# catalyst tidy

```
Run linting on source code.


catalyst tidy [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -p,     --profiles TEXT [[common]]  ... 
                              The profile composition to lint
          --fix               Automatically fix lint warnings
```

## Details

Runs the linter configured in `manifest.tooling.LINTER` (such as `clang-tidy`) across all source files in the active profile composition to identify potential bugs, stylistic issues, and performance improvements. Pass `--fix` to apply suggested fixes in place.

## Examples

```bash
# Lint the default common profile
catalyst tidy

# Lint a specific profile and apply automatic fixes
catalyst tidy --profiles debug --fix
```
