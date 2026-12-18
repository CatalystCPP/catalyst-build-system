#pragma once
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <CLI11.hpp>
#include <ryml/ryml.hpp>

#include "catalyst/utils/result.hpp"
#include "catalyst/utils/yaml/configuration.hpp"
#include "catalyst/workspace.hpp"

namespace catalyst::fetch {
struct Parse {
    std::vector<std::string> profiles;
    std::optional<Workspace> workspace;
    bool local_only = false;    ///< Incrementally check local builds without refetching external packages.
    bool force_rebuild = false; ///< Propagate --force-rebuild to local/git Catalyst dependencies.
    bool regen = false;         ///< Propagate --regen to local/git Catalyst dependencies.
    std::filesystem::path executable_path{"catalyst"};
};

std::pair<CLI::App *, std::unique_ptr<Parse>> parse(CLI::App &app);
Result<void> action(const Parse &);
Result<void> fetchConanDeps(
    const std::vector<ryml::ConstNodeRef> &conan_deps, ///< util because conan needs to be fed the compiler and flags
    const std::string &build_dir,
    const utils::yaml::Configuration &config,
    const std::vector<std::string> &profiles);
} // namespace catalyst::fetch
