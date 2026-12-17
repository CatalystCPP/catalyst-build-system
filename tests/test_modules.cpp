#include <filesystem>
#include <future>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "catalyst/process_exec.hpp"
#include "catalyst/subcommands/generate.hpp"

using namespace catalyst::generate;

namespace {

constexpr std::string_view P1689_INTERFACE_WITH_IMPORT = R"json({
  "revision": 0,
  "rules": [
    {
      "primary-output": "obj/bar.o",
      "provides": [{ "logical-name": "bar", "is-interface": true, "source-path": "src/bar.cppm" }],
      "requires": [{ "logical-name": "foo" }]
    }
  ],
  "version": 1
})json";

constexpr std::string_view P1689_IMPORTER_ONLY = R"json({
  "rules": [
    {
      "primary-output": "obj/main.o",
      "requires": [{ "logical-name": "foo" }, { "logical-name": "bar" }, { "logical-name": "foo" }]
    }
  ]
})json";

constexpr std::string_view P1689_PLAIN_TU = R"json({
  "rules": [{ "primary-output": "obj/plain.o" }],
  "version": 1
})json";

} // namespace

TEST_CASE("P1689 parsing", "[modules]") {
    SECTION("Interface unit that also imports") {
        auto info = modules::parseP1689(P1689_INTERFACE_WITH_IMPORT);
        REQUIRE(info.has_value());
        REQUIRE(info->provides == "bar");
        REQUIRE(info->required == std::vector<std::string>{"foo"});
    }

    SECTION("Importer only, duplicate requires are deduped") {
        auto info = modules::parseP1689(P1689_IMPORTER_ONLY);
        REQUIRE(info.has_value());
        REQUIRE(info->provides.empty());
        REQUIRE(info->required == std::vector<std::string>{"foo", "bar"});
    }

    SECTION("TU that touches no modules") {
        auto info = modules::parseP1689(P1689_PLAIN_TU);
        REQUIRE(info.has_value());
        REQUIRE(info->provides.empty());
        REQUIRE(info->required.empty());
    }

    SECTION("Malformed input is an error") {
        auto info = modules::parseP1689("{ not json");
        REQUIRE_FALSE(info.has_value());
    }
}

TEST_CASE("Module helpers", "[modules]") {
    SECTION("BMI path") {
        REQUIRE(modules::bmiPath("foo") == "obj/foo.pcm");
        REQUIRE(modules::bmiPath("foo.util") == "obj/foo.util.pcm");
        // partition separator is sanitized
        REQUIRE(modules::bmiPath("foo:part") == "obj/foo-part.pcm");
    }

    SECTION("Interface extensions") {
        REQUIRE(modules::isInterfaceExtension("a.cppm"));
        REQUIRE(modules::isInterfaceExtension("a.ixx"));
        REQUIRE(modules::isInterfaceExtension("a.mpp"));
        REQUIRE(modules::isInterfaceExtension("a.cxxm"));
        REQUIRE_FALSE(modules::isInterfaceExtension("a.cpp"));
        REQUIRE_FALSE(modules::isInterfaceExtension("a.h"));
    }

    SECTION("Clang-native interface extensions need no -x c++-module") {
        REQUIRE_FALSE(modules::needsExplicitModuleType("a.cppm"));
        REQUIRE_FALSE(modules::needsExplicitModuleType("a.cxxm"));
        REQUIRE(modules::needsExplicitModuleType("a.ixx"));
        REQUIRE(modules::needsExplicitModuleType("a.mpp"));
        REQUIRE(modules::needsExplicitModuleType("a.cpp"));
    }
}

