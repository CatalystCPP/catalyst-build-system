# catalyst fmt

```
Format project source files.


catalyst fmt [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -p,     --profiles TEXT [[common]]  ... 
                              Profile composition whose source and include directories are
                              formatted.
          --check [0]         Check whether files are properly formatted without modifying
                              them; exits non-zero if formatting changes are needed.
```

## Details

Recursively formats all C/C++ source, header, and C++20 module interface files (including `.cppm` and all extensions
configured in [`toolchain.extensions.module_interfaces`](../concepts/toolchains.md#toolchainextensions)) in both the
source and include directories, honoring [`.catalystignore`](../concepts/catalystignore.md) patterns.

- **Formatter:** Taken from `manifest.tooling.FMT` (default `clang-format`). `clang-format` searches the project root and parent directories for a `.clang-format` style file.
- **Check mode (`--check`):** Verifies formatting without rewriting files and exits non-zero if any file would be modified — suitable for CI checks.
- **Workspaces:** When invoked from a [workspace](../concepts/workspaces.md) root, `catalyst fmt` formats (or checks) all workspace members.

## Examples

```bash
# Format files for the default common profile
catalyst fmt

# Verify formatting in CI without modifying files
catalyst fmt --check

# Format files for a specific profile composition
catalyst fmt --profiles test
```
