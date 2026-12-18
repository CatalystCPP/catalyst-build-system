#include <expected>
#include <filesystem>
#include <string>
#include <vector>

#include "catalyst/subcommands/ide_sync.hpp"
#include "catalyst/subcommands/init.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/result.hpp"
#include "catalyst/utils/yaml/configuration.hpp"

auto catalyst::ide_sync::action(const Parse &parse_args) -> Result<void> {
    catalyst::logger.debug("IDE sync subcommand invoked.");

    const std::filesystem::path root_dir = std::filesystem::current_path();

    std::vector<std::string> profiles = parse_args.profiles;
    if (profiles.empty()) {
        profiles.emplace_back("common");
    }

    const auto config = catalyst::utils::yaml::Configuration(profiles);

    auto name = config.getString("manifest.name");
    if (!name)
        return std::unexpected("Invalid profile: missing manifest.name in common profile.");

    std::vector<Parse::IdeType> ides = parse_args.ides;
    if (ides.empty()) {
        if (std::filesystem::exists(root_dir / ".vscode")) {
            ides.push_back(Parse::IdeType::vsc);
        }
        if (std::filesystem::exists(root_dir / ".idea")) {
            ides.push_back(Parse::IdeType::clion);
        }
        if (ides.empty()) {
            catalyst::logger.info("No existing IDE configuration directories (.vscode or .idea) found. "
                                  "Pass --ides vscode clion to generate them.");
            return {};
        }
    }

    const std::string build_base = config.getString("manifest.dirs.build").value_or("build");
    const std::string target_build_dir =
        catalyst::utils::yaml::multiplexedBuildDir(build_base, profiles).generic_string();

    catalyst::init::Parse init_parse{
        .name = *name,
        .path = root_dir,
        .provides = "",
        .dirs =
            {
                .include = config.getStringVector("manifest.dirs.include").value_or(std::vector<std::string>{}),
                .source = config.getStringVector("manifest.dirs.source").value_or(std::vector<std::string>{}),
                .build = build_base,
            },
        .target_build_dir = target_build_dir,
        .ides = std::move(ides),
        .force_emit_ide = parse_args.force_emit_ide,
    };

    if (auto res = invokeIDEConfigEmitters(init_parse); !res)
        return std::unexpected(res.error());

    catalyst::logger.debug("IDE sync subcommand finished successfully.");
    return {};
}
