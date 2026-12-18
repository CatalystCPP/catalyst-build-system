#include <cctype>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <iostream>
#include <print>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "catalyst/hooks.hpp"
#include "catalyst/process_exec.hpp"
#include "catalyst/subcommands/fetch.hpp"
#include "catalyst/subcommands/generate.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/result.hpp"
#include "catalyst/utils/toolchain.hpp"
#include "catalyst/utils/vcpkg.hpp"
#include "catalyst/utils/yaml/ryml_utils.hpp"

namespace catalyst::fetch {
namespace fs = std::filesystem;

std::string getCompilerVersion(const std::string &compiler_exe) {
    auto res = catalyst::processExecStdout({compiler_exe, "--version"});
    if (!res)
        return "";
    const std::string &out = *res;
    size_t pos = out.find("version");
    if (pos == std::string::npos) {
        pos = out.find(' ');
    }
    size_t digit_pos = std::string::npos;
    for (size_t i = (pos != std::string::npos ? pos : 0); i < out.size(); ++i) {
        if (std::isdigit(static_cast<unsigned char>(out[i]))) {
            digit_pos = i;
            break;
        }
    }
    if (digit_pos == std::string::npos)
        return "";
    size_t end_pos = digit_pos;
    while (end_pos < out.size() && (std::isdigit(static_cast<unsigned char>(out[end_pos])) || out[end_pos] == '.')) {
        end_pos++;
    }
    std::string version = out.substr(digit_pos, end_pos - digit_pos);
    size_t dot = version.find('.');
    if (dot != std::string::npos) {
        return version.substr(0, dot);
    }
    return version;
}

Result<void> fetchConanDeps(const std::vector<ryml::ConstNodeRef> &conan_deps,
                            const std::string &build_dir,
                            const utils::yaml::Configuration &config,
                            const std::vector<std::string> &profiles) {
    namespace yaml = utils::yaml;
    catalyst::logger.debug("Writing conanfile.txt in {}", build_dir);
    fs::path build_path(build_dir);
    fs::create_directories(build_path);
    fs::path conanfile_path = build_path / "conanfile.txt";
    std::ofstream conanfile(conanfile_path);
    if (!conanfile.is_open()) {
        return std::unexpected(std::format("Failed to open {} for writing", conanfile_path.string()));
    }

    conanfile << "[requires]\n";
    for (ryml::ConstNodeRef dep : conan_deps) {
        auto name = yaml::asString(yaml::child(dep, "name"));
        auto version = yaml::asString(yaml::child(dep, "version"));
        if (!name || !version) {
            return std::unexpected("Conan dependency is missing 'name' or 'version'.");
        }
        conanfile << *name << "/" << *version << "\n";
    }

    conanfile << "\n[generators]\n";
    conanfile << "PkgConfigDeps\n";
    conanfile.close();

    catalyst::logger.info("Installing Conan dependencies...");

    // Build conan command
    std::vector<std::string> conan_cmd = {"conan",
                                          "install",
                                          build_dir,
                                          "--output-folder=" + (build_path / "conan").string(),
                                          "--build=missing",
                                          "-g",
                                          "PkgConfigDeps"};

    // 1. Determine build type
    std::string build_type = "Release";
    for (const auto &profile : profiles) {
        if (profile == "debug") {
            build_type = "Debug";
            break;
        }
    }
    conan_cmd.push_back("-s");
    conan_cmd.push_back("build_type=" + build_type);

    // 2. Determine compiler from the active toolchain's C++ compiler.
    catalyst::toolchain::ToolchainDef tc;
    if (auto tc_path = config.getString("manifest.toolchain")) {
        auto parsed = catalyst::toolchain::parseToolchain(*tc_path);
        if (!parsed) {
            return std::unexpected(std::format("Failed to load toolchain {}: {}", *tc_path, parsed.error()));
        }
        tc = std::move(*parsed);
    }
    if (const std::string &cxx = tc.compiler.cxx.executable; !cxx.empty()) {
        std::string compiler = "";
        if (cxx.find("clang++") != std::string::npos || cxx.find("clang") != std::string::npos) {
            compiler = "clang";
        } else if (cxx.find("g++") != std::string::npos || cxx.find("gcc") != std::string::npos) {
            compiler = "gcc";
        } else if (cxx.find("cl") != std::string::npos || cxx.find("MSVC") != std::string::npos) {
            compiler = "msvc";
        }

        if (!compiler.empty()) {
            conan_cmd.push_back("-s");
            conan_cmd.push_back("compiler=" + compiler);

            std::string version = getCompilerVersion(cxx);
            if (!version.empty()) {
                conan_cmd.push_back("-s");
                conan_cmd.push_back("compiler.version=" + version);
            }

            if (compiler == "gcc" || compiler == "clang") {
#if defined(__linux__)
                conan_cmd.push_back("-s");
                conan_cmd.push_back("compiler.libcxx=libstdc++11");
#endif
            }

            conan_cmd.push_back("-s");
            conan_cmd.push_back("compiler.cppstd=23");
        }
    }

    std::string cmd_str;
    for (const auto &arg : conan_cmd) {
        cmd_str += arg + " ";
    }
    catalyst::logger.debug("Executing Conan command: {}", cmd_str);

    auto res = catalyst::processExec(std::move(conan_cmd));
    if (!res) {
        return std::unexpected(res.error());
    }

    if (res.value().get() != 0) {
        return std::unexpected("Conan installation failed.");
    }

    return {};
}

namespace {

Result<void> fetchGit(
    const std::string &build_dir, std::string name, std::string source, std::string version, std::string hash = "") {
    catalyst::logger.debug("Fetching git dependency: {}@{} (hash: {}) from {}", name, version, hash, source);
    fs::path dep_path = fs::path(build_dir) / "catalyst-libs" / name;

    std::string target = hash.empty() ? version : hash;
    std::println(std::cout, "Fetching: {}@{} from {}", name, target, source);

    std::vector<std::string> args;
    if (hash.empty()) {
        args = {"git", "clone", "--depth", "1"};
        if (version == "latest") {
            args.emplace_back("--");
            args.push_back(source);
            args.push_back(dep_path.string());
        } else {
            args.emplace_back("--branch");
            args.push_back(version);
            args.emplace_back("--");
            args.push_back(source);
            args.push_back(dep_path.string());
        }
        if (catalyst::processExec(std::move(args)).value().get() != 0) {
            return std::unexpected(std::format("Failed to fetch dependency: {}", name));
        }
    } else {
        // If we have a hash, we clone and then checkout the hash.
        // We can still try --depth 1 if we're lucky, but it's safer to clone and checkout.
        // Actually, let's try to be efficient:
        args = {"git", "clone", source, dep_path.string()};
        if (catalyst::processExec(std::move(args)).value().get() != 0) {
            return std::unexpected(std::format("Failed to clone dependency: {}", name));
        }

        args = {"git", "-C", dep_path.string(), "checkout", hash};
        if (catalyst::processExec(std::move(args)).value().get() != 0) {
            return std::unexpected(std::format("Failed to checkout hash {} for dependency: {}", hash, name));
        }
    }

    return {};
}

Result<void> fetchSystem(const std::string &name) {
    // assuming installed on system
    catalyst::logger.debug("Skipping fetch for system dependency: {}", name);
    return {};
}

Result<void> fetchCustom(const std::string &name) {
    // Resolution happens by running the dependency's command/script at
    // generate time (see findCustom); nothing to fetch upfront.
    catalyst::logger.debug("Skipping fetch for custom dependency: {}", name);
    return {};
}

struct FetchLocalArgs {
    std::string name;
    std::string path;
    std::vector<std::string> profiles;
    std::vector<std::string> features;
    bool force_rebuild = false;
    bool regen = false;
    std::filesystem::path executable_path{"catalyst"};
};

Result<void> fetchLocal(const FetchLocalArgs &fn_args) {
    const std::string &name = fn_args.name;
    const std::string &path = fn_args.path;
    std::vector<std::string> profiles = fn_args.profiles;
    if (profiles.empty())
        profiles.emplace_back("common");
    std::error_code ec;
    fs::path local_path = fs::weakly_canonical(path, ec);
    if (ec) {
        return std::unexpected(
            std::format("Failed to resolve path '{}' for local dependency '{}': {}", path, name, ec.message()));
    }
    std::string local_path_str = local_path.string();
    const char *visited_env_tmp = std::getenv("CATALYST_VISITED");
    std::string visited_env = visited_env_tmp ? visited_env_tmp : "";

    // Cycle detection
    std::string_view visited_view(visited_env);
    size_t start = 0;
    while (start < visited_view.length()) {
        size_t end = visited_view.find(':', start);
        if (end == std::string_view::npos)
            end = visited_view.length();
        std::string_view segment = visited_view.substr(start, end - start);
        if (!segment.empty()) {
            std::error_code ec;
            if (fs::equivalent(fs::path(segment), local_path, ec) || (!ec && segment == local_path_str)) {
                return std::unexpected(std::format("Dependency cycle detected involving {}", local_path_str));
            }
        }
        start = end + 1;
    }

    std::string new_visited = visited_env.empty() ? local_path_str : visited_env + ":" + local_path_str;

    catalyst::logger.explain("Recursively building local dependency '{}' at '{}'.", name, local_path.string());
    catalyst::logger.debug("Recursively building local dependency: {} at {}", name, local_path.string());
    std::println(std::cout, "Building local dependency: {} at {}", name, local_path.string());

    std::vector<std::string> args = {
        fn_args.executable_path.empty() ? std::string{"catalyst"} : fn_args.executable_path.string(), "build"};
    if (catalyst::logger.explainEnabled())
        args.emplace_back("--explain");
    if (fn_args.regen || fn_args.force_rebuild)
        args.emplace_back("--regen");
    if (fn_args.force_rebuild)
        args.emplace_back("--force-rebuild");
    // Bind each value to its option: names such as "test" are also CLI subcommands.
    for (const auto &profile : profiles)
        args.push_back("--profiles=" + profile);
    for (const auto &feature : fn_args.features)
        args.push_back("--features=" + feature);

    std::unordered_map<std::string, std::string> env_map;
    env_map["CATALYST_VISITED"] = new_visited;
    env_map["CATALYST_MACHINE"] = "1";
    if (catalyst::logger.getVerboseLogging())
        env_map["CATALYST_VERBOSE"] = "1";
    std::unordered_map<std::string, std::string> child_env;
    if (catalyst::logger.explainEnabled()) {
        child_env = catalyst::logger.explainChildEnvironment(name);
        env_map.insert(child_env.begin(), child_env.end());
    }

    auto res = catalyst::processExec(std::move(args), local_path.string(), env_map);
    if (!res) {
        if (catalyst::logger.explainEnabled()) {
            catalyst::logger.collectExplainChild(child_env, name, std::nullopt);
        }
        catalyst::logger.explain("Failed to execute build for local dependency '{}': {}", name, res.error());
        return std::unexpected(res.error());
    }

    const int exit_code = res.value().get();
    if (catalyst::logger.explainEnabled()) {
        catalyst::logger.collectExplainChild(child_env, name, exit_code);
    }
    if (exit_code != 0) {
        catalyst::logger.explain("Local dependency '{}' build exited with non-zero status code: {}", name, exit_code);
        return std::unexpected(std::format("Failed to build local dependency: {}", name));
    }
    catalyst::logger.explain("Local dependency '{}' build completed successfully.", name);

    return {};
}

struct LockedDep {
    std::string hash;
    std::string url;
    std::string version;
    std::string triplet;
    std::string path;
    std::optional<int> port_version;
};

Result<void> fetchDependency(ryml::ConstNodeRef dep,
                             const std::string &build_dir,
                             const std::unordered_map<std::string, LockedDep> &lockfile_deps,
                             const Parse &parse_args) {
    namespace yaml = utils::yaml;
    auto name = yaml::asString(yaml::child(dep, "name")).value_or("");
    auto source = yaml::asString(yaml::child(dep, "source")).value_or("");

    if (source == "local" && parse_args.workspace) {
        if (auto member = parse_args.workspace->findPackage(name)) {
            catalyst::logger.explain(
                "Dependency '{}' resolved to workspace member at '{}'", name, member->path.string());
            catalyst::logger.info(
                "Dependency '{}' found in workspace at '{}'. Linking...", name, member->path.string());
            fs::path lib_path = fs::path(build_dir) / "catalyst-libs" / name;

            try {
                if (fs::exists(lib_path) || fs::is_symlink(lib_path)) {
                    if (fs::is_symlink(lib_path)) {
                        if (fs::read_symlink(lib_path) != member->path) {
                            fs::remove(lib_path);
                            fs::create_directory_symlink(member->path, lib_path);
                        }
                    } else {
                        fs::remove_all(lib_path);
                        fs::create_directory_symlink(member->path, lib_path);
                    }
                } else {
                    fs::create_directories(lib_path.parent_path());
                    fs::create_directory_symlink(member->path, lib_path);
                }
            } catch (const std::exception &e) {
                return std::unexpected(e.what());
            }

            // When orchestrated from the workspace root, prerequisite members have already been built in
            // topological order. When building a member directly, incrementally check/build the dependency.
            if (std::getenv("CATALYST_WORKSPACE_MEMBER_BUILD") == nullptr) {
                std::vector<std::string> profiles_vec = Workspace::resolveDependencyProfiles(
                    yaml::asStringVector(yaml::child(dep, "profiles")).value_or(std::vector<std::string>{}), member);
                auto features = yaml::asStringVector(yaml::child(dep, "using")).value_or(std::vector<std::string>{});
                if (auto res = fetchLocal({.name = name,
                                           .path = member->path.string(),
                                           .profiles = profiles_vec,
                                           .features = features,
                                           .force_rebuild = parse_args.force_rebuild,
                                           .regen = parse_args.regen,
                                           .executable_path = parse_args.executable_path});
                    !res) {
                    return std::unexpected(res.error());
                }
            }
            return {};
        }
    }

    catalyst::logger.debug("Fetching dependency '{}' from '{}'", name, source);

    // Check if locked
    std::string locked_hash;
    std::string locked_url;
    std::string locked_version;
    std::string locked_path;
    if (lockfile_deps.contains(name)) {
        locked_hash = lockfile_deps.at(name).hash;
        locked_url = lockfile_deps.at(name).url;
        locked_version = lockfile_deps.at(name).version;
        locked_path = lockfile_deps.at(name).path;
        catalyst::logger.explain("Dependency '{}' is locked: version='{}', hash='{}', url='{}', path='{}'",
                                 name,
                                 locked_version,
                                 locked_hash,
                                 locked_url,
                                 locked_path);
        catalyst::logger.debug("Dependency '{}' is locked.", name);
    } else {
        catalyst::logger.explain("Dependency '{}' is unpinned (no matching entry in lockfile)", name);
    }

    if (source == "system") {
        catalyst::logger.explain("Dependency '{}': selected source 'system' (discovery via pkg-config)", name);
        if (auto res = fetchSystem(name); !res)
            return std::unexpected(res.error());
    } else if (source == "custom") {
        catalyst::logger.explain("Dependency '{}': selected source 'custom'", name);
        if (auto res = fetchCustom(name); !res)
            return std::unexpected(res.error());
    } else if (source == "local") {
        std::string path;
        if (!locked_path.empty()) {
            fs::path candidate{locked_path};
            if (parse_args.workspace && candidate.is_relative()
                && fs::exists(parse_args.workspace->getRoot() / candidate)) {
                path = (parse_args.workspace->getRoot() / candidate).string();
            } else {
                path = locked_path;
            }
        } else if (auto p = yaml::asString(yaml::child(dep, "path")))
            path = *p;
        else
            return std::unexpected(std::format("Local dependency '{}' is missing path.", name));

        catalyst::logger.explain("Dependency '{}': selected source 'local' at path '{}'", name, path);
        std::vector<std::string> profiles_vec =
            yaml::asStringVector(yaml::child(dep, "profiles")).value_or(std::vector<std::string>{});
        auto features = yaml::asStringVector(yaml::child(dep, "using")).value_or(std::vector<std::string>{});
        if (auto res = fetchLocal({.name = name,
                                   .path = path,
                                   .profiles = profiles_vec,
                                   .features = features,
                                   .force_rebuild = parse_args.force_rebuild,
                                   .regen = parse_args.regen,
                                   .executable_path = parse_args.executable_path});
            !res)
            return std::unexpected(res.error());
    } else {
        fs::path dep_path = fs::path(build_dir) / "catalyst-libs" / name;
        std::string version;
        if (!locked_version.empty())
            version = locked_version;
        else if (auto v = yaml::asString(yaml::child(dep, "version")))
            version = *v;
        else
            version = "latest";

        std::string url;
        if (!locked_url.empty())
            url = locked_url;
        else if (auto u = yaml::asString(yaml::child(dep, "url")); source == "git" && u)
            url = *u;
        else
            url = source;

        auto trim_ws = [](std::string s) {
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
                s.pop_back();
            return s;
        };

        auto checkout_matches_request = [&]() -> bool {
            if (!fs::exists(dep_path / ".git")) {
                return true;
            }
            const std::string desired_ref = !locked_hash.empty() ? locked_hash : version;
            if (desired_ref.empty() || desired_ref == "latest") {
                return true;
            }
            auto head_res = catalyst::processExecStdout({"git", "-C", dep_path.string(), "rev-parse", "HEAD"});
            if (!head_res) {
                return false;
            }
            const std::string head_sha = trim_ws(*head_res);
            for (const std::string &candidate : {desired_ref + "^{commit}",
                                                 "refs/tags/" + desired_ref + "^{commit}",
                                                 "refs/remotes/origin/" + desired_ref + "^{commit}"}) {
                auto target_res =
                    catalyst::processExecStdout({"git", "-C", dep_path.string(), "rev-parse", "--verify", candidate});
                if (target_res && trim_ws(*target_res) == head_sha) {
                    return true;
                }
            }
            return false;
        };

        bool needs_clone = !fs::exists(dep_path);
        if (!needs_clone && !checkout_matches_request()) {
            catalyst::logger.info("Git dependency '{}' version/ref changed to '{}'; refetching.",
                                  name,
                                  !locked_hash.empty() ? locked_hash : version);
            std::error_code rm_ec;
            fs::remove_all(dep_path, rm_ec);
            if (rm_ec) {
                return std::unexpected(
                    std::format("Failed to remove stale git checkout '{}': {}", dep_path.string(), rm_ec.message()));
            }
            needs_clone = true;
        }

        if (!needs_clone) {
            catalyst::logger.explain(
                "Dependency '{}': selected source 'git' (reusing cached checkout at '{}')", name, dep_path.string());
            std::println(std::cout, "Skipping fetch for existing git dependency: {}", name);
        } else {
            catalyst::logger.explain(
                "Dependency '{}': selected source 'git' (cloning from url='{}', ref/version='{}')", name, url, version);
            if (auto res = fetchGit(build_dir, name, url, version, locked_hash); !res)
                return std::unexpected(res.error());
        }

        if (fs::exists(dep_path / "catalyst.yaml") || fs::exists(dep_path / "CATALYST.yaml")) {
            std::vector<std::string> profiles_vec =
                yaml::asStringVector(yaml::child(dep, "profiles")).value_or(std::vector<std::string>{});
            if (profiles_vec.empty())
                profiles_vec.emplace_back("common");
            auto features = yaml::asStringVector(yaml::child(dep, "using")).value_or(std::vector<std::string>{});
            if (auto res = fetchLocal({.name = name,
                                       .path = dep_path.string(),
                                       .profiles = profiles_vec,
                                       .features = features,
                                       .force_rebuild = parse_args.force_rebuild,
                                       .regen = parse_args.regen,
                                       .executable_path = parse_args.executable_path});
                !res) {
                return std::unexpected(res.error());
            }
        }
    }
    return {};
}

} // namespace

std::string fetchState(const utils::yaml::Configuration &config, const std::optional<Workspace> &workspace) {
    namespace yaml = utils::yaml;
    std::string state = "v1\n";
    if (auto deps = yaml::child(config.rootRef(), "dependencies"); deps.readable()) {
        state += "dependencies:\n";
        state += yaml::emitYaml(deps);
        state += "\n";
    } else {
        state += "dependencies: []\n";
    }

    fs::path lockfile_path = workspace ? (workspace->getRoot() / "catalyst.lock") : fs::path("catalyst.lock");
    std::error_code ec;
    if (fs::exists(lockfile_path, ec) && !ec) {
        std::ifstream lock_in{lockfile_path, std::ios::binary};
        if (lock_in) {
            state += "lockfile:\n";
            state.append(std::istreambuf_iterator<char>{lock_in}, std::istreambuf_iterator<char>{});
            state += "\n";
        } else {
            state += "lockfile: <unreadable>\n";
        }
    } else {
        state += "lockfile: <none>\n";
    }
    return state;
}

Result<void> action(const Parse &parse_args) {
    catalyst::logger.debug("Fetch subcommand invoked.");
    catalyst::logger.debug("Composing profiles.");
    utils::yaml::Configuration config{parse_args.profiles};

    if (parse_args.local_only) {
        catalyst::logger.explain("Dependency fetch mode: local-only incremental check");
    } else {
        catalyst::logger.explain("Dependency fetch mode: full dependency fetch");
        catalyst::logger.debug("Running pre-fetch hooks.");
        if (auto res = hooks::preFetch(config); !res)
            return res;
    }

    // Load lockfile if it exists
    std::unordered_map<std::string, LockedDep> lockfile_deps;
    std::optional<std::string> locked_vcpkg_baseline;
    fs::path lockfile_path = "catalyst.lock";
    if (parse_args.workspace) {
        lockfile_path = parse_args.workspace->getRoot() / "catalyst.lock";
    }

    if (fs::exists(lockfile_path)) {
        namespace yaml = utils::yaml;
        catalyst::logger.info("Using lockfile at {}", lockfile_path.string());
        auto lock_tree = yaml::loadFile(lockfile_path);
        if (!lock_tree) {
            catalyst::logger.warn("Failed to load lockfile: {}", lock_tree.error());
        } else if (ryml::ConstNodeRef lock_deps = yaml::child(lock_tree->crootref(), "dependencies");
                   lock_deps.readable() && lock_deps.is_seq()) {
            locked_vcpkg_baseline =
                yaml::asString(yaml::child(yaml::child(lock_tree->crootref(), "vcpkg"), "builtin_baseline"));
            for (ryml::ConstNodeRef dep : lock_deps.children()) {
                auto dep_name = yaml::asString(yaml::child(dep, "name"));
                if (!dep_name)
                    continue;
                LockedDep ld;
                ld.hash = yaml::asString(yaml::child(dep, "hash")).value_or("");
                ld.url = yaml::asString(yaml::child(dep, "url")).value_or("");
                ld.version = yaml::asString(yaml::child(dep, "version")).value_or("");
                ld.triplet = yaml::asString(yaml::child(dep, "triplet")).value_or("");
                ld.path = yaml::asString(yaml::child(dep, "path")).value_or("");
                ld.port_version = yaml::asInt(yaml::child(dep, "port_version"));
                lockfile_deps[*dep_name] = ld;
            }
        }
        catalyst::logger.explain("Lockfile discovered at '{}' ({} pinned dependencies loaded)",
                                 fs::absolute(lockfile_path).string(),
                                 lockfile_deps.size());
    } else {
        catalyst::logger.explain("No lockfile found at '{}'", fs::absolute(lockfile_path).string());
    }

    namespace yaml = utils::yaml;
    std::string build_dir = config.getBuildDir().string();
    if (!parse_args.local_only) {
        std::error_code ec;
        fs::remove(fs::path(build_dir) / FETCH_STATE_FILENAME, ec);
    }
    if (auto deps = yaml::child(config.rootRef(), "dependencies"); deps.readable() && deps.is_seq()) {
        std::vector<ryml::ConstNodeRef> parallel_deps;
        std::vector<ryml::ConstNodeRef> serial_deps;
        std::vector<ryml::ConstNodeRef> conan_deps;
        std::vector<utils::vcpkg::Dependency> vcpkg_deps;
        std::unordered_set<std::string> seen_deps;

        for (int ii = 0; ryml::ConstNodeRef dep : deps.children()) {
            auto name_opt = yaml::asString(yaml::child(dep, "name"));
            if (!name_opt) {
                return std::unexpected(std::format("Dependency: {} does not define field: name", ii));
            }
            std::string name = *name_opt;
            auto source_opt = yaml::asString(yaml::child(dep, "source"));
            if (!source_opt) {
                catalyst::logger.error("Dependency: {} does not define field: source", name);
                return std::unexpected(std::format("Dependency: {} does not define field: source", name));
            }

            if (parse_args.local_only && *source_opt != "local") {
                ++ii;
                continue;
            }

            // 1. Deduplicate by logical target name
            if (seen_deps.contains(name)) {
                catalyst::logger.debug("Skipping duplicate dependency entry: {}", name);
                ++ii;
                continue;
            }
            seen_deps.insert(name);

            std::string source = *source_opt;
            bool is_workspace_member =
                source == "local" && parse_args.workspace && parse_args.workspace->findPackage(name).has_value();

            if (source == "vcpkg") {
                const auto locked = lockfile_deps.find(name);
                const std::string version = locked != lockfile_deps.end() && !locked->second.version.empty()
                                                ? locked->second.version
                                                : yaml::asString(yaml::child(dep, "version")).value_or("latest");
                const std::string triplet = locked != lockfile_deps.end() && !locked->second.triplet.empty()
                                                ? locked->second.triplet
                                                : yaml::asString(yaml::child(dep, "triplet")).value_or("");
                if (triplet.empty()) {
                    return std::unexpected(std::format("vcpkg dependency '{}' is missing triplet.", name));
                }
                vcpkg_deps.push_back(
                    {.name = name,
                     .version = version,
                     .triplet = triplet,
                     .features = yaml::asStringVector(yaml::child(dep, "using")).value_or(std::vector<std::string>{}),
                     .port_version = locked != lockfile_deps.end() ? locked->second.port_version : std::nullopt});
                ++ii;
                continue;
            }

            // 2. Categorize by safety
            // Workspace links, vcpkg installs, and local builds mutate shared state
            if (source == "conan") {
                conan_deps.push_back(dep);
            } else if (is_workspace_member || source == "local") {
                serial_deps.push_back(dep);
            } else {
                parallel_deps.push_back(dep);
            }
            ++ii;
        }

        if (!vcpkg_deps.empty()) {
            catalyst::logger.info("Installing vcpkg dependencies in manifest mode.");
            auto installed = utils::vcpkg::install(vcpkg_deps, build_dir, locked_vcpkg_baseline);
            if (!installed) {
                return std::unexpected(installed.error());
            }
        }

        // 3. Execute parallel-safe (git, system)
        if (!parallel_deps.empty()) {
            std::vector<std::future<Result<void>>> futures;
            for (auto dep : parallel_deps) {
                // Launch fetch in parallel
                futures.push_back(std::async(std::launch::async, [dep, build_dir, &lockfile_deps, &parse_args]() {
                    return fetchDependency(dep, build_dir, lockfile_deps, parse_args);
                }));
            }

            // Wait for all fetches and collect errors
            std::vector<std::string> errors;
            for (auto &f : futures) {
                if (auto res = f.get(); !res) {
                    errors.push_back(res.error());
                }
            }

            if (!errors.empty()) {
                std::string combined_error = "Parallel fetch failed with the following errors:\n";
                for (const auto &err : errors) {
                    combined_error += " - " + err + "\n";
                }
                return std::unexpected(combined_error);
            }
        }

        // 4. Execute serial-only (vcpkg, local, workspace link)
        // Maintain fail-fast semantics for these
        for (auto dep : serial_deps) {
            if (auto res = fetchDependency(dep, build_dir, lockfile_deps, parse_args); !res) {
                return res; // Fail fast
            }
        }

        // Execute Conan dependencies seperately from other dependencies since conan needs compiler info and stuff
        if (!conan_deps.empty()) {
            if (auto res = fetchConanDeps(conan_deps, build_dir, config, parse_args.profiles); !res) {
                return res;
            }
        }
    }

    if (!parse_args.local_only) {
        catalyst::logger.debug("Running post-fetch hooks.");
        if (auto res = hooks::postFetch(config); !res)
            return res;

        std::error_code ec;
        fs::create_directories(build_dir, ec);
        const fs::path fetch_state_path = fs::path(build_dir) / FETCH_STATE_FILENAME;
        std::ofstream fetch_state_out{fetch_state_path, std::ios::binary | std::ios::trunc};
        if (fetch_state_out) {
            fetch_state_out << fetchState(config, parse_args.workspace);
        }
        // Invalidate the generated build file state so the next build regenerates
        // with the freshly fetched dependency artifacts.
        fs::remove(fs::path(build_dir) / catalyst::generate::GENERATION_STATE_FILENAME, ec);
    }

    catalyst::logger.debug("Fetch subcommand finished successfully.");
    return {};
}
} // namespace catalyst::fetch
