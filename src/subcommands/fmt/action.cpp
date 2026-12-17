#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <ranges>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "catalyst/dir_guard.hpp"
#include "catalyst/process_exec.hpp"
#include "catalyst/subcommands/fmt.hpp"
#include "catalyst/subcommands/generate.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/result.hpp"
#include "catalyst/utils/toolchain.hpp"
#include "catalyst/utils/yaml/ryml_utils.hpp"
#include "catalyst/workspace.hpp"

namespace catalyst::fmt {
namespace fs = std::filesystem;

namespace {
constexpr std::array<std::string_view, 5> DEFAULT_MODULE_EXTENSIONS{".cppm", ".ixx", ".mpp", ".ccm", ".cxxm"};

bool isModuleExtension(const catalyst::toolchain::ToolchainDef &tc, std::string_view extension) {
    return std::ranges::contains(tc.extensions.module_interfaces, extension)
           || std::ranges::contains(DEFAULT_MODULE_EXTENSIONS, extension);
}

std::string readFileBytes(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

Result<void> formatProject(const Parse &parse_args) {
    const std::vector<std::string> &profiles = parse_args.profiles;
    catalyst::logger.debug("Composing profiles.");
    auto res = generate::profileComposition(profiles);
    if (!res) {
        return std::unexpected(res.error());
    }
    const utils::yaml::Configuration &profile_comp = res.value();

    auto formatter_opt = profile_comp.getString("manifest.tooling.FMT");
    if (!formatter_opt) {
        return std::unexpected("field: manifest.tooling.FMT is not defined");
    }
    const std::string &formatter = *formatter_opt;
    catalyst::logger.debug("Using formatter: {}", formatter);

    // Resolve active toolchain to get extensions
    catalyst::toolchain::ToolchainDef tc;
    if (auto toolchain_path = profile_comp.getString("manifest.toolchain")) {
        if (auto parsed = catalyst::toolchain::parseToolchain(*toolchain_path)) {
            tc = std::move(*parsed);
        }
    }

    std::unordered_set<fs::path> source_dirs;
    std::unordered_set<fs::path> include_dirs;

    for (const auto &dir : profile_comp.getStringVector("manifest.dirs.source").value_or(std::vector<std::string>{})) {
        source_dirs.insert(fs::absolute(dir));
    }

    for (const auto &dir : profile_comp.getStringVector("manifest.dirs.include").value_or(std::vector<std::string>{})) {
        include_dirs.insert(fs::absolute(dir));
    }

    auto get_ignore_regexes = [](const fs::path &dir, const std::vector<std::string> &active_profiles) {
        namespace yaml = catalyst::utils::yaml;
        fs::path ignore_file = dir / ".catalystignore";
        std::vector<std::regex> regexes;
        if (fs::exists(ignore_file)) {
            try {
                auto ignore_config = yaml::loadFile(ignore_file);
                if (!ignore_config)
                    return regexes; // Keep moving on configuration parsing errors
                for (const auto &profile : active_profiles) {
                    ryml::ConstNodeRef profile_node = yaml::child(ignore_config->crootref(), profile);
                    if (!profile_node.readable() || !profile_node.is_seq())
                        continue;
                    for (ryml::ConstNodeRef pattern_node : profile_node.children()) {
                        if (auto pattern = yaml::asString(pattern_node)) {
                            catalyst::logger.debug("Loaded ignore pattern: {} for profile: {} in dir: {}",
                                                   *pattern,
                                                   profile,
                                                   dir.string());
                            regexes.emplace_back(*pattern);
                        }
                    }
                }
            } catch (...) {
                // Keep moving on configuration parsing errors
            }
        }
        return regexes;
    };

    auto is_ignored = [](const fs::path &path, const std::vector<std::regex> &regexes) {
        return std::ranges::any_of(
            regexes, [&path](const std::regex &reg) { return std::regex_match(path.filename().string(), reg); });
    };

    std::unordered_set<fs::path> seen_files;
    std::vector<fs::path> files_to_format;

    auto add_file = [&](const fs::path &p) {
        if (seen_files.insert(p).second) {
            files_to_format.push_back(p);
        }
    };

    for (const auto &dir : source_dirs) {
        if (!fs::exists(dir) || !fs::is_directory(dir)) {
            continue;
        }
        auto ignore_regexes = get_ignore_regexes(dir, profiles);
        for (const auto &entry : fs::recursive_directory_iterator(dir)) {
            if (entry.is_regular_file()) {
                if (is_ignored(entry.path(), ignore_regexes)) {
                    continue;
                }
                std::string extension = entry.path().extension().string();
                if (std::ranges::contains(tc.extensions.cpp_sources, extension)
                    || std::ranges::contains(tc.extensions.c_sources, extension) || isModuleExtension(tc, extension)) {
                    add_file(entry.path());
                }
            }
        }
    }

    for (const auto &dir : include_dirs) {
        if (!fs::exists(dir) || !fs::is_directory(dir)) {
            continue;
        }
        auto ignore_regexes = get_ignore_regexes(dir, profiles);
        for (const auto &entry : fs::recursive_directory_iterator(dir)) {
            if (entry.is_regular_file()) {
                if (is_ignored(entry.path(), ignore_regexes)) {
                    continue;
                }
                std::string extension = entry.path().extension().string();
                if (std::ranges::contains(tc.extensions.headers, extension) || isModuleExtension(tc, extension)) {
                    add_file(entry.path());
                }
            }
        }
    }

    std::ranges::sort(files_to_format);

    if (files_to_format.empty()) {
        if (parse_args.check) {
            catalyst::logger.info("No files found to check.");
        } else {
            catalyst::logger.info("No files found to format.");
        }
        return {};
    }

    struct FileResult {
        fs::path file;
        bool changed{false};
        std::optional<std::string> error;
    };

    std::vector<std::future<FileResult>> futures;
    futures.reserve(files_to_format.size());

    const bool check_only = parse_args.check;
    for (const auto &file : files_to_format) {
        futures.push_back(std::async(std::launch::async, [formatter, file, check_only]() -> FileResult {
            FileResult out{.file = file, .changed = false, .error = std::nullopt};
            const std::string file_str = file.string();
            if (check_only) {
                auto process_res = catalyst::processExec({formatter, "--dry-run", "--Werror", file_str});
                if (!process_res) {
                    out.error = process_res.error();
                    return out;
                }
                int exit_code = process_res.value().get();
                if (exit_code != 0) {
                    out.changed = true;
                    out.error = std::format("File needs formatting: {}", file_str);
                }
                return out;
            }

            const std::string before = readFileBytes(file);
            auto process_res = catalyst::processExec({formatter, "-i", file_str});
            if (!process_res) {
                out.error = process_res.error();
                return out;
            }
            int exit_code = process_res.value().get();
            if (exit_code != 0) {
                out.error = std::format("Error running {} on {}. Exit code: {}", formatter, file_str, exit_code);
                return out;
            }
            const std::string after = readFileBytes(file);
            out.changed = (before != after);
            return out;
        }));
    }

    std::size_t changed_count = 0;
    std::size_t failed_count = 0;
    std::string errors;
    for (auto &f : futures) {
        FileResult r = f.get();
        if (r.changed) {
            ++changed_count;
            if (!check_only) {
                catalyst::logger.info("Formatted {}", r.file.string());
            }
        }
        if (r.error) {
            ++failed_count;
            errors += *r.error + "\n";
        }
    }

    if (check_only) {
        if (failed_count > 0) {
            catalyst::logger.error("Checked {} file(s): {} need formatting.", files_to_format.size(), failed_count);
            return std::unexpected(errors);
        }
        catalyst::logger.info("Checked {} file(s): all properly formatted.", files_to_format.size());
        return {};
    }

    if (failed_count > 0) {
        return std::unexpected(errors);
    }

    catalyst::logger.info("Formatted {} of {} file(s).", changed_count, files_to_format.size());
    return {};
}
} // namespace

Result<void> action(const Parse &parse_args) {
    catalyst::logger.debug("Fmt subcommand invoked.");

    if (auto ws = catalyst::Workspace::findRoot()) {
        bool is_root = false;
        try {
            is_root = fs::equivalent(ws->getRoot(), fs::current_path());
        } catch (...) {
            is_root = false;
        }

        if (is_root) {
            if (parse_args.check) {
                catalyst::logger.info("Checking formatting for all workspace members.");
            } else {
                catalyst::logger.info("Formatting all workspace members.");
            }
            bool any_failed = false;
            std::string errors;
            for (const auto &[name, member] : ws->getMembers()) {
                catalyst::logger.info("Processing workspace member: {}", name);
                catalyst::DirectoryChangeGuard dir_guard(member.path);
                if (auto res = formatProject(parse_args); !res) {
                    catalyst::logger.error("Fmt failed for member '{}': {}", name, res.error());
                    errors += std::format("[{}] {}\n", name, res.error());
                    any_failed = true;
                }
            }
            if (any_failed) {
                return std::unexpected(errors);
            }
            catalyst::logger.debug("Fmt subcommand finished successfully.");
            return {};
        }
    }

    if (auto res = formatProject(parse_args); !res) {
        return res;
    }

    catalyst::logger.debug("Fmt subcommand finished successfully.");
    return {};
}
} // namespace catalyst::fmt
