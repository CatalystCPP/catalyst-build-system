#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <CLI11.hpp>
#include <catch2/catch_test_macros.hpp>

#include "catalyst/dir_guard.hpp"
#include "catalyst/dispatch.hpp"
#include "catalyst/process_exec.hpp"
#include "catalyst/subcommands/clean.hpp"
#include "catalyst/subcommands/doc.hpp"
#include "catalyst/subcommands/fmt.hpp"
#include "catalyst/subcommands/ide_sync.hpp"
#include "catalyst/subcommands/init.hpp"
#include "catalyst/subcommands/install.hpp"
#include "catalyst/subcommands/pack.hpp"
#include "catalyst/utils/os/os_defs.hpp"
#include "catalyst/utils/toolchain.hpp"
#include "catalyst/utils/yaml/configuration.hpp"

namespace {
namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string &name) : path(fs::temp_directory_path() / ("catalyst_polish_" + name)) {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    TempDir(const TempDir &) = delete;
    TempDir &operator=(const TempDir &) = delete;
};

std::string readText(const fs::path &p) {
    std::ifstream in(p);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void writeText(const fs::path &p, const std::string &content) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p);
    out << content;
}
} // namespace

// NOLINTBEGIN(cppcoreguidelines-avoid-do-while)

TEST_CASE("doc runners dispatch explicit specializations instead of primary template", "[doc]") {
    TempDir tmp("doc_dispatch");
    catalyst::DirectoryChangeGuard dg(tmp.path);

    writeText(tmp.path / "catalyst.yaml",
              "meta:\n"
              "  min_ver: 2.0.0\n"
              "manifest:\n"
              "  name: docdemo\n"
              "  type: BINARY\n"
              "  dirs:\n"
              "    include: [include]\n"
              "    source: [src]\n"
              "    build: build\n");

    catalyst::utils::yaml::Configuration config({"common"}, tmp.path);
    catalyst::doc::Parse opts;

    SECTION("Jocasta specialization runs instead of throwing primary template") {
        auto res = catalyst::doc::DerivedRunner<catalyst::doc::DocEngine::Jocasta>(opts, config).run();
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().find("Jocasta") != std::string::npos);
    }

    SECTION("ClangDoc specialization runs and reports missing compile_commands.json") {
        auto res = catalyst::doc::DerivedRunner<catalyst::doc::DocEngine::ClangDoc>(opts, config).run();
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().find("compile_commands.json") != std::string::npos);
    }
}

TEST_CASE("install fails on missing artifact and skips empty include for BINARY", "[install]") {
    TempDir tmp("install_checks");
    fs::path project = tmp.path / "app";
    fs::path dest = tmp.path / "dist";
    fs::create_directories(project / "include");
    fs::create_directories(project / "src");
    fs::create_directories(project / "build" / "common");

    writeText(project / "catalyst.yaml",
              "meta:\n"
              "  min_ver: 2.0.0\n"
              "manifest:\n"
              "  name: myapp\n"
              "  type: BINARY\n"
              "  dirs:\n"
              "    include: [include]\n"
              "    source: [src]\n"
              "    build: build\n");

    catalyst::install::Parse args{
        .source_path = project,
        .target_path = dest,
        .profiles = {"common"},
    };

    SECTION("Missing target binary returns an error") {
        auto res = catalyst::install::action(args);
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().find("not found") != std::string::npos);
    }

    SECTION("Existing binary installs bin/myapp and does not create empty include/") {
        writeText(project / "build" / "common" / "myapp", "#!/bin/sh\necho ok\n");
        auto res = catalyst::install::action(args);
        REQUIRE(res.has_value());
        CHECK(fs::exists(dest / "bin" / "myapp"));
        CHECK_FALSE(fs::exists(dest / "include"));
    }
}

