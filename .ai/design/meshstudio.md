# Mesh Studio — the mesh inspection and processing product

> **Status**: current (the document commands and format conversion work; simplification and normal generation are declared skeletons)
> **Last verified**: 2026-12-01
> **Scope**: the `meshstudio` product: its two front ends (`meshstudio`, `meshstudio-cli`), the document-centric
> commands (`open_mesh`, `simplify`, `generate_normals`, `export`), the headless one-shot `convert`, and the
> header-only operation layer they share. It excludes mesh I/O itself (see `meshio-brepio-design.md`) and the host
> contract (see `appfw-app-hosts.md`).
> **Sources**: `src/apps/meshstudio/`, `tests/test_meshstudio`, `tests/test_gui`, `tests/test_cli`, and
> `.ai/decisions/ADR-2026-12-01-meshstudio-cli-and-operations.md`.

## 1. Overview

### 1.1 Problem and background

Mesh Studio started as a model viewer, and the first version of its processing commands got the ownership wrong:
each command took an input path and an output path, so "simplify" meant "read a file, write a file". That bypasses
the document the application already has open and splits one workflow (open, process, export) into commands that
each repeat the I/O.

The processing model every mesh tool converges on is the opposite: a command transforms the CURRENT document in
memory, and writing a file is a separate, explicit export that chooses a format. MeshLab filters, Blender operators
and VTK filters all mutate the open mesh; their batch front ends compose open + filter + export.

The pieces that already exist and must not be duplicated:

- `vn::appfw::Document` / `DocumentManager` own the open set and the current document; a document type answers
  `isDirty()` and may raise its own change event.
- `vn::appfw::Command` carries a name, a parameter declaration, requirements (including document type), availability
  and an asynchronous body; the CLI host dispatches `argv` through `CommandManager`.
- `vn::meshio::MeshLoader` / `MeshExporter` read and write STL, OBJ, PLY, glTF, GLB, FBX, COLLADA and 3MF with one
  format table and value-based failures.

### 1.2 Goals

- Processing commands act on the current `model` document and change it in memory; they never name a file.
- One `export` command serializes the current model, and the FORMAT is chosen there.
- A document reports its own content change, so the view rebuilds and the info panel re-reads the counts.
- `open_mesh` opens a file into a document without a dialog, so a shell can drive the same workflow as the GUI.
- A `meshstudio-cli` console front end, plus a headless one-shot `convert` for scripts, using the same operations.

### 1.3 Non-goals

- No mesh algorithm in this stage: simplification and normal generation answer `NotApplicable` with a diagnostic.
- No filter graph / pipeline language; a chain is a REPL sequence (interactive) or the one-shot `convert` (batch).
- No point-cloud, B-rep or image processing; those are separate modules and separate products.
- No ribbon group or toolbar button; the GUI exposes the commands through the command surface it already has.
- No second command system, no second argument parser and no host-level orchestration in `main.cpp`.

### 1.4 Conclusion in one sentence

**A mesh operation is a `Command` that transforms the current document's model in memory, `export` serializes that
model with a format chosen at export time, and both front ends of the product run the same commands — with the
headless `convert` composing load + export for scripts.**

## 2. Design Points

### 2.1 A product is two front ends and one plugin

- **What**: `src/apps/meshstudio/` holds `gui/` (the `meshstudio` executable), `cli/` (the `meshstudio-cli`
  executable) and `plugins/meshstudio/` (the product plugin). `vn_begin_product(meshstudio)` states the id once; both
  front ends inherit it and scan `plugins/vine/meshstudio`.
- **Why**: `G1`, `G5` — a command must reach both front ends, so the plugin that registers it cannot belong to one
  executable. The product id is the domain, the executable name is the front end, and the CLI passes only `NAME`.
- **Boundary**: the CLI is not a plugin and does not own a second command system; it is a host leaf
  (`createCliApplication`) in front of the same `CommandManager`.

### 2.2 The document owns the model; a command transforms it in memory

