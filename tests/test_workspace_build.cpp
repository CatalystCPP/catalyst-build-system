#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "catalyst/dir_guard.hpp"
#include "catalyst/process_exec.hpp"
#include "catalyst/subcommands/build.hpp"
#include "catalyst/subcommands/doctor.hpp"
#include "catalyst/subcommands/fetch.hpp"
#include "catalyst/subcommands/generate.hpp"
#include "catalyst/subcommands/lock.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/yaml/configuration.hpp"
#include "catalyst/utils/yaml/ryml_utils.hpp"
#include "catalyst/workspace.hpp"

// Catch2 assertion/test-case macros expand to do-while loops and large generated functions.
// NOLINTBEGIN(cppcoreguidelines-avoid-do-while, readability-function-cognitive-complexity)

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

class TemporaryWorkspace {
public:
    TemporaryWorkspace(const TemporaryWorkspace &) = delete;
    TemporaryWorkspace(TemporaryWorkspace &&) = delete;
    TemporaryWorkspace &operator=(const TemporaryWorkspace &) = delete;
    TemporaryWorkspace &operator=(TemporaryWorkspace &&) = delete;

    TemporaryWorkspace() {
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        root_path = fs::temp_directory_path() / std::format("catalyst_workspace_build_{}", suffix);
        fs::create_directories(root_path);
    }

    ~TemporaryWorkspace() {
        std::error_code error;
        fs::remove_all(root_path, error);
    }

    [[nodiscard]] const fs::path &root() const {
        return root_path;
    }

private:
    fs::path root_path;
};

class ProcessExecutorGuard {
public:
    explicit ProcessExecutorGuard(std::shared_ptr<catalyst::IProcessExecutor> executor) {
        catalyst::setProcessExecutor(std::move(executor));
    }

    ProcessExecutorGuard(const ProcessExecutorGuard &) = delete;
    ProcessExecutorGuard(ProcessExecutorGuard &&) = delete;
    ProcessExecutorGuard &operator=(const ProcessExecutorGuard &) = delete;
    ProcessExecutorGuard &operator=(ProcessExecutorGuard &&) = delete;

    ~ProcessExecutorGuard() {
        catalyst::setProcessExecutor(std::make_shared<catalyst::ProcessExecutor>());
    }
};

std::future<int> readyProcess(int exit_code) {
    std::promise<int> promise;
    promise.set_value(exit_code);
    return promise.get_future();
}

void writeFile(const fs::path &path, const std::string &contents) {
    std::ofstream output{path};
    REQUIRE(output.is_open());
    output << contents;
    REQUIRE(output.good());
}

void writeMember(const fs::path &workspace_root,
                 const std::string &member_name,
                 const std::vector<std::string> &dependencies = {}) {
    const fs::path member_path = workspace_root / member_name;
    fs::create_directories(member_path);

    std::string manifest = std::format("common:\n"
                                       "  manifest:\n"
                                       "    name: {}\n"
                                       "    type: INTERFACE\n"
                                       "    dirs:\n"
                                       "      source: []\n"
                                       "      include: []\n"
                                       "      build: build\n",
                                       member_name);
    if (!dependencies.empty()) {
        manifest += "  dependencies:\n";
        for (const auto &dependency : dependencies) {
            manifest += std::format("    - name: {}\n"
                                    "      source: local\n"
                                    "      path: ../{}\n",
                                    dependency,
                                    dependency);
        }
    }
    writeFile(member_path / "CATALYST.yaml", manifest);
}

std::optional<catalyst::Workspace>
writeWorkspace(const fs::path &root, const std::vector<std::pair<std::string, std::vector<std::string>>> &members) {
    std::string workspace_manifest;
    for (const auto &[member_name, dependencies] : members) {
        workspace_manifest += std::format("{}:\n"
                                          "  path: {}\n"
                                          "  profiles: [common]\n",
                                          member_name,
                                          member_name);
        writeMember(root, member_name, dependencies);
    }
    writeFile(root / "WORKSPACE.yaml", workspace_manifest);
    return catalyst::Workspace::findRoot(root);
}

catalyst::build::Parse buildArgs(const catalyst::Workspace &workspace) {
    return {
        .regen = false,
        .force_rebuild = false,
        .force_refetch = false,
        .workspace_build = true,
        .watch = false,
        .package = "",
        .profiles = {"common"},
        .enabled_features = {},
        .backend = "",
        .workspace = workspace,
        .executable_path = "catalyst-test",
    };
}

class WorkspaceProcessExecutor : public catalyst::IProcessExecutor {
public:
    enum class Behavior : std::uint8_t { ParallelBarrier, DependencyOrder, FailureWait };

    explicit WorkspaceProcessExecutor(Behavior selected_behavior) : behavior(selected_behavior) {
    }

    catalyst::Result<std::future<int>>
    processExec(std::vector<std::string> &&args,
                std::optional<std::string> working_dir,
                std::optional<std::unordered_map<std::string, std::string>> environment,
                bool silent) override {
        static_cast<void>(std::move(args));
        static_cast<void>(environment);
        static_cast<void>(silent);
        if (!working_dir)
            return std::unexpected("Workspace build did not provide a working directory.");
        const std::string member_name = fs::path(*working_dir).filename().string();

        {
            std::lock_guard lock{mutex};
            working_directories.insert(fs::path(*working_dir));
        }

        switch (behavior) {
            case Behavior::ParallelBarrier:
                return parallelBarrier(member_name);
            case Behavior::DependencyOrder:
                return dependencyOrder(member_name);
            case Behavior::FailureWait:
                return failureWait(member_name);
        }
        return std::unexpected("Unknown workspace process-executor behavior.");
    }

    catalyst::Result<std::string>
    processExecStdout(const std::vector<std::string> &args,
                      const std::optional<std::string> &working_dir,
                      const std::optional<std::unordered_map<std::string, std::string>> &environment) override {
        static_cast<void>(args);
        static_cast<void>(working_dir);
        static_cast<void>(environment);
        return std::unexpected("Unexpected stdout process execution.");
    }

