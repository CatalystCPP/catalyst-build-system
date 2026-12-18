#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "catalyst/dir_guard.hpp"
#include "catalyst/dispatch.hpp"
#include "catalyst/subcommands/bench.hpp"
#include "catalyst/subcommands/run.hpp"
#include "catalyst/subcommands/test.hpp"
#include "catalyst/workspace.hpp"

// Catch2 assertion macros expand to do-while loops.
// NOLINTBEGIN(cppcoreguidelines-avoid-do-while)
TEST_CASE("Test passthrough preserves arguments after the separator", "[cli][test]") {
    std::vector<std::string> arguments{
        "catalyst",
        "test",
        "--rebuild",
        "--",
        "[toolchain]",
        "--reporter=compact",
        "value with spaces",
        "comma,value",
        R"(quoted "value")",
    };
    std::vector<char *> argv;
    argv.reserve(arguments.size());
    for (std::string &argument : arguments) {
        argv.push_back(argument.data());
    }

    catalyst::CliContext context;
    const auto [exit_code, should_return] = catalyst::parseCli(static_cast<int>(argv.size()), argv.data(), context);

    CHECK(exit_code == 0);
    CHECK_FALSE(should_return);
    REQUIRE(context.test_res != nullptr);
    CHECK(context.test_res->rebuild);
    CHECK(context.test_res->params
          == std::vector<std::string>{
              "[toolchain]",
              "--reporter=compact",
              "value with spaces",
              "comma,value",
              R"(quoted "value")",
          });
}

TEST_CASE("Legacy test params remain supported", "[cli][test]") {
    std::vector<std::string> arguments{
        "catalyst",
        "test",
        "--params",
        "legacy-param",
    };
    std::vector<char *> argv;
    argv.reserve(arguments.size());
    for (std::string &argument : arguments) {
        argv.push_back(argument.data());
    }

    catalyst::CliContext context;
    const auto [exit_code, should_return] = catalyst::parseCli(static_cast<int>(argv.size()), argv.data(), context);

    CHECK(exit_code == 0);
    CHECK_FALSE(should_return);
    REQUIRE(context.test_res != nullptr);
    CHECK(context.test_res->params == std::vector<std::string>{"legacy-param"});
}

TEST_CASE("Run passthrough preserves arguments after the separator", "[cli][run]") {
    std::vector<std::string> arguments{
        "catalyst",
        "run",
        "--profiles",
        "common",
        "--",
        "[application]",
        "--verbose",
        "value with spaces",
        "comma,value",
        R"(quoted "value")",
    };
    std::vector<char *> argv;
    argv.reserve(arguments.size());
    for (std::string &argument : arguments) {
        argv.push_back(argument.data());
    }

    catalyst::CliContext context;
    const auto [exit_code, should_return] = catalyst::parseCli(static_cast<int>(argv.size()), argv.data(), context);

    CHECK(exit_code == 0);
    CHECK_FALSE(should_return);
    REQUIRE(context.run_res != nullptr);
    CHECK(context.run_res->params
          == std::vector<std::string>{
              "[application]",
              "--verbose",
              "value with spaces",
              "comma,value",
              R"(quoted "value")",
          });
}

TEST_CASE("Bench passthrough preserves arguments after the separator", "[cli][bench]") {
    std::vector<std::string> arguments{
        "catalyst",
        "bench",
        "--rebuild",
        "--",
        "[benchmark]",
        "--benchmark_filter=fast.*",
        "value with spaces",
        "comma,value",
        R"(quoted "value")",
    };
    std::vector<char *> argv;
    argv.reserve(arguments.size());
    for (std::string &argument : arguments) {
        argv.push_back(argument.data());
    }

    catalyst::CliContext context;
    const auto [exit_code, should_return] = catalyst::parseCli(static_cast<int>(argv.size()), argv.data(), context);

    CHECK(exit_code == 0);
    CHECK_FALSE(should_return);
    REQUIRE(context.bench_res != nullptr);
    CHECK(context.bench_res->rebuild);
    CHECK(context.bench_res->params
          == std::vector<std::string>{
              "[benchmark]",
              "--benchmark_filter=fast.*",
              "value with spaces",
              "comma,value",
              R"(quoted "value")",
          });
}

