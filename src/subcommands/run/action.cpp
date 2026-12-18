#include <algorithm>
#include <cctype>
#include <expected>
#include <filesystem>
#include <format>
#include <print>
#include <string>
#include <vector>

#include "catalyst/dir_guard.hpp"
#include "catalyst/hooks.hpp"
#include "catalyst/process_exec.hpp"
#include "catalyst/subcommands/generate.hpp"
#include "catalyst/subcommands/run.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/result.hpp"
#include "catalyst/utils/yaml/configuration.hpp"

namespace fs = std::filesystem;

namespace catalyst::run {

namespace {
std::string commandStr(const fs::path &executable, const std::vector<std::string> &params) {
    catalyst::logger.debug("Constructing command string.");
    std::string command = executable;
    for (const auto &param : params) {
        command += " " + param;
    }
    return command;
}
std::string formatWorkspaceMembers(const Workspace &ws) {
    std::vector<std::string> names;
    names.reserve(ws.getMembers().size());
    for (const auto &[name, member] : ws.getMembers()) {
        names.push_back(name);
    }
    std::ranges::sort(names);
    std::string out;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i > 0) {
            out += ", ";
        }
        out += names[i];
    }
    return out;
}
} // namespace

Result<int> action(const Parse &args) {
    catalyst::logger.debug("Run subcommand invoked.");

    if (!args.package.empty()) {
        if (!args.workspace) {
            return std::unexpected("Option '--package' can only be used inside a Catalyst workspace.");
        }
        std::optional<WorkspaceMember> target;
        if (auto it = args.workspace->getMembers().find(args.package); it != args.workspace->getMembers().end()) {
            target = it->second;
        } else {
            target = args.workspace->findPackage(args.package);
        }
        if (!target) {
            const std::string members = formatWorkspaceMembers(*args.workspace);
            return std::unexpected(
                members.empty()
                    ? std::format("Workspace member '{}' not found (WORKSPACE.yaml defines no members).", args.package)
                    : std::format(
                          "Workspace member '{}' not found. Available workspace members: {}.", args.package, members));
        }

        const DirectoryChangeGuard guard(target->path);
        Parse member_args = args;
        member_args.package.clear();
        member_args.workspace = std::nullopt;
        return action(member_args);
    }

    if (args.workspace) {
        bool is_root = false;
        try {
            is_root = fs::equivalent(args.workspace->getRoot(), fs::current_path());
        } catch (...) {
            std::ignore;
        }
        if (is_root && !fs::exists("catalyst.yaml") && !fs::exists("CATALYST.yaml")) {
            const std::string members = formatWorkspaceMembers(*args.workspace);
            if (members.empty()) {
                return std::unexpected(
                    "Cannot run from workspace root: WORKSPACE.yaml defines no members and no catalyst.yaml exists.");
            }
            return std::unexpected(std::format(
                "Cannot run directly from workspace root without specifying a package. "
                "Available workspace members: {}. Use 'catalyst run --package <member>' or run from a member directory.",
                members));
        }
    }

    const std::vector<std::string> &profiles = args.profiles;

    catalyst::logger.debug("Composing profiles.");
    auto res = generate::profileComposition(profiles);
    if (!res) {
        return std::unexpected(res.error());
    }
    const utils::yaml::Configuration &profile_comp = res.value();

    catalyst::logger.debug("Running pre-run hooks.");
    if (Result<void> hook_res = hooks::preRun(profile_comp); !hook_res) {
        return std::unexpected(hook_res.error());
    }

    std::string exe;
    std::string build_dir;
    auto str_to_lower = [](std::string &input) -> void {
        auto lower = [](const char c) -> char { return static_cast<char>(std::tolower(c)); };
        std::ranges::transform(input, input.begin(), lower);
        return;
    };
    std::optional<std::string> type_opt = profile_comp.getString("manifest.type");
    std::string target_type = type_opt.value_or("");
    str_to_lower(target_type);

    if (!type_opt || target_type != "binary") {
        if (!type_opt) {
            return std::unexpected("Profile does not define field: 'manifest.type'.");
        }
        return std::unexpected(
            std::format("Profile defines 'manifest.type' = {}. Expected 'manifest.type' = BINARY", target_type));
    }

    std::string build_dir_base = profile_comp.getString("manifest.dirs.build").value_or("build");
    if (build_dir_base.empty())
        build_dir_base = "build";
    build_dir = catalyst::utils::yaml::multiplexedBuildDir(build_dir_base, profiles).string();

    if (auto provides = profile_comp.getString("manifest.provides"); provides && !provides->empty()) {
        exe = *provides;
    } else if (auto name = profile_comp.getString("manifest.name"); name && !name->empty()) {
        exe = *name;
    } else {
        return std::unexpected("Unable to figure out executable name."
                               "manifest.name and manifest.provides are undefined");
    }

    fs::path exe_path = fs::absolute(fs::path(std::format("{}/{}", build_dir, exe)));
    std::string command = commandStr(exe_path, args.params);
    catalyst::toolchain::ToolchainDef tc;
    if (auto tc_path = profile_comp.getString("manifest.toolchain")) {
        auto parsed = catalyst::toolchain::parseToolchain(*tc_path);
        if (!parsed) {
            return std::unexpected(std::format("Failed to load toolchain {}: {}", *tc_path, parsed.error()));
        }
        tc = std::move(*parsed);
    }

    Result<std::string> lib_path_res = catalyst::generate::libPath(profile_comp, profiles, tc);
    if (!lib_path_res) {
        return std::unexpected("Failed to generate LD_LIBRARY_PATH");
    }

    std::unordered_map<std::string, std::string> exec_env;
#if defined(_WIN32)
    exec_env["PATH"] = lib_path_res.value();
#elif defined(__APPLE__)
    exec_env["DYLD_LIBRARY_PATH"] = lib_path_res.value();
#else
    exec_env["LD_LIBRARY_PATH"] = lib_path_res.value();
#endif

    catalyst::logger.debug("Executing command: {}", command);

    std::vector<std::string> exec_args;
    exec_args.push_back(exe_path.string());
    if (!args.params.empty())
        exec_args.insert(exec_args.end(), args.params.begin(), args.params.end());

    if (!fs::exists(exe_path)) {
        return std::unexpected(std::format("Target executable not found at '{}'; build it first with 'catalyst build'.",
                                           exe_path.string()));
    }

    if (int exit_code = catalyst::processExec(std::move(exec_args), std::nullopt, exec_env).value().get();
        exit_code != 0) {
        catalyst::logger.debug("Target executable: {} exited with code: {}", exe_path.string(), exit_code);
        return exit_code;
    }

    catalyst::logger.debug("Running post-run hooks.");
    if (Result<void> res = hooks::postRun(profile_comp); !res) {
        return std::unexpected(res.error());
    }

    catalyst::logger.debug("Run subcommand finished successfully.");
    return 0;
}

} // namespace catalyst::run
