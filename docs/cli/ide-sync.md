# catalyst ide-sync

```
Sync IDE configuration files for an existing project.


catalyst ide-sync [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -p,     --profiles TEXT [[common]]  ... 
                              Profiles to use from the configuration file
          --ides ENUM ...     IDEs to generate project files for: vscode, clion
  -f,     --force-ide [0]     force emitting IDE config even if one already exists
```

## Details

The `ide-sync` command generates or updates IDE project files (VS Code `.vscode/` and CLion `.idea/` configurations) based on the current Catalyst configuration. This is useful when you've modified your project's structure, dependencies, or build settings and need to update your IDE integration.

- **Default behavior (no `--ides`):** When `--ides` is omitted, `catalyst ide-sync` detects existing IDE configuration directories in the project (`.vscode/` and/or `.idea/`) and syncs those. If no IDE configuration exists yet, pass `--ides vscode`, `--ides clion`, or `--ides vscode clion` explicitly to choose which IDE files to generate.
- **Re-sync behavior:** Existing IDE configuration files are protected from accidental overwrite by default. When re-syncing after configuration changes, pass `-f` / `--force-ide` to overwrite and update existing IDE files.

## Examples

**Create VS Code configuration for the first time:**
```bash
catalyst ide-sync --ides vscode
```

**Re-sync existing IDE configurations in place:**
```bash
catalyst ide-sync --force-ide
```

**Sync for multiple IDEs with specific profiles:**
```bash
catalyst ide-sync --ides vscode clion --profiles common debug --force-ide
```