    [[nodiscard]] bool slowBuildCompleted() const {
        std::lock_guard lock{mutex};
        return slow_build_completed;
    }

    [[nodiscard]] std::unordered_set<fs::path> workingDirectories() const {
        std::lock_guard lock{mutex};
        return working_directories;
    }

private:
    catalyst::Result<std::future<int>> parallelBarrier(const std::string &member_name) {
        std::unique_lock lock{mutex};
        started_members.insert(member_name);
        condition.notify_all();
        const bool both_started = condition.wait_for(lock, 2s, [this]() { return started_members.size() == 2; });
        return readyProcess(both_started ? 0 : 1);
    }

    catalyst::Result<std::future<int>> dependencyOrder(const std::string &member_name) {
        std::lock_guard lock{mutex};
        if (member_name == "library") {
            library_completed = true;
            return readyProcess(0);
        }
        return readyProcess(library_completed ? 0 : 1);
    }

    catalyst::Result<std::future<int>> failureWait(const std::string &member_name) {
        if (member_name == "failing")
            return readyProcess(1);

        std::this_thread::sleep_for(100ms);
        {
            std::lock_guard lock{mutex};
            slow_build_completed = true;
        }
        return readyProcess(0);
    }

    Behavior behavior;
    mutable std::mutex mutex;
    std::condition_variable condition;
    std::unordered_set<std::string> started_members;
    std::unordered_set<fs::path> working_directories;
    bool library_completed{false};
    bool slow_build_completed{false};
};

} // namespace

TEST_CASE("Independent workspace builds run concurrently with explicit working directories", "[build][workspace]") {
    TemporaryWorkspace temporary_workspace;
    auto workspace = writeWorkspace(temporary_workspace.root(), {{"left", {}}, {"right", {}}});
    REQUIRE(workspace.has_value());

    auto executor = std::make_shared<WorkspaceProcessExecutor>(WorkspaceProcessExecutor::Behavior::ParallelBarrier);
    ProcessExecutorGuard executor_guard{executor};
    const fs::path original_working_directory = fs::current_path();

    auto result = catalyst::build::action(buildArgs(*workspace));

    REQUIRE(result.has_value());
    REQUIRE(fs::current_path() == original_working_directory);
    REQUIRE(executor->workingDirectories()
            == std::unordered_set<fs::path>{temporary_workspace.root() / "left", temporary_workspace.root() / "right"});
}

TEST_CASE("Workspace dependencies complete before their dependents start", "[build][workspace]") {
    TemporaryWorkspace temporary_workspace;
    auto workspace =
        writeWorkspace(temporary_workspace.root(), {{"library", {}}, {"application", {"library"}}, {"unrelated", {}}});
    REQUIRE(workspace.has_value());

    auto executor = std::make_shared<WorkspaceProcessExecutor>(WorkspaceProcessExecutor::Behavior::DependencyOrder);
    ProcessExecutorGuard executor_guard{executor};
    auto args = buildArgs(*workspace);
    args.package = "application";

    REQUIRE(catalyst::build::action(args).has_value());
    REQUIRE(executor->workingDirectories()
            == std::unordered_set<fs::path>{temporary_workspace.root() / "library",
                                            temporary_workspace.root() / "application"});
}

TEST_CASE("Workspace builds wait for every dispatched task before reporting failure", "[build][workspace]") {
    TemporaryWorkspace temporary_workspace;
    auto workspace = writeWorkspace(temporary_workspace.root(), {{"failing", {}}, {"slow", {}}});
    REQUIRE(workspace.has_value());

    auto executor = std::make_shared<WorkspaceProcessExecutor>(WorkspaceProcessExecutor::Behavior::FailureWait);
    ProcessExecutorGuard executor_guard{executor};

    auto result = catalyst::build::action(buildArgs(*workspace));

    REQUIRE_FALSE(result.has_value());
    REQUIRE(executor->slowBuildCompleted());
}

TEST_CASE("Invalid workspace build graphs fail before dispatch", "[build][workspace]") {
    SECTION("Circular dependencies") {
        TemporaryWorkspace temporary_workspace;
        auto workspace = writeWorkspace(temporary_workspace.root(), {{"left", {"right"}}, {"right", {"left"}}});
        REQUIRE(workspace.has_value());

        auto executor = std::make_shared<WorkspaceProcessExecutor>(WorkspaceProcessExecutor::Behavior::DependencyOrder);
        ProcessExecutorGuard executor_guard{executor};

        auto result = catalyst::build::action(buildArgs(*workspace));

        REQUIRE_FALSE(result.has_value());
        REQUIRE(result.error().find("Circular workspace dependency") != std::string::npos);
        REQUIRE(executor->workingDirectories().empty());
    }

    SECTION("Invalid member configuration") {
        TemporaryWorkspace temporary_workspace;
        auto workspace = writeWorkspace(temporary_workspace.root(), {{"member", {}}});
        REQUIRE(workspace.has_value());
        writeFile(temporary_workspace.root() / "WORKSPACE.yaml",
                  "member:\n"
                  "  path: member\n"
                  "  profiles: [missing]\n");
        workspace = catalyst::Workspace::findRoot(temporary_workspace.root());
        REQUIRE(workspace.has_value());

        auto executor = std::make_shared<WorkspaceProcessExecutor>(WorkspaceProcessExecutor::Behavior::DependencyOrder);
        ProcessExecutorGuard executor_guard{executor};

        auto result = catalyst::build::action(buildArgs(*workspace));

        REQUIRE_FALSE(result.has_value());
        REQUIRE(result.error().find("Failed to load config") != std::string::npos);
        REQUIRE(executor->workingDirectories().empty());
    }
}

