#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <ranges>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#include "catalyst/dir_guard.hpp"
#include "catalyst/process_exec.hpp"
#include "catalyst/subcommands/install.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/os/os_defs.hpp"
#include "catalyst/utils/result.hpp"
#include "catalyst/utils/toolchain.hpp"
#include "catalyst/utils/yaml/configuration.hpp"
#include "catalyst/utils/yaml/ryml_utils.hpp"
#include "catalyst/workspace.hpp"

namespace catalyst::install {
namespace fs = std::filesystem;

namespace {
#if defined(__linux__)
fs::path normalizePath(const fs::path &p) {
    std::error_code ec;
    fs::path norm = fs::weakly_canonical(p, ec);
    if (ec) {
        return p.lexically_normal();
    }
    return norm;
}

bool isPathPrefix(const fs::path &prefix, const fs::path &target) {
    auto pit = prefix.begin();
    auto tit = target.begin();
    for (; pit != prefix.end() && tit != target.end(); ++pit, ++tit) {
        if (*pit != *tit) {
            return false;
        }
    }
    return pit == prefix.end();
}

std::vector<fs::path> collectBuildTreeRoots(const fs::path &source_path,
                                            const fs::path &build_dir,
                                            const utils::yaml::Configuration &config) {
    std::vector<fs::path> roots;
    auto add_root = [&](const fs::path &p) {
        fs::path norm = normalizePath(p);
        if (!std::ranges::contains(roots, norm)) {
            roots.push_back(std::move(norm));
        }
    };

    add_root(build_dir);
    add_root(source_path);

    if (auto ws = catalyst::Workspace::findRoot(source_path)) {
        add_root(ws->getRoot() / "build");
        for (const auto &[_, member] : ws->getMembers()) {
            add_root(member.path);
        }
    }

    namespace yaml = catalyst::utils::yaml;
    ryml::ConstNodeRef deps = yaml::child(config.rootRef(), "dependencies");
    if (deps.readable() && deps.is_seq()) {
        for (ryml::ConstNodeRef dep : deps.children()) {
            auto src = yaml::asString(yaml::child(dep, "source"));
            if (!src || *src != "local") {
                continue;
            }
            if (auto dep_path = yaml::asString(yaml::child(dep, "path")); dep_path && !dep_path->empty()) {
                fs::path resolved = fs::path(*dep_path);
                if (resolved.is_relative()) {
                    resolved = source_path / resolved;
                }
                add_root(resolved);
            }
        }
    }

    return roots;
}

bool isBuildTreePath(const fs::path &entry, const std::vector<fs::path> &build_tree_roots) {
    if (!entry.is_absolute()) {
        return false;
    }
    fs::path norm_entry = normalizePath(entry);
    return std::ranges::any_of(build_tree_roots, [&](const fs::path &root) { return isPathPrefix(root, norm_entry); });
}

bool isElfBinary(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    std::array<unsigned char, 4> magic{};
    in.read(reinterpret_cast<char *>(magic.data()), static_cast<std::streamsize>(magic.size()));
    return in.gcount() == 4 && magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F';
}

void relocateBuildTreeRpath(const fs::path &artifact_path,
                            const fs::path &install_path,
                            bool is_shared_lib,
                            const std::vector<fs::path> &build_tree_roots,
                            std::unordered_set<std::string> &visited) {
    if (!isElfBinary(artifact_path)) {
        return;
    }
    const std::string canonical_key = normalizePath(artifact_path).string();
    if (!visited.insert(canonical_key).second) {
        return;
    }
    if (!catalyst::utils::os::isCommandInstalled("patchelf")) {
        return;
    }

    auto rpath_res = catalyst::processExecStdout({"patchelf", "--print-rpath", artifact_path.string()});
    if (!rpath_res) {
        catalyst::logger.warn("Failed to inspect RPATH on '{}': {}", artifact_path.string(), rpath_res.error());
        return;
    }
    std::string rpath = *rpath_res;
    while (!rpath.empty() && (rpath.back() == '\n' || rpath.back() == '\r' || rpath.back() == ' ')) {
        rpath.pop_back();
    }
    if (rpath.empty()) {
        return;
    }

    std::vector<std::string> kept;
    std::vector<fs::path> stripped_dirs;
    std::size_t start = 0;
    while (start <= rpath.size()) {
        std::size_t colon = rpath.find(':', start);
        std::string entry = (colon == std::string::npos) ? rpath.substr(start) : rpath.substr(start, colon - start);
        if (!entry.empty()) {
            if (isBuildTreePath(fs::path(entry), build_tree_roots)) {
                stripped_dirs.emplace_back(entry);
            } else {
                kept.push_back(std::move(entry));
            }
        }
        if (colon == std::string::npos) {
            break;
        }
        start = colon + 1;
    }

    if (stripped_dirs.empty()) {
        return;
    }

    // Check DT_NEEDED entries against stripped build-tree directories so local shared libraries
    // are installed alongside the artifact instead of leaving broken links.
    auto needed_res = catalyst::processExecStdout({"patchelf", "--print-needed", artifact_path.string()});
    if (!needed_res) {
        catalyst::logger.warn(
            "Failed to inspect DT_NEEDED on '{}': {}; leaving RPATH unchanged to avoid breaking runtime lookup.",
            artifact_path.string(),
            needed_res.error());
        return;
    }

    bool installed_local_shlib = false;
    std::vector<fs::path> copied_shlibs;
    std::istringstream needed_stream(*needed_res);
    std::string needed_lib;
    while (std::getline(needed_stream, needed_lib)) {
        while (!needed_lib.empty() && (needed_lib.back() == '\r' || needed_lib.back() == ' ')) {
            needed_lib.pop_back();
        }
        if (needed_lib.empty()) {
            continue;
        }
        for (const auto &dir : stripped_dirs) {
            fs::path candidate = dir / needed_lib;
            std::error_code ec;
            if (fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec)) {
                fs::path dest_lib_dir = install_path / "lib";
                fs::path dest_lib = dest_lib_dir / needed_lib;
                try {
                    fs::create_directories(dest_lib_dir);
                    fs::copy_file(candidate, dest_lib, fs::copy_options::overwrite_existing);
                    catalyst::logger.info(
                        "Installing shared dependency: {} -> {}", candidate.string(), dest_lib.string());
                    installed_local_shlib = true;
                    copied_shlibs.push_back(dest_lib);
                } catch (const fs::filesystem_error &e) {
                    catalyst::logger.warn(
                        "Failed to install shared dependency '{}' to '{}': {}; leaving RPATH unchanged.",
                        candidate.string(),
                        dest_lib.string(),
                        e.what());
                    return;
                }
                break;
            }
        }
    }

