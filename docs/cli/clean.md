# catalyst clean

```
Clean artifacts.


catalyst clean [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -p,     --profiles TEXT [[common]]  ... 
                              Profile composition to clean.
  -i,     --intermediates     Clean intermediate files only.
          --all-profiles [0]  Clean all composed profile build directories.
```

## Details

- `-i` / `--intermediates` removes intermediate object files only; it is supported only by the `cob` and `ninja` backends (with `gmake` it fails with an error).
- `--all-profiles` cleans every composed profile build directory under `manifest.dirs.build` (for example, `common`, `common-debug`, `common-test`) instead of only the selected profile composition.
- **Workspaces:** When invoked from a [workspace](../concepts/workspaces.md) root, `catalyst clean` cleans all workspace members.

## Examples

```bash
# Clean the default common build directory
catalyst clean

# Clean a specific profile composition
catalyst clean --profiles debug

# Clean all composed profile build directories
catalyst clean --all-profiles

# Remove intermediate object files only (cob and ninja backends)
catalyst clean --intermediates
```