TEST_CASE("COB writer module emission", "[modules][writers]") {
    std::ostringstream out;
    buildwriters::DerivedWriter<buildwriters::TargetType::COB> writer(out);

    SECTION("No extra args or implicit deps: format unchanged") {
        REQUIRE(writer.addBuild({"obj/main.o"}, "cxx_compile", {"main.cpp"}).has_value());
        REQUIRE(out.str() == "cxx|main.cpp|obj/main.o\n");
    }

    SECTION("Implicit deps become opaque '!' inputs, extra args the 4th field") {
        REQUIRE(writer
                    .addBuild({"obj/main.o"},
                              "cxx_compile",
                              {"main.cpp"},
                              {"obj/foo.o", "obj/bar.o"},
                              {"-fmodule-file=foo=obj/foo.pcm", "-fmodule-file=bar=obj/bar.pcm"})
                    .has_value());
        REQUIRE(out.str()
                == "cxx|main.cpp,!obj/foo.o,!obj/bar.o|obj/main.o|"
                   "extra = -fmodule-file=foo=obj/foo.pcm -fmodule-file=bar=obj/bar.pcm\n");
    }

    SECTION("Interface unit: -fmodule-output only, no opaque inputs") {
        REQUIRE(writer.addBuild({"obj/foo.o"}, "cxx_compile", {"foo.cppm"}, {}, {"-fmodule-output=obj/foo.pcm"})
                    .has_value());
        REQUIRE(out.str() == "cxx|foo.cppm|obj/foo.o|extra = -fmodule-output=obj/foo.pcm\n");
    }
}

TEST_CASE("Ninja writer module emission", "[modules][writers]") {
    std::ostringstream out;
    buildwriters::DerivedWriter<buildwriters::TargetType::Ninja> writer(out);

    SECTION("Extra args become a per-edge variable") {
        REQUIRE(
            writer
                .addBuild({"obj/main.o"}, "cxx_compile", {"main.cpp"}, {"obj/foo.o"}, {"-fmodule-file=foo=obj/foo.pcm"})
                .has_value());
        REQUIRE(out.str()
                == "build obj/main.o: cxx_compile main.cpp | obj/foo.o\n"
                   "  extra_args = -fmodule-file=foo=obj/foo.pcm\n");
    }

    SECTION("No extra args: no edge variable emitted") {
        REQUIRE(writer.addBuild({"obj/main.o"}, "cxx_compile", {"main.cpp"}).has_value());
        REQUIRE(out.str() == "build obj/main.o: cxx_compile main.cpp\n");
    }
}

TEST_CASE("Make writer module emission", "[modules][writers]") {
    std::ostringstream out;
    buildwriters::DerivedWriter<buildwriters::TargetType::Make> writer(out);

    SECTION("Extra args become a private target-specific variable") {
        REQUIRE(
            writer
                .addBuild({"obj/main.o"}, "cxx_compile", {"main.cpp"}, {"obj/foo.o"}, {"-fmodule-file=foo=obj/foo.pcm"})
                .has_value());
        REQUIRE(out.str()
                == "obj/main.o : private extra_args := -fmodule-file=foo=obj/foo.pcm\n"
                   "obj/main.o : main.cpp | obj/foo.o\n"
                   "\t$(cxx_compile)\n\n");
    }

    SECTION("No extra args: no variable line emitted") {
        REQUIRE(writer.addBuild({"obj/main.o"}, "cxx_compile", {"main.cpp"}).has_value());
        REQUIRE(out.str()
                == "obj/main.o : main.cpp\n"
                   "\t$(cxx_compile)\n\n");
    }
}

