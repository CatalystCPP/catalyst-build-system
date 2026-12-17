# catalyst clean

```
Clean artifacts.


catalyst clean [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -p,     --profiles TEXT [[common]]  ... 
                              Profile composition to clean.
  -i,     --intermediates     Clean intermediate files only.
```

## Details
`-i/--intermediates` is supported only by the `cob` and `ninja` backends; with `gmake` it fails with an error.

## Examples

```bash
# Clean the default common build directory
catalyst clean

# Clean a specific profile composition
catalyst clean --profiles debug

# Remove intermediate object files only (cob and ninja backends)
catalyst clean --intermediates
```
