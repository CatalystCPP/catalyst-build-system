#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <ranges>
#include <string>
#include <vector>

#include "catalyst/dir_guard.hpp"
#include "catalyst/process_exec.hpp"
#include "catalyst/subcommands/install.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/os/os_defs.hpp"
#include "catalyst/utils/result.hpp"
#include "catalyst/utils/toolchain.hpp"
#include "catalyst/utils/yaml/configuration.hpp"

namespace catalyst::install {
namespace fs = std::filesystem;

namespace {
#if defined(__linux__)
bool isBuildTreePath(const fs::path &entry, const fs::path &source_path, const fs::path &build_dir) {
    if (!entry.is_absolute()) {
        return false;
    }
    std::error_code ec;
    fs::path norm_entry = fs::weakly_canonical(entry, ec);
    if (ec) {
        norm_entry = entry.lexically_normal();
    }
    fs::path norm_build = fs::weakly_canonical(build_dir, ec);
    if (ec) {
        norm_build = build_dir.lexically_normal();
    }
    fs::path norm_source = fs::weakly_canonical(source_path, ec);
    if (ec) {
        norm_source = source_path.lexically_normal();
    }

    auto is_prefix = [](const fs::path &prefix, const fs::path &target) {
        auto pit = prefix.begin();
        auto tit = target.begin();
        for (; pit != prefix.end() && tit != target.end(); ++pit, ++tit) {
            if (*pit != *tit) {
                return false;
            }
        }
        return pit == prefix.end();
    };

    if (is_prefix(norm_build, norm_entry) || is_prefix(norm_source, norm_entry)) {
        return true;
    }
    return std::ranges::any_of(norm_entry, [](const fs::path &part) { return part == "build"; });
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

void stripBuildTreeRpath(const fs::path &artifact_path, const fs::path &source_path, const fs::path &build_dir) {
    if (!isElfBinary(artifact_path) || !catalyst::utils::os::isCommandInstalled("patchelf")) {
        return;
    }
    auto rpath_res = catalyst::processExecStdout({"patchelf", "--print-rpath", artifact_path.string()});
    if (!rpath_res) {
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
    bool modified = false;
    std::size_t start = 0;
    while (start <= rpath.size()) {
        std::size_t colon = rpath.find(':', start);
        std::string entry = (colon == std::string::npos) ? rpath.substr(start) : rpath.substr(start, colon - start);
        if (!entry.empty()) {
            if (isBuildTreePath(fs::path(entry), source_path, build_dir)) {
                modified = true;
            } else {
                kept.push_back(std::move(entry));
            }
        }
        if (colon == std::string::npos) {
            break;
        }
        start = colon + 1;
    }

    if (!modified) {
        return;
    }

    if (kept.empty()) {
        catalyst::logger.debug("Removing build-tree RPATH/RUNPATH from '{}'", artifact_path.string());
        if (auto res = catalyst::processExec(
                {"patchelf", "--remove-rpath", artifact_path.string()}, std::nullopt, std::nullopt, true)) {
            (void)res.value().get();
        }
    } else {
        std::string joined = kept[0];
        for (std::size_t i = 1; i < kept.size(); ++i) {
            joined += ':';
            joined += kept[i];
        }
        catalyst::logger.debug("Updating RPATH/RUNPATH on '{}' to '{}'", artifact_path.string(), joined);
        if (auto res = catalyst::processExec(
                {"patchelf", "--set-rpath", joined, artifact_path.string()}, std::nullopt, std::nullopt, true)) {
            (void)res.value().get();
        }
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
                stripBuildTreeRpath(dest, source_path, fs::absolute(build_dir));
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