TEST_CASE("install for STATICLIB only ships non-empty include directory", "[install]") {
    TempDir tmp("install_lib");
    fs::path project = tmp.path / "lib";
    fs::path dest = tmp.path / "dist";
    fs::create_directories(project / "include");
    fs::create_directories(project / "src");
    fs::create_directories(project / "build" / "common");

    writeText(project / "catalyst.yaml",
              "meta:\n"
              "  min_ver: 2.0.0\n"
              "manifest:\n"
              "  name: mylib\n"
              "  type: STATICLIB\n"
              "  dirs:\n"
              "    include: [include]\n"
              "    source: [src]\n"
              "    build: build\n");
    writeText(project / "build" / "common" / "libmylib.a", "fake-archive");

    catalyst::install::Parse args{
        .source_path = project,
        .target_path = dest,
        .profiles = {"common"},
    };

    SECTION("Empty include dir is not created in target") {
        auto res = catalyst::install::action(args);
        REQUIRE(res.has_value());
        CHECK(fs::exists(dest / "lib" / "libmylib.a"));
        CHECK_FALSE(fs::exists(dest / "include"));
    }

    SECTION("Non-empty include dir installs headers") {
        writeText(project / "include" / "mylib.hpp", "#pragma once\n");
        auto res = catalyst::install::action(args);
        REQUIRE(res.has_value());
        CHECK(fs::exists(dest / "include" / "mylib.hpp"));
    }
}

TEST_CASE("pack includes license/readme, uses /usr prefix for DEB, and cleans _CPack_Packages", "[pack]") {
    if (!catalyst::utils::os::isCommandInstalled("cpack")) {
        SKIP("cpack not installed");
    }

    TempDir tmp("pack_checks");
    fs::path project = tmp.path / "pkgapp";
    fs::path out = tmp.path / "out";
    fs::create_directories(project / "include");
    fs::create_directories(project / "src");
    fs::create_directories(project / "build" / "common");

    writeText(project / "catalyst.yaml",
              "meta:\n"
              "  min_ver: 2.0.0\n"
              "manifest:\n"
              "  name: pkgapp\n"
              "  version: 0.2.0\n"
              "  description: Pack test app\n"
              "  type: BINARY\n"
              "  license_file: LICENSE\n"
              "  readme_file: README.md\n"
              "  dirs:\n"
              "    include: [include]\n"
              "    source: [src]\n"
              "    build: build\n");
    writeText(project / "LICENSE", "MIT License\n");
    writeText(project / "README.md", "# pkgapp\n");
    fs::path bin_path = project / "build" / "common" / "pkgapp";
    writeText(bin_path, "#!/bin/sh\necho hi\n");
    fs::permissions(bin_path, fs::perms::owner_all | fs::perms::group_exec | fs::perms::others_exec);

    catalyst::pack::Parse args;
    args.profiles = {"common"};
    args.source_path = project;
    args.target_path = out;
    args.generators = {catalyst::pack::Generator::TGZ, catalyst::pack::Generator::DEB};
    args.silent = true;

    auto res = catalyst::pack::action(args);
    REQUIRE(res.has_value());
    CHECK_FALSE(fs::exists(out / "_CPack_Packages"));

    fs::path tgz = out / "pkgapp-0.2.0.tar.gz";
    REQUIRE(fs::exists(tgz));
    if (catalyst::utils::os::isCommandInstalled("tar")) {
        auto listing = catalyst::processExecStdout({"tar", "-tzf", tgz.string()});
        REQUIRE(listing.has_value());
        CHECK(listing->find("LICENSE") != std::string::npos);
        CHECK(listing->find("README.md") != std::string::npos);
        CHECK(listing->find("bin/pkgapp") != std::string::npos);
        CHECK(listing->find("/include") == std::string::npos);
    }

    fs::path deb = out / "pkgapp-0.2.0.deb";
    REQUIRE(fs::exists(deb));
    if (catalyst::utils::os::isCommandInstalled("dpkg-deb")) {
        auto listing = catalyst::processExecStdout({"dpkg-deb", "-c", deb.string()});
        REQUIRE(listing.has_value());
        CHECK(listing->find("./usr/bin/pkgapp") != std::string::npos);
        CHECK(listing->find("./usr/share/doc/pkgapp/LICENSE") != std::string::npos);
        CHECK(listing->find("./usr/share/doc/pkgapp/README.md") != std::string::npos);
        CHECK(listing->find("./bin/pkgapp") == std::string::npos);
    }
}

