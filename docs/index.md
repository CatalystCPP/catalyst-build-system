# Catalyst: **A Modern, Declarative C++ Build System**

!!! warning inline end

    Catalyst is currently in early development. The command line interface and
    features are subject to change.

!!! note inline end

    This documentation refers to binaries built from the `master` branch of
    [CatalystCPP/catalyst-build-system](https://github.com/CatalystCPP/catalyst-build-system).

Catalyst is a declarative meta-build system for C++ focused on simplicity,
reproducibility, and developer experience.

## Key Features

- **Declarative Configuration:** Define targets, toolchains, and build settings in clean YAML files—no complex scripting required.
- **Profile Composition:** Layer and compose build configurations (e.g., `debug`, `release`, `asan`) left to right without duplicating settings.
- **Dependency Management:** Built-in support for `vcpkg`, Conan 2.x, `git` repositories, local packages, system libraries, and custom command/script resolvers—with lockfile pinning.
- **Workspaces & C++20 Modules:** Manage multi-package monorepos with `WORKSPACE.yaml` and compile named C++20 modules with zero extra configuration.
- **Lifecycle Hooks & Feature Flags:** Automate codegen and workflows with hooks, and map typed feature flags directly to preprocessor macros and conditional source sets.
- **Reproducible Builds:** Designed for determinism and isolation across machines and CI.

## Documentation

### Getting Started
- [Installation](installation.md)
- [Getting Started Guide](getting_started.md)
- [Concepts Overview](concepts/index.md)
- [Command Overview](cli/index.md)

### Core Concepts
- [Configuration](concepts/configuration.md)
- [Profiles](concepts/profiles.md)
- [Toolchains](concepts/toolchains.md)
- [Dependencies](concepts/dependencies.md)
- [Preprocessor & Features](concepts/preprocessor.md)
- [Catalystignore](concepts/catalystignore.md)
- [C++20 Modules](concepts/modules.md)
- [Hooks](concepts/hooks.md)
- [Workspaces](concepts/workspaces.md)
- [Log](concepts/log.md)
- [Environment Variables](concepts/environment-variables.md)

### CLI Reference
- [add](cli/add.md)
- [bench](cli/bench.md)
- [build](cli/build.md)
- [clean](cli/clean.md)
- [completion](cli/completion.md)
- [doc](cli/doc.md)
- [doctor](cli/doctor.md)
- [download](cli/download.md)
- [feature-ls](cli/feature_ls.md)
- [fetch](cli/fetch.md)
- [fmt](cli/fmt.md)
- [generate](cli/generate.md)
- [ide-sync](cli/ide-sync.md)
- [init](cli/init.md)
- [install](cli/install.md)
- [introspect](cli/introspect.md)
- [lock](cli/lock.md)
- [pack](cli/pack.md)
- [profile-ls](cli/profile_ls.md)
- [run](cli/run.md)
- [test](cli/test.md)
- [tidy](cli/tidy.md)

### Community & Contributing
- [Contributing Guidelines](CONTRIBUTING.md)

