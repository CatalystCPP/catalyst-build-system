# Installation

## Prerequisites

### Build Executor

Depending on your configured build backend, Catalyst uses one of the following:

- **Catalyst Orchestrated Builder (`cob`)** *(preferred)*
    - No installation required: Catalyst ships with an embedded `cob` binary that is
      automatically extracted to `~/.catalyst/bin/` (or `%USERPROFILE%\.catalyst\bin\`
      on Windows) the first time a `cob`-backed build runs. If `$HOME` / `$USERPROFILE`
      is unavailable, extraction falls back to a temporary directory.
    - To install `cob` yourself instead, see the [cob repository on GitHub](https://github.com/CatalystCPP/catalyst-orchestrated-builder).
- **`ninja`** — available on most package managers.
- **`make`** — available on most package managers.


### C++ Compiler

Out of the box, Catalyst works with any GNU-compatible compiler (`gcc`, `g++`, `clang`, and `clang++`).

Other compilers are supported via [Toolchain Definitions](concepts/toolchains.md). An example
MSVC toolchain definition is provided in the [Toolchains](concepts/toolchains.md#example) guide.

### Dependency Managers

Install only the tools needed for the dependency sources your project uses:

- **`git`** — available on most package managers.
- **`vcpkg`** — follow the [Windows](https://learn.microsoft.com/en-us/vcpkg/get_started/get-started?pivots=shell-powershell) or [UNIX](https://learn.microsoft.com/en-us/vcpkg/get_started/get-started?pivots=shell-bash) setup instructions.
- **`pkg-config`** — available on most package managers.
- **`conan` (Conan 2.x)** — used for `source: conan` dependencies. Catalyst warns if it is not installed or not on `PATH`.

### Optional Tools

Certain subcommands rely on external tools (all available on most package managers):

- **`doxygen`** (or `clang-doc` / `jocasta`) — required for `catalyst doc`.
- **`clang-format`** — required for `catalyst fmt`.
- **`clang-tidy`** — required for `catalyst tidy`.
- **`cpack`** (distributed with `cmake`) — required for `catalyst pack`.

## Installation

After installing the prerequisites you need, download and install the package for your platform from
the [latest GitHub release](https://github.com/CatalystCPP/catalyst-build-system/releases/latest).

!!! tip

    - If an install fails, please open an issue with the error message.
    - If your preferred package format is not available, please open an issue requesting it.

!!! note

    Package filenames may vary depending on the version you are installing.

### Building from Source

1.  **Clone the repository:**

    ```bash
    git clone https://github.com/CatalystCPP/catalyst-build-system.git
    cd catalyst-build-system
    ```

2.  **Build the bootstrap version using CMake:**

    The `1.0.0` tag is the last release that ships a CMake build:

    ```bash
    git checkout tags/1.0.0
    cmake -B build-bootstrap -S . -DCMAKE_BUILD_TYPE=Release
    cmake --build build-bootstrap --config Release
    ```

3.  **Build Catalyst:**

    Catalyst 2.1.0 requires `min_ver: 1.8.0`, so the bootstrap binary cannot build `master` directly. Build the `v1.8.0` tag first, then build `master` with that binary:

    ```bash
    git checkout tags/v1.8.0
    ./build-bootstrap/catalyst build
    cp build/common/catalyst build-bootstrap/catalyst-1.8.0
    git checkout master
    ./build-bootstrap/catalyst-1.8.0 build
    ```

    Alternatively, if Catalyst 1.8.0 or later is already installed, skip steps 2 and 3 and run `catalyst build` directly on `master`.

4.  **Verify the built binary:**

    The build artifact is written to `./build/common/catalyst` (each profile composition gets its own directory under `build/`):

    ```bash
    ./build/common/catalyst -v
    ```

## Verifying Installation

Run the following command to verify that Catalyst is installed and on your `PATH`:

```bash
catalyst -v # should be 2.1.0 or later
```

## Next Steps

- [Getting Started Guide](getting_started.md)
