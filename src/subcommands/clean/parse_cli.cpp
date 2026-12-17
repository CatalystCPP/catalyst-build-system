#include "catalyst/subcommands/clean.hpp"

auto catalyst::clean::parse(CLI::App &app) -> std::pair<CLI::App *, std::unique_ptr<Parse>> {
    CLI::App *clean = app.add_subcommand("clean", "Clean artifacts.");
    auto ret = std::make_unique<Parse>();
    clean->add_option("-p,--profiles", ret->profiles, "Profile composition to clean.")
        ->default_val(std::vector<std::string>{"common"});
    clean->add_flag("-i,--intermediates", ret->intermediates, "Clean intermediate files only.");
    clean->add_flag("-a,--all-profiles", ret->all_profiles, "Clean all profile build directories.");
    return {clean, std::move(ret)};
}
