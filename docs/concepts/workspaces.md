# Workspaces

Workspaces in Catalyst allow you to manage multiple related projects (packages) within a single repository (monorepo). A workspace is defined by a `WORKSPACE.yaml` file at the root of the directory tree.

## Structure

A workspace consists of a root directory containing a `WORKSPACE.yaml` configuration file and one or more member
projects. Each member project is a standard Catalyst project with its own `catalyst.yaml`.

### Example Layout

```
my_workspace/
├── WORKSPACE.yaml
├── app/
│   ├── catalyst.yaml
│   └── src/
└── lib/
    ├── catalyst.yaml
    └── src/
```

## `WORKSPACE.yaml`

The `WORKSPACE.yaml` file is a map where keys represent workspace member identifiers,
and values define the member's configuration.

### Configuration Fields

For each member entry:

- **`path`** (optional): The relative path to the member's directory from the workspace root. If omitted, defaults to the member identifier (key).
- **`profiles`** (optional): A list of profiles to apply when loading the member's configuration (e.g., `["common"]`).

### Example

```yaml
# WORKSPACE.yaml

# A library member
my_lib:
  path: libs/my_lib
  profiles: [common, release]

# An application member
my_app:
  path: apps/my_app
  profiles: [common]
```

## Discovery

Catalyst detects if it is running inside a workspace by searching upwards from the current directory for a
`WORKSPACE.yaml` file.

Catalyst **only attaches to an ancestor `WORKSPACE.yaml` if the current package is listed as a member** of that
workspace (or if you are running from the workspace root itself). Standalone projects located in subdirectories beneath
an unrelated repository's `WORKSPACE.yaml` are not attached to it and continue using their own local `catalyst.lock`.

## Member Dependencies

Workspace members can depend on sibling members using `source: local` without hardcoding a relative `path`:

```yaml title="apps/my_app/catalyst.yaml"
dependencies:
  - name: my_lib
    source: local
```

When `path` is omitted on a `local` dependency, Catalyst resolves `name` against the active workspace's members. You
can still provide an explicit relative `path` (e.g., `path: ../../libs/my_lib`) if you want the package to remain
buildable standalone outside the workspace.

## Profile Precedence

Each member in `WORKSPACE.yaml` may specify a default `profiles` list (e.g., `profiles: [common, release]`):

1. **CLI `-p` / `--profiles` wins:** When you pass `-p` / `--profiles` on the command line (for example,
   `catalyst build -p debug`), it overrides each member's `profiles` setting in `WORKSPACE.yaml` for that invocation.
2. **`WORKSPACE.yaml` member `profiles`:** Used when no `-p` / `--profiles` flag is passed on the CLI.
3. **Default `[common]`:** Used if neither the CLI flag nor `WORKSPACE.yaml` specifies profiles for the member.

## Workspace-Aware Subcommands

The following table summarizes how subcommands behave when invoked from a workspace root:

| Subcommand | Workspace-Aware | Behavior at Workspace Root |
|---|---|---|
| [`build`](../cli/build.md) | Yes | Builds all members in topological dependency order (same as `--workspace`). Use `-P <pkg>` to build one member and its dependencies. |
| [`test`](../cli/test.md) | Yes | Builds and runs tests for all members that define a `test` profile; skips members without one. |
| [`bench`](../cli/bench.md) | Yes | Builds and runs benchmarks for all members that define a `bench` profile; skips members without one. |
| [`clean`](../cli/clean.md) | Yes | Cleans build artifacts across all workspace members (supports `--all-profiles` and `-i`). |
| [`fmt`](../cli/fmt.md) | Yes | Formats (or checks with `--check`) all workspace members. |
| [`doctor`](../cli/doctor.md) | Yes | Validates workspace configuration and diagnoses all workspace members. |
| [`run`](../cli/run.md) | Yes (`-P`) | Runs a specific binary member selected with `-P <pkg>` / `--package <pkg>`. |
| [`lock`](../cli/lock.md) | Yes | Generates a single consolidated `catalyst.lock` at the workspace root for all members. |

Other package-level commands (such as `add`, `fetch`, `generate`, `install`, `pack`, `tidy`, `doc`, `ide-sync`, `profile-ls`, and `feature-ls`) operate on an individual package directory.

## Consolidated Lockfiles

In a workspace, running [`catalyst lock`](../cli/lock.md) will generate a single `catalyst.lock` at the workspace root. This consolidated lockfile contains the resolved and pinned dependencies for **all** workspace members defined in `WORKSPACE.yaml`.

This ensures that version consistency is maintained across the entire workspace, and any external dependencies used by multiple members are pinned to the same version.

## Use Cases

- Monorepos: Manage all your microservices or library sets in one place.
- Shared Development: Iterate on a library and an application consuming it simultaneously.