TEST_CASE("Workspace watch mode is rejected before dispatch", "[build][workspace]") {
    TemporaryWorkspace temporary_workspace;
    auto workspace = writeWorkspace(temporary_workspace.root(), {{"member", {}}});
    REQUIRE(workspace.has_value());

    auto executor = std::make_shared<WorkspaceProcessExecutor>(WorkspaceProcessExecutor::Behavior::DependencyOrder);
    ProcessExecutorGuard executor_guard{executor};
    auto args = buildArgs(*workspace);
    args.watch = true;

    auto result = catalyst::build::action(args);

    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().find("do not support --watch") != std::string::npos);
    REQUIRE(executor->workingDirectories().empty());
}

TEST_CASE("Workspace feature requirements are validated before dispatch", "[build][workspace][features]") {
    TemporaryWorkspace temporary_workspace;
    auto workspace = writeWorkspace(temporary_workspace.root(), {{"library", {}}, {"application", {"library"}}});
    REQUIRE(workspace.has_value());
    const auto append = [](const fs::path &path, const std::string &text) {
        std::ofstream stream(path, std::ios::app);
        stream << text;
        REQUIRE(stream.good());
    };
    append(temporary_workspace.root() / "library/CATALYST.yaml",
           "  features:\n    capacity:\n      type: int\n      default: 64\n");
    auto args = buildArgs(*workspace);
    bool compatible = false;
    std::string expected = "workspace build=64, dependency request=128";
    SECTION("Conflicting dependency override") {
        append(temporary_workspace.root() / "application/CATALYST.yaml", "      using: [capacity=128]\n");
    }
    SECTION("Explicit matching default is compatible") {
        append(temporary_workspace.root() / "application/CATALYST.yaml", "      using: [capacity=64]\n");
        compatible = true;
    }
    SECTION("Workspace CLI overrides change the scheduled value") {
        args.enabled_features = {"capacity=128"};
        expected = "workspace build=128, dependency request=64";
    }
    SECTION("Different profiles must not silently link different artifacts") {
        append(temporary_workspace.root() / "library/CATALYST.yaml", "alternate: {}\n");
        append(temporary_workspace.root() / "application/CATALYST.yaml", "      profiles: [common, alternate]\n");
        expected = "Dependency request profiles:";
    }
    SECTION("Invalid requested feature values fail before dispatch") {
        append(temporary_workspace.root() / "application/CATALYST.yaml", "      using: [capacity=invalid]\n");
        expected = "not a valid integer";
    }
    SECTION("Unselected consumers do not block a package-only build") {
        append(temporary_workspace.root() / "application/CATALYST.yaml", "      using: [capacity=128]\n");
        args.package = "library";
        compatible = true;
    }
    auto executor = std::make_shared<WorkspaceProcessExecutor>(WorkspaceProcessExecutor::Behavior::DependencyOrder);
    ProcessExecutorGuard executor_guard{executor};
    auto result = catalyst::build::action(args);
    if (compatible) {
        REQUIRE(result.has_value());
        REQUIRE_FALSE(executor->workingDirectories().empty());
    } else {
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().find("library") != std::string::npos);
        CHECK(result.error().find("application -> library") != std::string::npos);
        CHECK(result.error().find(expected) != std::string::npos);
        REQUIRE(executor->workingDirectories().empty());
    }
}

namespace {

class EnvVarGuard {
public:
    EnvVarGuard(std::string key, std::optional<std::string> value) : name(std::move(key)) {
        if (const char *existing = std::getenv(name.c_str()))
            previous = existing;
        set(value);
    }

    EnvVarGuard(const EnvVarGuard &) = delete;
    EnvVarGuard(EnvVarGuard &&) = delete;
    EnvVarGuard &operator=(const EnvVarGuard &) = delete;
    EnvVarGuard &operator=(EnvVarGuard &&) = delete;

    ~EnvVarGuard() {
        set(previous);
    }

private:
    void set(const std::optional<std::string> &value) const {
#ifdef _WIN32
        _putenv_s(name.c_str(), value ? value->c_str() : "");
#else
        if (value)
            ::setenv(name.c_str(), value->c_str(), 1);
        else
            ::unsetenv(name.c_str());
#endif
    }

    std::string name;
    std::optional<std::string> previous;
};

struct RecordedCall {
    std::vector<std::string> args;
    std::optional<std::string> working_dir;
    std::optional<std::unordered_map<std::string, std::string>> env;
};

class RecordingProcessExecutor : public catalyst::IProcessExecutor {
public:
    explicit RecordingProcessExecutor(int exit_code = 0) : return_exit_code(exit_code) {
    }

    catalyst::Result<std::future<int>>
    processExec(std::vector<std::string> &&args,
                std::optional<std::string> working_dir,
                std::optional<std::unordered_map<std::string, std::string>> environment,
                bool silent) override {
        static_cast<void>(silent);
        std::lock_guard lock{mutex};
        calls.push_back({std::move(args), std::move(working_dir), std::move(environment)});
        return readyProcess(return_exit_code);
    }

    catalyst::Result<std::string>
    processExecStdout(const std::vector<std::string> &args,
                      const std::optional<std::string> &working_dir,
                      const std::optional<std::unordered_map<std::string, std::string>> &environment) override {
        static_cast<void>(args);
        static_cast<void>(working_dir);
        static_cast<void>(environment);
        return std::unexpected("Unexpected stdout execution in RecordingProcessExecutor");
    }

    [[nodiscard]] std::vector<RecordedCall> recordedCalls() const {
        std::lock_guard lock{mutex};
        return calls;
    }

private:
    int return_exit_code{0};
    mutable std::mutex mutex;
    std::vector<RecordedCall> calls;
};

} // namespace