TEST_CASE("Transitive module closure", "[modules]") {
    namespace fs = std::filesystem;

    SECTION("Chain of depth 2+ resolves all transitive imports in topological order") {
        modules::ScanResult scan;
        const fs::path c_src = "src/c.cppm";
        const fs::path b_src = "src/b.cppm";
        scan.providers["c"] = c_src;
        scan.providers["b"] = b_src;
        scan.tu_modules[c_src] = {.provides = "c", .required = {}};
        scan.tu_modules[b_src] = {.provides = "b", .required = {"c"}};

        auto closure = modules::transitiveModuleClosure(scan, {}, {"b"});
        REQUIRE(closure.has_value());
        REQUIRE(*closure == std::vector<std::string>{"c", "b"});
    }

    SECTION("Partitions and implementation units resolve full transitive closure") {
        modules::ScanResult scan;
        const fs::path sku_src = "src/sku.cppm";
        const fs::path item_src = "src/item.cppm";
        const fs::path inv_src = "src/inventory.cppm";
        scan.providers["inventory:sku"] = sku_src;
        scan.providers["inventory:item"] = item_src;
        scan.providers["inventory"] = inv_src;
        scan.tu_modules[sku_src] = {.provides = "inventory:sku", .required = {}};
        scan.tu_modules[item_src] = {.provides = "inventory:item", .required = {"inventory:sku"}};
        scan.tu_modules[inv_src] = {.provides = "inventory", .required = {"inventory:item", "inventory:sku"}};

        auto closure = modules::transitiveModuleClosure(scan, {}, {"inventory"});
        REQUIRE(closure.has_value());
        REQUIRE(*closure == std::vector<std::string>{"inventory:sku", "inventory:item", "inventory"});
    }

    SECTION("Diamond dependencies are deduplicated in topological order") {
        modules::ScanResult scan;
        scan.providers["d"] = "src/d.cppm";
        scan.providers["b"] = "src/b.cppm";
        scan.providers["c"] = "src/c.cppm";
        scan.tu_modules["src/d.cppm"] = {.provides = "d", .required = {}};
        scan.tu_modules["src/b.cppm"] = {.provides = "b", .required = {"d"}};
        scan.tu_modules["src/c.cppm"] = {.provides = "c", .required = {"d"}};

        auto closure = modules::transitiveModuleClosure(scan, {}, {"c", "b"});
        REQUIRE(closure.has_value());
        REQUIRE(*closure == std::vector<std::string>{"d", "b", "c"});
    }

    SECTION("Cross-package external modules combine with local modules") {
        modules::ScanResult scan;
        scan.providers["app"] = "src/app.cppm";
        scan.tu_modules["src/app.cppm"] = {.provides = "app", .required = {"inventory"}};

        modules::ExternalModuleMap external;
        external["inventory:sku"] = {
            .name = "inventory:sku", .bmi_path = "/abs/ledger/obj/inventory-sku.pcm", .required = {}};
        external["inventory"] = {
            .name = "inventory", .bmi_path = "/abs/ledger/obj/inventory.pcm", .required = {"inventory:sku"}};

        auto closure = modules::transitiveModuleClosure(scan, external, {"app"});
        REQUIRE(closure.has_value());
        REQUIRE(*closure == std::vector<std::string>{"inventory:sku", "inventory", "app"});
    }

    SECTION("Cycles are detected and reported as errors") {
        modules::ScanResult scan;
        scan.providers["a"] = "src/a.cppm";
        scan.providers["b"] = "src/b.cppm";
        scan.tu_modules["src/a.cppm"] = {.provides = "a", .required = {"b"}};
        scan.tu_modules["src/b.cppm"] = {.provides = "b", .required = {"a"}};

        auto closure = modules::transitiveModuleClosure(scan, {}, {"a"});
        REQUIRE_FALSE(closure.has_value());
        REQUIRE(closure.error().find("Circular module dependency") != std::string::npos);
    }

    SECTION("Missing transitive provider is an error") {
        modules::ScanResult scan;
        scan.providers["b"] = "src/b.cppm";
        scan.tu_modules["src/b.cppm"] = {.provides = "b", .required = {"missing"}};

        auto closure = modules::transitiveModuleClosure(scan, {}, {"b"});
        REQUIRE_FALSE(closure.has_value());
        REQUIRE(closure.error().find("missing") != std::string::npos);
    }
}

