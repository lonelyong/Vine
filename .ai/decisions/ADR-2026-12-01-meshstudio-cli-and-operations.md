# ADR-2026-12-01: Mesh Studio gains a console front end and one operation surface

- Status: accepted
- Date: 2026-12-01
- Related: `../design/meshstudio.md`, `../design/appfw-app-hosts.md`, `../design/app-vntest-cli.md`,
  `../design/meshio-brepio-design.md`, `ADR-2026-12-01-model-viewer-product-is-meshstudio.md`

## Background

The product was renamed from `model-viewer` to `meshstudio` because its scope includes mesh processing, not only
viewing (`ADR-2026-12-01-model-viewer-product-is-meshstudio.md`). Two gaps remain:

1. There is no console front end, so a conversion cannot be scripted or run on a machine without a display.
2. Format conversion, simplification and normal generation have no home. The mesh reader and writer already exist in
   `vn::meshio`, and the command framework already owns names, parameters, requirements, availability and dispatch.

The request is explicit about the staging: build the skeleton first, make format conversion work, and declare
simplification and normal generation without implementing them yet.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep the GUI a viewer; add a separate conversion tool under `tools/` | No product change | A second command implementation and a second identity; the GUI still cannot convert (G1, G5) |
| B. Add `meshstudio-cli` as the product's console front end, and expose operations as commands (chosen) | One product id, one plugin domain, one command surface for both front ends | The product plugin links Qt and graphics, so the console host loads them too (already true for `app_shell`) |
| C. Add a `--headless` mode to the GUI executable | One executable | Keeps the GUI identity, startup frame and window dependencies in a console run (G1, G7) |
| D. Create a new library module for the operations | A reusable module | Today's only consumer is this product; a module would be an extension point with no second user (G8) |

## Decision

- Add `src/apps/meshstudio/cli/` as a console front end. It inherits the product id from the root
  (`vn_begin_product(meshstudio)`) and passes only `NAME meshstudio-cli`, so both front ends scan
  `plugins/vine/meshstudio` and one product plugin install serves both.
- A processing command acts on the CURRENT document and changes its model IN MEMORY. `simplify` and
  `generate_normals` declare `document_types = { "model" }`, read `CommandExecutionContext::target()`, transform the
  `Model` through `ops/MeshOperations.hpp`, and call `ModelDocument::commitChange()`. They never take a file path.
- Opening and writing are separate commands. `open_mesh <path>` opens a document through the registered opener;
  `export <output> [--format] [--encoding]` serializes the current model and chooses the format at export time.
  `export` is not `save`: it writes a new file and leaves the document's source and dirty state alone.
- A document announces its own content change. `ModelDocument::commitChange()` recounts, marks dirty and triggers
  `changed`; `ModelRenderView` rebuilds its scene and `ModelInfoPanel` re-reads the counts by subscribing. The
  framework keeps no `dirtyChanged` event (`appfw-document-model.md` D5).
- The headless one-shot path is `convert`, a command that composes `ops::loadModel()` and `ops::exportModel()`. It
  exists because a one-shot CLI invocation resolves its target once and cannot carry a document between commands; a
  sequence is the REPL. Neither path hard-codes orchestration in `main.cpp`.
- Simplification and normal generation are declared: their commands and parameters exist, and their operation
  entries return `implemented = false`, which the commands report as `NotApplicable` with a diagnostic.
- Take the `--format` choices from `vn::meshio::formatName()`, and disable the loader's automatic scaling in
  `ops::loadModel()` so no step changes a coordinate.

## Consequences

- Good: a processing command transforms the open document, so one workflow (open -> process -> export) has one
  owner at each step and no command duplicates the file I/O.
- Good: the format is chosen at export, which is the only place it is known, and `export` is distinct from `save`.
- Good: one content-change signal keeps the view and the info panel in step without polling.
- Good: the GUI and the CLI run the same command bodies; interactive sequences are the REPL and the batch entry is
  `convert`, so no orchestration lives in the console host.
- Bad / cost: `ModelDocument` became mutable and carries a dirty flag, and `ModelRenderView` had to learn to rebuild
  its scene. A dirty viewer document is still closable because the product has no write-back source; that is revisited
  when save/undo is designed.
- Bad / cost: the product plugin is one module that links Qt and graphics, so `meshstudio-cli` loads those libraries
  even though its operations are headless. This is the same trade `app_shell` already makes for `vntest-cli`.
- Bad / cost: the operation layer lives inside the product plugin rather than a library. Moving it to `src/<layer>` is
  a mechanical step when a second product needs it.
- Trigger (when to reopen): a second product needs the same operations, a measured chain/pipeline is wanted (then a
  batch command calls the in-memory operations), or the console host's Qt/graphics load becomes a measured cost.

## Evidence

- `src/apps/meshstudio/CMakeLists.txt`: the product root states the id once; `gui/`, `cli/` and `plugins/` inherit it.
- `src/apps/meshstudio/cli/main.cpp`: the console front end, modeled on `src/apps/vntest/cli/main.cpp`.
- `src/apps/meshstudio/plugins/meshstudio/src/ops/MeshOperations.hpp`: `loadModel`, `exportModel`, `simplify`,
  `generateNormals`, `convert` and the value-based `OperationResult`.
- `src/apps/meshstudio/plugins/meshstudio/src/ModelDocument.hpp`: the mutable model, `changed`, `commitChange` and
  `replaceModel`.
- `src/apps/meshstudio/plugins/meshstudio/src/ModelRenderView.hpp` and `ModelInfoPanel.hpp`: the subscribers.
- `src/apps/meshstudio/plugins/meshstudio/src/commands/`: `open_mesh`, `simplify`, `generate_normals`, `export`
  and `convert`, each registered with `VN_DECLARE_COMMAND`.
- `src/fw/appfw/sdk/vine/appfw/Command.hpp`: `CommandRequirements::document_types`, `CommandStatus::NotApplicable`,
  `CommandParameterSet`, `CommandOutput`.
- `src/fw/appfw/sdk/vine/appfw/CommandManager.cpp`: `executeChild` reuses the parent's fixed target, and the CLI's
  REPL re-resolves the current document per line (`CliReplCommand.cpp`) - the reason the batch path is a command.
- `src/loaders/meshio/sdk/vine/meshio/MeshFormat.hpp` and `MeshExporter.hpp`: the format table and the writer.
- `tests/test_meshstudio`, `tests/test_gui`, `tests/test_cli`: the operation round trip, the document/panel change
  cases and the console smoke tests.

## Erratum (2026-12-27)

The clause that the headless one-shot path is a `Command` named `convert` is superseded by
`ADR-2026-12-27-standalone-cli-actions-are-not-commands.md`: `convert` is now an explicit standalone
`CliProductAction` in the product CLI's `CliActions` table, not a `CommandManager` command. Its raw-token contract is
further superseded by `ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md` (declared parameters/outputs, typed
handler, framework runner). The rest of this decision stands.

## Erratum (2026-12-27)

`convert` is now format/encoding conversion only and is an explicit standalone `CliProductAction`; the headless
processing path is the separate `simplify` and `generate-normals` file actions
(`ADR-2026-12-27-convert-is-format-conversion-not-processing.md`). The CLI has no one-shot `exec` action
(`ADR-2026-12-27-cli-has-no-one-shot-exec-action.md`); session commands run in the REPL. The in-memory command model
and operations decision below stand.