TEST_CASE("Multi-value -p options preserve profile names matching subcommands", "[cli][profiles]") {
    auto parse_args = [](std::vector<std::string> arguments, catalyst::CliContext &context) {
        std::vector<char *> argv;
        argv.reserve(arguments.size());
        for (std::string &argument : arguments) {
            argv.push_back(argument.data());
        }
        return catalyst::parseCli(static_cast<int>(argv.size()), argv.data(), context);
    };

    SECTION("catalyst test -p asan test") {
        catalyst::CliContext context;
        const auto [exit_code, should_return] = parse_args({"catalyst", "test", "-p", "asan", "test"}, context);
        CHECK(exit_code == 0);
        CHECK_FALSE(should_return);
        CHECK(*context.test_subc);
        CHECK(context.test_res->profiles == std::vector<std::string>{"asan", "test"});
    }

    SECTION("catalyst build -p asan test") {
        catalyst::CliContext context;
        const auto [exit_code, should_return] = parse_args({"catalyst", "build", "-p", "asan", "test"}, context);
        CHECK(exit_code == 0);
        CHECK_FALSE(should_return);
        CHECK(*context.build_subc);
        CHECK_FALSE(*context.test_subc);
        CHECK(context.build_res->profiles == std::vector<std::string>{"asan", "test"});
        CHECK(context.build_res->enabled_features.empty());
    }

    SECTION("catalyst build -p release bench") {
        catalyst::CliContext context;
        const auto [exit_code, should_return] = parse_args({"catalyst", "build", "-p", "release", "bench"}, context);
        CHECK(exit_code == 0);
        CHECK_FALSE(should_return);
        CHECK(*context.build_subc);
        CHECK_FALSE(*context.bench_subc);
        CHECK(context.build_res->profiles == std::vector<std::string>{"release", "bench"});
    }

    SECTION("catalyst run -p test") {
        catalyst::CliContext context;
        const auto [exit_code, should_return] = parse_args({"catalyst", "run", "-p", "test"}, context);
        CHECK(exit_code == 0);
        CHECK_FALSE(should_return);
        CHECK(*context.run_subc);
        CHECK_FALSE(*context.test_subc);
        CHECK(context.run_res->profiles == std::vector<std::string>{"test"});
    }

    SECTION("catalyst add git still parses nested subcommand") {
        catalyst::CliContext context;
        const auto [exit_code, should_return] = parse_args(
            {"catalyst", "add", "git", "https://example.com/foo.git", "-n", "foo", "-p", "common", "test"}, context);
        CHECK(exit_code == 0);
        CHECK_FALSE(should_return);
        CHECK(*context.add_subc);
        CHECK(*context.add_git_subc);
        CHECK(context.add_git_res->profiles == std::vector<std::string>{"common", "test"});
    }
}

TEST_CASE("Test, bench --no-build/-f and run --package/-P flags parse cleanly", "[cli]") {
    auto parse_args = [](std::vector<std::string> arguments, catalyst::CliContext &context) {
        std::vector<char *> argv;
        argv.reserve(arguments.size());
        for (std::string &argument : arguments) {
            argv.push_back(argument.data());
        }
        return catalyst::parseCli(static_cast<int>(argv.size()), argv.data(), context);
    };

    SECTION("catalyst test --no-build -f fast") {
        catalyst::CliContext context;
        const auto [exit_code, should_return] =
            parse_args({"catalyst", "test", "--no-build", "-f", "fast"}, context);
        CHECK(exit_code == 0);
        CHECK_FALSE(should_return);
        CHECK(context.test_res->no_build);
        CHECK_FALSE(context.test_res->rebuild);
        CHECK(context.test_res->enabled_features == std::vector<std::string>{"fast"});
    }

    SECTION("catalyst bench --no-build -f fast") {
        catalyst::CliContext context;
        const auto [exit_code, should_return] =
            parse_args({"catalyst", "bench", "--no-build", "-f", "fast"}, context);
        CHECK(exit_code == 0);
        CHECK_FALSE(should_return);
        CHECK(context.bench_res->no_build);
        CHECK_FALSE(context.bench_res->rebuild);
        CHECK(context.bench_res->enabled_features == std::vector<std::string>{"fast"});
    }

    SECTION("catalyst run --package pkg -- arg1") {
        catalyst::CliContext context;
        const auto [exit_code, should_return] =
            parse_args({"catalyst", "run", "--package", "calc_cli", "--", "1+1"}, context);
        CHECK(exit_code == 0);
        CHECK_FALSE(should_return);
        CHECK(context.run_res->package == "calc_cli");
        CHECK(context.run_res->params == std::vector<std::string>{"1+1"});
    }

    SECTION("catalyst run -P preserves legacy --params behavior") {
        catalyst::CliContext context;
        const auto [exit_code, should_return] = parse_args({"catalyst", "run", "-P", "legacy-param"}, context);
        CHECK(exit_code == 0);
        CHECK_FALSE(should_return);
        CHECK(context.run_res->package.empty());
        CHECK(context.run_res->params == std::vector<std::string>{"legacy-param"});
    }
}