- **What**: `simplify` and `generate_normals` declare `document_types = { ModelDocument::kTypeId }`, read the
  document the dispatch resolved (`CommandExecutionContext::target()`), transform its `Model` through
  `ops/MeshOperations.hpp`, and call `ModelDocument::commitChange()`.
- **Why**: `G1`, `G4`, `G12` — the document is the one owner of the open model; a command that took paths would
  duplicate the open/export boundary and could act on a file nobody has open. Typed requirements make "this command
  needs a model document" a fact the UI and CLI can see before the click.
- **Boundary**: the operation layer takes a `vn::models::Model&`; it does not know about documents, views or files.
  A command that needs more than the resolved target refuses with `NotApplicable`.

### 2.3 A content change is announced by the document, once

- **What**: `ModelDocument::commitChange()` recomputes the counts, sets the dirty flag and triggers
  `ModelDocument::changed`; `replaceModel()` replaces the model and then calls it. `ModelRenderView` rebuilds its
  scene and `ModelInfoPanel` re-reads the counts by subscribing to that signal.
- **Why**: `G1`, `G11` — "the document changed" has one publisher and one meaning. The framework deliberately keeps
  no `dirtyChanged` event (`appfw-document-model.md` D5): a document type raises its own change event and the host
  subscribes, so the product owns the vocabulary and the framework owns only the lifecycle.
- **Boundary**: the signal carries the document, not a diff; a listener re-reads what it needs (counts, the model).
  A command calls `commitChange()` exactly once after a successful in-place change.

### 2.4 Export is serialization; the format belongs to the request

- **What**: `export <output> [--format] [--encoding]` reads the current document's `Model` and writes it with
  `ops::exportModel()`. The format defaults to the output extension and `--format` overrides it.
- **Why**: `G4`, `G6` — a document holds a format-agnostic model, so the target format is a property of the export
  request, not of the document or of the operation that produced it. `export` is not `save`: it writes a NEW file and
  leaves the document's source and dirty state alone.
- **Boundary**: the format vocabulary is `vn::meshio`'s; `ops::formatNames()` and `ops::formatFromName()` iterate the
  exporter's own table, so the choices cannot drift from what can be written.

### 2.5 A working operation and a declared skeleton answer differently

- **What**: `ops::simplify` / `ops::generateNormals` answer `OperationResult{ ok = false, implemented = false,
  message = ... }` until their algorithm exists; the commands map that to `CommandStatus::NotApplicable`. A real
  failure maps to `Failed`.
- **Why**: `G4`, `G8` — the skeleton must be visible (in `--list-commands`, in the GUI) without pretending the
  feature works, and "understood, nothing went wrong, not available here" is exactly what `NotApplicable` means.
- **Boundary**: `implemented` is a fact of the operation layer, not a new command status; the CLI still maps
  `NotApplicable` to exit code 3.

### 2.6 The operation layer does not rescale geometry

- **What**: `ops::loadOptions()` sets `ScaleMode::Disabled`; the one loader (`ops::loadModel()`) and the opener both
  use it.
- **Why**: `G4`, `G10` — the loader's default `Auto` mode infers millimetres from the AABB and rescales, which is
  right for a robot package and wrong for an editor: a command must not change a vertex as a side effect.
- **Boundary**: an operation that genuinely needs unit conversion takes it as an explicit option, not as a side
  effect.

### 2.7 Orchestration is a command or the REPL, never `main.cpp`

- **What**: interactive sequences are the REPL (`open_mesh a.obj` → `simplify --ratio 0.5` → `export b.stl`), whose
  dispatcher re-resolves the current document per line. The one-shot path is `convert`, a command that composes
  `loadModel()` + `exportModel()` for when no document can be open.
- **Why**: `G1`, `G7` — the REPL's per-line target resolution is the framework's designed sequence driver, and a
  one-shot invocation resolves its target once. A batch pipeline is therefore a COMMAND using the same operation
  layer, not a second orchestration loop in the host. `executeChild` passes the parent's fixed target, so a parent
  cannot hand a just-opened document to a child; the batch command uses the operation layer directly instead.
