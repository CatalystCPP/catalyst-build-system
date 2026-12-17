#include <algorithm>
#include <cctype>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "catalyst/process_exec.hpp"
#include "catalyst/subcommands/generate.hpp"
#include "catalyst/utils/log/log.hpp"
#include "catalyst/utils/result.hpp"
#include "catalyst/utils/yaml/ryml_utils.hpp"

namespace fs = std::filesystem;

namespace {

bool isCxxSource(const fs::path &src, const catalyst::toolchain::ToolchainDef &tc) {
    const std::string ext = src.extension().string();
    return std::ranges::contains(tc.extensions.cpp_sources, ext) || std::ranges::contains(tc.extensions.c_sources, ext)
           || catalyst::generate::modules::isInterfaceExtension(src, tc);
}

// Whitespace-split a flags string into argv elements for the scanner
// invocation. Quoting inside flags is not interpreted; the scan only needs
// include dirs / -std / defines to resolve imports.
std::vector<std::string> splitFlags(std::string_view flags) {
    std::vector<std::string> args;
    size_t pos = 0;
    while (pos < flags.size()) {
        size_t start = flags.find_first_not_of(" \t", pos);
        if (start == std::string_view::npos)
            break;
        size_t end = flags.find_first_of(" \t", start);
        if (end == std::string_view::npos)
            end = flags.size();
        args.emplace_back(flags.substr(start, end - start));
        pos = end;
    }
    return args;
}

std::string yamlQuote(std::string_view value) {
    std::string quoted;
    quoted.reserve(value.size() + 2);
    quoted.push_back('"');
    for (char c : value) {
        switch (c) {
            case '"':
                quoted += "\\\"";
                break;
            case '\\':
                quoted += "\\\\";
                break;
            case '\n':
                quoted += "\\n";
                break;
            case '\r':
                quoted += "\\r";
                break;
            case '\t':
                quoted += "\\t";
                break;
            default:
                quoted.push_back(c);
                break;
        }
    }
    quoted.push_back('"');
    return quoted;
}

} // namespace