namespace {
struct ScopedTempDir {
    std::filesystem::path path;
    explicit ScopedTempDir(const std::string &prefix)
        : path(std::filesystem::temp_directory_path() / (prefix + "_" + std::to_string(std::rand()))) {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    ScopedTempDir(const ScopedTempDir &) = delete;
    ScopedTempDir &operator=(const ScopedTempDir &) = delete;
};

void writeTextFile(const std::filesystem::path &file_path, const std::string &content) {
    std::filesystem::create_directories(file_path.parent_path());
    std::ofstream out(file_path);
    out << content;
}
} // namespace

TEST_CASE("Test and bench --no-build report missing executable clearly", "[cli][test][bench]") {
    ScopedTempDir dir{"catalyst_missing_exe"};
    writeTextFile(dir.path / "CATALYST.yaml", R"(common:
  manifest:
    name: myproj
    type: BINARY
    version: 0.1.0
    dirs:
      include: [include]
      source: [src]
      build: build
test:
  manifest:
    name: myproj_tests
    type: BINARY
bench:
  manifest:
    name: myproj_bench
    type: BINARY
)");
    std::filesystem::create_directories(dir.path / "src");
    std::filesystem::create_directories(dir.path / "include");

    const catalyst::DirectoryChangeGuard guard(dir.path);

    SECTION("test --no-build reports missing binary") {
        catalyst::test::Parse args;
        args.no_build = true;
        args.profiles = {"common", "test"};
        auto res = catalyst::test::action(args);
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().find("Test executable not found") != std::string::npos);
    }

    SECTION("bench --no-build reports missing binary") {
        catalyst::bench::Parse args;
        args.no_build = true;
        auto res = catalyst::bench::action(args);
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().find("Bench executable not found") != std::string::npos);
    }
}

TEST_CASE("Workspace root run UX, exit code passthrough, and mixed workspace test skip",
          "[cli][run][test][workspace]") {
    ScopedTempDir dir{"catalyst_ws_cli"};
    writeTextFile(dir.path / "WORKSPACE.yaml", R"(alpha:
  path: alpha
beta:
  path: beta
)");
    writeTextFile(dir.path / "alpha" / "catalyst.yaml", R"(manifest:
  name: alpha
  type: BINARY
  version: 0.1.0
  dirs:
    include: [include]
    source: [src]
    build: build
)");
    writeTextFile(dir.path / "beta" / "catalyst.yaml", R"(manifest:
  name: beta
  type: STATICLIB
  version: 0.1.0
  dirs:
    include: [include]
    source: [src]
    build: build
)");
    std::filesystem::create_directories(dir.path / "alpha" / "src");
    std::filesystem::create_directories(dir.path / "alpha" / "include");
    std::filesystem::create_directories(dir.path / "beta" / "src");
    std::filesystem::create_directories(dir.path / "beta" / "include");

    auto ws = catalyst::Workspace::findRoot(dir.path);
    REQUIRE(ws.has_value());

    const catalyst::DirectoryChangeGuard guard(dir.path);

    SECTION("catalyst run at workspace root without --package lists available members") {
        catalyst::run::Parse args;
        args.profiles = {"common"};
        args.workspace = ws;
        auto res = catalyst::run::action(args);
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().find("alpha") != std::string::npos);
        CHECK(res.error().find("beta") != std::string::npos);
        CHECK(res.error().find("--package") != std::string::npos);
    }

    SECTION("catalyst run propagates exact non-zero child exit code via -P") {
        const std::filesystem::path fake_exe = dir.path / "alpha" / "build" / "common" / "alpha";
        writeTextFile(fake_exe, "#!/bin/sh\nexit 42\n");
        std::filesystem::permissions(fake_exe,
                                     std::filesystem::perms::owner_all | std::filesystem::perms::group_exec
                                         | std::filesystem::perms::others_exec,
                                     std::filesystem::perm_options::add);

        catalyst::run::Parse args;
        args.profiles = {"common"};
        args.package = "alpha";
        args.workspace = ws;
        auto res = catalyst::run::action(args);
        REQUIRE(res.has_value());
        CHECK(*res == 42);
    }

    SECTION("catalyst test at workspace root skips members without test profile") {
        catalyst::test::Parse args;
        args.no_build = true;
        args.profiles = {"common", "test"};
        args.workspace = ws;
        auto res = catalyst::test::action(args);
        CHECK(res.has_value());
    }

    SECTION("catalyst bench at workspace root skips members without bench profile") {
        catalyst::bench::Parse args;
        args.no_build = true;
        args.workspace = ws;
        auto res = catalyst::bench::action(args);
        CHECK(res.has_value());
    }
}
// NOLINTEND(cppcoreguidelines-avoid-do-while)