    if (installed_local_shlib) {
        const std::string origin_rpath = is_shared_lib ? "$ORIGIN" : "$ORIGIN/../lib";
        if (!std::ranges::contains(kept, origin_rpath)) {
            kept.insert(kept.begin(), origin_rpath);
        }
    }

    if (kept.empty()) {
        catalyst::logger.debug("Removing build-tree RPATH/RUNPATH from '{}'", artifact_path.string());
        auto res = catalyst::processExec(
            {"patchelf", "--remove-rpath", artifact_path.string()}, std::nullopt, std::nullopt, true);
        if (!res) {
            catalyst::logger.warn(
                "Failed to execute patchelf --remove-rpath on '{}': {}", artifact_path.string(), res.error());
        } else if (int code = res.value().get(); code != 0) {
            catalyst::logger.warn(
                "patchelf --remove-rpath failed on '{}' with exit code {}.", artifact_path.string(), code);
        }
    } else {
        std::string joined = kept[0];
        for (std::size_t i = 1; i < kept.size(); ++i) {
            joined += ':';
            joined += kept[i];
        }
        catalyst::logger.debug("Updating RPATH/RUNPATH on '{}' to '{}'", artifact_path.string(), joined);
        auto res = catalyst::processExec(
            {"patchelf", "--set-rpath", joined, artifact_path.string()}, std::nullopt, std::nullopt, true);
        if (!res) {
            catalyst::logger.warn(
                "Failed to execute patchelf --set-rpath on '{}': {}", artifact_path.string(), res.error());
        } else if (int code = res.value().get(); code != 0) {
            catalyst::logger.warn(
                "patchelf --set-rpath failed on '{}' with exit code {}.", artifact_path.string(), code);
        }
    }

