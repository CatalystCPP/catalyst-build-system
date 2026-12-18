# catalyst install

```
Install the build artifacts


catalyst install [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -p,     --profiles TEXT [[common]]  ... 
                              the profiles to compose in the build artifact
  -s,     --source TEXT [/home/som/Projects/catalyst/catalyst]  
                              the source of the path to build
  -t,     --target TEXT REQUIRED 
                              the path to install to
```

## Details

The `install` command copies the built artifacts (executables, libraries) and public headers to a specified installation directory. It organizes them into standard subdirectories (`bin/`, `lib/`, `include/`) within the target path.

- You must run `catalyst build` before running `catalyst install`; `install` exits with an error if the primary build artifact is missing.
- For `BINARY` targets, `include/` is not copied. For library targets, `include/` is created only when headers are present.
- On Linux, build-tree `RPATH`/`RUNPATH` entries pointing into the project, workspace, or local dependency build directories are stripped from installed ELF artifacts (via `patchelf`, when available). If an installed binary or shared library links against local `SHAREDLIB` dependencies, those shared libraries are copied into `<target>/lib` and the installed artifact's `RUNPATH` is updated to `$ORIGIN/../lib` (or `$ORIGIN` for shared libraries).

## Examples

**Install to a local `dist` folder:**
```bash
catalyst install --target ./dist
```

**Install a debug build:**
```bash
catalyst install --target ./dist --profiles debug
```

**Install from a specific source directory:**
```bash
catalyst install --source ./my-project --target /opt/my-project
```
