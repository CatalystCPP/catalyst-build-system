#pragma once
#include <expected>
#include <string>
#include <vector>

#include <CLI11.hpp>

#include "catalyst/utils/result.hpp"
#include "catalyst/workspace.hpp"

namespace catalyst::test {
struct Parse {
    bool rebuild = false;
    bool no_build = false;
    bool single_package_only = false;
    std::vector<std::string> params;
    std::vector<std::string> profiles;
    std::vector<std::string> enabled_features;
    std::optional<Workspace> workspace;
};

std::pair<CLI::App *, std::unique_ptr<Parse>> parse(CLI::App &app);
Result<void> action(const Parse &);
} // namespace catalyst::test
