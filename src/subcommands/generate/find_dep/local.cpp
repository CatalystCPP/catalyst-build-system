#include <algorithm>
#include <expected>
#include <format>
#include <fstream>
#include <iterator>
#include <string>

#include "catalyst/dir_guard.hpp"
#include "catalyst/subcommands/generate.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/result.hpp"
#include "catalyst/utils/yaml/configuration.hpp"
#include "catalyst/utils/yaml/ryml_utils.hpp"
#include "catalyst/workspace.hpp"

namespace catalyst::generate {
namespace fs = std::filesystem;

namespace {
Result<FindRes> resolveLocal(ryml::ConstNodeRef dep,
                             const catalyst::toolchain::ToolchainDef &tc,
                             std::unordered_set<fs::path> ancestors) {
    namespace yaml = catalyst::utils::yaml;
    std::string dep_name = yaml::asString(yaml::child(dep, "name")).value_or("<unnamed>");
    catalyst::logger.debug("Resolving local dependency: {}", dep_name);

    auto dep_path_opt = yaml::asString(yaml::child(dep, "path"));
    std::optional<catalyst::WorkspaceMember> ws_member;
    const auto ws = catalyst::Workspace::findRoot();
    if ((!dep_path_opt || dep_path_opt->empty()) && ws) {
        if (auto member = ws->findPackage(dep_name)) {
            ws_member = *member;
            dep_path_opt = member->path.string();
        }
    }
    if (!dep_path_opt || dep_path_opt->empty()) {
        return std::unexpected(std::format("Local Dependency: {} does not define path.", dep_name));
    }

    std::error_code ec;
    fs::path dep_path = fs::canonical(*dep_path_opt, ec);
    if (ec)
        return std::unexpected(std::format("Cannot resolve local dependency '{}': {}", dep_name, ec.message()));
    if (!ws_member && ws) {
        ws_member = ws->getMemberByPath(dep_path);
        if (!ws_member) {
            ws_member = ws->findPackage(dep_name);
        }
    }
    if (!ancestors.insert(dep_path).second)
        return std::unexpected(std::format("Dependency cycle detected involving {}", dep_path.string()));
    catalyst::logger.debug("Changing directory to: {}", dep_path.string());
    catalyst::DirectoryChangeGuard dg(dep_path);

    std::vector<std::string> profiles = catalyst::Workspace::resolveDependencyProfiles(
        yaml::asStringVector(yaml::child(dep, "profiles")).value_or(std::vector<std::string>{}), ws_member);

    catalyst::logger.debug("Composing profiles for local dependency.");
    auto pc = catalyst::generate::profileComposition(profiles);

    if (!pc) {
        return std::unexpected(pc.error());
    }
    const utils::yaml::Configuration &profile = pc.value();

    auto features = resolveFeatureFlags(
        profile, yaml::asStringVector(yaml::child(dep, "using")).value_or(std::vector<std::string>{}));
    if (!features)
        return std::unexpected(std::format("Local dependency '{}': {}", dep_name, features.error()));
    auto definitions = featureDefinitions(profile.getString("manifest.name").value_or("name"), *features);

    // Resolution is read-only; fetch builds the same profiles and feature overrides.

    // Add include directories
    std::string include_path;
    if (auto includes = profile.getStringVector("manifest.dirs.include")) {
        for (const auto &dir : *includes) {
            auto curr = fs::absolute(dir);
            catalyst::logger.debug("Adding include path: {}", curr.string());
            include_path += " " + catalyst::toolchain::expandTemplate(tc.flags.include_dir, {{"path", curr.string()}});
        }
    }

    // Add library directory
    std::string library_path;
    std::vector<std::string> lib_dirs;
    if (auto build_dir_str = profile.getString("manifest.dirs.build")) {
        fs::path build_dir = catalyst::utils::yaml::multiplexedBuildDir(*build_dir_str, profiles);
        auto lib_path = fs::absolute(build_dir);
        catalyst::logger.debug("Adding library path: {}", lib_path.string());
        library_path += " " + catalyst::toolchain::expandTemplate(tc.flags.lib_dir, {{"path", lib_path.string()}});
        lib_dirs.push_back(lib_path.string());
    }

    // Add library
    std::string libs;
    std::string type = profile.getString("manifest.type").value_or("BINARY");
    if (type != "INTERFACE") {
        if (auto lib_name = profile.getString("manifest.name")) {
            catalyst::logger.debug("Adding library: {}", *lib_name);
            libs += " " + catalyst::toolchain::expandTemplate(tc.flags.lib, {{"name", *lib_name}});
        }
    }

    FindRes result{.lib_path = library_path,
                   .inc_path = include_path,
                   .libs = libs,
                   .lib_dirs = lib_dirs,
                   .definitions = std::move(definitions),
                   .configuration_state = dep_path.string() + "\n" + yaml::emitYaml(profile.rootRef())};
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
        result.link_inputs.push_back(fs::absolute(profile.getBuildDir() / filename).string());
        result.configuration_state += "\n" + catalyst::toolchain::serializeToolchain(*dependency_tc);
    }
    const fs::path dep_modules_manifest = fs::absolute(profile.getBuildDir() / modules::MODULES_MANIFEST_FILENAME);
    if (fs::exists(dep_modules_manifest)) {
        if (std::ifstream manifest_in{dep_modules_manifest, std::ios::binary}; manifest_in) {
            const std::string content{std::istreambuf_iterator<char>{manifest_in}, std::istreambuf_iterator<char>{}};
            auto parsed_modules = modules::parseModuleManifest(content);
            if (!parsed_modules) {
                return std::unexpected(std::format("Local dependency '{}' has invalid module manifest '{}': {}",
                                                   dep_name,
                                                   dep_modules_manifest.string(),
                                                   parsed_modules.error()));
            }
            for (auto &[mod_name, ext_mod] : *parsed_modules) {
                result.modules.emplace(mod_name, std::move(ext_mod));
            }
            result.configuration_state += "\n" + content;
        }
    }
    if (auto deps = yaml::child(profile.rootRef(), "dependencies"); deps.readable() && deps.is_seq()) {
        for (auto child : deps.children()) {
            auto resolved = yaml::asString(yaml::child(child, "source")) == "local"
                                ? resolveLocal(child, tc, ancestors)
                                : findDep(profile.getBuildDir().string(), child, tc);
            if (!resolved)
                return std::unexpected(resolved.error());
            auto merged = mergeFeatureDefinitions(result.definitions, resolved->definitions);
            if (!merged)
                return std::unexpected(merged.error());
            result.definitions = std::move(*merged);
            result.configuration_state += "\n" + resolved->configuration_state;
            result.inc_path += " " + resolved->inc_path;
            result.lib_path += " " + resolved->lib_path;
            result.libs += " " + resolved->libs;
            result.lib_dirs.insert(result.lib_dirs.end(), resolved->lib_dirs.begin(), resolved->lib_dirs.end());
            result.link_inputs.insert(
                result.link_inputs.end(), resolved->link_inputs.begin(), resolved->link_inputs.end());
            for (auto &[mod_name, ext_mod] : resolved->modules) {
                result.modules.emplace(mod_name, std::move(ext_mod));
            }
        }
    }
    return result;
}
} // namespace

