# ADR-2026-12-27: convert is format conversion, not a processing chain

- Status: accepted
- Date: 2026-12-27
- Related: `../design/meshstudio.md` §2.7 / §3.6 / §5 / §8, `../design/appfw-cli.md` §2.8,
  `../decisions/ADR-2026-12-01-meshstudio-simplification-is-vertex-clustering.md`,
  `../decisions/ADR-2026-12-01-meshstudio-cli-and-operations.md`

## Background

MeshStudio's standalone `convert` action had grown `--simplify` and `--normals` options, and
`meshstudio::kit::ConvertOptions` carried the same processing fields. That made one action mean three things at once:
format conversion, simplification and normal generation. The option names also leaked processing vocabulary into a
conversion command, so a caller could not tell whether `convert` would preserve geometry.

The rest of MeshStudio already treats simplification and normal generation as separate named operations
(`simplify()`, `generateNormals()`) and separate session commands. The standalone CLI surface should say the same
thing: conversion changes format and encoding only; processing is an explicit operation of its own.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep `--simplify`/`--normals` on `convert` | One command for a batch chain | Changes `convert`'s semantics; duplicates the operation names and blurs the action boundary |
| B. Remove the CLI options but keep the kit fields | Smaller CLI diff | The public kit still advertises processing as conversion options; a C++ caller and the CLI disagree on what conversion means |
| C. Make `convert` format conversion only and add standalone `simplify` /
  `generate-normals` actions, sharing one mesh-file declaration (chosen) | Each action has one operation and an honest name; processing stays available headless; the shared declaration keeps options/choices one source | One more action and one more kit helper; `MeshStudioCli` gains two actions; `ConvertOptions` is replaced by `MeshFileOptions` and the kit ABI moves to 7 |

## Decision

- `meshstudio::kit::MeshFileOptions` holds the common file-job request (`input`, `output`, `format`, `text`).
  `convert()`, `simplifyFile()` and `generateNormalsFile()` all use it; `convert()` is the composition of
  `loadModel()` and `exportModel()` only.
- `meshstudio-cli` declares three standalone `CliProductAction`s:
  - `convert <input> <output> [--format] [--encoding]` — format/encoding conversion only;
  - `simplify <input> <output> [--ratio <r>] [--format] [--encoding]` — load, `simplify()`, export;
  - `generate-normals <input> <output> [--mode smooth|flat] [--format] [--encoding]` — load, `generateNormals()`,
    export.
  The `--simplify` and `--normals` options are not part of `convert` and are refused as undeclared parameters.
- All three actions share `apps::meshFileParameters()` / `apps::meshFileOutputs()` / `apps::meshFileValues()` /
  `apps::meshFileArgumentProblem()` / `apps::meshFileSuccess()` in `src/apps/common/vine/apps/CliMeshFile.hpp`.
  Product-specific declarations append only their own option (`--ratio` or `--mode`) and the kit provides the format
  list and operation.
- `simplifyFile()` and `generateNormalsFile()` own load -> one operation -> export, including progress bands and the
  cancellation boundary. A stopped file job writes nothing and returns `ok == false`.
- `MESHSTUDIO_KIT_ABI_VERSION` moves from 6u to 7u because `MeshFileOptions` replaces `ConvertOptions` and the new
  helper functions are part of the purchased SDK package. The session commands (`simplify`, `generate_normals`) remain
  the in-memory document commands; processing via CLI scripts uses the separate file actions.

## Consequences

- Good: `convert` never changes geometry; `simplify` and `generate-normals` each state their operation in the action
  name and option set. Scripts can combine them explicitly, and the help text cannot imply `convert` processes.
- Good: the file-action declaration, format validation, progress/cancellation and result shape stay shared between
  BrepStudio and MeshStudio; MeshStudio's `--ratio` declaration uses the kit's `(0, 1]` domain directly.
- Bad / cost: two new product actions and two kit entry points; the kit's ABI moves 6u -> 7u and in-tree callers
  (`tests/test_meshstudio`) move from `ConvertOptions` to `MeshFileOptions`. The old batch chain test is replaced by
  per-action end-to-end checks and by `convert` refusal checks for the removed switches.
- Trigger (when to reopen): a real multi-step batch flow is needed; add an explicit composition primitive rather than
  folding another operation into `convert`.

## Evidence

- `src/apps/meshstudio/kit/sdk/meshstudio/kit/Operations.hpp`, `src/apps/meshstudio/kit/src/Convert.cpp`:
  `MeshFileOptions`, `simplifyFile`, `generateNormalsFile`, two/three-band progress and file-job validation.
- `src/apps/meshstudio/cli/CliActions.cpp`: three actions, shared parameter set, `--ratio` / `--mode` declarations.
- `src/apps/common/vine/apps/CliMeshFile.hpp`: shared file-action declaration/mapping helpers.
- `tests/test_cli/MeshstudioActions.cmake`, `tests/test_cli/MeshstudioConvert.cmake`,
  `tests/test_cli/CMakeLists.txt`: end-to-end and refusal checks.
- `tests/test_meshstudio/MeshOperationsTest.cpp`: conversion and simplification file-job cancellation without processing.
