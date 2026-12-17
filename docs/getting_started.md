# Getting Started

If you haven't already, [install Catalyst](installation.md) first.

This guide walks you through creating, building, and running your first C++ project with Catalyst.

## 1. Initialize a Project

Create a new directory for your project and initialize it:

```bash
mkdir my-app
cd my-app
catalyst init
```

This generates a starter project layout:

```text
my-app/
├── catalyst.yaml           # Configuration for the default `common` profile
├── tc_catalyst.yaml        # Default toolchain configuration
├── build/                  # Build output directory
├── src/                    # Source files
│   ├── .catalystignore     # Profile-based file exclusion rules
│   └── my-app.cpp          # Default entry point
└── include/                # Public header directory
```

## 2. Build the Project

Run the build command:

```bash
catalyst build
```

This will:

1.  Generate build files for the `common` profile.
2.  Compile your source code.
3.  Link the executable.

Artifacts are written to `build/common/` (each profile composition gets its own subdirectory under `build/`).

## 3. Run the Application

Execute the built binary:

```bash
catalyst run
```

You should see:

```text
Hello, Catalyst!
```

## Next Steps

- **Add Dependencies:** Pull in libraries from Git, vcpkg, Conan, local paths, or the system with [`catalyst add`](cli/add.md) and [Dependencies](concepts/dependencies.md).
- **Configure Profiles:** Set up composable debug, release, and sanitizer builds in [Profiles](concepts/profiles.md).
- **Customize Toolchains:** Configure compiler and linker flags in [Toolchains](concepts/toolchains.md).
- **Explore Configuration:** See the full schema in the [Configuration Guide](concepts/configuration.md).
