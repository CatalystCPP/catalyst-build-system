# catalyst bench

```
Execute all benchmarks of a local package.


catalyst bench [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -f,     --features TEXT [{}]  ... 
                              Feature overrides forwarded to the automatic build.
  -P,     --params TEXT ...   Params to pass to the bench executable.
  -r,     --rebuild [0]       Force rebuild before benchmarking.
          --no-build [0]      Skip building before benchmarking.
```

## Build Behavior

`catalyst bench` builds the `common` + `bench` profile composition automatically (incrementally) before running the benchmark executable:

- Default (`catalyst bench`): runs an incremental build for the benchmark profile, then executes the benchmark binary.
- `-f` / `--features`: forwards feature flag overrides (e.g., `-f logging`, `-f log_level=info`) to the automatic build before running benchmarks.
- `--no-build`: skips the build step and runs the already-built benchmark executable directly.
- `-r` / `--rebuild`: forces a full rebuild (regenerating build files) before running benchmarks.

When run from a [workspace](../concepts/workspaces.md) root, `catalyst bench` runs benchmarks for every workspace member that defines a `bench` profile and skips members that do not define one.

## Examples

```bash
catalyst bench
catalyst bench --no-build
catalyst bench -r
catalyst bench -- --benchmark_filter=fast.*
```

Arguments after `--` are forwarded to the benchmark executable exactly as
received from the shell. Use this form for benchmark-runner options or any
argument that Catalyst must not interpret.