Result<FindRes> findLocal(ryml::ConstNodeRef dep, const catalyst::toolchain::ToolchainDef &tc) {
    try {
        return resolveLocal(dep, tc, {fs::canonical(fs::current_path())});
    } catch (const std::exception &error) {
        return std::unexpected(error.what());
    }
}
Result<std::string> generationState(const utils::yaml::Configuration &config,
                                    const std::vector<std::string> &profiles,
                                    std::span<const std::string> enabled_features) {
    namespace yaml = utils::yaml;
    std::string state = yaml::emitYaml(config.rootRef());
    for (const auto &feature : enabled_features)
        state += std::format("\n{}:{}", feature.size(), feature);

    // Added, removed and renamed sources change the build graph without touching any manifest.
    auto source_dirs = config.getStringVector("manifest.dirs.source");
    if (!source_dirs)
        return std::unexpected("Unable to get value for manifest.dirs.source");
    const fs::path current_dir = fs::current_path();
    for (auto &dir : *source_dirs)
        dir = (current_dir / dir).string();
    auto source_set = buildSourceSet(*source_dirs, profiles);
    if (!source_set)
        return std::unexpected(source_set.error());
    std::vector<std::string> sources;
    sources.reserve(source_set->size());
    for (const auto &source : *source_set)
        sources.push_back(source.string());
    std::ranges::sort(sources);
    state += std::format("\nsources:{}", sources.size());
    for (const auto &source : sources)
        state += std::format("\n{}:{}", source.size(), source);
    if (auto deps = yaml::child(config.rootRef(), "dependencies"); deps.readable() && deps.is_seq()) {
        for (auto dep : deps.children()) {
            if (yaml::asString(yaml::child(dep, "source")) != "local")
                continue;
            auto resolved = findLocal(dep, catalyst::toolchain::ToolchainDef{});
            if (!resolved)
                return std::unexpected(resolved.error());
            state += "\n" + resolved->configuration_state;
        }
    }
    return state;
}
} // namespace catalyst::generate