namespace catalyst::generate::modules {

bool isInterfaceExtension(const fs::path &src, const catalyst::toolchain::ToolchainDef &tc) {
    const std::string ext = src.extension().string();
    return std::ranges::contains(tc.extensions.module_interfaces, ext);
}

bool needsExplicitModuleType(const fs::path &src, const catalyst::toolchain::ToolchainDef &tc) {
    const std::string ext = src.extension().string();
    return !std::ranges::contains(tc.extensions.clang_modules, ext);
}

std::string bmiPath(std::string_view module_name, const catalyst::toolchain::ToolchainDef &tc) {
    // Partition names contain ':', which is unfriendly to build files; map it
    // to '-' (module names themselves cannot contain '-').
    std::string name{module_name};
    std::ranges::replace(name, ':', '-');
    std::string ext = tc.extensions.bmi.empty() ? ".pcm" : tc.extensions.bmi;
    return (fs::path{"obj"} / (name + ext)).string();
}

Result<ModuleInfo> parseP1689(std::string_view json) {
    namespace yaml = catalyst::utils::yaml;
    auto tree = yaml::parseYaml(json, "<clang-scan-deps p1689>"); // rapidyaml parses JSON
    if (!tree) {
        return std::unexpected(std::format("Failed to parse P1689 output: {}", tree.error()));
    }

    ModuleInfo info;
    ryml::ConstNodeRef rules = yaml::child(tree->crootref(), "rules");
    if (!rules.readable() || !rules.is_seq()) {
        return info; // no rules -> TU touches no modules
    }
    for (ryml::ConstNodeRef rule : rules.children()) {
        if (ryml::ConstNodeRef provides = yaml::child(rule, "provides"); provides.readable() && provides.is_seq()) {
            for (ryml::ConstNodeRef p : provides.children()) {
                if (auto name = yaml::asString(yaml::child(p, "logical-name"))) {
                    if (!info.provides.empty() && info.provides != *name) {
                        return std::unexpected(
                            std::format("TU provides multiple modules ('{}' and '{}')", info.provides, *name));
                    }
                    info.provides = *name;
                }
            }
        }
        if (ryml::ConstNodeRef requires_node = yaml::child(rule, "requires");
            requires_node.readable() && requires_node.is_seq()) {
            for (ryml::ConstNodeRef r : requires_node.children()) {
                if (auto name = yaml::asString(yaml::child(r, "logical-name"))) {
                    if (std::ranges::find(info.required, *name) == info.required.end()) {
                        info.required.push_back(*name);
                    }
                }
            }
        }
    }
    return info;
}

Result<ScanResult> scanModules(const std::unordered_set<fs::path> &source_set,
                               const catalyst::toolchain::ToolchainDef &tc,
                               std::string_view cxxflags,
                               const ExternalModuleMap &external_modules) {
    ScanResult scan;

    // Modules only enter a project through an interface unit or an external
    // dependency providing modules; without either, there is nothing to resolve,
    // and we avoid requiring clang-scan-deps.
    if (external_modules.empty()
        && std::ranges::none_of(source_set, [&tc](const fs::path &src) { return isInterfaceExtension(src, tc); })) {
        return scan;
    }

    catalyst::logger.debug(
        "Module interface unit(s) or module-providing dependencies found; running P1689 dependency scan.");
    const std::vector<std::string> flag_args = splitFlags(cxxflags);
    const fs::path current_dir = fs::current_path();

    for (const auto &src : source_set) {
        if (!isCxxSource(src, tc))
            continue;

        std::vector<std::string> cmd = {"clang-scan-deps", "-format=p1689", "--", tc.compiler.cxx.executable};
        cmd.insert(cmd.end(), flag_args.begin(), flag_args.end());
        if (isInterfaceExtension(src, tc) && needsExplicitModuleType(src, tc)) {
            cmd.emplace_back("-x");
            cmd.emplace_back("c++-module");
        }
        cmd.emplace_back("-c");
        cmd.emplace_back(src.string());
        cmd.emplace_back("-o");
        cmd.emplace_back((fs::path{"obj"} / src.filename().replace_extension(tc.extensions.object)).string());

        auto output = catalyst::processExecStdout(cmd);
        if (!output) {
            return std::unexpected(
                std::format("Module dependency scan failed for {} (is clang-scan-deps installed?): {}",
                            src.string(),
                            output.error()));
        }
        auto info = parseP1689(*output);
        if (!info) {
            return std::unexpected(std::format("{} while scanning {}", info.error(), src.string()));
        }
        if (info->provides.empty() && info->required.empty())
            continue;

        if (!info->provides.empty()) {
            auto [it, inserted] = scan.providers.emplace(info->provides, src);
            if (!inserted) {
                return std::unexpected(std::format(
                    "Module '{}' is provided by both {} and {}", info->provides, it->second.string(), src.string()));
            }
            catalyst::logger.debug("{} provides module '{}'", src.string(), info->provides);
        }
        scan.tu_modules.emplace(src, std::move(*info));
    }

    // Every required module must have a provider in the local source set or
    // in a local Catalyst dependency's exported modules.
    for (const auto &[src, info] : scan.tu_modules) {
        for (const auto &req : info.required) {
            if (!scan.providers.contains(req) && !external_modules.contains(req)) {
                return std::unexpected(
                    std::format("{} imports module '{}', but no source or local dependency provides it",
                                fs::relative(src, current_dir).string(),
                                req));
            }
        }
    }

    return scan;
}

Result<std::vector<std::string>> transitiveModuleClosure(const ScanResult &scan,
                                                         const ExternalModuleMap &external_modules,
                                                         const std::vector<std::string> &direct_required) {
    enum class VisitState : std::uint8_t { Unvisited, Visiting, Visited };
    std::unordered_map<std::string, VisitState> states;
    std::vector<std::string> ordered;

    std::function<Result<void>(const std::string &)> visit = [&](const std::string &mod_name) -> Result<void> {
        const VisitState state = states[mod_name];
        if (state == VisitState::Visited) {
            return {};
        }
        if (state == VisitState::Visiting) {
            return std::unexpected(std::format("Circular module dependency detected involving '{}'", mod_name));
        }

        std::vector<std::string> deps;
        if (auto local_it = scan.providers.find(mod_name); local_it != scan.providers.end()) {
            if (auto tu_it = scan.tu_modules.find(local_it->second); tu_it != scan.tu_modules.end()) {
                deps = tu_it->second.required;
            }
        } else if (auto ext_it = external_modules.find(mod_name); ext_it != external_modules.end()) {
            deps = ext_it->second.required;
        } else {
            return std::unexpected(std::format("No provider for module '{}'", mod_name));
        }

        states[mod_name] = VisitState::Visiting;
        std::ranges::sort(deps);
        for (const std::string &dep : deps) {
            if (auto res = visit(dep); !res) {
                return res;
            }
        }
        states[mod_name] = VisitState::Visited;
        ordered.push_back(mod_name);
        return {};
    };

    std::vector<std::string> sorted_direct = direct_required;
    std::ranges::sort(sorted_direct);
    for (const std::string &req : sorted_direct) {
        if (auto res = visit(req); !res) {
            return std::unexpected(res.error());
        }
    }

    return ordered;
}

std::string serializeModuleManifest(const ScanResult &scan,
                                    const fs::path &build_dir,
                                    const catalyst::toolchain::ToolchainDef &tc) {
    std::vector<std::string> names;
    names.reserve(scan.providers.size());
    for (const auto &[name, _] : scan.providers) {
        names.push_back(name);
    }
    std::ranges::sort(names);

    std::ostringstream out;
    out << "modules:";
    if (names.empty()) {
        out << " []\n";
        return out.str();
    }
    out << '\n';
    for (const std::string &name : names) {
        const fs::path &src = scan.providers.at(name);
        const std::string abs_bmi = fs::absolute(build_dir / bmiPath(name, tc)).string();
        out << "  - name: " << yamlQuote(name) << '\n';
        out << "    bmi: " << yamlQuote(abs_bmi) << '\n';
        std::vector<std::string> reqs;
        if (auto it = scan.tu_modules.find(src); it != scan.tu_modules.end()) {
            reqs = it->second.required;
        }
        std::ranges::sort(reqs);
        if (reqs.empty()) {
            out << "    requires: []\n";
        } else {
            out << "    requires:\n";
            for (const std::string &req : reqs) {
                out << "      - " << yamlQuote(req) << '\n';
            }
        }
    }
    return out.str();
}

Result<ExternalModuleMap> parseModuleManifest(std::string_view yaml_content) {
    namespace yaml = catalyst::utils::yaml;
    auto tree = yaml::parseYaml(yaml_content, "<catalyst_modules>");
    if (!tree) {
        return std::unexpected(std::format("Failed to parse module manifest: {}", tree.error()));
    }

    ExternalModuleMap result;
    ryml::ConstNodeRef modules_node = yaml::child(tree->crootref(), "modules");
    if (!modules_node.readable() || !modules_node.is_seq()) {
        return result;
    }

    for (ryml::ConstNodeRef entry : modules_node.children()) {
        auto name = yaml::asString(yaml::child(entry, "name"));
        auto bmi = yaml::asString(yaml::child(entry, "bmi"));
        if (!name || !bmi || name->empty() || bmi->empty()) {
            return std::unexpected("Module manifest entry is missing 'name' or 'bmi'");
        }
        ExternalModule mod;
        mod.name = *name;
        mod.bmi_path = *bmi;
        if (auto reqs = yaml::asStringVector(yaml::child(entry, "requires"))) {
            mod.required = std::move(*reqs);
        }
        result.emplace(mod.name, std::move(mod));
    }
    return result;
}

bool supportsModuleFileDeps(const catalyst::toolchain::ToolchainDef &tc) {
    const bool has_depfile = tc.compiler.cxx.command.contains("{object}.d") || tc.compiler.cxx.command.contains("-MMD")
                             || tc.compiler.cxx.command.contains("-MD");
    if (!has_depfile) {
        return false;
    }

    std::string exe = fs::path(tc.compiler.cxx.executable).filename().string();
    std::ranges::transform(exe, exe.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (exe.contains("clang")) {
        return true;
    }
    if (exe == "cl" || exe == "cl.exe" || exe == "g++" || exe == "gcc" || exe.starts_with("g++-")
        || exe.starts_with("gcc-") || exe.ends_with("-g++") || exe.ends_with("-gcc")) {
        return false;
    }
    return true;
}

std::string yamlQuote(std::string_view value) {
    std::string quoted;
    quoted.reserve(value.size() + 2);
    quoted.push_back('"');
    for (char c : value) {
        switch (c) {
            case '"':
                quoted += "\\\"";
                break;
            case '\\':
                quoted += "\\\\";
                break;
            case '\n':
                quoted += "\\n";
                break;
            case '\r':
                quoted += "\\r";
                break;
            case '\t':
                quoted += "\\t";
                break;
            default:
                quoted.push_back(c);
                break;
        }
    }
    quoted.push_back('"');
    return quoted;
}

} // namespace catalyst::generate::modules