TEST_CASE("Workspace discovery only adopts ancestor WORKSPACE.yaml for root or declared members", "[workspace]") {
    TemporaryWorkspace temp;
    auto workspace = writeWorkspace(temp.root(), {{"lib", {}}, {"app", {"lib"}}});
    REQUIRE(workspace.has_value());

    // 1. Workspace root itself is owned
    auto from_root = catalyst::Workspace::findRoot(temp.root());
    REQUIRE(from_root.has_value());
    CHECK(fs::equivalent(from_root->getRoot(), temp.root()));

    // 2. Declared member and its non-package subdirectory are owned
    auto from_member = catalyst::Workspace::findRoot(temp.root() / "app");
    REQUIRE(from_member.has_value());
    CHECK(fs::equivalent(from_member->getRoot(), temp.root()));

    fs::path member_subdir = temp.root() / "app" / "src";
    fs::create_directories(member_subdir);
    auto from_subdir = catalyst::Workspace::findRoot(member_subdir);
    REQUIRE(from_subdir.has_value());
    CHECK(fs::equivalent(from_subdir->getRoot(), temp.root()));

    // 3. Unrelated sibling directory under workspace root is NOT hijacked
    fs::path unrelated = temp.root() / "unrelated_project";
    fs::create_directories(unrelated);
    writeFile(unrelated / "catalyst.yaml", "manifest:\n  name: unrelated\n");
    CHECK_FALSE(catalyst::Workspace::findRoot(unrelated).has_value());

    // 4. Nested standalone project inside a declared member is NOT hijacked
    fs::path nested = temp.root() / "app" / "demo" / "standalone";
    fs::create_directories(nested);
    writeFile(nested / "CATALYST.yaml", "common:\n  manifest:\n    name: standalone\n");
    CHECK_FALSE(catalyst::Workspace::findRoot(nested).has_value());
    fs::path nested_src = nested / "src";
    fs::create_directories(nested_src);
    CHECK_FALSE(catalyst::Workspace::findRoot(nested_src).has_value());
}

TEST_CASE("Root-level workspace member (path: .) sets recursion guard and empty workspace warns",
          "[build][workspace]") {
    SECTION("Member with path: . dispatches once with recursion env guards") {
        TemporaryWorkspace temp;
        writeFile(temp.root() / "WORKSPACE.yaml", "rootpkg:\n  path: .\n  profiles: [common]\n");
        writeFile(temp.root() / "CATALYST.yaml",
                  "common:\n"
                  "  manifest:\n"
                  "    name: rootpkg\n"
                  "    type: INTERFACE\n"
                  "    dirs:\n"
                  "      source: []\n"
                  "      include: []\n"
                  "      build: build\n");
        auto ws = catalyst::Workspace::findRoot(temp.root());
        REQUIRE(ws.has_value());

        auto executor = std::make_shared<RecordingProcessExecutor>();
        ProcessExecutorGuard guard{executor};

        auto result = catalyst::build::action(buildArgs(*ws));
        REQUIRE(result.has_value());
        auto calls = executor->recordedCalls();
        REQUIRE(calls.size() == 1);
        REQUIRE(calls[0].env.has_value());
        CHECK(calls[0].env->at("CATALYST_WORKSPACE_MEMBER_BUILD") == "1");
        CHECK_FALSE(calls[0].env->at("CATALYST_WORKSPACE_VISITED").empty());
    }

    SECTION("Recursive workspace dispatch is rejected via CATALYST_WORKSPACE_VISITED") {
        TemporaryWorkspace temp;
        auto ws = writeWorkspace(temp.root(), {{"member", {}}});
        REQUIRE(ws.has_value());

        EnvVarGuard visited_guard{"CATALYST_WORKSPACE_VISITED", fs::weakly_canonical(temp.root()).string()};
        auto executor = std::make_shared<RecordingProcessExecutor>();
        ProcessExecutorGuard guard{executor};

        auto result = catalyst::build::action(buildArgs(*ws));
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().find("Recursive workspace build") != std::string::npos);
        CHECK(executor->recordedCalls().empty());
    }

    SECTION("Empty WORKSPACE.yaml exits cleanly without dispatching") {
        TemporaryWorkspace temp;
        writeFile(temp.root() / "WORKSPACE.yaml", "{}\n");
        auto ws = catalyst::Workspace::findRoot(temp.root());
        REQUIRE(ws.has_value());

        auto executor = std::make_shared<RecordingProcessExecutor>();
        ProcessExecutorGuard guard{executor};

        auto result = catalyst::build::action(buildArgs(*ws));
        REQUIRE(result.has_value());
        CHECK(executor->recordedCalls().empty());
    }
}

TEST_CASE("Workspace -P flag matches either member identifier or manifest.name", "[build][workspace]") {
    TemporaryWorkspace temp;
    writeFile(temp.root() / "WORKSPACE.yaml",
              "lib_id:\n"
              "  path: lib_dir\n"
              "  profiles: [common]\n"
              "tool_id:\n"
              "  path: tool_dir\n"
              "  profiles: [common]\n");
    fs::create_directories(temp.root() / "lib_dir");
    writeFile(temp.root() / "lib_dir" / "CATALYST.yaml",
              "common:\n  manifest:\n    name: actual_lib\n    type: INTERFACE\n");
    fs::create_directories(temp.root() / "tool_dir");
    writeFile(temp.root() / "tool_dir" / "CATALYST.yaml",
              "common:\n"
              "  manifest:\n"
              "    name: actual_tool\n"
              "    type: INTERFACE\n"
              "  dependencies:\n"
              "    - name: actual_lib\n"
              "      source: local\n");

    auto ws = catalyst::Workspace::findRoot(temp.root());
    REQUIRE(ws.has_value());

    for (const std::string &selector : {std::string{"tool_id"}, std::string{"actual_tool"}}) {
        auto executor = std::make_shared<RecordingProcessExecutor>();
        ProcessExecutorGuard guard{executor};
        auto args = buildArgs(*ws);
        args.package = selector;
        REQUIRE(catalyst::build::action(args).has_value());
        CHECK(executor->recordedCalls().size() == 2);
    }
}

