#include "catalyst/workspace.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <functional>

#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/yaml/configuration.hpp"
#include "catalyst/utils/yaml/ryml_utils.hpp"

namespace catalyst {

namespace fs = std::filesystem;

namespace {

fs::path normalizePath(const fs::path &path) {
    std::error_code ec;
    fs::path canonical = fs::weakly_canonical(path, ec);
    if (!ec) {
        return canonical;
    }
    return fs::absolute(path, ec).lexically_normal();
}

bool hasPackageManifest(const fs::path &dir) {
    std::error_code ec;
    return fs::exists(dir / "CATALYST.yaml", ec) || fs::exists(dir / "catalyst.yaml", ec);
}

} // namespace

std::optional<Workspace> Workspace::findRoot(const fs::path &start_path) {
    fs::path abs_start = normalizePath(start_path);
    fs::path current = abs_start;
    fs::path root = current.root_path();

    while (true) {
        fs::path config_path = current / "WORKSPACE.yaml";
        std::error_code ec;
        if (fs::exists(config_path, ec) && !ec) {
            if (auto ws = load(config_path)) {
                if (ws->ownsPath(abs_start)) {
                    logger.debug("Found workspace root at: {}", current.string());
                    return ws;
                }
                logger.debug("Ignoring ancestor workspace at '{}' because '{}' is not a member.",
                             current.string(),
                             abs_start.string());
            }
        }

        if (current == root) {
            break;
        }
        current = current.parent_path();
    }

    return std::nullopt;
}

std::optional<Workspace> Workspace::load(const fs::path &workspace_file) {
    namespace yaml = utils::yaml;
    auto tree = yaml::loadFile(workspace_file);
    if (!tree) {
        logger.warn("Failed to parse WORKSPACE.yaml: {}. Continuing in non-workspace build.", tree.error());
        return std::nullopt;
    }

    Workspace workspace;
    workspace.root_path = workspace_file.parent_path();

    ryml::ConstNodeRef root = tree->crootref();
    if (!root.is_map()) {
        logger.warn("WORKSPACE.yaml must be a map. Continuing in non-workspace build.");
        return std::nullopt;
    }

    for (ryml::ConstNodeRef member_node : root.children()) {
        if (!member_node.has_key())
            continue;
        std::string key{member_node.key().str, member_node.key().len};

        WorkspaceMember member;
        member.name = key;

        if (auto path = yaml::asString(yaml::child(member_node, "path"))) {
            member.path = workspace.root_path / *path;
        } else {
            member.path = workspace.root_path / key;
        }

        if (ryml::ConstNodeRef profiles = yaml::child(member_node, "profiles"); profiles.readable()) {
            if (auto profile_list = yaml::asStringVector(profiles)) {
                member.profiles = std::move(*profile_list);
            } else {
                logger.warn("Member '{}' profiles is not a sequence, ignoring.", key);
            }
        }

        workspace.members[key] = member;
    }

    return workspace;
}

bool Workspace::contains(const fs::path &path) const {
    fs::path abs_path = fs::absolute(path);
    fs::path rel = abs_path.lexically_relative(root_path);
    return !rel.empty() && rel.native().front() != '.';
}

bool Workspace::ownsPath(const fs::path &path) const {
    const fs::path abs_path = normalizePath(path);
    const fs::path ws_root = normalizePath(root_path);
    if (abs_path == ws_root) {
        return true;
    }

    for (const auto &[name, member] : members) {
        const fs::path member_abs = normalizePath(member.path);
        if (abs_path == member_abs) {
            return true;
        }
        const fs::path rel = abs_path.lexically_relative(member_abs);
        if (!rel.empty() && rel != "." && *rel.begin() != "..") {
            // Check whether an intermediate directory (or abs_path itself) is a nested standalone package.
            bool nested_package = false;
            fs::path cursor = abs_path;
            while (cursor != member_abs) {
                if (hasPackageManifest(cursor)) {
                    nested_package = true;
                    break;
                }
                const fs::path parent = cursor.parent_path();
                if (parent == cursor) {
                    break;
                }
                cursor = parent;
            }
            if (!nested_package) {
                return true;
            }
        }
    }
    return false;
}

std::optional<WorkspaceMember> Workspace::getMemberByPath(const fs::path &path) const {
    fs::path abs_path = fs::absolute(path);
    for (const auto &[name, member] : members) {
        std::error_code ec;
        if (fs::equivalent(member.path, abs_path, ec) && !ec) {
            return member;
        }
    }
    return std::nullopt;
}

std::optional<WorkspaceMember> Workspace::findPackage(std::string_view package_name) const {
    for (const auto &[key, member] : members) {
        try {
            std::vector<std::string> profiles = member.profiles;
            if (profiles.empty())
                profiles.emplace_back("common");

            utils::yaml::Configuration config(profiles, member.path);
            auto name_opt = config.getString("manifest.name");
            if (name_opt && *name_opt == package_name) {
                return member;
            }
        } catch (std::exception &e) {
            catalyst::logger.warn("Failed to load configuration for member '{}'. Error: {}. Ignoring.", key, e.what());
        } catch (...) {
            catalyst::logger.warn("Unknown error occurred while loading configuration for member '{}'. Ignoring.", key);
        }
    }
    if (auto it = members.find(std::string(package_name)); it != members.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::vector<std::string> Workspace::resolveDependencyProfiles(const std::vector<std::string> &declared_profiles,
                                                              const std::optional<WorkspaceMember> &member) {
    if (!declared_profiles.empty()) {
        return declared_profiles;
    }
    if (member && !member->profiles.empty()) {
        return member->profiles;
    }
    return {"common"};
}

std::optional<std::string>
Workspace::resolveDependencyOrder(const std::unordered_map<std::string, std::vector<std::string>> &dependencies,
                                  const std::unordered_map<std::string, std::string> &member_id_to_package,
                                  std::vector<std::string> *topological_order) {
    enum class VisitState : std::uint8_t { Unvisited, Visiting, Visited };
    std::unordered_map<std::string, VisitState> states;
    std::vector<std::string> active_path;
    std::optional<std::string> cycle_error;

    std::function<void(const std::string &)> visit = [&](const std::string &package_name) {
        if (cycle_error)
            return;
        const VisitState state = states[package_name];
        if (state == VisitState::Visited)
            return;
        if (state == VisitState::Visiting) {
            auto cycle_start = std::ranges::find(active_path, package_name);
            std::string cycle;
            for (auto it = cycle_start; it != active_path.end(); ++it)
                cycle += (cycle.empty() ? "" : " -> ") + *it;
            cycle += " -> " + package_name;
            cycle_error = std::move(cycle);
            return;
        }

        states[package_name] = VisitState::Visiting;
        active_path.push_back(package_name);
        if (auto deps_it = dependencies.find(package_name); deps_it != dependencies.end()) {
            for (const auto &dependency : deps_it->second) {
                std::string resolved_dep;
                if (dependencies.contains(dependency)) {
                    resolved_dep = dependency;
                } else if (auto id_it = member_id_to_package.find(dependency); id_it != member_id_to_package.end()) {
                    resolved_dep = id_it->second;
                }
                if (!resolved_dep.empty()) {
                    visit(resolved_dep);
                    if (cycle_error)
                        return;
                }
            }
        }
        active_path.pop_back();
        states[package_name] = VisitState::Visited;
        if (topological_order) {
            topological_order->push_back(package_name);
        }
    };

    for (const auto &[package_name, _] : dependencies) {
        visit(package_name);
        if (cycle_error)
            return cycle_error;
    }
    return std::nullopt;
}

} // namespace catalyst
