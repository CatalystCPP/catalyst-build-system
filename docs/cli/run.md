# catalyst run

```
Run a built executable.


catalyst run [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -p,     --profiles TEXT [[common]]  ... 
                              Profile composition to run.
  -P,     --package TEXT      Workspace member package to run (when invoked in a workspace).
          --params TEXT ...   Params to pass to the executable.
```

## Details

- **Exit code passthrough:** `catalyst run` propagates the exact exit code returned by the target executable (for example, if the executable exits with code `2`, `catalyst run` exits with code `2`).
- **Workspaces:** When invoked from a [workspace](../concepts/workspaces.md) root (or another member directory), pass `-P <name>` / `--package <name>` to run a specific binary member of the workspace.

## Examples

**Run the default build:**
```bash
catalyst run
```

**Run a specific workspace member from the workspace root:**
```bash
catalyst run -P my_app -- --verbose
```

**Run the debug build with arguments:**
```bash
catalyst run --profiles debug -- --verbose --input data.txt
```

Arguments after `--` are forwarded to the built executable exactly as received
from the shell. Use this form for options or any argument that Catalyst must not
interpret.