TEST_CASE("Direct member fetch builds workspace local deps and respects CATALYST_WORKSPACE_MEMBER_BUILD",
          "[fetch][workspace]") {
    TemporaryWorkspace temp;
    auto ws = writeWorkspace(temp.root(), {{"lib", {}}, {"app", {"lib"}}});
    REQUIRE(ws.has_value());

    catalyst::DirectoryChangeGuard dg{temp.root() / "app"};

    SECTION("Direct member build incrementally invokes local workspace dep with flags") {
        EnvVarGuard member_env{"CATALYST_WORKSPACE_MEMBER_BUILD", std::nullopt};
        auto executor = std::make_shared<RecordingProcessExecutor>();
        ProcessExecutorGuard guard{executor};

        auto res = catalyst::fetch::action({.profiles = {"common"},
                                            .workspace = ws,
                                            .local_only = true,
                                            .force_rebuild = true,
                                            .regen = true,
                                            .executable_path = "catalyst-test"});
        REQUIRE(res.has_value());
        auto calls = executor->recordedCalls();
        REQUIRE(calls.size() == 1);
        CHECK(fs::equivalent(fs::path(*calls[0].working_dir), temp.root() / "lib"));
        CHECK(std::ranges::contains(calls[0].args, "--force-rebuild"));
        CHECK(std::ranges::contains(calls[0].args, "--regen"));
    }

    SECTION("Orchestrated workspace member build skips redundant local workspace dep build") {
        EnvVarGuard member_env{"CATALYST_WORKSPACE_MEMBER_BUILD", "1"};
        auto executor = std::make_shared<RecordingProcessExecutor>();
        ProcessExecutorGuard guard{executor};

        auto res = catalyst::fetch::action({.profiles = {"common"}, .workspace = ws, .local_only = true});
        REQUIRE(res.has_value());
        CHECK(executor->recordedCalls().empty());
    }
}

TEST_CASE("Pathless local workspace dependency resolves from WORKSPACE.yaml and unknown source reports valid types",
          "[generate][workspace]") {
    TemporaryWorkspace temp;
    writeFile(temp.root() / "WORKSPACE.yaml", "calc:\n  path: calc\napp:\n  path: app\n");
    fs::create_directories(temp.root() / "calc" / "include");
    writeFile(temp.root() / "calc" / "catalyst.yaml",
              "manifest:\n"
              "  name: calc\n"
              "  type: STATICLIB\n"
              "  dirs:\n"
              "    include: [include]\n"
              "    build: build\n");
    fs::create_directories(temp.root() / "app");
    writeFile(temp.root() / "app" / "catalyst.yaml",
              "manifest:\n"
              "  name: app\n"
              "  type: BINARY\n"
              "dependencies:\n"
              "  - name: calc\n"
              "    source: local\n");

    catalyst::DirectoryChangeGuard dg{temp.root() / "app"};
    auto tree = catalyst::utils::yaml::parseYaml("name: calc\nsource: local\n", "<dep>");
    REQUIRE(tree.has_value());

    catalyst::toolchain::ToolchainDef tc;
    auto res = catalyst::generate::findLocal(tree->crootref(), tc);
    REQUIRE(res.has_value());
    CHECK(res->inc_path.find((temp.root() / "calc" / "include").string()) != std::string::npos);
    CHECK(res->libs.find("calc") != std::string::npos);

    auto bad_tree = catalyst::utils::yaml::parseYaml("name: foo\nsource: workspace\n", "<bad>");
    REQUIRE(bad_tree.has_value());
    auto bad_res = catalyst::generate::findDep("build/common", bad_tree->crootref(), tc);
    REQUIRE_FALSE(bad_res.has_value());
    CHECK(bad_res.error().find("Unknown source_type") != std::string::npos);
    CHECK(bad_res.error().find("local") != std::string::npos);
    CHECK(bad_res.error().find("git") != std::string::npos);
}

TEST_CASE("Hook metadata reports actual workspace root when inside a workspace", "[hooks][workspace]") {
    TemporaryWorkspace temp;
    auto ws = writeWorkspace(temp.root(), {{"app", {}}});
    REQUIRE(ws.has_value());

    {
        catalyst::DirectoryChangeGuard dg{temp.root() / "app"};
        catalyst::utils::yaml::Configuration config({"common"});
        REQUIRE(config.syncHookState("post-build").has_value());
        auto env = config.hookEnvironment("post-build");
        CHECK(fs::equivalent(fs::path(env.at("CATALYST_WORKSPACE_ROOT")), temp.root()));

        std::ifstream snapshot_in{env.at("CATALYST_INTROSPECT_FILE")};
        std::string snapshot_text{std::istreambuf_iterator<char>{snapshot_in}, std::istreambuf_iterator<char>{}};
        auto parsed = catalyst::utils::yaml::parseYaml(snapshot_text, "<snapshot>");
        REQUIRE(parsed.has_value());
        auto ws_root = catalyst::utils::yaml::asString(catalyst::utils::yaml::child(
            catalyst::utils::yaml::child(parsed->crootref(), "_catalyst"), "workspace_root"));
        REQUIRE(ws_root.has_value());
        CHECK(fs::equivalent(fs::path(*ws_root), temp.root()));
    }

    // Outside any workspace, workspace_root falls back to package dir
    TemporaryWorkspace standalone;
    writeFile(standalone.root() / "catalyst.yaml", "manifest:\n  name: solo\n  type: INTERFACE\n");
    {
        catalyst::DirectoryChangeGuard dg{standalone.root()};
        catalyst::utils::yaml::Configuration config({"common"});
        auto env = config.hookEnvironment("post-build");
        CHECK(fs::equivalent(fs::path(env.at("CATALYST_WORKSPACE_ROOT")), standalone.root()));
    }
}