    for (const auto &shlib : copied_shlibs) {
        relocateBuildTreeRpath(shlib, install_path, true, build_tree_roots, visited);
    }
}
#endif
} // namespace

Result<void> action(const Parse &parse_args) {
    catalyst::logger.debug("Install subcommand invoked.");

    // Handle source and target paths
    fs::path source_path = fs::absolute(parse_args.source_path);
    fs::path install_path = fs::absolute(parse_args.target_path);

    if (!fs::exists(source_path) || !fs::is_directory(source_path)) {
        return std::unexpected(std::format("Source directory '{}' does not exist.", source_path.string()));
    }

    catalyst::logger.debug("Changing working directory to: {}", source_path.string());
    catalyst::DirectoryChangeGuard dg(source_path);

    catalyst::logger.debug("Composing profiles.");
    utils::yaml::Configuration config;
    try {
        config = utils::yaml::Configuration(parse_args.profiles);
    } catch (const std::exception &e) {
        return std::unexpected(e.what());
    }

    fs::path build_dir = config.getBuildDir();

    if (!fs::exists(build_dir)) {
        return std::unexpected(
            std::format("Build directory '{}' does not exist in '{}'. Please run 'catalyst build' first.",
                        build_dir.string(),
                        source_path.string()));
    }

    catalyst::logger.info("Installing to: {}", install_path.string());

    try {
        fs::create_directories(install_path);
    } catch (const fs::filesystem_error &e) {
        return std::unexpected(std::format("Failed to create install directory: {}", e.what()));
    }

    // Resolve active toolchain to get extensions
    catalyst::toolchain::ToolchainDef tc;
    if (auto toolchain_path = config.getString("manifest.toolchain")) {
        if (auto parsed = catalyst::toolchain::parseToolchain(*toolchain_path)) {
            tc = std::move(*parsed);
        }
    }

    std::string type = config.getString("manifest.type").value_or("BINARY");
    std::string target_name = config.getString("manifest.name").value_or("name");
    std::string target_filename;
    std::string import_lib_filename; // For Windows SHAREDLIB
    fs::path artifact_subdir;
    fs::path import_lib_subdir = "lib";

    if (type == "STATICLIB") {
        std::string static_prefix = tc.extensions.static_lib_prefix;
        std::string static_ext = tc.extensions.static_lib.empty() ? ".a" : tc.extensions.static_lib;
        target_filename = static_prefix + target_name + static_ext;
        artifact_subdir = "lib";
    } else if (type == "SHAREDLIB") {
#if defined(_WIN32)
        std::string shared_ext = tc.extensions.shared_lib.empty() ? ".dll" : tc.extensions.shared_lib;
        target_filename = target_name + shared_ext;
        import_lib_filename = target_name + (tc.extensions.static_lib.empty() ? ".lib" : tc.extensions.static_lib);
        artifact_subdir = "bin";
#elif defined(__APPLE__)
        std::string shared_prefix = tc.extensions.shared_lib_prefix;
        std::string shared_ext = tc.extensions.shared_lib.empty() ? ".dylib" : tc.extensions.shared_lib;
        target_filename = shared_prefix + target_name + shared_ext;
        artifact_subdir = "lib";
#else
        std::string shared_prefix = tc.extensions.shared_lib_prefix;
        std::string shared_ext = tc.extensions.shared_lib.empty() ? ".so" : tc.extensions.shared_lib;
        target_filename = shared_prefix + target_name + shared_ext;
        artifact_subdir = "lib";
#endif
    } else if (type == "BINARY") {
#if defined(_WIN32)
        std::string binary_ext = tc.extensions.executable.empty() ? ".exe" : tc.extensions.executable;
        target_filename = target_name + binary_ext;
#else
        target_filename = target_name + tc.extensions.executable;
#endif
        artifact_subdir = "bin";
    } else if (type == "INTERFACE") {
        // noop
    } else {
        return std::unexpected(std::format(
            "Unexpected value for manifest.type: {}. Expected: STATICLIB, SHAREDLIB, BINARY, or INTERFACE.", type));
    }

    auto copy_artifact = [&](const fs::path &source,
                             const fs::path &dest_dir,
                             const std::string &filename,
                             bool required) -> Result<void> {
        fs::path dest = dest_dir / filename;
        if (fs::exists(source)) {
            catalyst::logger.info("Installing artifact: {} -> {}", source.string(), dest.string());
            try {
                fs::create_directories(dest_dir);
                fs::copy_file(source, dest, fs::copy_options::overwrite_existing);
            } catch (const fs::filesystem_error &e) {
                return std::unexpected(std::format("Failed to install artifact: {}", e.what()));
            }
#if defined(__linux__)
            if (type == "BINARY" || type == "SHAREDLIB") {
                const auto build_tree_roots = collectBuildTreeRoots(source_path, fs::absolute(build_dir), config);
                std::unordered_set<std::string> visited;
                relocateBuildTreeRpath(dest, install_path, type == "SHAREDLIB", build_tree_roots, visited);
            }
#endif
        } else if (required) {
            return std::unexpected(std::format(
                "Artifact '{}' not found in build directory. Please run 'catalyst build' first.", source.string()));
        } else {
            catalyst::logger.warn("Artifact '{}' not found in build directory. Skipping.", source.string());
        }
        return {};
    };

    if (type != "INTERFACE") {
        fs::path source_artifact = build_dir / target_filename;
        fs::path dest_artifact_dir = install_path / artifact_subdir;

        if (auto res = copy_artifact(source_artifact, dest_artifact_dir, target_filename, true); !res) {
            return res;
        }
    }

    // Handle Windows import lib for SHAREDLIB
    if (!import_lib_filename.empty()) {
        fs::path source_import_lib = build_dir / import_lib_filename;
        fs::path dest_import_lib_dir = install_path / import_lib_subdir;
        // We don't fail hard if import lib is missing, just warn, but it's usually important.
        if (auto res = copy_artifact(source_import_lib, dest_import_lib_dir, import_lib_filename, false); !res) {
            return res;
        }
    }

    // Install headers for library/interface targets if non-empty
    if (type != "BINARY") {
        if (auto include_dirs = config.getStringVector("manifest.dirs.include")) {
            fs::path dest_include_dir = install_path / "include";
            for (const auto &inc_dir : *include_dirs) {
                fs::path source_inc = fs::path(inc_dir); // Relative to current path (which is source_path)
                if (fs::exists(source_inc) && fs::is_directory(source_inc)) {
                    bool has_files = false;
                    for (const auto &entry : fs::recursive_directory_iterator(source_inc)) {
                        if (entry.is_regular_file()) {
                            has_files = true;
                            break;
                        }
                    }
                    if (!has_files) {
                        continue;
                    }
                    catalyst::logger.info(
                        "Installing headers from: {} -> {}", source_inc.string(), dest_include_dir.string());
                    try {
                        fs::create_directories(dest_include_dir);
                        for (const auto &entry : fs::recursive_directory_iterator(source_inc)) {
                            if (!entry.is_regular_file()) {
                                continue;
                            }
                            fs::path relative_path = fs::relative(entry.path(), source_inc);
                            fs::path target_path = dest_include_dir / relative_path;
                            fs::create_directories(target_path.parent_path());
                            fs::copy_file(entry.path(), target_path, fs::copy_options::overwrite_existing);
                        }
                    } catch (const fs::filesystem_error &e) {
                        return std::unexpected(std::format("Failed to install headers: {}", e.what()));
                    }
                }
            }
        }
    }

    catalyst::logger.debug("Install subcommand finished successfully.");
    return {};
}

} // namespace catalyst::install