TEST_CASE("Module manifest serialization and parsing", "[modules]") {
    namespace fs = std::filesystem;
    modules::ScanResult scan;
    scan.providers["inventory:sku"] = "src/sku.cppm";
    scan.providers["inventory"] = "src/inventory.cppm";
    scan.tu_modules["src/sku.cppm"] = {.provides = "inventory:sku", .required = {}};
    scan.tu_modules["src/inventory.cppm"] = {.provides = "inventory", .required = {"inventory:sku"}};

    catalyst::toolchain::ToolchainDef tc;
    const fs::path build_dir = "/tmp/catalyst_mod_manifest_test/build/common";
    const std::string yaml = modules::serializeModuleManifest(scan, build_dir, tc);

    auto parsed = modules::parseModuleManifest(yaml);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->size() == 2);
    REQUIRE(parsed->contains("inventory"));
    REQUIRE(parsed->contains("inventory:sku"));
    REQUIRE(parsed->at("inventory").bmi_path == (build_dir / "obj" / "inventory.pcm").string());
    REQUIRE(parsed->at("inventory").required == std::vector<std::string>{"inventory:sku"});
    REQUIRE(parsed->at("inventory:sku").bmi_path == (build_dir / "obj" / "inventory-sku.pcm").string());
    REQUIRE(parsed->at("inventory:sku").required.empty());
}

TEST_CASE("supportsModuleFileDeps checks compiler and depfile support", "[modules]") {
    catalyst::toolchain::ToolchainDef tc;
    tc.compiler.cxx.executable = "clang++";
    REQUIRE(modules::supportsModuleFileDeps(tc));

    tc.compiler.cxx.executable = "g++";
    REQUIRE_FALSE(modules::supportsModuleFileDeps(tc));

    tc.compiler.cxx.executable = "cl.exe";
    REQUIRE_FALSE(modules::supportsModuleFileDeps(tc));

    tc.compiler.cxx.executable = "clang++";
    tc.compiler.cxx.command = "{cxx} {cxxflags} -c {source} -o {object}";
    REQUIRE_FALSE(modules::supportsModuleFileDeps(tc));
}

TEST_CASE("Pure-importer package scans when external modules are provided", "[modules]") {
    namespace fs = std::filesystem;

    class MockScanExecutor : public catalyst::IProcessExecutor {
    public:
        int scan_calls = 0;

        std::expected<std::future<int>, std::string>
        processExec(std::vector<std::string> &&,
                    std::optional<std::string> = std::nullopt,
                    std::optional<std::unordered_map<std::string, std::string>> = std::nullopt,
                    bool = false) override {
            std::promise<int> p;
            p.set_value(0);
            return p.get_future();
        }

        std::expected<std::string, std::string>
        processExecStdout(const std::vector<std::string> &args,
                          const std::optional<std::string> & = std::nullopt,
                          const std::optional<std::unordered_map<std::string, std::string>> & = std::nullopt) override {
            if (!args.empty() && args[0] == "clang-scan-deps") {
                ++scan_calls;
                return R"json({
                  "rules": [
                    {
                      "primary-output": "obj/invtool.o",
                      "requires": [{ "logical-name": "inventory" }]
                    }
                  ],
                  "version": 1
                })json";
            }
            return "";
        }
    };

    auto mock = std::make_shared<MockScanExecutor>();
    catalyst::setProcessExecutor(mock);

    catalyst::toolchain::ToolchainDef tc;
    tc.compiler.cxx.executable = "clang++";
    const std::unordered_set<fs::path> sources = {fs::current_path() / "src" / "invtool.cpp"};

    SECTION("Without external modules or .cppm sources, scanner is skipped") {
        auto res = modules::scanModules(sources, tc, "-std=c++20", {});
        REQUIRE(res.has_value());
        REQUIRE(mock->scan_calls == 0);
        REQUIRE(res->tu_modules.empty());
    }

    SECTION("With external modules, pure-importer .cpp is scanned and validated") {
        modules::ExternalModuleMap external;
        external["inventory"] = {
            .name = "inventory", .bmi_path = "/abs/ledger/build/common/obj/inventory.pcm", .required = {}};

        auto res = modules::scanModules(sources, tc, "-std=c++20", external);
        REQUIRE(res.has_value());
        REQUIRE(mock->scan_calls == 1);
        REQUIRE(res->tu_modules.size() == 1);
        REQUIRE(res->tu_modules.begin()->second.required == std::vector<std::string>{"inventory"});
    }

    catalyst::setProcessExecutor(std::make_shared<catalyst::ProcessExecutor>());
}
