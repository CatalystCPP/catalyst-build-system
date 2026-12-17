# C++20 Modules

Catalyst supports C++20 **named modules** with zero configuration. This allows
you to drop a module interface unit next to your other sources, `import` it
wherever you like, and let `catalyst generate` figure the rest out.

There is nothing to declare in `catalyst.yaml` (or a centralized [`CATALYST.yaml`](profiles.md#centralized-definition)) as the import graph is discovered automatically at generate time.

!!! warning "MVP scope"

    Module support is currently **Clang-only** and covers **named modules**.
    `import std;`, header units (`import <vector>;`), GCC, and MSVC are not
    supported yet.

## Quick Start

```
src/
  foo.cppm    # export module foo;
  main.cpp    # import foo;
```

```cpp title="src/foo.cppm"
export module foo;
export int the_answer() { return 42; }
```

```cpp title="src/main.cpp"
import foo;
#include <cstdio>
int main() { std::printf("%d\n", the_answer()); }
```

```bash
catalyst generate -b ninja
ninja -C build/common -f build.ninja
```

## Requirements

- A **Clang** toolchain, with `-std=c++20` (or later) in the toolchain's
  `compiler.cxx.flags`. Catalyst does not inject the standard flag.
- **`clang-scan-deps`** on `PATH` (only required if your source set actually
  contains a module interface unit). Projects without modules never invoke the
  scanner, and their generated build files are unchanged.

## Recognized Extensions

Module interface units are discovered by extension:

| Extension | Notes |
|---|---|
| `.cppm`, `.cxxm` | Recognized natively by Clang. |
| `.ixx`, `.mpp` | Catalyst adds `-x c++-module` to the compile automatically. |
| `.cpp` (etc.) | A regular source file containing `export module M;` also works since the scan detects it and Catalyst adds `-x c++-module`. |


## How It Works

At `generate` time, when at least one interface unit is present, Catalyst runs
Clang's P1689 dependency scanner (`clang-scan-deps -format=p1689`) over every
C++ translation unit, using the exact compile flags that TU will be built with
(include dirs, defines, and `-std` all affect how imports resolve). From the
scan it learns which module each TU *provides* and which modules it *requires*,
then emits build edges where:

- an interface unit providing module `M` compiles with
  `-fmodule-output=obj/M.pcm`, producing its BMI as a side effect of the normal
  object compile (for a partition `M:P`, the BMI filename replaces `:` with `-`,
  e.g. `obj/M-P.pcm`);
- a TU importing `M` compiles with `-fmodule-file=` mappings for `M` and its
  **transitive** module dependencies, and gains dependency edges on their
  **object files**, which guarantees correct build ordering and staleness
  propagation through the import graph;
- an interface unit that itself imports other modules gets both treatments.

BMIs live at `obj/<module>.pcm` inside the build directory and are located
explicitly by name — never through a search path — so the mapping is
deterministic.

Import errors are caught at generate time with the file and module named:

```
[ERROR] src/main.cpp imports module 'ghost', but no source in the set provides it
        (external/prebuilt modules are not supported yet)
```

Two sources exporting the same module name is likewise a hard error.

## Partitions, Implementation Units, and Transitive Imports

### Module Partitions (`foo:bar`)

Module partitions — both interface partitions (`export module foo:bar;`) and
internal partitions (`module foo:internal;`) — are discovered automatically by
`clang-scan-deps`:

```cpp title="src/foo_math.cppm"
export module foo:math;
export int add(int a, int b) { return a + b; }
```

```cpp title="src/foo.cppm"
export module foo;
export import :math;
```

Catalyst emits the partition BMI as `obj/foo-math.pcm` and wires the primary
module interface (`foo.cppm`) and all downstream importers to both `foo` and
`foo:math` automatically.

### Separate Module Implementation Units

Module implementation units (`module foo;` in a `.cpp` file, without `export`)
are supported alongside interface units:

```cpp title="src/foo_impl.cpp"
module foo;

int helper_impl() { return 42; }
```

The scanner identifies the implicit dependency on the primary module interface
`foo` (and any partitions or other modules it imports), so the implementation
unit receives the required `-fmodule-file=` flags without producing a new BMI.

### Transitive Imports

If `main.cpp` imports `b` and `b.cppm` imports `c`, Clang requires access to
`c`'s BMI when compiling `main.cpp` even though `main.cpp` does not directly
import `c`. Catalyst computes the transitive closure of the module import graph
and emits `-fmodule-file=` arguments for every transitively required module
(including partitions) automatically.

## Cross-Package Local Module Dependencies

When a package depends on a `local` Catalyst dependency (or a sibling
[workspace](workspaces.md) member) that exports C++20 modules, Catalyst
propagates the dependency's exported module BMIs to the consumer automatically:

```yaml title="app/catalyst.yaml"
dependencies:
  - name: my_mod_lib
    source: local
    path: ../my_mod_lib   # optional inside a workspace
```

The consumer can `import` modules provided by `my_mod_lib` directly without
manual `-fprebuilt-module-path` flags. Both the library and consumer must use a
compatible Clang version and C++ standard flag (see [Tooling Caveats](#tooling-caveats)).

## Installing and Distributing Module Libraries

Because compiled BMIs (`.pcm` files) are tightly coupled to the exact compiler
major version, C++ standard, and preprocessor defines used to build them,
BMIs are **not portable** and are not installed for external consumption.

To distribute a C++20 module library with [`catalyst install`](../cli/install.md)
or [`catalyst pack`](../cli/pack.md):

1. Place your public module interface units (e.g., `.cppm`) under `include/`
   (for example, `include/my_lib/foo.cppm`) and list `include` in both
   `manifest.dirs.include` and `manifest.dirs.source`.
2. `catalyst install` copies everything under `manifest.dirs.include` into the
   target's `include/` directory alongside any traditional headers, shipping the
   compiled library archive in `lib/` and the `.cppm` interfaces in `include/`.
3. External consumers compile the shipped `.cppm` interface units with their own
   toolchain and flags and link against the installed library.

## Rebuild Semantics

!!! tip

    Changing an `import` alters the build graph and requires a regenerate
    (`catalyst build -r`). Unlike adding, removing or renaming a source file,
    which is detected automatically, import edits are not part of the
    generation state. Editing a file *without* changing its imports needs no
    regenerate.

Staleness propagates in the import direction only: touching an interface unit
rebuilds it and everything that (transitively) imports it, in topological
order; touching a pure importer rebuilds only that file. Propagation is
timestamp-based through object files — there is no content-based cutoff, so a
comment-only edit to an interface still rebuilds its importers.

## Tooling Caveats

!!! warning "BMIs are version-locked"

    A `.pcm` file can only be read by tooling from the **same LLVM major
    version** as the compiler that produced it. If `clang-tidy` or `clangd`
    reports something like *"module file 'obj/foo.pcm' uses an older format
    that is no longer supported"*, your analysis tool and your compiler are
    different Clang versions — a common trap with editor-bundled binaries
    (VS Code's cpptools and Mason ship their own LLVM). Point your editor at
    the same `clang-tidy`/`clangd` version as the toolchain's `clang++`.

The dependency scan runs one `clang-scan-deps` process per C++ TU on every
generate. On large source sets this is noticeable; scan parallelism and caching
are planned follow-ups.