TEST_CASE("Git dependency defaults profiles to common, does not double paths, and builds on fetch", "[generate][git]") {
    TemporaryWorkspace temp;
    fs::path build_dir = "build/common";
    fs::path cloned = temp.root() / build_dir / "catalyst-libs" / "units";
    fs::create_directories(cloned / "include");
    writeFile(cloned / "catalyst.yaml",
              "manifest:\n"
              "  name: units\n"
              "  type: STATICLIB\n"
              "  dirs:\n"
              "    include: [include]\n"
              "    build: build\n");
    writeFile(temp.root() / "catalyst.yaml",
              "manifest:\n"
              "  name: consumer\n"
              "  type: BINARY\n"
              "  dirs:\n"
              "    build: build\n"
              "dependencies:\n"
              "  - name: units\n"
              "    source: git\n"
              "    url: https://example.invalid/units.git\n"
              "    version: v1\n");

    catalyst::DirectoryChangeGuard dg{temp.root()};
    auto dep_tree = catalyst::utils::yaml::parseYaml(
        "name: units\nsource: git\nurl: https://example.invalid/units.git\nversion: v1\n", "<git>");
    REQUIRE(dep_tree.has_value());

    catalyst::toolchain::ToolchainDef tc;
    auto res = catalyst::generate::findGit(build_dir.string(), dep_tree->crootref(), tc);
    REQUIRE(res.has_value());
    const std::string expected_inc = (temp.root() / build_dir / "catalyst-libs" / "units" / "include").string();
    const std::string expected_lib =
        (temp.root() / build_dir / "catalyst-libs" / "units" / "build" / "common").string();
    CHECK(res->inc_path.find(expected_inc) != std::string::npos);
    CHECK(res->inc_path.find("catalyst-libs/units/build/common/catalyst-libs/units") == std::string::npos);
    CHECK(res->lib_path.find(expected_lib) != std::string::npos);
    CHECK(res->libs.find("units") != std::string::npos);
    CHECK(res->libs.find("-lname") == std::string::npos);

    // Fetch invokes catalyst build on the cloned Catalyst package
    auto executor = std::make_shared<RecordingProcessExecutor>();
    ProcessExecutorGuard guard{executor};
    auto fetch_res = catalyst::fetch::action(
        {.profiles = {"common"}, .workspace = std::nullopt, .local_only = false, .executable_path = "catalyst-test"});
    REQUIRE(fetch_res.has_value());
    auto calls = executor->recordedCalls();
    REQUIRE(calls.size() == 1);
    CHECK(fs::equivalent(fs::path(*calls[0].working_dir), cloned));
}

TEST_CASE("System dependency resolves relative include and lib paths relative to project root", "[generate][system]") {
    TemporaryWorkspace temp;
    fs::create_directories(temp.root() / "ext" / "include");
    fs::create_directories(temp.root() / "ext" / "lib");

    catalyst::DirectoryChangeGuard dg{temp.root()};
    auto dep_tree =
        catalyst::utils::yaml::parseYaml("name: mylib\nsource: system\ninclude: ext/include\nlib: ext/lib\n", "<sys>");
    REQUIRE(dep_tree.has_value());

    catalyst::toolchain::ToolchainDef tc;
    auto res = catalyst::generate::findSystem(dep_tree->crootref(), tc);
    REQUIRE(res.has_value());
    CHECK(res->inc_path.find((temp.root() / "ext" / "include").string()) != std::string::npos);
    CHECK(res->lib_path.find((temp.root() / "ext" / "lib").string()) != std::string::npos);
    REQUIRE(res->lib_dirs.size() == 1);
    CHECK(res->lib_dirs[0] == (temp.root() / "ext" / "lib").string());
}

TEST_CASE("Lock records workspace local dependencies with workspace-relative paths", "[lock][workspace]") {
    TemporaryWorkspace temp;
    auto ws = writeWorkspace(temp.root(), {{"ledger", {}}, {"tool", {"ledger"}}});
    REQUIRE(ws.has_value());

    catalyst::DirectoryChangeGuard dg{temp.root() / "tool"};
    auto res = catalyst::lock::action({.profiles = {"common"}, .workspace = ws});
    REQUIRE(res.has_value());

    const fs::path lock_path = temp.root() / "catalyst.lock";
    REQUIRE(fs::exists(lock_path));
    auto lock_tree = catalyst::utils::yaml::loadFile(lock_path);
    REQUIRE(lock_tree.has_value());
    auto deps = catalyst::utils::yaml::child(lock_tree->crootref(), "dependencies");
    REQUIRE(deps.readable());
    REQUIRE(deps.is_seq());
    REQUIRE(deps.num_children() == 1);
    CHECK(catalyst::utils::yaml::asString(catalyst::utils::yaml::child(deps[0], "name")) == "ledger");
    CHECK(catalyst::utils::yaml::asString(catalyst::utils::yaml::child(deps[0], "source")) == "local");
    CHECK(catalyst::utils::yaml::asString(catalyst::utils::yaml::child(deps[0], "path")) == "ledger");
}

