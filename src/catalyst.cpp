#include <filesystem>
#include <optional>
#include <print>
#include <string>
#include <utility>
#include <vector>

#include <CLI11.hpp>

#include "catalyst/dispatch.hpp"
#include "catalyst/globals.hpp"
#include "catalyst/utils/concat_argv.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/runtime_context.hpp"
#include "catalyst/utils/yaml/ryml_init.hpp"

int main(int argc, char **argv) {
    catalyst::utils::yaml::installRymlErrorHandler();
    catalyst::logger.debug("{}", catalyst::concatArgv(argc, argv));

    std::vector<std::string> command_line;
    command_line.reserve(static_cast<std::size_t>(argc));
    for (int index = 0; index < argc; ++index)
        command_line.emplace_back(argv[index]);
    catalyst::utils::runtime::setCommandLine(command_line);

    catalyst::CliContext ctx;
    if (auto [exit_code, should_return] = catalyst::parseCli(argc, argv, ctx); should_return)
        return exit_code;

    // Keep Catalyst diagnostic logs out of stdout for commands whose stdout is user/machine output.
    std::optional<catalyst::LogT::ConsoleToStderr> console_guard;
    if (*ctx.doctor_subc || *ctx.run_subc || *ctx.introspect_subc)
        console_guard.emplace();
    ctx.workspace = catalyst::Workspace::findRoot();

    std::filesystem::path executable_path{argv[0]};
    if (executable_path.has_parent_path())
        executable_path = std::filesystem::absolute(executable_path);
    ctx.build_res->executable_path = std::move(executable_path);

    auto assign_ws_if = [&ctx](auto *subc, auto &res) constexpr -> bool {
        return (subc && *subc) ? (res->workspace = ctx.workspace, true) : false;
    };

    assign_ws_if(ctx.bench_subc, ctx.bench_res) || assign_ws_if(ctx.build_subc, ctx.build_res)
        || assign_ws_if(ctx.clean_subc, ctx.clean_res) || assign_ws_if(ctx.fetch_subc, ctx.fetch_res)
        || assign_ws_if(ctx.lock_subc, ctx.lock_res) || assign_ws_if(ctx.run_subc, ctx.run_res)
        || assign_ws_if(ctx.test_subc, ctx.test_res);

    if (ctx.show_version) {
        std::println("{}", catalyst::CATALYST_VERSION);
        return 0;
    }

    return dispatch(ctx);
}
