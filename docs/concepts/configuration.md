# Configuration

Catalyst projects are configured using YAML files. The primary configuration file
is `catalyst.yaml`, which defines the `common` profile. Additional profiles can be defined
in `catalyst_<profile>.yaml` files.

## Schema Overview

A Catalyst profile configuration consists of several top-level sections:

```yaml
meta:           # Catalyst-specific metadata
manifest:       # Project identity and structure
dependencies:   # External packages
features:       # Feature flags
hooks:          # Lifecycle scripts
```

---

## `meta`

Defines constraints for the Catalyst tool itself.

| Field | Type | Default | Description |
|---|---|---|---|
| `min_ver` | String | `0.0.1` | Minimum Catalyst version required to build the project. `catalyst init` writes the running Catalyst version. Across composed profiles, the highest `min_ver` wins. |
| `generator` | String | `cob` | The generator to use. Supported: `cob` (default/recommended), `ninja`, `gmake` (or `make`). |

---

## `manifest`
Defines the project's identity, build settings, and directory structure.

| Field | Type | Default | Description |
|---|---|---|---|
| `name` | String | `name` (built-in); `catalyst init` uses the current directory name | Project name. Must be unique in a workspace. |
| `type` | String | `BINARY` | Artifact type: `BINARY`, `STATICLIB`, `SHAREDLIB`, `INTERFACE`. |
| `version` | String | `0.0.1` | Project version string. |
| `description`| String | `""` (`catalyst init` writes a placeholder) | Human-readable description. |
| `author` | String | `""` | Project author. Used by the `pack` subcommand. |
| `maintainer` | String | `""` | Project maintainer. Used by the `pack` subcommand. |
| `vendor` | String | `"Catalyst"` | Project vendor. Used by the `pack` subcommand. |
| `license_file` | String | `""` | Path to the license file. Used by the `pack` subcommand. |
| `readme_file` | String | `""` | Path to the readme file. Used by the `pack` subcommand. |
| `provides` | String | - | Output artifact name pattern (e.g., `*.so`). |
| `tooling` | Object | - | Formatter/linter, compiler launchers, and doc settings. |
| `toolchain` | Path | - | Path to a [toolchain](toolchains.md) YAML file. |
| `dirs` | Object | - | Source, include, and build directory configuration. |


!!! note
    Fields like `author`, `maintainer`, `vendor`, `license_file`, and `readme_file` are currently only used by `catalyst pack` to generate package metadata.

### `manifest.tooling`

| Field | Default | Description |
|---|---|---|
| `FMT` | `clang-format` | Formatter invoked by `catalyst fmt`. |
| `LINTER` | `clang-tidy` | Linter invoked by `catalyst tidy`. |
| `doc` | `engine: doxygen`, `config: Doxyfile`, `out_dir: docs/` | Settings for `catalyst doc`: `engine`, `config`, and `out_dir`. |
| `CC_LAUNCHER` | `""` | C compiler launcher (e.g., `ccache`), prepended to the toolchain's C compiler. |
| `CXX_LAUNCHER` | `""` | C++ compiler launcher (e.g., `ccache`), prepended to the toolchain's C++ compiler. |

!!! note

    `FMT` and `LINTER` name the executables used by the `fmt` and `tidy`
    subcommands; they do not affect builds. The launchers prepend to the toolchain's
    compiler executables (e.g., `ccache clang++`). `manifest.tooling.doc` (`engine`,
    `config`, `out_dir`) configures the `doc` subcommand.

??? warning "Removed in 1.7.0"
    `CC`, `CXX`, `CCFLAGS`, `CXXFLAGS`, and `LDFLAGS` were removed from `manifest.tooling`.

    Define compilers, compiler flags, and linker flags in a
    [toolchain](toolchains.md) file instead.

    The replacements are:

    1. `CC` -> `compiler.c.executable`
    2. `CXX` -> `compiler.cxx.executable`
    3. `CCFLAGS` -> `compiler.c.flags`
    4. `CXXFLAGS` -> `compiler.cxx.flags`
    5. `LDFLAGS` -> `linker.flags`

    Setting any of these keys is now an error.

    To share flags or a base toolchain
    configuration across profiles, use [Toolchain Inheritance](toolchains.md#toolchain-inheritance-extends).

### `manifest.dirs`

| Field | Default | Description |
|---|---|---|
| `include` | `[]` (`catalyst init` writes `[include]`) | List of include directories. Accumulates across composed profiles. |
| `source` | `[]` (`catalyst init` writes `[src]`) | List of source directories. Accumulates across composed profiles. |
| `build` | `build` | Output directory. |

!!! note

    `dirs.source` is recursive. Use a [`.catalystignore`](catalystignore.md) to exclude files.

### `manifest.toolchain`

A path to a toolchain file. See [Toolchains](toolchains.md) for the schema.

---

## `dependencies`

A list of dependencies. See [Dependencies](dependencies.md) for detailed schema.

```yaml
dependencies:
    - name: fmt
      source: git
      url: https://github.com/fmtlib/fmt.git
      version: 8.1.1
```

---

## `features`

Defines feature flags that can be toggled via profiles or CLI.
Flags may be **boolean** (on/off) or **valued** (`enum`, `int`, or `string`); enabling or setting a
flag defines a preprocessor macro. Boolean flags can optionally list source files that will be
compiled if and only if the flag is enabled.

```yaml
features:
  logging: true
  predictive_execution:
    default: true
    files: ["src/predictive_execution.cpp"]
  log_level:
    type: enum
    values: [off, error, info, debug]
    default: error
```

See [Preprocessor & Features](preprocessor.md) for details, including valued flags and the emitted macros.

---

## `hooks`

Defines scripts to run at specific build lifecycle stages.

```yaml
hooks:
  pre-build:
    - command: "echo 'Starting build...'"
```

See [Hooks](hooks.md) for the full list of available hooks.

---

## Centralized Configuration

For projects with several profiles, keeping separate `catalyst_*.yaml` files can clutter
the project root. You can combine all profiles into a single `CATALYST.yaml` file instead,
keyed by profile name:

```yaml
common:
  # Same schema as catalyst.yaml
debug:
  # Same schema as catalyst_debug.yaml
release:
  # Same schema as catalyst_release.yaml
test:
  # Same schema as catalyst_test.yaml
```

!!! tip "Editor autocompletion & validation"
    Add the JSON Schema comment at the top of `CATALYST.yaml` (or `catalyst.yaml`) to enable validation and completion in editors with `yaml-language-server`:

    ```yaml
    # yaml-language-server: $schema=https://raw.githubusercontent.com/CatalystCPP/catalyst-build-system/refs/heads/master/catalyst.schema.json
    ```