TEST_CASE("Doctor validates workspace root, pathless workspace local deps, and module scanner", "[doctor][workspace]") {
    SECTION("Workspace root without catalyst.yaml validates members") {
        TemporaryWorkspace temp;
        auto ws = writeWorkspace(temp.root(), {{"lib", {}}, {"app", {"lib"}}});
        REQUIRE(ws.has_value());

        catalyst::DirectoryChangeGuard dg{temp.root()};
        auto res = catalyst::doctor::action({.profiles = {"common"}, .json = false, .strict = false});
        REQUIRE(res.has_value());
    }

    SECTION("Workspace root detects circular dependencies") {
        TemporaryWorkspace temp;
        auto ws = writeWorkspace(temp.root(), {{"a", {"b"}}, {"b", {"a"}}});
        REQUIRE(ws.has_value());

        catalyst::DirectoryChangeGuard dg{temp.root()};
        auto res = catalyst::doctor::action({.profiles = {"common"}, .json = false, .strict = false});
        REQUIRE_FALSE(res.has_value());
    }

    SECTION("Pathless local dependency on workspace member passes doctor") {
        TemporaryWorkspace temp;
        writeFile(temp.root() / "WORKSPACE.yaml", "lib:\n  path: lib\napp:\n  path: app\n");
        fs::create_directories(temp.root() / "lib");
        writeFile(
            temp.root() / "lib" / "catalyst.yaml",
            "manifest:\n  name: lib\n  type: INTERFACE\n  dirs:\n    source: []\n    include: []\n    build: build\n");
        fs::create_directories(temp.root() / "app");
        writeFile(temp.root() / "app" / "catalyst.yaml",
                  "manifest:\n"
                  "  name: app\n"
                  "  type: INTERFACE\n"
                  "  dirs:\n"
                  "    source: []\n"
                  "    include: []\n"
                  "    build: build\n"
                  "dependencies:\n"
                  "  - name: lib\n"
                  "    source: local\n");

        catalyst::DirectoryChangeGuard dg{temp.root() / "app"};
        auto res = catalyst::doctor::action({.profiles = {"common"}, .json = false, .strict = false});
        REQUIRE(res.has_value());
    }

    SECTION("Doctor checks clang-scan-deps when .cppm module interfaces are present") {
        TemporaryWorkspace temp;
        fs::create_directories(temp.root() / "src");
        writeFile(temp.root() / "src" / "mod.cppm", "export module demo;\n");
        fs::path fake_tool = temp.root() / "fake-tool";
        writeFile(fake_tool, "#!/bin/sh\nexit 0\n");
        fs::permissions(fake_tool, fs::perms::owner_all);
        writeFile(temp.root() / "tc.yaml",
                  std::format("toolchain:\n"
                              "  compiler:\n"
                              "    c:\n      executable: \"{}\"\n"
                              "    cxx:\n      executable: \"{}\"\n"
                              "  linker:\n    executable: \"{}\"\n",
                              fake_tool.string(),
                              fake_tool.string(),
                              fake_tool.string()));
        writeFile(temp.root() / "catalyst.yaml",
                  "manifest:\n"
                  "  name: modpkg\n"
                  "  type: BINARY\n"
                  "  toolchain: tc.yaml\n"
                  "  dirs:\n"
                  "    source: [src]\n"
                  "    include: []\n"
                  "    build: build\n");

        catalyst::DirectoryChangeGuard dg{temp.root()};
        EnvVarGuard path_guard{"PATH", (temp.root() / "empty-bin").string()};
        auto res = catalyst::doctor::action({.profiles = {"common"}, .json = false, .strict = false});
        REQUIRE_FALSE(res.has_value());
    }
}

TEST_CASE("Workspace member profiles are resolved consistently by fetch and findLocal",
          "[workspace][fetch][generate]") {
    TemporaryWorkspace temp;
    writeFile(temp.root() / "WORKSPACE.yaml",
              "mylib:\n"
              "  path: mylib\n"
              "  profiles: [common, debug]\n"
              "app:\n"
              "  path: app\n"
              "  profiles: [common]\n");
    fs::create_directories(temp.root() / "mylib" / "include");
    writeFile(temp.root() / "mylib" / "CATALYST.yaml",
              "common:\n"
              "  manifest:\n"
              "    name: mylib\n"
              "    type: STATICLIB\n"
              "    dirs:\n"
              "      include: [include]\n"
              "      build: build\n"
              "debug:\n"
              "  manifest:\n"
              "    name: mylib\n");
    fs::create_directories(temp.root() / "app");
    writeFile(temp.root() / "app" / "CATALYST.yaml",
              "common:\n"
              "  manifest:\n"
              "    name: app\n"
              "    type: BINARY\n"
              "    dirs:\n"
              "      build: build\n"
              "  dependencies:\n"
              "    - name: mylib\n"
              "      source: local\n");

    auto ws = catalyst::Workspace::findRoot(temp.root() / "app");
    REQUIRE(ws.has_value());

    catalyst::DirectoryChangeGuard dg{temp.root() / "app"};
    EnvVarGuard member_env{"CATALYST_WORKSPACE_MEMBER_BUILD", std::nullopt};

    auto executor = std::make_shared<RecordingProcessExecutor>();
    ProcessExecutorGuard guard{executor};
    auto fetch_res = catalyst::fetch::action(
        {.profiles = {"common"}, .workspace = ws, .local_only = true, .executable_path = "catalyst-test"});
    REQUIRE(fetch_res.has_value());
    auto calls = executor->recordedCalls();
    REQUIRE(calls.size() == 1);
    CHECK(std::ranges::contains(calls[0].args, "--profiles=common"));
    CHECK(std::ranges::contains(calls[0].args, "--profiles=debug"));

    auto dep_tree = catalyst::utils::yaml::parseYaml("name: mylib\nsource: local\n", "<dep>");
    REQUIRE(dep_tree.has_value());
    catalyst::toolchain::ToolchainDef tc;
    auto find_res = catalyst::generate::findLocal(dep_tree->crootref(), tc);
    REQUIRE(find_res.has_value());
    const std::string expected_dir = (temp.root() / "mylib" / "build" / "common-debug").string();
    REQUIRE(find_res->lib_dirs.size() == 1);
    CHECK(find_res->lib_dirs[0] == expected_dir);
    REQUIRE(find_res->link_inputs.size() == 1);
    CHECK(find_res->link_inputs[0].find("common-debug") != std::string::npos);
}

