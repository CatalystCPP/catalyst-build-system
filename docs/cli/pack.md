# catalyst pack

```
Assemble the local package for distribution.


catalyst pack [OPTIONS]


OPTIONS:
  -h,     --help              Print this help message and exit
  -p,     --profiles TEXT [[common]]  ... 
                              the profiles to compose for packing
  -s,     --source TEXT [/home/som/Projects/catalyst/catalyst]  
                              the source path to pack
  -t,     --target TEXT [build/pack]  
                              the output directory for the package
  -G,     --generators ENUM ... 
                              CPack generators to use: 7Z, APK, DEB, DMG, EXTERNAL, FREEBSD,
                              NSIS, RPM, STGZ, TGZ, TXZ, WIX, ZIP
  -a,     --all               Run all available CPack generators
  -q,     --silent            Suppress CPack output
```

## Generators

Supported CPack generators for `-G, --generators`:

| Generator | Format |
| --- | --- |
| `TGZ` | Tar GZip archive |
| `TXZ` | Tar XZ archive |
| `STGZ` | Self-extracting Tar GZip archive |
| `ZIP` | Zip archive |
| `7Z` | 7zip archive |
| `DEB` | Debian package *(contact comes from `manifest.maintainer`, falling back to `manifest.author`; set one before publishing)* |
| `RPM` | Red Hat Package Manager |
| `APK` | Alpine / Android package |
| `FREEBSD` | FreeBSD package |
| `DMG` | macOS DragNDrop disk image |
| `NSIS` | Windows installer (NSIS) |
| `WIX` | Windows installer (WiX Toolset) |
| `EXTERNAL` | CPack external generator |

## Configuration

The `pack` subcommand uses several fields from the `manifest` section of your `catalyst.yaml` to populate package metadata:

- `author`: The project author.
- `maintainer`: The DEB/RPM contact (`CPACK_PACKAGE_CONTACT`). Falls back to `author`; if neither is set, a placeholder (`Unknown <unknown@example.com>`) is written, so set one before publishing.
- `vendor`: The package vendor. Defaults to `Catalyst`.
- `license_file`: Path to the license file to be included in the package (placed at the archive root for `TGZ`/`ZIP`, or under `usr/share/doc/<name>` for `DEB`/`RPM`).
- `readme_file`: Path to the readme file to be included in the package (placed at the archive root for `TGZ`/`ZIP`, or under `usr/share/doc/<name>` for `DEB`/`RPM`).

`DEB` and `RPM` packages stage artifacts under the standard `/usr` prefix (`usr/bin`, `usr/lib`, `usr/include`, `usr/share/doc/<name>`).

## Examples

To package a release build into a TGZ archive and a DEB package:

```bash
catalyst pack -p release -G TGZ DEB
```
