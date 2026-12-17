# catalyst doc

```
Build a package's documentation.


catalyst doc [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -e,     --engine TEXT       Override the documentation engine (doxygen, clang-doc, jocasta)
          --open              Open the generated documentation in the default browser upon
                              completion
          --clean             Clean the existing output directory before generation
```

## Configuration

Defaults come from `manifest.tooling.doc` in the profile configuration:

- `engine`: Documentation engine (default `doxygen`).
- `config`: Engine configuration file (default `Doxyfile`).
- `out_dir`: Output directory (default `docs/`).

## Examples

```bash
# Build docs using the configured engine
catalyst doc

# Clean, rebuild, and open in the default browser
catalyst doc --clean --open

# Override the documentation engine
catalyst doc --engine clang-doc
```