#if defined(__linux__)
TEST_CASE("install relocates local SHAREDLIB dependencies and preserves non-build-tree RPATHs", "[install]") {
    if (!catalyst::utils::os::isCommandInstalled("c++") || !catalyst::utils::os::isCommandInstalled("patchelf")) {
        SKIP("c++ or patchelf not installed");
    }

    TempDir tmp("install_shared_dep");
    fs::path dep_dir = tmp.path / "shdep";
    fs::path dep_build = dep_dir / "build" / "common";
    fs::path app_dir = tmp.path / "shapp";
    fs::path app_build = app_dir / "build" / "common";
    fs::path dist = tmp.path / "dist";
    fs::create_directories(dep_build);
    fs::create_directories(app_build);

    writeText(dep_dir / "shdep.cpp", "extern \"C\" int shdep_value() { return 42; }\n");
    writeText(app_dir / "main.cpp",
              "extern \"C\" int shdep_value();\nint main() { return shdep_value() == 42 ? 0 : 1; }\n");
    writeText(app_dir / "catalyst.yaml",
              "meta:\n"
              "  min_ver: 2.0.0\n"
              "manifest:\n"
              "  name: shapp\n"
              "  type: BINARY\n"
              "  dirs:\n"
              "    include: [include]\n"
              "    source: [src]\n"
              "    build: build\n"
              "dependencies:\n"
              "  - name: shdep\n"
              "    source: local\n"
              "    path: ../shdep\n");

    // Compile libshdep.so into dep_build
    auto lib_exec = catalyst::processExec({"c++",
                                           "-shared",
                                           "-fPIC",
                                           "-Wl,-soname,libshdep.so",
                                           (dep_dir / "shdep.cpp").string(),
                                           "-o",
                                           (dep_build / "libshdep.so").string()},
                                          std::nullopt,
                                          std::nullopt,
                                          true);
    REQUIRE(lib_exec.has_value());
    REQUIRE(lib_exec.value().get() == 0);

    // Compile shapp with both build-tree RPATH and an unrelated /opt/build/lib RPATH
    auto app_exec = catalyst::processExec({"c++",
                                           (app_dir / "main.cpp").string(),
                                           "-L" + dep_build.string(),
                                           "-lshdep",
                                           "-Wl,-rpath," + dep_build.string() + ":/opt/build/lib",
                                           "-o",
                                           (app_build / "shapp").string()},
                                          std::nullopt,
                                          std::nullopt,
                                          true);
    REQUIRE(app_exec.has_value());
    REQUIRE(app_exec.value().get() == 0);

    catalyst::install::Parse args{
        .source_path = app_dir,
        .target_path = dist,
        .profiles = {"common"},
    };
    auto res = catalyst::install::action(args);
    REQUIRE(res.has_value());

    fs::path installed_bin = dist / "bin" / "shapp";
    fs::path installed_lib = dist / "lib" / "libshdep.so";
    REQUIRE(fs::exists(installed_bin));
    REQUIRE(fs::exists(installed_lib));

    auto rpath_out = catalyst::processExecStdout({"patchelf", "--print-rpath", installed_bin.string()});
    REQUIRE(rpath_out.has_value());
    CHECK(rpath_out->find("$ORIGIN/../lib") != std::string::npos);
    CHECK(rpath_out->find("/opt/build/lib") != std::string::npos);
    CHECK(rpath_out->find(dep_build.string()) == std::string::npos);

    // Remove the build tree completely and verify the installed binary runs and exits 0
    fs::remove_all(dep_build);
    fs::remove_all(app_build);
    auto run_exec = catalyst::processExec({installed_bin.string()}, std::nullopt, std::nullopt, true);
    REQUIRE(run_exec.has_value());
    CHECK(run_exec.value().get() == 0);
}
#endif

