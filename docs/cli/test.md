# catalyst test

```
Run the test executable.


catalyst test [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -p,     --profiles TEXT [[common,test]]  ... 
                              Profile composition to test.
  -f,     --features TEXT [{}]  ... 
                              Feature overrides forwarded to the automatic build.
  -P,     --params TEXT ...   Params to pass to the test executable.
  -r,     --rebuild [0]       Force rebuild before testing.
          --no-build [0]      Skip building before testing.
```

## Build Behavior

`catalyst test` builds the composed test profile automatically (incrementally) before running the test executable:

- Default (`catalyst test`): runs an incremental build for the test profile composition, then executes the test binary.
- `-f` / `--features`: forwards feature flag overrides (e.g., `-f logging`, `-f no-json_output`, `-f log_level=debug`) to the automatic build before running tests.
- `--no-build`: skips the build step and runs the already-built test executable directly.
- `-r` / `--rebuild`: forces a full rebuild (regenerating build files) before running tests.

## Setting Up a `test` Profile

Catalyst does not bundle a specific test framework — a test target is a normal `BINARY` profile (by convention named `test`) that compiles your tests and links your project code.

### Binary Project

For a `BINARY` project, keep `manifest.type: BINARY`, append your `tests` directory to `manifest.dirs.source`, and exclude your application's `main.cpp` under the `test` profile using [`.catalystignore`](../concepts/catalystignore.md) so the test runner supplies `main()`.

```yaml title="catalyst.yaml"
manifest:
  name: my_app
  type: BINARY
  dirs:
    include: [include]
    source: [src]
```

```yaml title="catalyst_test.yaml"
manifest:
  dirs:
    source: [tests]
dependencies:
  - name: doctest
    source: vcpkg
    triplet: x64-linux
```

```yaml title="src/.catalystignore"
test:
  - 'main\.cpp'
```

### Library Project (`STATICLIB` / `SHAREDLIB`)

For a library project, override `manifest.type` to `BINARY` in `catalyst_test.yaml` and append `tests` to `manifest.dirs.source`. Because `dirs.source` accumulates across composed profiles, Catalyst compiles the library sources and the test sources together into a runnable test executable.

```yaml title="catalyst.yaml"
manifest:
  name: my_lib
  type: STATICLIB
  dirs:
    include: [include]
    source: [src]
```

```yaml title="catalyst_test.yaml"
manifest:
  type: BINARY
  dirs:
    source: [tests]
```

!!! warning "Avoid renaming `manifest.name` in `test` when using feature flags"

    Feature flag macros use the prefix `FF_<name>__<flag>`, derived from `manifest.name` (see [Preprocessor Variables & Features](../concepts/preprocessor.md#feature-flags)). Overriding `manifest.name` in `catalyst_test.yaml` (e.g., to `my_app_tests`) changes the generated macro prefix, which can cause `#if FF_my_app__<flag>` checks in your sources or tests to evaluate as undefined/false. Because composed profiles already build into separate directories (`build/common-test/`), keeping the original `manifest.name` does not overwrite your normal build output.

## Workspaces

When run from a [workspace](../concepts/workspaces.md) root, `catalyst test` runs tests for every workspace member that defines a `test` profile and skips members that do not define one.

## Examples

```bash
catalyst test
catalyst test --no-build
catalyst test -r
catalyst test --params "--gtest_filter=MyTest.*"
catalyst test -- '[toolchain]'
catalyst test -- --gtest_filter=MyTest.*
```

Arguments after `--` are forwarded to the test executable exactly as received
from the shell. Use this form for Catch2 tag expressions, test-runner options,
or any argument that Catalyst must not interpret.
