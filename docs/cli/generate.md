# catalyst generate

```
Generate a build file.


catalyst generate [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -p,     --profiles TEXT [[common]]  ... 
                              Profile composition to generate.
  -f,     --features TEXT ... Features to enable.
  -b,     --backend TEXT      Backend to use for generation (ninja, gmake, cob).
```

## Examples

```bash
# Generate build files for the default common profile
catalyst generate

# Generate Ninja build files for the debug profile
catalyst generate --profiles debug --backend ninja

# Generate with feature flag overrides
catalyst generate --features logging
```
