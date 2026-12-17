#include <expected>
#include <filesystem>
#include <format>
#include <string>

#include "catalyst/dir_guard.hpp"
#include "catalyst/subcommands/generate.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/result.hpp"
#include "catalyst/utils/yaml/configuration.hpp"
#include "catalyst/utils/yaml/ryml_utils.hpp"

namespace catalyst::generate {
namespace fs = std::filesystem;

Result<FindRes>
findGit(const std::string &build_dir, ryml::ConstNodeRef dep, const catalyst::toolchain::ToolchainDef &tc) {
    namespace yaml = catalyst::utils::yaml;
    std::string dep_name = yaml::asString(yaml::child(dep, "name")).value_or("<unnamed>");
    catalyst::logger.debug("Resolving git dependency: {}", dep_name);

    fs::path dep_path = fs::absolute(fs::path(build_dir) / "catalyst-libs" / dep_name).lexically_normal();
    if (!fs::exists(dep_path)) {
        return std::unexpected(std::format(
            "Git dependency '{}' not found at '{}'. Run 'catalyst fetch' first.", dep_name, dep_path.string()));
    }

    DirectoryChangeGuard dg(dep_path);

    std::vector<std::string> profiles =
        yaml::asStringVector(yaml::child(dep, "profiles")).value_or(std::vector<std::string>{});
    if (profiles.empty())
        profiles.emplace_back("common");

    catalyst::logger.debug("Composing profiles for git dependency.");
    auto pc = catalyst::generate::profileComposition(profiles);

    if (!pc) {
        return std::unexpected(pc.error());
    }

    const utils::yaml::Configuration &profile = *pc;

    auto features = resolveFeatureFlags(
        profile, yaml::asStringVector(yaml::child(dep, "using")).value_or(std::vector<std::string>{}));
    if (!features)
        return std::unexpected(std::format("Git dependency '{}': {}", dep_name, features.error()));
    auto definitions = featureDefinitions(profile.getString("manifest.name").value_or("name"), *features);

    std::string include_path_flags;
    if (auto dep_includes = profile.getStringVector("manifest.dirs.include")) {
        for (const auto &include_dir : *dep_includes) {
            fs::path abs_include_path = (dep_path / include_dir).lexically_normal();
            catalyst::logger.debug("Adding include path: {}", abs_include_path.string());
            include_path_flags +=
                " " + catalyst::toolchain::expandTemplate(tc.flags.include_dir, {{"path", abs_include_path.string()}});
        }
    }

    std::string library_path_flags;
    std::vector<std::string> lib_dirs;
    if (auto dep_build_dir_str = profile.getString("manifest.dirs.build")) {
        fs::path dep_build_dir = catalyst::utils::yaml::multiplexedBuildDir(*dep_build_dir_str, profiles);
        fs::path lib_path = (dep_path / dep_build_dir).lexically_normal();
        catalyst::logger.debug("Adding library path: {}", lib_path.string());
        library_path_flags +=
            " " + catalyst::toolchain::expandTemplate(tc.flags.lib_dir, {{"path", lib_path.string()}});
        lib_dirs.push_back(lib_path.string());
    }

    std::string libs_flags;
    std::string type = profile.getString("manifest.type").value_or("BINARY");
    if (type != "INTERFACE") {
        if (auto lib_name = profile.getString("manifest.name")) {
            catalyst::logger.debug("Adding library: {}", *lib_name);
            libs_flags += " " + catalyst::toolchain::expandTemplate(tc.flags.lib, {{"name", *lib_name}});
        }
    }

    FindRes result{.lib_path = library_path_flags,
                   .inc_path = include_path_flags,
                   .libs = libs_flags,
                   .lib_dirs = lib_dirs,
                   .definitions = std::move(definitions)};

    if (type == "STATICLIB" || type == "SHAREDLIB") {
        std::optional<fs::path> toolchain_path;
        if (auto path = profile.getString("manifest.toolchain"))
            toolchain_path = *path;
        auto dependency_tc = catalyst::toolchain::resolveToolchain(toolchain_path);
        if (!dependency_tc)
            return std::unexpected(dependency_tc.error());
        const auto &extensions = dependency_tc->extensions;
        const auto name = profile.getString("manifest.name").value_or("name");
        const auto filename = type == "STATICLIB" ? extensions.static_lib_prefix + name + extensions.static_lib
                                                  : extensions.shared_lib_prefix + name + extensions.shared_lib;
        result.link_inputs.push_back((dep_path / profile.getBuildDir() / filename).lexically_normal().string());
    }

    return result;
}
} // namespace catalyst::generate