TEST_CASE("ide-sync detects existing IDEs, respects --force-ide, and uses profile build dir", "[ide_sync]") {
    TempDir tmp("ide_sync");
    catalyst::DirectoryChangeGuard dg(tmp.path);

    writeText(tmp.path / "catalyst.yaml",
              "meta:\n"
              "  min_ver: 2.0.0\n"
              "manifest:\n"
              "  name: invtool\n"
              "  type: BINARY\n"
              "  dirs:\n"
              "    include: [include]\n"
              "    source: [src]\n"
              "    build: build\n");
    writeText(tmp.path / "catalyst_debug.yaml", "{}\n");

    // 1. Omitting --ides when no IDE directories exist does nothing and exits cleanly
    auto empty_res = catalyst::ide_sync::action({
        .profiles = {"common"},
        .ides = {},
        .force_emit_ide = false,
    });
    REQUIRE(empty_res.has_value());
    CHECK_FALSE(fs::exists(tmp.path / ".vscode"));
    CHECK_FALSE(fs::exists(tmp.path / ".idea"));

    // 2. Explicitly requesting vscode and clion generates configs with profile build dir
    auto init_res = catalyst::ide_sync::action({
        .profiles = {"common"},
        .ides = {catalyst::ide_sync::Parse::IdeType::vsc, catalyst::ide_sync::Parse::IdeType::clion},
        .force_emit_ide = false,
    });
    REQUIRE(init_res.has_value());

    const fs::path launch_path = tmp.path / ".vscode" / "launch.json";
    const fs::path clion_path = tmp.path / ".idea" / "runConfigurations" / "Catalyst.xml";
    REQUIRE(fs::exists(launch_path));
    REQUIRE(fs::exists(clion_path));
    CHECK(readText(launch_path).find("${workspaceFolder}/build/common/invtool") != std::string::npos);
    CHECK(readText(clion_path).find("$PROJECT_DIR$/build/common/invtool") != std::string::npos);

    // 3. Hand-edit launch.json and re-run without -f (with --ides omitted): must NOT overwrite
    const std::string custom_launch = R"({"custom": true})"
                                      "\n";
    writeText(launch_path, custom_launch);

    auto no_force = catalyst::ide_sync::action({
        .profiles = {"common", "debug"},
        .ides = {},
        .force_emit_ide = false,
    });
    REQUIRE_FALSE(no_force.has_value());
    CHECK(readText(launch_path) == custom_launch);

    // 4. Re-run with -f (with --ides omitted): auto-detects existing .vscode/.idea and updates them
    auto with_force = catalyst::ide_sync::action({
        .profiles = {"common", "debug"},
        .ides = {},
        .force_emit_ide = true,
    });
    REQUIRE(with_force.has_value());
    CHECK(readText(launch_path).find("${workspaceFolder}/build/common-debug/invtool") != std::string::npos);
    CHECK(readText(clion_path).find("$PROJECT_DIR$/build/common-debug/invtool") != std::string::npos);
}

TEST_CASE("fmt formats .cppm module interfaces, supports --check, and runs at workspace root", "[fmt]") {
    if (!catalyst::utils::os::isCommandInstalled("clang-format")) {
        SKIP("clang-format not installed");
    }

    TempDir tmp("fmt_checks");
    fs::path ws_root = tmp.path;
    fs::path member_a = ws_root / "mod_a";

    writeText(ws_root / "WORKSPACE.yaml",
              "mod_a:\n"
              "  path: mod_a\n");

    writeText(member_a / "catalyst.yaml",
              "meta:\n"
              "  min_ver: 2.0.0\n"
              "manifest:\n"
              "  name: mod_a\n"
              "  type: STATICLIB\n"
              "  tooling:\n"
              "    FMT: clang-format\n"
              "  dirs:\n"
              "    include: [include]\n"
              "    source: [src]\n"
              "    build: build\n");

    const std::string unformatted_cpp = "int   foo(int x){return x+1;}\n";
    const std::string unformatted_cppm = "export module mod_a;\nexport int   bar(int y){return y*2;}\n";
    writeText(member_a / "src" / "foo.cpp", unformatted_cpp);
    writeText(member_a / "src" / "mod_a.cppm", unformatted_cppm);

    catalyst::DirectoryChangeGuard dg(ws_root);

    // 1. --check at workspace root fails on unformatted files and leaves them untouched
    auto check_before = catalyst::fmt::action({.profiles = {"common"}, .check = true});
    REQUIRE_FALSE(check_before.has_value());
    CHECK(readText(member_a / "src" / "mod_a.cppm") == unformatted_cppm);

    // 2. fmt at workspace root formats both .cpp and .cppm
    auto fmt_res = catalyst::fmt::action({.profiles = {"common"}, .check = false});
    REQUIRE(fmt_res.has_value());
    CHECK(readText(member_a / "src" / "foo.cpp") != unformatted_cpp);
    CHECK(readText(member_a / "src" / "mod_a.cppm") != unformatted_cppm);

    // 3. --check now succeeds
    auto check_after = catalyst::fmt::action({.profiles = {"common"}, .check = true});
    REQUIRE(check_after.has_value());
}