- **Boundary**: no filter graph today. `convert` is load + export; a chain is added when the algorithms exist, by
  calling the same in-memory operations.

### 2.8 What the shape borrows from MeshLab and other tools

- **What**: a mesh tool exposes named operations (MeshLab filters, Blender operators, VTK filters) that act on the
  open mesh, plus a batch front end (MeshLab's batch mode) that composes open + filter + export.
- **Why**: `G6`, `G9` — the command model already is that catalogue (name, parameter declaration, body, dispatch);
  mapping an operation to a `Command` gives the GUI a menu entry and the CLI a subcommand, and `convert` is the
  batch composition.
- **Boundary**: no filter graph; each command is one operation on the current model, and the chain is the REPL or the
  batch command.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Console front end | `meshstudio-cli` boots the framework, loads `plugins/vine/meshstudio`, dispatches `argv` through `CommandManager` | in place |
| F2 | Open a document | `open_mesh <input>` opens a mesh file as the current `model` document | in place |
| F3 | Simplify the current model | `simplify [--ratio]` transforms the current document in memory | declared |
| F4 | Generate normals | `generate_normals [--mode]` transforms the current document in memory | declared |
| F5 | Export the current model | `export <output> [--format] [--encoding]` serializes the current document | in place |
| F6 | Headless one-shot conversion | `convert <input> <output> [--format] [--encoding]` composes load + export | in place |
| F7 | Content-change broadcast | `commitChange()` recounts, marks dirty, triggers `changed`; view rebuilds, panel refreshes | in place |
| F8 | Operation layer and registration | `ops::loadModel` / `exportModel` / `simplify` / `generateNormals`; `VN_DECLARE_COMMAND` registers each command | in place |

### 3.2 F1 Console front end

- **Behaviour**: `src/apps/meshstudio/cli/main.cpp` parses the invocation, answers `--version` / `--help` before an
  application exists, installs the crash identity, builds the console host and returns `run()`. The host declares
  `HostKind::Console` and no `Widgets`; the product plugin loads and registers its commands.
- **Constraints**: `C1`, `C2`.
- **Requirements**: `R1`, `R2`.
- **Acceptance**: `T1`, `T2`.

### 3.3 F2 Open a document

- **Behaviour**: `open_mesh <input>` builds a `MeshFilePayload` and opens it through the registered opener (the same
  one the GUI's file dialog uses), then sets it current. It declares no document requirement.
- **Constraints**: `C6`.
- **Requirements**: `R3`.
- **Acceptance**: `T6`.

### 3.4 F3/F4 Processing commands

- **Behaviour**: `simplify [--ratio]` and `generate_normals [--mode]` declare `document_types = { "model" }`, read
  the resolved document, call the operation on its `Model`, and call `commitChange()` when the operation succeeds.
  Until the algorithms exist they report `NotApplicable` with the operation's diagnostic.
- **Constraints**: `C3`, `C4`.
- **Requirements**: `R4`, `R5`.
- **Acceptance**: `T4`, `T5`, `T7`.

### 3.5 F5 Export the current model

- **Behaviour**: `export <output> [--format] [--encoding]` serializes the current document's model. The format is
  `--format`, else the output extension; `--encoding text` picks a text variant where the format offers both.
- **Constraints**: `C4`.
- **Requirements**: `R6`.
- **Acceptance**: `T8`.

### 3.6 F6 Headless one-shot conversion

- **Behaviour**: `convert <input> <output> [--format] [--encoding]` loads a model in memory and exports it, with no
  document. It is the batch composition of the same `loadModel()`/`exportModel()` the document commands use.
- **Constraints**: `C5`.
- **Requirements**: `R6`, `R9`.
- **Acceptance**: `T3`, `T8`.

### 3.7 F7 Content-change broadcast

- **Behaviour**: `ModelDocument::commitChange()` recounts the model, sets dirty, and triggers `changed`;
  `ModelRenderView` clears its selection, clears the scene root and rebuilds; `ModelInfoPanel` re-reads the counts.
- **Constraints**: `C7`.
- **Requirements**: `R7`.
- **Acceptance**: `T5`, `T9`

### 3.8 F8 Operation layer and registration

- **Behaviour**: `ops/MeshOperations.hpp` is header-only so the product's test suite drives the same functions the
  commands include; each command registers itself through `VN_DECLARE_COMMAND`, so the plugin manager flushes the
  module's queue when the product plugin loads.
- **Constraints**: `C8`.
- **Requirements**: `R8`.
- **Acceptance**: `T4`, `T5`.

## 4. Public Interface

### 4.1 Operation layer (`ops/MeshOperations.hpp`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `OperationResult` | `ok`, `implemented`, `message` | a skeleton is `ok = false`, `implemented = false` |
| `ConvertOptions` | input, output, format (`Unknown` = from extension), `text` | the batch entry only |
| `SimplifyOptions` | `ratio` | declared |
| `NormalsOptions` | `smooth` | declared |
| `loadModel` | path -> `Result<intrusive_ptr<Model>>`, scaling disabled | one loader |
| `exportModel` | `Model` + path + format + text -> `IoError` | the serialization |
| `convert` | `loadModel` + `exportModel`, diagnostic on failure | the batch composition |
| `simplify` | `Model&` -> `OperationResult`; `implemented = false` | algorithm pending |
| `generateNormals` | `Model&` -> `OperationResult`; `implemented = false` | algorithm pending |
| `formatNames` | one name per writable format, from meshio | the `--format` choices |
| `formatFromName` | name -> `MeshFormat`, `Unknown` when absent | the inverse of `formatName` |
| `loadOptions` | loader options with scaling disabled | a read never rescales |

### 4.2 Commands

| Interface | Contract | Notes |
| --- | --- | --- |
| `OpenMeshPathCommand` | `open_mesh`, group `Model`, opens a path into a document | no target requirement |
| `SimplifyCommand` | `simplify`, group `Mesh`, `document_types = {"model"}` | skeleton |
| `GenerateNormalsCommand` | `generate_normals`, group `Mesh`, `document_types = {"model"}` | skeleton |
| `ExportCommand` | `export`, group `Mesh`, `document_types = {"model"}` | serialization, not save |
| `ConvertCommand` | `convert`, group `Mesh`, no target requirement | headless one-shot |

### 4.3 Document and view

| Interface | Contract | Notes |
| --- | --- | --- |
| `ModelDocument` | mutable model, `changed` signal, `commitChange`, `replaceModel`, dirty state | the content owner |
| `ModelRenderView` | rebuilds its scene on `changed` | one view per document |
| `ModelInfoPanel` | re-reads counts on `changed` | follows the current document |

### 4.4 Console front end

| Interface | Contract | Notes |
| --- | --- | --- |
| `MeshStudioCli` | the console product target, output name `meshstudio-cli` | `vn_add_product(... CONSOLE NAME meshstudio-cli)` |
| `createCliApplication` | builds the console host from the product config | the framework's leaf, not this product's |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

- `C1` `meshstudio-cli` is a console target (`WIN32_EXECUTABLE FALSE`) so stdout/stderr stay attached on Windows.
- `C2` `--version` and `--help` construct no application, create no data directory and read no configuration.
- `C3` A processing command declares `document_types = { "model" }` and acts on `CommandExecutionContext::target()`;
  it never takes an input or output path.
- `C4` `export` (and `convert`) takes the format from `--format`, else the output extension; an unknown extension is
  refused before anything is written.
- `C5` `convert` is the only command that names files, because it is the batch composition for when no document can
  be open.
- `C6` `open_mesh` uses the registered opener, so "what a file becomes" has one answer.
- `C7` A successful in-place change calls `ModelDocument::commitChange()` exactly once; that call is the only
  broadcaster of "the document changed".
- `C8` `ops/MeshOperations.hpp` includes base-module headers only (meshio, models, io); the layer includes no GUI
  type, so the test suite can link it without Qt.

### 5.2 Requirements

- `R1` `meshstudio-cli --version` prints the display name and exits 0; `--help` prints the grammar and exits 0.
- `R2` Both front ends register `open_mesh`, `simplify`, `generate_normals`, `export` and `convert` when the product
  plugin loads.
- `R3` `open_mesh <file>` opens a `model` document and makes it current.
- `R4` `simplify` / `generate_normals` with no current model document answer `NotApplicable` (exit 3).
- `R5` `simplify` / `generate_normals` with a model document report `NotApplicable` today (algorithm pending).
- `R6` `export` writes the current model in the chosen format; `convert a.obj b.stl` writes a real STL.
- `R7` A content change marks the document dirty and triggers `changed` once; the view rebuilds and the panel
  re-reads the counts.
- `R8` A new operation is one operation function plus one command class; no central list is edited.
- `R9` The `--format` choices equal the exporter's names, and `formatFromName(formatNames()[i])` round-trips.

### 5.3 Invariants

- `N1` No step changes the file's coordinates: every loader runs with scaling disabled.
- `N2` A format that cannot carry an attribute (STL carries no material) drops it; a target that cannot hold the
  content answers `Failed` with the exporter's reason.
- `N3` `NotApplicable` is not a failure: the CLI maps it to exit 3, distinct from success and failure.
- `N4` Interactive sequences are the REPL (it re-resolves the current document per line); a one-shot invocation
  resolves its target once, so it uses `open_mesh`/`convert` rather than a chain.
- `N5` A dirty viewer document may still close: the product has no write-back source, so the in-memory result is kept
  only by an explicit export; refusing the close would trap the user.

## 6. Caveats and Traps

### 6.1 P1 A processing command with no document

- **How it fails**: `meshstudio-cli simplify` in a one-shot run has no current document; a command that read
  `current()` in its body would crash or silently do nothing.
- **How to detect it**: the command's `requirements()` names the type; `--list-commands` shows it, and running it
  answers `NotApplicable` with the reason.
- **How to prevent it**: declare `document_types` and answer `NotApplicable` when `targetModel()` is null.

### 6.2 P2 The view keeps the old picture

- **How it fails**: a command mutates the model but never calls `commitChange()`, so the document still reports the old
  counts and the view keeps the old scene.
- **How to detect it**: the info panel does not change after a command; the scene does not update.
- **How to prevent it**: every successful in-place change calls `commitChange()` once; the view/panel subscribe to
  `changed` rather than polling.

### 6.3 P3 A skeleton that reads as a failure

- **How it fails**: `simplify` returns `Failed`, the CLI exits 1, and a script treats a declared-but-unbuilt feature
  as a broken one.
- **How to detect it**: the exit code is 1 rather than 3, and the log carries an error.
- **How to prevent it**: map `implemented == false` to `NotApplicable`; only a real failure is `Failed`.

### 6.4 P4 A conversion that silently rescales

- **How it fails**: the loader's default `ScaleMode::Auto` multiplies a model a couple of metres across by 1000.
- **How to detect it**: compare a vertex before and after.
- **How to prevent it**: `ops::loadModel()` and the opener use `loadOptions()` (scaling disabled).

### 6.5 P5 The plugin is not loaded, so the commands are missing

- **How it fails**: `meshstudio-cli open_mesh ...` reports an unknown command because the product plugin was not
  discovered (wrong product id, wrong plugin root).
- **How to detect it**: `meshstudio-cli --list-plugins` omits `meshstudio`.
- **How to prevent it**: the id comes from `vn_add_product` (`apps::kProductId`) and the plugin installs under
  `plugins/vine/meshstudio`; `--list-commands` is the smoke test.

## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | Processing commands that take an input and output path | `G1`/`G4`: bypasses the open document and duplicates open/export; the operation has no business naming files | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D2 | Choosing the format on the operation instead of on `export` | `G4`: the document is format-agnostic; the format is a property of the export request | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D3 | Hard-coding open -> process -> export in `main.cpp` | `G1`/`G7`: a second place knows the pipeline; the GUI cannot reuse it and it bypasses the declared requirements | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D4 | A separate operation registry beside the command system | `G1`: names, parameters, requirements and dispatch already exist | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D5 | A framework-level `dirtyChanged` event | `appfw-document-model.md` D5: the document type raises its own change event and the host subscribes | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D6 | A filter graph / pipeline language | `G8`: today a REPL sequence plus the `convert` batch composes the same steps | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | `meshstudio-cli --version` prints `Vine Mesh Studio CLI <version>` and exits 0 | `meshstudio_cli_version` (CTest) |
| T2 | `--list-commands` lists `open_mesh`, `simplify`, `generate_normals`, `export`, `convert` | `meshstudio_cli_list_commands` (CTest) |
| T3 | `convert` OBJ -> ASCII STL writes a real STL that reads back as one triangle | `MeshOperationsTest.ConvertsObjToAsciiStl`, `meshstudio_cli_convert` |
| T4 | The skeleton operations answer `implemented = false` on a model | `MeshOperationsTest.SimplificationIsDeclaredButNotImplemented`, `MeshOperationsTest.NormalGenerationIsDeclaredButNotImplemented` |
| T5 | A content change raises `changed` once, marks dirty and updates the counts | `MeshStudioTest.AContentChangeAnnouncesItselfAndUpdatesTheCounts` |
| T6 | `open_mesh` opens a document; a processing command with none refuses | `meshstudio_cli_simplify_needs_document` |
| T7 | The info panel re-reads the counts when the current document changes | `MeshStudioTest.TheInfoPanelFollowsAContentChange` |
| T8 | The format defaults to the extension; an unknown extension is refused | `MeshOperationsTest.DefaultsTheFormatFromTheOutputExtension`, `MeshOperationsTest.RefusesAnUnknownOutputFormat` |
| T9 | The `--format` choices are the exporter's vocabulary | `MeshOperationsVocabularyTest.TheFormatChoicesAreTheExporterVocabulary` |

## 9. Status and Evolution

### 9.1 Current state

`open_mesh`, `export` and `convert` work; `simplify` and `generate_normals` act on the current document and refuse
with a stated skeleton until their algorithms exist. A content change is broadcast once and the view/panel follow it.
The console front end is installed as `meshstudio-cli`.

### 9.2 Known gaps

- The simplification and normal-generation algorithms are not built (see `F3`, `F4`).
- The GUI exposes the commands through the command surface only; a ribbon group or a File -> Export entry is a
  presentation follow-up that binds the same command.
- `convert` composes load + export; a `--simplify` / `--normals` chain arrives with the algorithms.

### 9.3 Compatibility / migration

The product was renamed from `model-viewer` to `meshstudio` (see
`ADR-2026-12-01-model-viewer-product-is-meshstudio.md`); the CLI is new, so no caller migrates. A caller outside the
repository reaches the same I/O through `vn::meshio` directly.

## 10. References

- Product source: `src/apps/meshstudio/` (`gui/`, `cli/`, `plugins/meshstudio/`).
- Operation layer and commands: `src/apps/meshstudio/plugins/meshstudio/src/ops/MeshOperations.hpp`,
  `src/apps/meshstudio/plugins/meshstudio/src/commands/`.
- Mesh I/O: `src/loaders/meshio/sdk/vine/meshio/`; design in `meshio-brepio-design.md`.
- Host contract: `appfw-app-hosts.md`; console front-end shape in `app-vntest-cli.md`.
- Decision: `.ai/decisions/ADR-2026-12-01-meshstudio-cli-and-operations.md`.
- Tests: `tests/test_meshstudio`, `tests/test_gui`, `tests/test_cli`.
