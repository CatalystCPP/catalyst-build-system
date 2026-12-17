#pragma once
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include <CLI11.hpp>

#include "catalyst/utils/result.hpp"
#include "catalyst/workspace.hpp"

namespace catalyst::run {
struct Parse {
    std::string profile;
    std::string package;
    std::vector<std::string> profiles;
    std::vector<std::string> params;
    std::optional<Workspace> workspace;
};

std::pair<CLI::App *, std::unique_ptr<Parse>> parse(CLI::App &app);
Result<int> action(const Parse &);
} // namespace catalyst::run