TEST_CASE("fetchLocal handles failing local dependencies and --explain without double future::get",
          "[fetch][explain]") {
    TemporaryWorkspace temp;
    fs::create_directories(temp.root() / "broken_lib");
    writeFile(temp.root() / "broken_lib" / "catalyst.yaml", "manifest:\n  name: broken_lib\n  type: STATICLIB\n");
    fs::create_directories(temp.root() / "consumer");
    writeFile(temp.root() / "consumer" / "catalyst.yaml",
              "manifest:\n"
              "  name: consumer\n"
              "  type: BINARY\n"
              "  dirs:\n"
              "    build: build\n"
              "dependencies:\n"
              "  - name: broken_lib\n"
              "    source: local\n"
              "    path: ../broken_lib\n");

    catalyst::DirectoryChangeGuard dg{temp.root() / "consumer"};

    SECTION("Failing local dependency returns error cleanly") {
        auto executor = std::make_shared<RecordingProcessExecutor>(1);
        ProcessExecutorGuard guard{executor};
        auto res = catalyst::fetch::action({.profiles = {"common"},
                                            .workspace = std::nullopt,
                                            .local_only = true,
                                            .executable_path = "catalyst-test"});
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().find("Failed to build local dependency: broken_lib") != std::string::npos);
    }

    SECTION("Explain session with local dependency succeeds and fails cleanly") {
        struct ExplainGuard {
            ExplainGuard() {
                catalyst::logger.beginExplainSession("catalyst build --explain");
            }
            ~ExplainGuard() {
                catalyst::logger.endExplainSession(catalyst::ExplainStatus::Success);
            }
        } explain_guard;

        {
            auto executor = std::make_shared<RecordingProcessExecutor>(0);
            ProcessExecutorGuard guard{executor};
            auto res = catalyst::fetch::action({.profiles = {"common"},
                                                .workspace = std::nullopt,
                                                .local_only = true,
                                                .executable_path = "catalyst-test"});
            REQUIRE(res.has_value());
        }
        {
            auto executor = std::make_shared<RecordingProcessExecutor>(2);
            ProcessExecutorGuard guard{executor};
            auto res = catalyst::fetch::action({.profiles = {"common"},
                                                .workspace = std::nullopt,
                                                .local_only = true,
                                                .executable_path = "catalyst-test"});
            REQUIRE_FALSE(res.has_value());
            CHECK(res.error().find("Failed to build local dependency: broken_lib") != std::string::npos);
        }
    }
}

TEST_CASE("Changing a git dependency version refetches and rebuilds the new tag", "[fetch][git]") {
    TemporaryWorkspace temp;
    const fs::path upstream = temp.root() / "upstream";
    fs::create_directories(upstream);

    auto run_git = [&](std::vector<std::string> args) {
        auto res = catalyst::processExec(std::move(args), upstream.string());
        REQUIRE(res.has_value());
        REQUIRE(res->get() == 0);
    };

    run_git({"git", "init"});
    run_git({"git", "config", "user.email", "test@example.com"});
    run_git({"git", "config", "user.name", "Test"});
    run_git({"git", "config", "commit.gpgsign", "false"});
    run_git({"git", "config", "tag.gpgsign", "false"});
    writeFile(upstream / "catalyst.yaml",
              "manifest:\n  name: upstream\n  type: INTERFACE\n  dirs:\n    include: []\n    build: build\n");
    writeFile(upstream / "v1.txt", "one\n");
    run_git({"git", "add", "."});
    run_git({"git", "commit", "-m", "v1"});
    run_git({"git", "tag", "v1"});

    fs::remove(upstream / "v1.txt");
    writeFile(upstream / "v2.txt", "two\n");
    run_git({"git", "add", "-A"});
    run_git({"git", "commit", "-m", "v2"});
    run_git({"git", "tag", "v2"});

    const fs::path consumer = temp.root() / "consumer";
    fs::create_directories(consumer);
    auto write_consumer_manifest = [&](std::string_view version) {
        writeFile(consumer / "catalyst.yaml",
                  std::format("manifest:\n"
                              "  name: consumer\n"
                              "  type: BINARY\n"
                              "  dirs:\n"
                              "    build: build\n"
                              "dependencies:\n"
                              "  - name: upstream\n"
                              "    source: git\n"
                              "    url: \"{}\"\n"
                              "    version: {}\n",
                              upstream.string(),
                              version));
    };

    // Pass real git commands through while intercepting recursive `catalyst-test build` invocations.
    class GitPassthroughExecutor : public catalyst::IProcessExecutor {
    public:
        catalyst::Result<std::future<int>>
        processExec(std::vector<std::string> &&args,
                    std::optional<std::string> working_dir,
                    std::optional<std::unordered_map<std::string, std::string>> environment,
                    bool silent) override {
            if (!args.empty() && args[0] == "catalyst-test") {
                std::lock_guard lock{mutex};
                ++build_invocations;
                return readyProcess(0);
            }
            return real.processExec(std::move(args), std::move(working_dir), std::move(environment), silent);
        }

        catalyst::Result<std::string>
        processExecStdout(const std::vector<std::string> &args,
                          const std::optional<std::string> &working_dir,
                          const std::optional<std::unordered_map<std::string, std::string>> &environment) override {
            return real.processExecStdout(args, working_dir, environment);
        }

        [[nodiscard]] int buildCount() const {
            std::lock_guard lock{mutex};
            return build_invocations;
        }

    private:
        catalyst::ProcessExecutor real;
        mutable std::mutex mutex;
        int build_invocations{0};
    };

    catalyst::DirectoryChangeGuard dg{consumer};
    auto executor = std::make_shared<GitPassthroughExecutor>();
    ProcessExecutorGuard guard{executor};

    const fs::path checkout = consumer / "build" / "common" / "catalyst-libs" / "upstream";

    write_consumer_manifest("v1");
    REQUIRE(catalyst::fetch::action({.profiles = {"common"},
                                     .workspace = std::nullopt,
                                     .local_only = false,
                                     .executable_path = "catalyst-test"})
                .has_value());
    CHECK(fs::exists(checkout / "v1.txt"));
    CHECK_FALSE(fs::exists(checkout / "v2.txt"));
    CHECK(executor->buildCount() == 1);

    write_consumer_manifest("v2");
    REQUIRE(catalyst::fetch::action({.profiles = {"common"},
                                     .workspace = std::nullopt,
                                     .local_only = false,
                                     .executable_path = "catalyst-test"})
                .has_value());
    CHECK_FALSE(fs::exists(checkout / "v1.txt"));
    CHECK(fs::exists(checkout / "v2.txt"));
    CHECK(executor->buildCount() == 2);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while, readability-function-cognitive-complexity)