TEST_CASE("init creates .gitignore, minimal tc_catalyst.yaml, and consistent description help", "[init]") {
    TempDir tmp("init_checks");
    catalyst::init::Parse args;
    args.name = "demo";
    args.path = tmp.path;

    auto res = catalyst::init::action(args);
    REQUIRE(res.has_value());

    REQUIRE(fs::exists(tmp.path / ".gitignore"));
    std::string gitignore = readText(tmp.path / ".gitignore");
    CHECK(gitignore.find("build/") != std::string::npos);
    CHECK(gitignore.find(".catalyst.log") != std::string::npos);
    CHECK(gitignore.find(".catalyst.log.lock") != std::string::npos);
    CHECK(gitignore.find(".catalyst.logs/") != std::string::npos);
    CHECK(gitignore.find("compile_commands.json") != std::string::npos);

    REQUIRE(fs::exists(tmp.path / "tc_catalyst.yaml"));
    std::string tc = readText(tmp.path / "tc_catalyst.yaml");
    CHECK(tc.find("shell_scripts") == std::string::npos);
    auto line_count = std::ranges::count(tc, '\n');
    CHECK(line_count < 20);

    // Verify minimal tc_catalyst.yaml parses cleanly and inherits built-in defaults
    auto parsed_tc = catalyst::toolchain::parseToolchain(tmp.path / "tc_catalyst.yaml");
    REQUIRE(parsed_tc.has_value());
    CHECK(parsed_tc->extensions.shell_scripts == std::vector<std::string>{".bat", ".cmd"});

    // Check init -d default string capitalization
    CLI::App app;
    auto [init_cmd, _] = catalyst::init::parse(app);
    auto *desc_opt = init_cmd->get_option("--description");
    REQUIRE(desc_opt != nullptr);
    CHECK(desc_opt->get_default_str() == "Your description goes here.");
}

TEST_CASE("CLI parses fmt --check and clean --all-profiles", "[cli][fmt][clean]") {
    {
        std::vector<std::string> arguments{"catalyst", "fmt", "--check"};
        std::vector<char *> argv;
        for (auto &a : arguments)
            argv.push_back(a.data());
        catalyst::CliContext context;
        const auto [exit_code, should_return] = catalyst::parseCli(static_cast<int>(argv.size()), argv.data(), context);
        CHECK(exit_code == 0);
        CHECK_FALSE(should_return);
        REQUIRE(context.fmt_res != nullptr);
        CHECK(context.fmt_res->check);
    }

    {
        std::vector<std::string> arguments{"catalyst", "clean", "--all-profiles"};
        std::vector<char *> argv;
        for (auto &a : arguments)
            argv.push_back(a.data());
        catalyst::CliContext context;
        const auto [exit_code, should_return] = catalyst::parseCli(static_cast<int>(argv.size()), argv.data(), context);
        CHECK(exit_code == 0);
        CHECK_FALSE(should_return);
        REQUIRE(context.clean_res != nullptr);
        CHECK(context.clean_res->all_profiles);
    }
}

// NOLINTEND(cppcoreguidelines-avoid-do-while)
