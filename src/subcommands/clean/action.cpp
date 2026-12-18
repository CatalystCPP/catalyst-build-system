#include <algorithm>
#include <filesystem>
#include <format>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <catalyst/hooks.hpp>
#include <catalyst/subcommands/clean.hpp>

#include "catalyst/dir_guard.hpp"
#include "catalyst/process_exec.hpp"
#include "catalyst/subcommands/generate.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/result.hpp"
#include "catalyst/utils/yaml/configuration.hpp"

namespace catalyst::clean {
namespace fs = std::filesystem;

namespace {
Result<void> runGeneratorClean(const std::string &generator, const std::string &build_dir, bool intermediates) {
    catalyst::logger.debug("Cleaning build directory: {}", build_dir);

    std::vector<std::string> clean_cmd = {generator, "-C", build_dir, "-t", "clean"};
    if (intermediates) {
        if (generator == "ninja") {
            clean_cmd.emplace_back("-r");
            clean_cmd.emplace_back("cxx_compile");
            clean_cmd.emplace_back("cc_compile");
        } else if (generator == "cob") {
            clean_cmd.emplace_back("-i");
        } else {
            return std::unexpected(std::format("Generator: {} does not support cleaning intermediates.", generator));
        }
    }

    if (generator == "ninja" || generator == "cob") {
        std::string cmd_str = clean_cmd[0];
        for (size_t i = 1; i < clean_cmd.size(); ++i) {
            cmd_str += " " + clean_cmd[i];
        }
        auto exec_res = catalyst::processExec(std::move(clean_cmd));
        if (!exec_res) {
            return std::unexpected(std::format("Failed to execute {}: {}", cmd_str, exec_res.error()));
        }
        if (int rtn = exec_res.value().get(); rtn != 0) {
            return std::unexpected(std::format("Command: {} failed with exit code: {}", cmd_str, rtn));
        }
    }

    return {};
}
} // namespace

Result<void> action(const Parse &parse_args) {
    catalyst::logger.debug("Clean subcommand invoked.");

    if (parse_args.workspace) {
        bool is_root = false;
        try {
            is_root = fs::equivalent(parse_args.workspace->getRoot(), fs::current_path());
        } catch (...) {
            std::ignore;
        }

        if (is_root) {
            catalyst::logger.info("Cleaning all workspace members.");
            bool any_failed = false;

            for (const auto &[name, member] : parse_args.workspace->getMembers()) {
                catalyst::logger.info("Cleaning member: {}", name);
                catalyst::DirectoryChangeGuard dir_guard(member.path);

                Parse member_args = parse_args;
                member_args.workspace = std::nullopt; // Prevent recursion loop

                if (auto res = action(member_args); !res) {
                    catalyst::logger.error("Clean failed for member: {}", name);
                    any_failed = true;
                }
            }
            if (any_failed)
                return std::unexpected("Clean failed for some members.");
            return {};
        }
    }

    auto profiles = parse_args.all_profiles ? std::vector<std::string>{"common"} : parse_args.profiles;
    if (std::ranges::find(profiles, "common") == profiles.end()) {
        profiles.insert(profiles.begin(), "common");
    }

    catalyst::logger.debug("Composing profiles.");
    auto res = generate::profileComposition(profiles);
    if (!res) {
        return std::unexpected(res.error());
    }
    const utils::yaml::Configuration &profile_comp = res.value();

    catalyst::logger.debug("Running pre-clean hooks.");
    if (auto hook_res = hooks::preClean(profile_comp); !hook_res) {
        return hook_res;
    }

    if (parse_args.all_profiles) {
        fs::path base_build_dir = profile_comp.getString("manifest.dirs.build").value_or("build");
        std::vector<std::pair<fs::path, std::string>> targets;
        if (fs::exists(base_build_dir) && fs::is_directory(base_build_dir)) {
            for (const auto &entry : fs::recursive_directory_iterator(base_build_dir)) {
                if (!entry.is_regular_file()) {
                    continue;
                }
                const auto filename = entry.path().filename().string();
                if (filename == "catalyst.build") {
                    targets.emplace_back(entry.path().parent_path(), "cob");
                } else if (filename == "build.ninja") {
                    targets.emplace_back(entry.path().parent_path(), "ninja");
                }
            }
        }
        std::ranges::sort(targets);
        if (targets.empty()) {
            catalyst::logger.info("No profile build directories found under '{}'.", base_build_dir.string());
        } else {
            for (const auto &[dir, gen] : targets) {
                catalyst::logger.info("Cleaning profile build directory: {}", dir.string());
                if (auto clean_res = runGeneratorClean(gen, dir.string(), parse_args.intermediates); !clean_res) {
                    return clean_res;
                }
            }
        }
    } else {
        auto build_dir = catalyst::utils::yaml::multiplexedBuildDir(
                             profile_comp.getString("manifest.dirs.build").value_or(""), profiles)
                             .string();
        auto generator_opt = profile_comp.getString("meta.generator");
        if (!generator_opt) {
            return std::unexpected("Unable to get value for meta.generator");
        }
        if (auto clean_res = runGeneratorClean(*generator_opt, build_dir, parse_args.intermediates); !clean_res) {
            return clean_res;
        }
    }

    catalyst::logger.debug("Running post-clean hooks.");
    if (auto hook_res = hooks::postClean(profile_comp); !hook_res) {
        return hook_res;
    }

    catalyst::logger.debug("Clean subcommand finished successfully.");
    return {};
}
} // namespace catalyst::clean
