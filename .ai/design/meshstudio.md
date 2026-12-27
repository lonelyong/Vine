# Mesh Studio — the mesh inspection and processing product

> **Status**: current (open through the shell's format flow, including STEP files, simplify, generate_normals, export
> and the standalone CLI convert action work; triangle selection/deletion and part merging work; the GUI carries
> editing and reload on an Edit ribbon tab and file operations on the shell's Backstage)
> **Last verified**: 2026-12-27
> **Scope**: the `meshstudio` product: its two front ends (`meshstudio`, `meshstudio-cli`), the algorithm library
> (`meshstudio::Kit`) they link, the Edit ribbon tab and the Export Backstage page (Open/Save are the shell's
> `FilePages`), the document-centric commands (`simplify`, `generate_normals`, `export`), the `model` type's
> registered formats (meshio plus the backend-gated `step`) and payload, the STEP precision settings, and the headless
> the standalone `convert` CLI action with its processing chain. It excludes mesh
> I/O itself (see `meshio-brepio-design.md`) and the host contract (see `appfw-app-hosts.md`).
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
- Simplification reduces a model's triangle count towards a ratio, and normal generation authors a smooth or a
  flat normal channel - both as in-memory operations on the current document.
- A document reports its own content change, so the view rebuilds and the info panel re-reads the counts.
- The shell's `open_document` opens a file through the type's registered formats without a dialog, so a
  shell can drive the same workflow as the GUI.
- The GUI reaches every command from a product-owned Mesh ribbon tab.
- A `meshstudio-cli` console front end whose explicit standalone `convert` product action runs the same processing
  steps for scripts without a document or GUI host.

### 1.3 Non-goals

- No filter graph / pipeline language; a chain is a REPL sequence (interactive) or `convert`'s fixed
  simplify-then-normals steps (batch).
- No quadric error metrics or edge-collapse decimation: simplification is vertex clustering, which cannot
  introduce a self-intersection or a non-manifold result (see `D7`).
- No texture re-parameterisation after simplification; the cluster keeps its representative corner's coordinates
  (see `N6`).
- No point-cloud, B-rep or image processing; those are separate modules and separate products.
- No second command system or argument parser for session operations; `meshstudio-cli` declares its standalone `convert` action explicitly in `cli/CliActions.cpp` and runs it before the host, while document commands stay in `CommandManager`.

### 1.4 Conclusion in one sentence

**A mesh operation is a `Command` that transforms the current document's model in memory, `export` serializes
that model with a format chosen at export time, and the GUI's Mesh tab, the CLI's REPL and the explicit standalone
`convert` product action all compose the same kit operations.**

## 2. Design Points

### 2.1 A product is two front ends, one library and one plugin

- **What**: `src/apps/meshstudio/` holds `kit/` (the algorithm library `meshstudio::Kit`), `gui/` (the
  `meshstudio` executable), `cli/` (the `meshstudio-cli` executable) and `plugins/meshstudio/` (the product plugin).
  `vn_begin_product(meshstudio)` states the id once; both front ends inherit it and scan
  `plugins/vine/meshstudio`. Each front end is a declaration over the shared app-support unit
  (`apps::productConfig`, `apps::runGuiFrontEnd` / `apps::runCliFrontEnd`), so its `main` states only what that front
  end is; the composition contract is `apps-product-template.md` and MeshStudio is its reference implementation. The
  plugin uses every extension point that contract lists (one document type, two openers, one view, two dock panels with
  `meshstudio.dock.*` ids, one tab, its `Export` Backstage page (the shell's `FilePages` builds `Open` from the model
  type's registration) and the model commands) and edits no shell code to do it.
- **Why**: `G1`, `G5` — a command must reach both front ends, so the plugin that registers it cannot belong to one
  executable; and the algorithms both of them run have to be linkable by both, so they cannot live in the plugin
  either (§2.11). The product id is the domain, the executable name is the front end, and the CLI passes only `NAME`.
- **Boundary**: the CLI is not a plugin and does not own a second command system for document operations; it is a host
  leaf (`createCliApplication`) in front of the same `CommandManager`, plus an explicit standalone action table
  (`CliActions`) for the file-based `convert` job.

### 2.2 The document owns the model; a command transforms it in memory

- **What**: `simplify` and `generate_normals` declare `document_types = { ModelDocument::kTypeId }`, read the
  document the dispatch resolved (`CommandExecutionContext::target()`), transform its `Model` through
  `<meshstudio/kit/Operations.hpp>`, and call `ModelDocument::commitChange()`.
- **Why**: `G1`, `G4`, `G12` — the document is the one owner of the open model; a command that took paths would
  duplicate the open/export boundary and could act on a file nobody has open. Typed requirements make "this command
  needs a model document" a fact the UI and CLI can see before the click.
- **Boundary**: the kit takes a `vn::models::Model&`; it does not know about documents, views or files.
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

- **What**: `export <output> [--format] [--encoding] [--scope all|selected]` reads the current document's `Model`
  and writes it with `kit::exportModel()`. The format defaults to the output extension and `--format` overrides it;
  `kit::resolveFormat()` is the ONE implementation of that rule, called by `kit::convert()`, by the export body and by
  the `convert` CLI action that reports the format it wrote. `--encoding text` is refused for a format whose
  `MeshFormatInfo::has_encoding` is false: the exporter would ignore the value, and a parameter that silently does
  nothing is not a value the domain has (`G4`). `--scope selected` derives a temporary `models::Model` through
  `models::ModelSubset` (`models-subset.md`) from the view selection: the selected node subtree, selected triangles
  or selected faces; edge-only selection is refused because mesh formats carry triangles. The derived model is never
  installed into the document.
- **Why**: `G4`, `G6` — a document holds a format-agnostic model, so the target format is a property of the export
  request, not of the document or of the operation that produced it. `export` is not `save`: it writes a NEW file and
  leaves the document's source and dirty state alone.
- **Boundary**: the format vocabulary is `vn::meshio`'s; `kit::formatNames()` and `kit::formatFromName()` iterate its
  `allFormats()` list, so the choices cannot drift from what can be written - a format added to meshio's table reaches
  the `--format` choice without an edit here. Selection stays view state; the command maps it to `ModelSubset` calls
  and leaves the document source/dirty state untouched.

### 2.5 An operation answers success, change and availability separately

- **What**: `kit::OperationResult` carries three facts: `ok` (it ran), `changed` (the model is different) and
  `implemented` (this build has the algorithm). ONE function reads them into a command answer -
  `commitModelEdit()` (`commands/ModelCommandSupport.hpp`) - as `Success` + `commitChange()`, `Success` without a
  change announcement, `NotApplicable` (not implemented here) and `Failed` (a real refusal). The four in-place
  commands call it; a command whose announcement is more than the commit (a progress band, a selection on the
  rebuilt scene) passes its own `announce` instead of copying the mapping.
- **Why**: `G4` — "nothing to do" is not a failure and not an edit. A model already at the requested ratio, or
  one whose grid cannot remove a triangle without destroying it, answers `ok` with `changed == false`, so the
  document is not marked dirty for an edit that did not happen; `implemented` keeps the "declared but not built"
  answer available for the next operation without inventing a command status.
- **Boundary**: `changed` is a fact of the kit, not a new command status; `NotApplicable` still means
  "understood, nothing went wrong, not available here" and the CLI still maps it to exit code 3.

### 2.6 The kit does not rescale geometry

- **What**: `kit::loadOptions()` sets `ScaleMode::Disabled`; the one loader (`kit::loadModel()`) and the opener both
  use it.
- **Why**: `G4`, `G10` — the loader's default `Auto` mode infers millimetres from the AABB and rescales, which is
  right for a robot package and wrong for an editor: a command must not change a vertex as a side effect.
- **Boundary**: an operation that genuinely needs unit conversion takes it as an explicit option, not as a side
  effect.

### 2.7 Orchestration is a session command, the REPL, or the explicit standalone convert action

- **What**: interactive sequences are the REPL (`open_document type=model input=file:a.obj` → `simplify
  --ratio 0.5` → `export b.stl`), whose dispatcher re-resolves the current document per line. The one-shot path is
  `convert`, an explicit standalone `CliProductAction` in `src/apps/meshstudio/cli/CliActions.cpp` (not a
  `CommandManager` command): `meshstudio-cli convert <input> <output> [--format] [--encoding] [--simplify <ratio>]
  [--normals <none|smooth|flat>]` declares its `CommandParameterSet` parameters and `output`/`format` outputs, runs
  before `Application`, plugins, config or a document exist, and its typed handler composes the kit's `loadModel()`,
  optional in-memory operations and `exportModel()` (through `kit::convert()` / `runOperations()`) with
  `context.progress.range()`. The framework parses/helps/renders and owns the action lifecycle (`appfw-cli.md`);
  `--simplify` and `--normals` run in the fixed order simplify then normals.
- **Why**: `G1`, `G4`, `G12` - the REPL's per-line target resolution is the framework's sequence driver, and session
  commands own the open document. A one-shot batch job has no document, opens and exports files explicitly and must
  work on a headless console; declaring it as an explicit product action rather than a command keeps document
  requirements out of the keyless path and keeps the command registry session-only. `executeChild` passes the
  parent's fixed target, so a parent cannot hand a just-opened document to a child; the action uses the kit directly.
- **Boundary**: no filter graph today, and the batch chain's order is fixed rather than declared per call. The
  in-memory form of that chain is `kit::runOperations()` over `Operation` objects (§2.15), which `convert` uses; it is a
  list, not a graph. A command name is never an action; `exec convert` is unknown.

### 2.8 What the shape borrows from MeshLab and other tools

- **What**: a mesh tool exposes named operations (MeshLab filters, Blender operators, VTK filters) that act on the
  open mesh, plus a batch front end (MeshLab's batch mode) that composes open + filter + export.
- **Why**: `G6`, `G9` — the command model already is the session catalogue (name, parameter declaration, body,
  dispatch), so mapping a document operation to a `Command` gives the GUI a menu entry and the REPL a command; the
  standalone `convert` product action is the batch composition.
- **Boundary**: no filter graph; each command is one operation on the current model, the chain is the REPL or the
  standalone batch action. A sequence has ONE implementation: `kit::runOperations()` over `Operation` objects (§2.15),
  which `convert` uses and a C++ consumer calls directly.

### 2.9 Simplification is vertex clustering, not edge collapse

- **What**: `kit::simplify` clusters a mesh's vertices into the cells of a grid spanning its bounding box; each
  occupied cell becomes one vertex (the average of the vertices in it), collapsed and repeated triangles are
  dropped, and the grid resolution is the one whose triangle count lands closest to `ratio * triangleCount()`.
- **Why**: `G10`, `G11` — a clustering pass is linear, deterministic (same input and ratio, same mesh), cannot
  flip a triangle or create a non-manifold edge, and needs no priority queue or half-edge structure. A greedy edge
  collapse reaches a closer ratio but needs a topology with adjacency, a validity check per candidate and a
  tie-break that is easy to get wrong; that is a later replacement behind the same `kit::simplify()` contract, not
  a prerequisite.
- **Boundary**: the ratio is a TARGET the grid can only approximate; a mesh too small for the grid is left
  untouched and the result says `changed == false`. The source's normal channel is re-authored on the reduced
  triangles when it had one (the old normals describe triangles that no longer exist).

### 2.10 The product puts its editing commands on an Edit tab and its file commands on Backstage

- **What**: `installMeshStudioRibbon()` adds an Edit tab after the shell's View tab with two groups: `Document`
  (`reload_document`, first) and `Mesh` (`simplify`, `generate_normals`, `delete_triangles`, `merge`,
  `frame_selection`).
  `installMeshStudioBackstage()` adds ONE page to the shell's Backstage - `Export` (role `Export`, `export`) - with a
  command-bound entry; the page carries provider `meshstudio` and is withdrawn in the plugin's `unload()`. The `Open`
  page beside it are the shell's (`app_shell::FilePages`): they are built from the model type's readable/writable
  formats (`DocumentFileFlow::openFilters()` / `saveFilters()`) and its inline-SVG icon
  (`DocumentTypeRegistration`), so this product contributes no Open or Save page of its own.
- **Why**: `G4`, `G12` — a command already carries its own name, description and requirement; a button or a Backstage
  entry that binds the name inherits the enabled state, the tooltip and the refusal reason, so neither surface has a
  second copy of "can this run now". `G5` — the presentation lives in the product plugin, next to the commands it
  names. A tab names what it edits and a group names the kind of edit it holds: `Mesh` is the algorithms, and
  `Document` is the action that resets this document's content to its source, which is an edit of this document
  rather than a file operation (`meshstudio-reload.md` 2.6). A button that CHOOSES a file is a file operation, which
  is what the Backstage is for (`.ai/design/appfw-backstage.md` roles `Open`/`Export`). Nothing about the camera is
  here: "turntable or trackball" is an application PREFERENCE (`graphics-navigation.md` 2.13) that the shell states
  in the configuration window, so a product with a 3D area contributes no camera control (`appfw-app-hosts.md` 2.17).
- **Boundary**: the plugin declares `app_shell` as a dependency, so the shell's tabs and Backstage exist before the
  product contributes to them; a host without a main window (the console) builds neither and reaches the same
  commands through `CommandManager`. A host whose shell builds no Backstage gets no pages (the installer returns
  empty owners) rather than a second navigation surface. Product tabs are editing only: a view concern (a camera
  metaphor) belongs to the shell, and a document concern stays with this plugin. The product's pages own
  no commands: `removePages("meshstudio")` leaves the shell's pages alone. The icons are the product's own
  resources (`res/res.qrc`, prefix `/meshstudio/icons`).

### 2.11 The algorithms are a library; a command is only an entry point

- **What**: the mesh algorithms are compiled into `meshstudio::Kit` (`src/apps/meshstudio/kit`), which the content
  plugin, both front ends and the suites link. `ModelDocument` is NOT part of it: the document type belongs to the
  plugin that registers it, because it exists only as a document of this host. A command keeps the declaration
  (name, parameters, requirements), the history/cancellation identity and the ribbon/CLI binding; its body calls the
  kit.
- **Why**: `G2`, `G10`, `G12` — a plugin is a `MODULE` (`vn_add_plugin`), so no other image can link it and an
  algorithm inside one exists only through plugin registration; a header-only layer would instead be one image per
  consumer with no ABI between them. Domain policy (what a ratio means, which simplification) is product
  vocabulary, not an extension point. Decisions and rejected alternatives:
  `ADR-2026-12-01-meshstudio-business-is-a-product-library.md` (the library exists) and
  `ADR-2026-12-04-meshstudio-algorithms-are-a-library.md` (what it holds and what shape an algorithm takes).
- **Boundary**: the kit is the product's SDK, not a framework module. Its headers live in `kit/sdk/meshstudio/kit/`,
  install to `<prefix>/include/meshstudio/kit/`, and the target is exported as `meshstudio::Kit` in the product's own
  package (`find_package(MeshStudio)` - one package per product, created by `vn_begin_product(... PACKAGE MeshStudio)`),
  with `MESHSTUDIO_KIT_ABI_VERSION` stating the binary contract; it is NOT
  in `VineTargets`, because that set is what every consumer of the framework receives. `vn_add_library` reads that
  scope from the directory - this one is inside the product root `vn_begin_product(meshstudio)` opened - so the
  CMakeLists states only the link line. It links `vn::Models`, `vn::MeshIO` and `vn::Brep` publicly
  (`vn::brep::TessellationOptions` is the B-rep precision parameter of `loadModel()`), plus `vn::BrepIO` and
  `vn::Geom` privately (the STEP reader and the bounds walk), and NOT `vn::Appfw` or `vn::Graphics` - that absence is
  what lets a test, a tool or a third-party plugin run an algorithm with no document and no scene. It is marked
  `VN_HOST_SHIPPED`, so the host carries the one copy in `lib/` instead of a plugin-private one. No action layer sits
  above `Command`: the two levels are distinguished by what an execution targets, not by a second table (`M3` is what
  a real flow needs). The in-memory composition a C++ caller gets is `Operation` + `runOperations` (§2.15); it is not
  an action layer - it has no name resolution, no requirements and no history, which stay `Command`'s.

### 2.12 Selection and visibility are view state addressed by a model index

- **What**: `ModelRenderView` holds `selectedNode()` (a `Model` node index, or none) and the set of hidden node
  indices. A click maps the hit geometry to the model node that draws it and selects the whole part; the view
  highlights every leaf of that node, and re-applies the highlight after a rebuild. The structure panel reads and
  writes the same state. `graphics::SceneBuild::nodes` is the table that makes the mapping possible: one scene
  node per model node, by the model's own index.
- **Why**: `G4`, `G11` — the scene is rebuilt on every content change, so a scene-node pointer held as "the
  selection" would dangle; the model index survives, and the view re-resolves it (clearing it when that part is
  gone). `G13` — clicking, hiding and framing are "how the model is looked at", not "what the model is": the
  document stays clean and no undo entry is spent on them.
- **Boundary**: no selection state enters `graphics`, `models` or the document. Domain-agnostic mechanics live in
  `appfw` (`appfw-selection.md`): `SelectionMode`, the shared modifier mapping, `SelectionDomainLayout`/
  `SelectionDomainState`, `SelectionSet`/`OrdinalSelectionSet` and `SelectionChange`. A command obtains the view as
  an ability (`gui::targetView(target)` then `dynamic_cast<ModelRenderView*>`) and refuses with `NotApplicable` when
  the target is not one. Triangle selection is designed in `meshstudio-editing.md` 2.2 (`(entry index, triangle
  ordinal)`), and B-rep face/edge selection plus per-placement highlight in `brep-display.md` 2.6-2.8 (`(kind,
  ordinal)` over the paired `brep::TopologyMap` with one active selection domain); all of it stays view state, while
  this state names whole parts. `ModelSelection` uses the framework domain layout: `Part` and `Triangle` are each
  exclusive groups and `Face`/`Edge` share the element retention group; `Replace`/`Add`/`Toggle` clear other groups
  and activate their domain, `Remove` only deletes from its domain; the selection domain is switchable by the
  structure panel's combo, keys `1`-`4`, or `setActiveSelectionDomain()`, and a topology-backed document opens in
  Face (a topology-less model opens in Part; losing the map returns an element domain to Part).

### 2.13 The structure panel reads the model's own node tree

- **What**: `ModelStructurePanel` is a dock `Control` (panel id `meshstudio.dock.model_structure`, registered with the
  window's `DockPanelManager`) that lists the CURRENT document's node tree in pre-order — the
  node's name, the triangles that node itself draws, and a visibility checkbox — plus readouts for the model's box
  size in the source's units (`kit::modelBounds`), the active selection domain (`Part`/`Face`/`Edge`/`Triangle`
  combo) and the active domain's selection (part name or triangle/face/edge selected/total count). Clicking a row
  selects the node, toggling a checkbox hides or shows it, choosing a selection domain switches the view's active
  domain, and the panel re-reads on `changed` and on the view's selection/element/triangle/selection-domain
  signals.
- **Why**: `G1` — the open set already has its UI (the tab strip) and the parts already have their owner (the
  model's node tree), so a second list of documents or a scene-derived parts list would be a copy. `G11`, `G12` —
  the panel is where "what is this file made of" is answered, and it is the first reader of `model->nodes()` and
  of the picker.
- **Boundary**: the panel owns no state. It resolves the current view through the window on every refresh (it
  stores no view pointer), and it acts on nothing when the central area shows a different document. Measurement is
  a read-only query on the model; the box of a built scene stays `graphics::Scene::boundingBox()`.

### 2.14 The GUI reaches a command's parameters through the declaration

- **What**: a ribbon button runs its command through `vn::appfw::gui::executeCommandFromUi()`, which asks for the
  declared parameters through the framework's generated form: `simplify` asks for its `ratio`, `generate_normals`
  for its `mode`, `export` for its output path (a save dialog filtered to that format's own extension) and, in the
  formats that have both encodings, its encoding. `export` declares one parameter SET per writable format
  (`meshio::allFormats()`, each spelled by `meshio::formatName()`), so the form's set drop-down IS the format picker
  and the chosen set's name is the format the command writes (`CommandArguments::setName()`;
  `appfw-command-arguments.md` 2.16 / F8) - a spelling never shows an option it would ignore. The product
  contributes only the declaration (`parameterSets()`: name, kind, default, choices, description, path filters) and
  reads `CommandArguments` in its body exactly as the CLI does.
- **Why**: `G1`, `G7` — the declaration already states name, kind, default and choices for four readers (dispatch,
  usage, the console prompt, completion); a dialog written per command would be a second declaration that drifts.
  `G5` — the values a click sends are the values the CLI can send, so the product states no widget.
- **Boundary**: the form is the framework's (`appfw-command-arguments.md` F16); the product states defaults and
  bounds, and a bound such as `ratio` in (0, 1] stays in the command body, where it answers `InvalidArguments`.
  `frame_selection` declares no parameters, so it runs without a form. The shell's `open_document` is reached
  from the Backstage's Open page rather than a ribbon button, where the shell's `OpenDocumentForm` (the file picker
  with the app-wide readable formats) answers `--input file:<path>` and the suffix selects the `model` type and
  format; `export` is reached from the Export page — the generated form is the same one a ribbon button would have
  opened (§2.10). There is ONE open command: a second command that asked for the path itself would be a second
  declaration of the same parameter collection, so the Open page binds `open_document` with no values.

### 2.15 An operation binds an algorithm to its parameters

- **What**: `kit::Operation` (`Operation.hpp`, which also holds `OperationResult`) is one configured algorithm: a
  `name()` and a `const apply(Model&)`. The built-ins are one class per header — `SimplifyOperation`,
  `GenerateNormalsOperation`, `DeleteTrianglesOperation`, `MergeOperation` — each holding its options value (and a
  COPY of the references the two set-taking operations use) and applying the free function.
  `kit::runOperations()` applies a list in order and stops at the first refusal. The free functions remain the
  algorithms and the non-polymorphic entry point.
- **Why**: `G3`, `G4`, `G9` — the kit is the product's SDK, and a consumer that is C++ rather than a command line
  configures a step once and applies it to several models; an ordered, heterogeneous list is what lets a batch tool
  be a loop over its own configuration instead of a hand-written call sequence. The object is not a second
  algorithm: it holds options and calls the function, and one file per operation keeps "what this step is"
  readable (`G1`, `G12`).
- **Boundary**: an operation transforms a model in place; a read-only query (`modelBounds`), a per-`Mesh` helper
  (`smoothNormals`) and I/O (`loadModel` / `exportModel` / `convert`) are not operations. `apply()` is `const` and
  the class owns no model or per-run state, so one instance is reusable. Collection arguments are copied when the
  operation is configured; `MergeOperation::apply()` reports only the `OperationResult`, because the merged node's
  index is a view concern a chain has no target for. The full argument:
  `../decisions/ADR-2026-12-04-meshstudio-operations-are-configured-objects.md`.

### 2.16 Progress and cancellation are one borrowed `vn::progress::ProgressRange`

- **What**: the run-scoped seam between a caller that has progress and cancellation and a kit that must not know
  appfw is `vn::progress::ProgressRange`, passed BY VALUE and consumed by the call. A `LongRunning` command takes the
  progress surface of its own execution (`CommandExecutionContext::progress()`), starts its one scale
  (`beginOperationProgress()`), carves the worker stage and the install stage out of it (`appfw/CommandProgress.hpp`,
  `2.17`) and hands the worker stage's range to the kit. The kit opens its own `ProgressScope` from that range and
  decides how its work divides the portion, so the caller only states how much of its own scale the call owns
  (`G1`, `G4`). The range also carries cancellation: its indicator observes the execution's own stop source, so the
  kit's `isCancelled()` IS the command's Cancel button, with no token handed in beside it. An empty range means "not
  observed" - the scope is detached and every report is a no-op - so a caller with no host still runs one code path.
- **Why**: `G1`, `G6` - one progress vocabulary, not two: the four hand-written "slice a fraction into a band"
  helpers (the band lambda in `runOperations`, another in `convert`, `readModelFile`'s `×0.8`, `runOnWorker`'s
  monotonic clamp) all re-derived what `ProgressScope::next()` already owns. `G10` - the reader is the one that knows
  where it is, so it owns the split: `MeshLoader` reports byte-level read progress and reports its build per mesh,
  while `simplify` and `generateNormals` weight their work by triangles.
- **Boundary**: the seam is NOT a second `ProgressHost` - no registry, no stack, no signal - and neither a
  `ProgressIndicator&` nor a `ProgressScope&` appears in a public signature: an indicator OWNS a scale, and a scope
  would push an operation's internal phase split back onto its caller. The kit may depend on the base progress module
  directly (`base-progress.md` 2.7 names a loader and a kernel as consumers); `MESHSTUDIO_KIT_ABI_VERSION` 3 marked
  the change from the previous `OperationContext` (revision 2); revision 4 makes `loadModel()` return `brep::TessellatedModel`
  (the model plus its optional `brep::TopologyMap` sidecar). `export` stays non-`LongRunning` until meshio's
  exporter grows a seam of its own.

### 2.17 Opening a model: read on a worker, create the document on the application thread

- **What**: the shell's `open_document` is `LongRunning`. It resolves the source's readable format
  (`DocumentFileFlow::readerForOpen()`, the type's registered meshio format selected by a named format or the file
  suffix) and runs that format's `read` on a
  worker (`MeshStudioPlugin.cpp`: `readModelFile(path, ProgressRange)` - the kit's `loadModel(path, range)` plus the
  viewer's read rules: the triangle-mesh acceptance and the smooth-normal fill), and then resumes on the application
  thread to install the document through `openFormatPayload()`. The payload that carries the result is
  `ModelDocumentPayload` (`ModelDocumentPayload.hpp`): the already-read `Model` plus the display name the read
  computed, opened by its registered opener. `reload_document` resolves the same reader through
  `DocumentFileFlow::readerForOpen()` with the document's recorded format (falling back to the type-scoped suffix when
  none was recorded) and runs the same `read`, so opening and reloading cannot disagree about the
  slow half (`G1`, `G5`). A successful open reports the document it created as two declared outputs - `document`
  (title) and `type` (type id) - so `meshstudio-cli open_document model bunny.obj` prints `document: ...` /
  `type: ...`, and a parent command can read them by name (`appfw-command-arguments.md` F15). The CLI has no special case for opening: it renders the
  command's own result (`app-vntest-cli.md` 2.8). The run is ONE scale with two stages
  (`appfw/CommandProgress.hpp`): the worker stage owns `kWorkerStageShare` of it - the loader owns its first `0.9`, inside
  which its byte-level read and its per-mesh build report through the very range it was handed, and validation plus
  normal authoring own the last `0.1` - and the install stage owns the rest, closing only when the document is
  created, shown, its scene built and its first frame drawn. Each stage announces its own label
  (`Opening <file>`, then `Building the scene`); the bar offers Cancel (the range's cancellation) and the task list
  shows the task's title (the command description).
- **Why**: `G2`, `G5`, `G7` - the read is the slow half and it touches no application-thread state, so it is what
  moves off the thread; the document, the open set and the events a view subscribes to are application-thread
  state, so they stay on it (`appfw-command-manager.md` 2.9). Splitting it this way makes the bar actually paint:
  a synchronous load on the application thread would keep the event loop from drawing the bar it is reporting
  into. The read rules are NOT duplicated for the worker: `readModelFile()` is the one implementation, shared with
  the file payload's opener and with `reload_document`, and the loaded payload only carries its result (`G1`). The
  acceptance rule itself (`prepareModelForViewer()`, `ModelRead.hpp`) is enforced at every document door, so no
  payload can carry a model the viewer cannot draw, whatever produced it (`G1`, `G4`).
  `G4` is why the install gets a band of its own: 100 % means the work is done, so the bar must not report it while
  the scene is still being built on the application thread - before the split a large model's bar reached 100 % and
  then sat there, which reads as a hang.
- **Boundary**: `MeshLoader` reports byte-level progress through an assimp IO proxy and stops through the same
  proxy - a stop ends the read between 256 KiB slices - so a long read can be stopped and answers
  `IoError::Cancelled`; the build checks the same handle per mesh, so a stop that arrives after the bytes are in is
  answered too; a stream entry (a package
  entry) still reports its read as one step because a stream carries no length to divide. `export` stays
  synchronous (meshio's exporter has the same shape). `reload_document` resolves and runs the same
  format `read` (`meshstudio-reload.md` F3), so the two commands cannot disagree about the slow half, the worker hop
  or the two-stage scale; what differs is the install half (create a document vs adopt a source model into the one
  already open). `simplify` shares the split too: its
  algorithm owns the worker stage and `commitChange()` - which rebuilds the view's scene - runs under the install
  stage, so a command that hops never closes its scale before the application-thread half is done.

### 2.18 The viewer reads without a content cache, and reads once

- **What**: `kit::loadOptions()` sets `MeshLoader::Options::content_cache` to false, so every open, reload and
  file-payload read builds a fresh model. A loader with the cache off also skips the content fingerprint, so a file
  is read once per open instead of twice.
- **Why**: `G1`, `G4`, `G10`. A cache hit answers the very object an earlier read answered - meshio states it and
  `ModelLoadTest.KeepsEveryPartAndItsMaterial` pins it - and the document MUTATES the model it holds in place
  (`simplify` and `generate_normals` rewrite its arrays). A loader kept across opens would therefore hand a later
  open or reload the edited model under the original file's key, so `reload_document` would silently stop undoing
  edits; `meshstudio-reload.md` 2.2 already rejects an in-memory pristine copy for the same reason. The second cost
  is the fingerprint itself: it is a full pass over the file taken before the parser starts, so an open paid two
  reads and the bar sat at zero through the first one.
- **Boundary**: meshio keeps the cache ON by default for a caller that keeps one loader and treats a loaded model as
  immutable (tests, batch tools). The product states its choice in ONE place (`loadOptions()`), so no command or
  opener picks a policy of its own, and a cache that could hand out a model without aliasing (a parsed-scene cache)
  would change that one line rather than the chain.

### 2.19 A launched file is opened by the open flow, after the boot (G1, G3, G6, G11)

- **What**: the GUI process's positional arguments are opened by dispatching the shell's `open_document` once
  per file, in command-line order, after the boot ended. `MeshStudioPlugin::subscribeLaunchedFiles()` connects to
  `Application::bootFinished()`; the handler reads `parseGuiInvocation().files` and starts `openLaunchedFiles()`
  (`LaunchedFiles.hpp`), a coroutine that awaits each `executeCommandAsync(u8"open_document",
  {type = "model", input = sourceText(fileSource(path))})` and shows a non-success answer through
  `presentCommandResult()`. The last file that opened stays current; a failed file does not stop the rest; a
  cancelled run does.
- **Why**: a launched file must get what a click in the Open page gets - the worker read, the two-stage progress bar,
  the cancel button, the history entry and the failure sentence - and those are the command's (`2.17`, `F16`), not a
  second reading path's (`G1`, `G6`). The boot's progress sink is closed and the main window is up at
  `bootFinished()`, which is the first moment a top-level command is admitted (`appfw-startup-phases.md` F8, N6), so
  the file is read while the window paints instead of holding the boot (`G3`, `G10`).
- **Boundary**: the shell owns the open command and the framework owns the beat and the command line grammar
  (`appfw-app-hosts.md` 2.18); this product supplies the type id and the path's source text. A console host is never
  served: its own command line names its source, so `load()` subscribes only in its `HostCapability::Widgets` branch
  and the subscription helper does not re-ask a capability its caller already established. The launch has no
  separate "recent files" or single-instance behaviour - a second launch is a second process.

### 2.20 A plugin's `Model` becomes a `model` document through the kit's published payload (G1, G5, G9, G13)

- **What**: `meshstudio::Kit` publishes `ModelDocumentPayload` (`<meshstudio/kit/ModelDocumentPayload.hpp>`, in
  `meshstudio::kit`): a `vn::Object` payload carrying `display_name` and `vn::sptr<vn::models::Model> model`. It is
  the `model` type's **one content payload**, used in both directions: the meshstudio plugin registers the opener for
  it (`openModelDocumentPayload()`, beside `openLoadedModelPayload()`: a null model is refused, the model goes
  through the ONE viewer acceptance rule `prepareModelForViewer()`, and the opener builds the `ModelDocument` with no
  source) and registers the type's `content` callback (`DocumentTypeRegistration::content`) returning a payload
  wrapping the document's current `Model`. A plugin that read a `Model` with its own API opens it with
  `DocumentManager::open(&payload)` and, when it wants the new document selected, `setCurrent()`; a plugin that
  writes a format for `model` registers it through `DocumentManager::registerFormat()` with `read` returning a
  `ModelDocumentPayload` and `write` receiving one (appfw-document-model.md 2.12). MeshStudio registers the meshio
  formats for `model` the same way (`read` = `readModelFormatPayload()` -> `ModelDocumentPayload`; `write` =
  `kit::exportModel` over the content payload); the shell's `open_document` is the open flow (suffix -> `readerForExtension()`,
  worker read, `openFormatPayload()` + `setCurrent()`), and `reload_document` resolves the format by the document
  source's suffix (`readerForExtension()`), reads on a worker and adopts the payload's model into the existing
  document.
- **Why**: `G13` - the format implementation stays the plugin's, but "a `Model` becomes a `model` document" is the
  type owner's question and the owner is MeshStudio; publishing the payload in the product's SDK (`meshstudio::Kit`,
  which a plugin already links for the algorithms) is the one seam that lets another plugin hand over a `Model` or
  take one for writing without learning `ModelDocument`, without appfw learning a format, and without meshio becoming
  a plugin registry. `G1` - the opener stays the only door that builds a `ModelDocument` and
  `prepareModelForViewer()` stays the one acceptance rule; `G9` - the SDK gains a value type, not a format list.
- **Boundary**: the payload carries NO source: a format-opened document records the source in `openFormat()`
  (`meshstudio-reload.md` 2.2), and a document built from the bare payload has no origin, like the in-memory
  `MeshPayload` door; a plugin whose format owns its save/reload runs those as its own commands with its own API
  (reading again and opening again through this payload). The kit stays appfw-free: the payload is a plain `Object`
  value and the open/format registration is appfw on the application thread - no appfw header in the kit and no
  document class in the SDK; `open()` does not change `current()`, so the caller decides whether to select.
  `ModelDocumentPayload` carries one paired content value (a `models::Model` plus its optional `brep::TopologyMap`) for one
  document type - it is not a registry: no extension, no format id, no reader or writer.
- **Price**: `G10` - one `Object` type, one opener registration and one `content` callback; nothing per format.
  `G14` - the type carries its own metadata (`VN_OBJECT_META_DECL` in the SDK header, `VN_OBJECT_META_IMPL` in one
  kit translation unit) so the opener and every caller see the one `Type` it was registered under; adding a class
  changes no existing layout, so `MESHSTUDIO_KIT_ABI_VERSION` does not move.

### 2.21 A STEP file opens through a registered format and the precision set before the open

- **What**: the `model` type gains a readable `step` format (`stp`, `step`) whose `read` runs `readModelFile()` with
  the precision `stepTessellationOptions(config)` reads from the configuration (`meshstudio.step.deflection` /
  `meshstudio.step.angle`, registered by `registerStepPrecision()` under the product's `Mesh Studio` tab and `STEP`
  group). `kit::loadModel()` recognizes a B-rep input through `vn::brepio::formatFromPath()`: a fresh
  `vn::brepio::BrepLoader` reads the solid with the read band's `ProgressRange` (a STEP parse reports the bytes
  OCCT's scanner pulls through the stream, its OCCT translation reports progress, and both observe the stop),
  `vn::brep::tessellateToModel()` turns it into one solid node over bounded face/edge chunk entries paired with a
  `brep::TopologyMap` using the `vn::brep::TessellationOptions` the caller passed (defaults on the no-options
  overload; the product's STEP precision helper also requests edges), and the loader's cached `BrepShape` is dropped
  (`loader.clearCache()`) before the read returns, so the model and the document hold meshes and the topology map
  alone. `readModelFile()` transports `{model, topology_map}` into `ModelDocument`'s one paired slot and slot revision. The format is registered only when `BrepLoader::supportedExtensions()` is non-empty, so a build without
  OpenCASCADE offers no STEP file in a picker. `convert` and the file payload door read STEP through the same
  `kit::loadModel()`.
- **Why**: `G1`, `G4`, `G5`, `G10`, `G14` - "a model file becomes a model" is still one rule (`readModelFile()`), and
  the STEP format is just another registered format, so the shell's open flow, the Open page filters, the Recent page
  and `reload_document` reach it without a product command. The precision is state the reader consumes at open time,
  so it belongs in the one configuration the Settings window edits; a second channel (a dedicated dialog or a
  per-command option) would be a second place to state the same number. The `BrepShape` is a parse product with no
  reader after the face meshes exist, so keeping it in the model would pay its memory for the whole session (`G10`).
- **Boundary**: the kit exposes the precision through `loadModel(input, brep_tessellation, progress)` (using
  `vn::brep::TessellationOptions`, the brep module's own vocabulary, with `vn::Brep` PUBLIC and `vn::BrepIO` PRIVATE
  on the kit). The plugin owns the configuration keys and the format registration (`ModelStepFormat.hpp`); the kit knows no
  config key and no document. The solid's lifetime is the call: `loadModel()` creates its loader locally, clears its
  cache right after `tessellateToModel()`, and returns the paired model and optional topology map. The read band's range goes to the loader,
  which decides how its parse and OCCT translation divide it (`meshio-brepio-design.md` 2.7).

### 2.22 The product plugin is layered by subject: document, selection, scene, highlight, view

- **What**: the meshstudio plugin keeps one owner per subject, all header-only product code:
  - **Data**: `ModelDocument` is the only content owner (paired slot, counts, revision, change broadcast); `ModelRead`
    owns the single "a model file becomes a viewer model" rule (`readModelFile()`), the viewer acceptance rule
    (`prepareModelForViewer()`) and the one format-read packaging (`readModelFormatPayload()`);
    `ModelDocumentOpeners.hpp` exposes the one document door `openModelDocument()`, which every payload opener and
    format payload passes through (`singleMeshModel()` wraps a memory mesh into the one model shape).
    `ModelPayloads.hpp` carries values only.
  - **Interaction**: `ModelSelection` owns the complete headless selection state (`SelectionDomain`, node,
    `SelectionSet<TriangleRef>`, face/edge `OrdinalSelectionSet`, topology-map pairing), composing the shared
    `appfw::SelectionDomainState`/`SelectionMode`/`SelectionChange` mechanics (`appfw-selection.md`);
    `ModelPickTool` owns click/key routing. `ModelRenderView` only installs the tool, resolves a
    hit through the display map, forwards selection operations, and turns `SelectionChange` into its public
    signals, highlight refresh and frame request.
  - **Rendering**: `ModelDisplay` partitions model entries into face/edge placements; `ModelElements` maps
    placements to element addresses and plans `None`/`All`/`Partial` highlights; `ModelScene` builds the face/edge
    roots, node tables, base materials and depth/line states; `ModelHighlight` owns every scene mutation of
    highlighting (overlays, per-leaf bindings, restore) and its caches.
  - **Editing**: `ModelCommandSupport.hpp` owns the command-side target casts (`targetModel()`,
    `targetRenderView()`), the standard no-document refusal (`noModelDocument()`) and the one
    `OperationResult` -> command-answer mapping `commitModelEdit()` (with an explicit `TopologyUpdate` overload);
    commands keep only their declaration, parameters and kit call.
- **Why**: `G1`, `G5`, `G11`, `G12` - before this split one 1,800-line view owned scene construction, material
  policy, selection state, domain transitions, highlight overlays and signal interpretation, while document creation
  and format reading each repeated the acceptance and payload steps. One subject per type makes a change land in one
  file, makes the headless rules testable without Qt or a render backend, and makes the view a presentation adapter
  rather than a second state owner.
- **Boundary**: these are product-internal headers, not framework types (`G8`); `ModelSelection` is headless and
  knows neither Qt nor graphics, `ModelHighlight`/`ModelScene` know graphics scene facts but not documents or
  widgets, and only `ModelRenderView` touches the render control and emits view signals. Selection mechanics come
  from `appfw::Selection.hpp`; no document, model or graphics API changes for this split. `ModelRenderView`'s
  selection API was renamed to the shared vocabulary (`activeSelectionDomain`/`setActiveSelectionDomain`/
  `activeSelectionDomainChanged`, `selectElement(address, SelectionMode)`, `selectTriangle(entry, triangle,
  SelectionMode)`); `clearSelection()` clears every selection domain and keeps the active domain.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Console front end | `meshstudio-cli` declares its standalone `convert` product action explicitly, runs it before the host, and boots the framework/plugin/`CommandManager` for session commands | in place |
| F2 | Open a document | `open_document type=model input=file:<path>` opens a mesh file through the `model` type's registered formats as the current `model` document | in place |
| F3 | Simplify the current model | `simplify [--ratio]` clusters the current document's triangles towards the ratio | in place |
| F4 | Generate normals | `generate_normals [--mode]` authors smooth or flat normals on the current document | in place |
| F5 | Export the current model | `export <output> [--format] [--encoding] [--scope all\|selected]` serializes the current document or its selection | in place |
| F6 | Standalone convert action and chain | `convert <input> <output> [--format] [--encoding] [--simplify] [--normals]` is an explicit declared `CliProductAction` (not a command) composing load → (simplify → normals) → export with framework parsing/help/result/lifecycle (`appfw-cli.md`) | in place |
| F7 | Content-change broadcast | `commitChange()` recounts, marks dirty, triggers `changed`; view rebuilds, panel refreshes | in place |
| F8 | Algorithm kit and registration | `kit::loadModel` / `exportModel` / `simplify` / `generateNormals` / `smoothNormals`; `VN_DECLARE_COMMAND` registers each session command | in place |
| F9 | Edit ribbon tab and file Backstage | the product adds an Edit tab with `Document` (reload) and `Mesh` (simplify / normals / delete / merge / frame) groups and its `Export` Backstage page; the shell's `FilePages` builds `Open` from the model type's readable formats with a file suffix | in place |
| F10 | Structure panel | the current document's node tree with per-part visibility, the model's size, the selection-domain combo and the active-domain selection readout | in place |
| F11 | Frame the selection | `frame_selection` aims the camera at the selected part's world box | in place |
| F12 | Select and delete triangles | Ctrl+click toggles a triangle in the view; `delete_triangles` rebuilds each affected entry from its survivors and prunes an entry whose last triangle went | in place |
| F13 | Merge parts | `merge --scope selection\|model` flattens the selected part or the whole model into one node with one entry per material | in place |
| F14 | Composable operations | `kit::Operation` and its four concrete classes hold their parameters and apply the free functions; `kit::runOperations` runs an ordered list and names the step that refused | in place |
| F15 | Simplification progress and cancellation | `simplify` reports per-mesh/per-pass progress and honours the ambient host's cancel token; `SimplifyCommand` is `LongRunning` | landed |
| F16 | Opening progress | `open_document` reads through the type's format on a worker into the first stage of one scale (loader, validation, normals) and installs the document, its scene and the first frame in the second, so the bar reaches 100 % with the picture; the document is created back on the application thread from the format's `ModelDocumentPayload` | landed |
| F17 | Files launched with the process | the GUI opens each positional file by running `open_document` once (type `model`), in order, from `Application::bootFinished()`; the command supplies progress, cancel, history and the failure sentence | landed |
| F18 | Plugin model payload | `meshstudio::kit::ModelDocumentPayload` + the `model` type's opener and `content` callback: a plugin hands over a `Model` and gets the ordinary `model` document, or takes the `Model` of one to write its own format | landed (2026-12-22) |
| F19 | Open a STEP model | the `model` type's readable `step` format (backend-gated) reads a STEP file through `kit::loadModel()` into one solid node over bounded face/edge chunk entries paired with a `brep::TopologyMap`, using the precision configured before the open; the BrepShape is released inside the load | landed (2026-12-25) |

### 3.2 F1 Console front end

- **Behaviour**: `src/apps/meshstudio/cli/main.cpp` passes its declared `convert` product action table to
  `apps::runCliFrontEnd()`, which supplies the product crash hook to `appfw::runCliFrontEnd()`. The framework runner
  validates/parses the invocation, answers `--version` / `--help` / product-action help and runs declared product
  actions before an application exists, installs console logging, builds the console host for session actions and maps
  results to exit codes (`appfw-cli.md` 2.6). The host declares `HostKind::Console` and no `Widgets`; the product plugin
  loads and registers its session commands only through `exec`/the REPL.
- **Constraints**: `C1`, `C2`.
- **Requirements**: `R1`, `R2`.
- **Acceptance**: `T1`, `T2`.

### 3.3 F2 Open a document

- **Behaviour**: `open_document type=model input=file:<path>` reads the file (on a worker through the model
  type's format `read`, reporting progress - `2.17`, F16), opens the payload through the type's registered opener
  (`ModelDocumentPayload`) and sets the document current (`openFormatPayload()` + `setCurrent()`). The command
  declares no document requirement. The success result names what it created: `document` (title) and `type` (type
  id) declared outputs.
- **Constraints**: `C6`, `C17`.
- **Requirements**: `R3`, `R19`.
- **Acceptance**: `T6`, `T27`.

### 3.4 F3/F4 Processing commands

- **Behaviour**: `simplify [--ratio]` clusters the current document's meshes towards `ratio`; `generate_normals
  [--mode]` replaces each mesh's normal channel (smooth) or rebuilds it as a flat-normal triangle soup (flat).
  Both declare `document_types = { "model" }`, read the resolved document, call the operation on its `Model`, and
  call `commitChange()` only when the operation reports `changed`.
- **Constraints**: `C3`, `C4`, `C9`.
- **Requirements**: `R4`, `R5`, `R10`, `R11`.
- **Acceptance**: `T4`, `T5`, `T7`, `T11`, `T12`, `T13`.

### 3.5 F5 Export the current model

- **Behaviour**: `export <output> [--format] [--encoding] [--scope all|selected]` serializes the current document's
  model. The format is `--format`, else the output extension; `--encoding text` picks a text variant where the format
  offers both. `--scope selected` exports the selected node subtree, selected triangles or selected faces through
  `models::ModelSubset`; an edge-only or empty selection is refused with `NotApplicable`.
- **Constraints**: `C4`, `C10`.
- **Requirements**: `R6`.
- **Acceptance**: `T8`, `T38`.

### 3.6 F6 Standalone convert action and chain

- **Behaviour**: `convert <input> <output> [--format] [--encoding] [--simplify <ratio>] [--normals
  <none|smooth|flat>]` is an explicit standalone `CliProductAction` declared by `meshstudio-cli` (`CliActions.*`), not a
  `CommandManager` command. Its declared parameters/choices/ratio constraint and `output`/`format` outputs are parsed by
  the shared framework grammar before `Application`/QCoreApplication/plugin load/config/document; the typed handler
  loads a model in memory, optionally simplifies it and authors normals (fixed order simplify then normals) through
  `kit::runOperations()`, and exports it via the same kit functions the document commands use, passing
  `context.progress.range()`. The format is `--format`, else the output extension (`kit::resolveFormat()`); a path that
  names neither is a caller error (exit 2) before any work starts, and `--encoding text` for a format without a text
  variant is refused the same way. A ratio outside the kit's `(0, 1]` domain or an unknown option is also a caller
  error. The framework validates/renders the declared result (`output` and `format`), so a caller learns what the bytes
  are even when the extension chose the format; a kit read/process/write refusal exits 1. `meshstudio-cli help` /
  `help convert` / `convert --help` expose generated action help; `exec convert` is an unknown session command.
- **Constraints**: `C5`, `C9`, `C16`.
- **Requirements**: `R6`, `R9`, `R12`.
- **Acceptance**: `T3`, `T8`, `T14`, `T15`, `T32`.

### 3.7 F7 Content-change broadcast

- **Behaviour**: `ModelDocument::commitChange()` recounts the model, sets dirty, and triggers `changed`;
  `ModelRenderView` clears its selection, clears the scene root and rebuilds; `ModelInfoPanel` re-reads the counts.
- **Constraints**: `C7`.
- **Requirements**: `R7`.
- **Acceptance**: `T5`, `T9`

### 3.8 F8 Algorithm kit and registration

- **Behaviour**: `meshstudio/kit/Operations.hpp` is the API of `meshstudio::Kit` (§2.11), compiled once and
  linked by the commands, the opener and the suites; `ModelDocument.hpp` is the plugin's own header, beside the
  files that construct it. Each command registers itself through `VN_DECLARE_COMMAND`, so the plugin manager flushes
  the module's queue when the product plugin loads. `smoothNormals()` is the one implementation of the smooth-normal channel: `generate_normals`, the
  reduced result of `simplify` and the document door's "a source without normals still needs some to be drawn" all
  call it. The file payload (`openMeshFilePayload`) and the memory payload (`openMeshPayload`) are two payload
  openers that both delegate to `openModelDocument()` (`ModelDocumentOpeners.hpp`), the one door applying the viewer
  acceptance and normal rule, because the built-in SMOOTH content stage reads vertex location 1 unconditionally: a
  mesh without normals would leave the stage with an input the geometry cannot satisfy, and the Vulkan pipeline would
  not be created.
- **Constraints**: `C8`.
- **Requirements**: `R8`.
- **Acceptance**: `T4`, `T5`, `T10`.

### 3.9 F9 Edit ribbon tab and file Backstage

- **Behaviour**: `installMeshStudioRibbon()` adds an Edit tab after the shell's View tab with two groups:
  `Document` (`Reload`) first, then `Mesh` (`Simplify`, `Normals`, `Delete`, `Merge`, `Frame`).
  `installMeshStudioBackstage()` adds the `Export` page to the shell's Backstage; the `Open` and `Save` pages beside
  it are the shell's `FilePages`, built from the model type's readable and writable formats with a file suffix (and
  its inline-SVG icon). Every button
  and entry binds a command name, so its enabled state and tooltip come from the command registry, and clicking it
  runs the command through the framework's GUI entry: a command that declares parameters is asked for them first (the
  generated form, §2.14), so `Simplify` asks for its ratio and `Export` for its output path instead of running the
  declared defaults. The Export page is provider-tagged and withdrawn on unload, leaving the shell's own pages
  untouched.
- **Constraints**: `C11`, `C13` (Backstage provider withdrawal).
- **Requirements**: `R13`.
- **Acceptance**: `T16`, `MeshStudioRibbonTest.*`, `MeshStudioBackstageTest.*`.

### 3.10 F10 Structure panel

- **Behaviour**: the panel lists the current document's nodes in pre-order (the root first, then its children), one
  row each: the node's name (`(unnamed part)` when the source named none), the triangles that node itself draws,
  and a checkbox stating that node's own visibility. Three readouts sit under the tree: the model's box size in the
  source's units (three numbers, or `— (empty)`), the selection-domain combo (`Part`, `Face`, `Edge`, `Triangle`;
  mirrored with keys `1`-`4`, starting at `Face` for a topology-backed model and `Part` otherwise), and the active
  domain's selection readout (`— (nothing selected)` when empty, the selected part's name in Part domain, or
  `selected / total` counts for triangles, faces or edges).
  `follow()` binds it to the document manager's current document; a content change rebuilds the rows, and node,
  element, triangle and selection-domain changes update the matching row/readout.
- **Constraints**: `C12`, `C13`.
- **Requirements**: `R14`, `R15`.
- **Acceptance**: `T17`, `T18`, `BrepSelectionTest.TheStructurePanelShowsAndSwitchesTheSelectionDomainAndReadout`.

### 3.11 F11 Frame the selection

- **Behaviour**: `frame_selection` reads the selection from the resolved view and aims the camera at that part's
  world box (`Node::boundingBox()` fed to `OrbitCameraManipulator::fitToBox`, the same rule `fitToScreen()` uses
  for the scene). It declares `needs_view` beside the model document type, refuses with `NotApplicable` when the
  target view is not a model view, when nothing is selected, or when the index outlived its part, and answers
  `Success` otherwise.
- **Constraints**: `C14`.
- **Requirements**: `R16`.
- **Acceptance**: `T19`, `T20`.

### 3.12 F12 Select and delete triangles

- **Behaviour**: Ctrl+click toggles the triangle under the cursor; a plain click still selects its part. The view
  keeps a `(entry index, triangle ordinal)` set and draws it as an overlay that shares the leaf geometry's
  channels, on its own layer with a polygon offset. `delete_triangles` (group `Mesh`, the model document type,
  `needs_view`) calls `kit::deleteTriangles()`, prunes an entry whose last triangle went and remaps the node
  references; the view clears the selection in the rebuild the change causes.
- **Constraints**: `meshstudio-editing.md` `C1`-`C3`, `C5`.
- **Requirements**: `meshstudio-editing.md` `R1`-`R5`.
- **Acceptance**: `meshstudio-editing.md` `T1`-`T5`, `T8`.
- **Caveats**: `meshstudio-editing.md` `P1`-`P3`, `P5`, `P7`.

### 3.13 F13 Merge parts

- **Behaviour**: `merge` declares a `Choice` parameter `scope` (`selection` default, `model`). `selection`
  flattens the part the view has selected and needs a view; `model` flattens the root. `kit::mergeNodes()` bakes
  each placement's transform, groups triangles by material identity, compacts each group's vertices, prunes
  entries no surviving node references, and answers the merged node's index; the command selects it when a view
  is present.
- **Constraints**: `meshstudio-editing.md` `C4`, `C6`.
- **Requirements**: `meshstudio-editing.md` `R6`-`R9`.
- **Acceptance**: `meshstudio-editing.md` `T6`, `T7`, `T9`.
- **Caveats**: `meshstudio-editing.md` `P4`, `P8`, `P9`.

### 3.14 F14 Composable operations

- **Behaviour**: `kit::SimplifyOperation`, `kit::GenerateNormalsOperation`, `kit::DeleteTrianglesOperation` and
  `kit::MergeOperation` each hold their parameters (a constructor, `options()`, and typed setters such as
  `setRatio()` and `setSmooth()`), and `apply(Model&)` runs the corresponding free function. A caller composes a
  sequence with `kit::runOperations(Model&, std::span<const Operation* const>)`, which applies the steps in order,
  stops at the first `ok == false` or `implemented == false`, prefixes the message with the step's name and ORs
  `changed`. The standalone `convert` CLI action builds its optional steps as operations and runs them through the same function.
- **Constraints**: `C15`.
- **Requirements**: `R17`.
- **Acceptance**: `T21`, `T22`, `T23`.
- **Caveats**: `P9`.

### 3.15 F15 Simplification progress and cancellation

- **Behaviour**: `simplify` reports its completion through the `ProgressRange` it is handed (§2.16) - per mesh,
  weighted by triangle count, and per pass within a mesh - and observes the range's cancellation between items,
  stopping early when it is requested. `SimplifyCommand` declares `LongRunning`, so the command manager builds the
  ambient host; the command hands the worker stage's range to the kit - the install stage covers `commitChange()`,
  which makes the view rebuild its scene - and maps the stop request it reads back to `CommandStatus::Cancelled`.
  With no host (a fixture) the range is empty and the command runs one code path, unobserved.
- **Constraints**: `C16`.
- **Requirements**: `R18`.
- **Acceptance**: `T25`, `T26`, `T28`.
- **Caveats**: `N10`, `N12`.

### 3.16 F16 Opening progress

- **Behaviour**: the shell's `open_document` declares `LongRunning`. It resolves the source's readable format
  (`DocumentFileFlow::readerForOpen()`) and runs that format's `read` (`readModelFile(path, range)`) on a worker;
  back on the application thread after `MainThreadDispatcher::resumeOnMainThread()`, `openFormatPayload()` opens the
  returned `ModelDocumentPayload` through the type's registered opener and `setCurrent()` selects the document. The
  opener stays the one door into a document. The run is one scale in two stages: the loader owns its first `0.9` of
  the worker stage (byte-level read progress and a per-mesh build), validation and normal authoring own the last
  `0.1`, and the install stage closes when the document is shown, the view's scene built and its first frame drawn -
  so the bar never reports 100 % while the application thread is still making the picture. The stage label names
  the file for the read and the scene for the install, and the read's cancellation is the range's, with no token
  handed in beside it.
- **Constraints**: `C17`.
- **Requirements**: `R19`.
- **Acceptance**: `T27`, `T28`.
- **Caveats**: `N11`, `N12`.

### 3.17 F17 Files launched with the process

- **Behaviour**: in a windowed host the plugin connects to `Application::bootFinished()`. The handler parses the GUI
  command line (`parseGuiInvocation()`), and for each file starts `openLaunchedFiles()`, which awaits one
  `executeCommandAsync("open_document", {type = "model", input = sourceText(fileSource(path))})` per file in
  argument order, shows a non-success answer through `presentCommandResult()`, and returns when the list ends or a
  run is cancelled. Each successful open already makes its document current, so the last file opened is the one on
  screen.
- **Constraints**: `C18`.
- **Requirements**: `R20`.
- **Acceptance**: `T30`, `T31`.
- **Caveats**: `N14`.

### 3.18 F18 Plugin model payload

- **Behaviour**: a plugin that links `meshstudio::Kit` fills `kit::ModelDocumentPayload` (`display_name`, `model`),
  calls `DocumentManager::open(&payload)` on the application thread and `setCurrent()` when it wants the document
  shown; the `model` type's registered opener applies `prepareModelForViewer()` and creates the `ModelDocument` with
  no source. A null model, or a model the viewer refuses, answers nullptr (the reason is logged). The document is an
  ordinary `model` document - the MeshStudio view, commands and export work on it; `reload_document` refuses it (no
  source). The same payload is the type's content payload: the `model` type registers a `content` callback returning
  it for the document's current `Model`, so a `model` format's `read` returns this payload and a format's `write`
  receives it (appfw-document-model.md 2.12) - a plugin's own format reads and writes a `model` document without
  knowing `ModelDocument`.
- **Constraints**: `C19`.
- **Requirements**: `R21`.
- **Acceptance**: `T33`.
- **Caveats**: `N15`.

### 3.19 F19 Open a STEP model

- **Behaviour**: `MeshStudioPlugin::registerDocumentSurface()` registers the `step` format (`stp`, `step`) while
  `vn::brepio::BrepLoader::supportedExtensions()` is non-empty. Its `read` calls `readModelFile()` with
  `stepTessellationOptions(config)` - the two configuration keys `meshstudio.step.deflection` and
  `meshstudio.step.angle` (registered by `registerStepPrecision()` with the brep defaults and a positive range) -
  and returns the ordinary `ModelDocumentPayload`. `kit::loadModel()` routes a B-rep path through `BrepLoader` +
  `tessellateToModel()`, reporting two progress bands (read, face tessellation); the read band's range goes to
  `BrepLoader`, which reports the STEP parse's bytes and the OCCT translation and stops the translation through its
  break check, and the kit checks
  cancellation before the read and between the bands. The solid is released before the read returns. Reading a STEP
  through the shell's `open_document`, the file payload door, `reload_document` or `convert` goes through the same
  loader.
- **Constraints**: `C20`, `C21`.
- **Requirements**: `R22`, `R23`.
- **Acceptance**: `T34`, `T35`, `T36`.
- **Caveats**: `P10`, `N16`.

## 4. Public Interface

### 4.1 Algorithm kit (`meshstudio/kit/`, in `meshstudio::Kit`)

Shipped as the library `meshstudio::Kit` (`src/apps/meshstudio/kit`): one compiled image, marked
`VN_HOST_SHIPPED` and installed into `lib/`, so the plugin, both front ends and the suites link the same
functions (§2.11). Its headers are the product's SDK: they install to `<prefix>/include/meshstudio/kit/` and the
target is exported as `meshstudio::Kit` in the product's package `lib/cmake/MeshStudio/` (`find_package(MeshStudio)`).

| Interface | Contract | Notes |
| --- | --- | --- |
| `MESHSTUDIO_KIT_ABI_VERSION` | 4 (`std::uint32_t` literal) | bumped by a signature, a struct layout or an enum width; adding a function does not; revision 3 was the `vn::progress::ProgressRange` seam, revision 4 returns `brep::TessellatedModel` (model + optional `brep::TopologyMap`) from `loadModel()` |
| --- | --- | --- |
| `vn::progress::ProgressRange` | a move-only portion of the caller's scale, consumed by the call; `isCancelled()` forwards the indicator's stop state | the run-scoped seam; an empty range = unobserved (detached scope, every report a no-op); comes from the base `vn::Progress` module (`base-progress.md`) |
| `OperationResult` | `ok`, `implemented`, `changed`, `message` | `ok` ran; `changed` the model differs; `implemented` this build has the algorithm |
| `SimplifyOptions` | `ratio` in (0, 1] | a target the grid approximates |
| `NormalsOptions` | `smooth` | smooth keeps the vertex set; flat rebuilds as a soup |
| `ConvertOptions` | input, output, format (`Unknown` = from extension), `text`, optional `simplify` and `normals` | the batch entry; steps run simplify then normals |
| `loadModel` | path (+ a `ProgressRange`) -> `Result<sptr<Model>>`, scaling disabled; a mesh format goes through `MeshLoader` (byte progress + cancellation forwarded), a B-rep format through `BrepLoader` + `tessellateToModel()` with the default options and the solid released before return | one loader; a stopped read answers `IoError::Cancelled` |
| `loadModel(input, brep_tessellation, progress)` | path + `vn::brep::TessellationOptions` (+ a `ProgressRange`) -> `Result<sptr<Model>>`; B-rep inputs are meshed face by face with that precision, mesh formats ignore it; two bands (read, tessellation), the read band's range handed to `BrepLoader` | the precision overload; the solid is released inside the call (`C21`) |
| `exportModel` | `Model` + path + format + text -> `IoError` | the serialization |
| `ModelBounds` | `minimum`, `maximum`, `empty`, `size()` | the world-space extent of what the model draws |
| `modelBounds` | `Model` -> `ModelBounds` | walks the node transforms; read-only, cyclic references cut |
| `simplify` | `Model&` + options (+ a `ProgressRange`) -> `OperationResult` | vertex clustering, deterministic; a cancelled run leaves the model untouched |
| `generateNormals` | `Model&` + options (+ a `ProgressRange`) -> `OperationResult` | smooth or flat channel; a cancelled run stops between meshes |
| `smoothNormals` | `Mesh&` -> replaces the normal channel | the one smooth-normal implementation |
| `TriangleRef` | entry index + triangle ordinal | the element address |
| `deleteTriangles` | `Model&` + refs -> `OperationResult` | rebuilds each affected entry's index stream; prunes empty entries |
| `MergeOptions` / `MergeResult` | scope / merged node index | `MergeScope::Selection` or `Model` |
| `mergeNodes` | `Model&` + roots + options -> `MergeResult` | flatten, bake, group by material |
| `Operation` | one configured algorithm: `name()`, `apply(Model&, vn::progress::ProgressRange)` (virtual) and `apply(Model&)` (convenience); no model, no run state | `Operation.hpp`; copy disabled; vtable append-only |
| `SimplifyOperation` / `GenerateNormalsOperation` / `DeleteTrianglesOperation` / `MergeOperation` | one operation per header; options + accessors; `apply()` calls the function | `SimplifyOperation.hpp`, `GenerateNormalsOperation.hpp`, `DeleteTrianglesOperation.hpp`, `MergeOperation.hpp` |
| `runOperations` | `Model&` + `std::span<const Operation* const>` (+ a `ProgressRange`) -> `OperationResult` | in order; stops at the first refusal; `changed` ORed; the chain is one monotonic progress scale; no broadcast |
| `convert` | `loadModel` + optional steps + `exportModel`, diagnostic on failure | the batch composition, through `runOperations`; progress is three bands (load [0, 0.1], processing [0.1, 0.9], export [0.9, 1.0]) |
| `formatNames` | one name per writable format, from meshio | the `--format` choices |
| `formatFromName` | name -> `MeshFormat`, `Unknown` when absent | the inverse of `formatName` |
| `pathText` | path -> `vn::String` in the platform's local encoding | the diagnostic text an operation result carries |
| `loadOptions` | loader options with scaling disabled and the content cache off | a read never rescales, and it answers a model of its own (`2.18`) |
| `ModelDocumentPayload` | `display_name` + `vn::sptr<vn::models::Model>`; the payload a plugin hands to `DocumentManager::open()` to get the ordinary `model` document, and the `model` type's content payload a format's `write` receives | `meshstudio/kit/ModelDocumentPayload.hpp` (new SDK header); the type's own metadata (`VN_OBJECT_META_DECL` + one kit `VN_OBJECT_META_IMPL`); no source (`2.20`) | <!-- drift-ok -->

### 4.2 Commands

| Interface | Contract | Notes |
| --- | --- | --- |
| `open_document` (app_shell) | `open_document`, group `Document`, the shell's one open flow: `type` optional `String`, `input` optional `Source`, `format` optional `String` (named only) | no target requirement; the file suffix (or the shell's `OpenDocumentForm` file picker) selects the `model` type and format, and the launched-file flow dispatches `{type: model, input: sourceText(fileSource(path))}` |
| `ReloadDocumentCommand` | `reload_document`, group `Model`, `document_types = {"model"}` | re-reads the document's source into the same document; `meshstudio-reload.md` |
| `SimplifyCommand` | `simplify`, group `Mesh`, `document_types = {"model"}`, `LongRunning` | `--ratio` in (0, 1]; runs on a worker, reports through one `ProgressScope`, maps a stop to `Cancelled` (§3.15) |
| `GenerateNormalsCommand` | `generate_normals`, group `Mesh`, `document_types = {"model"}` | `--mode smooth\|flat` |
| `ExportCommand` | `export`, group `Mesh`, `document_types = {"model"}` | serialization, not save |
| `FrameSelectionCommand` | `frame_selection`, group `Mesh`, `needs_view = true` | frames the part the view has selected |
| `DeleteTrianglesCommand` | `delete_triangles`, group `Mesh`, `document_types = {"model"}`, `needs_view = true` | removes the view's triangle selection |
| `MergeCommand` | `merge`, group `Mesh`, `document_types = {"model"}`, `Choice` `scope` | `selection` needs a view; `model` flattens the root |

### 4.3 Document and view

| Interface | Contract | Notes |
| --- | --- | --- |
| `ModelDocument` | mutable model, optional paired `brep::TopologyMap`, slot `revision()`, `commitChange` / `commitChange(TopologyUpdate)`, `replaceModel`, dirty state | the paired content owner; a map that fails `brep::TopologyMap::matchesModel()` is discarded on installation, `commitChange()` invalidates the topology map by default, `commitChange(Preserve)` keeps it for channel-only edits, and element selection is paired with the map instance; `ModelDocument.hpp` beside the plugin's sources (the kit does not know a document) |
| `openModelDocument` / `singleMeshModel` | `(name, source, model, topology_map)` or a memory mesh -> `ModelDocument` through the one acceptance door | every payload opener and format payload calls `openModelDocument()`, which applies `prepareModelForViewer()` once; `ModelDocumentOpeners.hpp` |
| `readModelFormatPayload` | `(source, tessellation, progress)` -> the `model` type's kit payload | the single format-`read` implementation for meshio and STEP; `ModelRead.hpp` |
| `ModelSelection` / `SelectionChange` | headless selection state: active `SelectionDomain`, node, `SelectionSet<TriangleRef>`, face/edge `OrdinalSelectionSet`, topology pairing; composes `appfw::SelectionDomainState`/`SelectionChange` (`appfw-selection.md`) | every mutator returns domain-exact changed facts; owns opening rule/topology pairing; `ModelSelection.hpp`; no Qt or graphics dependency |
| `ModelScene` / `ModelHighlight` | scene builder (roots, node tables, placements, display map, depth/line state) and highlight pass (per-leaf material bindings, overlays, restore) | product rendering internals split out of the view; `ModelScene.hpp`, `ModelHighlight.hpp` |
| `meshTriangleCount` | `Mesh&` -> triangles it draws (quad/mixed triangulated first) | the one face-layout answer; document totals and per-row counts call it |
| `LoadedModelPayload` + `openLoadedModelPayload` | an already-read `model + topology map` pair (`brep::TessellatedModel` fields), its display name and its source; the opener re-applies the viewer's acceptance rule and creates the `ModelDocument` without touching a file | the earlier worker-half payload; the open flow's format `read` returns `ModelDocumentPayload` instead |
| `ModelDocumentPayload` + `openModelDocumentPayload` | a plugin's paired `Model` + optional `TopologyMap` and its display name; the opener refuses a null model, applies `prepareModelForViewer()` and builds the `ModelDocument` with no source | the public creation entry (`2.20`), opened by `DocumentManager::open(&payload)`; the same payload is what the `model` type's `content` callback returns | <!-- drift-ok -->
| `ModelStepFormat.hpp` | `registerStepPrecision(ConfigRegistry&)`, `stepTessellationOptions(const ConfigManager*)`, `stepFormatRegistration(const ConfigManager*)` | plugin-private header: the `step` format (readable only) and its two precision settings; header-only so `test_gui` drives the same functions the plugin registers |
| `ModelRenderView::selectedNode` / `selectNode` / `clearSelection` | a model node index, or none | selection is view state owned by `ModelSelection`; survives a rebuild, cleared when the part is gone; `clearSelection()` clears every selection domain and keeps the active domain |
| `ModelRenderView::selectedTriangles` / `selectTriangle` / `clearTriangleSelection` | a sorted `(entry, triangle)` set, or empty; `selectTriangle(entry, triangle, SelectionMode)` | view state owned by `ModelSelection`; cleared on every content change |
| `ModelRenderView::triangleSelectionChanged` | `Signal<ModelRenderView&>` | the triangle selection changed |
| `ModelRenderView::activeSelectionDomain` / `setActiveSelectionDomain` / `elementSelection` / `elementDisplayMap` / `activeSelectionDomainChanged` | one active `SelectionDomain`, headless face/edge bitsets, derived display map, change signal | B-rep element selection state; keys `1`-`4` (Part/Face/Edge/Triangle) and the panel combo switch domains; `Face`/`Edge` retain both bitsets, other domain groups are mutually exclusive (`appfw-selection.md`) |
| `ModelRenderView::selectElement` / `clearElementSelection` / `selectAllVisibleElements` / `elementSelectionChanged` | apply `SelectionMode`, clear/select-all element addresses and signal changes | `Ctrl+A`/modifier path; element selection clears point groups and only accepts a tessellated element with a visible placement; highlight is per-placement `None`/`All`/`Partial` with coalesced partial spans (`brep-display.md` 2.7) |
| `ModelRenderView::setNodeVisible` / `isNodeVisible` | hide or show a node's subtree | view state; never dirties the document |
| `ModelRenderView::frameNode` | index -> bool | aims the camera at that node's world box |
| `ModelRenderView::selectionChanged` | `Signal<ModelRenderView&>` | the panel follows the selection through it |
| `ModelRenderView` | rebuilds its scene on `changed`; wires `ModelPickTool`, `ModelScene`, `ModelSelection` and `ModelHighlight` to render control and public signals | one view per document; thin presentation adapter for the product modules (`2.22`) |
| `ModelCommandSupport.hpp` | `targetModel` / `targetRenderView` / `noModelDocument` / `commitModelEdit` (default or explicit `TopologyUpdate`) | one command-side target and outcome vocabulary (`2.22`) |
| `ModelInfoPanel` | re-reads counts on `changed` | follows the current document |

### 4.4 Console front end

| Interface | Contract | Notes |
| --- | --- | --- |
| `MeshStudioCli` | the console product target, output name `meshstudio-cli` | `vn_add_product(... CONSOLE NAME meshstudio-cli)` |
| `createCliApplication` | builds the console host from the product config | the framework's leaf, not this product's |

### 4.5 GUI presentation

| Interface | Contract | Notes |
| --- | --- | --- |
| `installMeshStudioRibbon` | adds the Edit tab after `vine.tab.render`; `Document` and `Mesh` bind command names | called from the plugin's `load()`, only with a main window; the tab is editing only - the camera preference is the shell's |
| `installMeshStudioBackstage` / `removeMeshStudioBackstage` | adds the Export page (role Export) with one command-bound entry; withdraws it by provider `meshstudio` | the plugin holds the page and action owners; `unload()` removes the page before releasing them; the Open page is the shell's `FilePages` |
| `ModelStructurePanel` | the current document's node tree, per-part visibility, size, selection-domain combo and active-domain selection readout | a `Control`; resolves the current view through the window, owns no state |
| `res/res.qrc` | the product's icons at `:/meshstudio/icons` | a product-owned prefix, so app_shell's `/icons` cannot collide |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

- `C1` `meshstudio-cli` is a console target (`WIN32_EXECUTABLE FALSE`) so stdout/stderr stay attached on Windows.
- `C2` `--version`, `--help` and the standalone `convert` product action construct no application, create no data directory and read no configuration; `convert` also loads no plugin and builds no QCoreApplication.
- `C3` A processing command declares `document_types = { "model" }` and acts on `CommandExecutionContext::target()`;
  it never takes an input or output path.
- `C4` `export` and the standalone `convert` action take the format from `--format`, else the output extension
  (`kit::resolveFormat()`); a path that names neither is refused before anything is written, `--encoding text` is
  refused for a format without a text variant, and the `convert` result names the resolved format it wrote.
- `C5` Session commands act on the open document and name no file paths; `convert` is an explicit standalone CLI
  product action (not a command), because a one-shot batch job has no document to act on.
- `C6` `open_document` opens through the type's registered format and opener, so "what a file becomes"
  has one answer.
- `C7` A successful in-place change calls `ModelDocument::commitChange()` exactly once; that call is the only
  broadcaster of "the document changed".
- `C8` `meshstudio/kit/Operations.hpp` includes base-module headers only (meshio, models, brep, io) and states no GUI
  or document type; the library it ships in therefore links no `vn::Appfw` and no `vn::Graphics` (its `vn::Brep` is
  PUBLIC for `TessellationOptions`, `vn::BrepIO` PRIVATE for the reader), so a suite or a tool drives the algorithms
  without building a window, a document or a scene.
- `C9` `simplify` is deterministic (same mesh and ratio, same result), never increases a mesh's triangle count,
  and leaves a mesh untouched when its grid cannot remove a triangle without destroying it.
- `C10` A path the command WRITES is declared `CommandParameterKind::File` with `require_existing = false`: the token
  needs no pre-existing file, and a host that asks (a save dialog) asks because the declaration says so.
- `C11` The product's ribbon contribution is placed by id after `vine.tab.render` and the plugin declares
  `app_shell` as a dependency; a command button binds a command name and carries no logic of its own.
- `C12` A selection is a MODEL node index held by the view, never a scene-node pointer: the view re-resolves it
  after every rebuild and clears it when that part is gone (`SceneBuild::nodes` is the table it resolves through).
- `C13` Selecting, hiding and framing never dirty the document: they change what is looked at, not the model.
- `C14` `frame_selection` declares `needs_view` and answers `NotApplicable` when the target view is not a model
  view, when nothing is selected, or when the selected index has no scene node.
- `C15` An `Operation` owns configuration only: `apply(Model&)` is `const`, the class holds no model and no per-run
  state, and its implementation calls the free function rather than restating it. A query (`modelBounds`), a
  per-`Mesh` helper (`smoothNormals`) and I/O (`loadModel` / `exportModel` / `convert`) are not operations.
- `C16` A kit algorithm reads progress and cancellation only through the `vn::progress::ProgressRange` it is handed
  (consumed by the call); the kit never includes appfw or graphics and never requests a stop (it observes the
  range's cancellation), and a command maps cancellation by reading its own stop source after the call.
  `convert()` is I/O, so a run the caller stops writes nothing and answers `ok == false` with a message - its
  postcondition is the file, unlike an in-place edit whose stopped run leaves the model exactly as it was - and the
  fact is read from the range's own cancellation, never from a step's message.
- `C17` Opening reads on a worker and creates the document on the application thread: after the hop the body awaits
  `MainThreadDispatcher::resumeOnMainThread()` before it touches the document manager, and the format `read`
  (`readModelFile()`) stays the one read rule (its payload carries the result and display name, never a second
  parse).
- `C18` A launched file is opened by the `open_document` command (with `type` `model`), one top-level run per
  file in argument order, started from `Application::bootFinished()`; the product adds no second reader, no second
  progress surface and no single-instance forwarding. `load()` subscribes only in a host with
  `HostCapability::Widgets`, and the subscription helper does not re-ask that capability.
- `C19` A plugin hands a `Model` to the `model` document, and takes one from it, only through
  `meshstudio::kit::ModelDocumentPayload` (display name + `sptr<vn::models::Model>`, no source): the type registers an
  opener for it (the only door that builds a `ModelDocument` and applies `prepareModelForViewer()`) and a `content`
  callback returning it; the kit names no appfw type.
- `C20` The STEP format is registered only when `vn::brepio::BrepLoader::supportedExtensions()` is non-empty, so a
  picker never offers a file a build without the OpenCASCADE backend would refuse; it registers no `write` callback
  (a mesh model cannot be written back to a B-rep).
- `C21` A B-rep load releases its `BrepShape` before returning: `BrepLoader` is local to `kit::loadModel()`, its
  cache is cleared right after `tessellateToModel()`, and the returned model holds mesh entries alone.

### 5.2 Requirements

- `R1` `meshstudio-cli --version` prints the display name and exits 0; `--help` prints the grammar and exits 0.
- `R2` Both front ends provide the shell's `open_document`; the product plugin registers session commands
  `simplify`, `generate_normals` and `export`; `meshstudio-cli` explicitly declares the standalone `convert` action.
- `R3` `open_document type=model input=file:<file>` opens a `model` document and makes it current.
- `R4` `simplify` / `generate_normals` with no current model document answer `NotApplicable` (exit 3).
- `R5` `simplify` / `generate_normals` on a model document run their operation and announce the change once.
- `R6` `export` writes the current model in the chosen format; `convert a.obj b.stl` writes a real STL and reports
  `output` and `format`.
- `R7` A content change marks the document dirty and triggers `changed` once; the view rebuilds and the panel
  re-reads the counts.
- `R8` A new session operation is one operation function plus one command class; a standalone CLI product action is
  listed explicitly in the front end's `CliActions` table and is not a command.
- `R9` The `--format` choices equal the exporter's names, and `formatFromName(formatNames()[i])` round-trips.
- `R10` `simplify --ratio r` lowers the triangle count of a reducible mesh towards `r`; a run that reduces nothing
  answers `Success` with a reason and leaves the document clean (exit 0).
- `R11` `generate_normals --mode smooth` replaces the channel without changing the counts; `--mode flat` gives one
  vertex per corner with that face's normal.
- `R12` `convert --simplify <r> --normals <mode>` writes a file whose triangle count is below the source's.
- `R13` The GUI shows a Mesh tab whose processing buttons are greyed out (with the refusal reason) while no model
  document is current.
- `R14` The structure panel lists the current document's nodes in pre-order with each node's own triangle count,
  shows the model's box size in the source's units, mirrors/switches the active selection domain, and reports the active
  domain's selection.
- `R15` Clicking a row selects that node in the view (highlighting every leaf it draws); toggling a row's checkbox
  hides or shows the node's subtree.
- `R16` `frame_selection` puts the camera in front of the selected part's world box, and keeps it still on refusal.
- `R17` A caller with no command layer composes steps: `kit::runOperations` applies an ordered list to one model,
  stops at the first refusal, and its message names the step that refused.
- `R18` `simplify` reports a monotonic fraction in [0, 1] and stops early when the range's cancellation is
  requested; a run with an empty range is the unchanged algorithm, and a `LongRunning` `simplify` command reports
  into the ambient host and answers `Cancelled` when the user requests it.
- `R19` `open_document` is `LongRunning`, reports its format `read` as real byte progress inside the worker
  stage (then validation and normals inside the same stage), answers `Cancelled` when the range's cancellation was
  requested even mid-read or mid-build, and leaves the open set unchanged on every refusal or cancellation.
- `R20` Each file named on the GUI command line becomes exactly one `open_document` run (type `model`); a
  failed file does not stop the rest, a cancelled run stops the sequence, and the last file that opened is the
  current document.
- `R21` A plugin that links `meshstudio::Kit` and has a `Model` opens it as the ordinary `model` document through
  `DocumentManager::open(&payload)` (and `setCurrent()` when it wants it selected): the document records no source,
  MeshStudio's view and commands accept it, and a model the viewer refuses answers nullptr; a format registered for
  `model` reads a `ModelDocumentPayload` and writes the one the type's `content` callback returns.
- `R22` `open_document` (or `reload_document`) on a `.step` / `.stp` file opens a `model` document holding one solid
  node over bounded face/edge chunk entries paired with a `brep::TopologyMap`, with normals; the `BrepShape` is not
  retained anywhere in the document.
- `R23` Changing `meshstudio.step.deflection` / `meshstudio.step.angle` in the configuration before an open changes
  the triangle count the STEP reader produces; a value outside the domain falls back to the brep default; without a
  backend the format is not registered and `kit::loadModel()` answers `Unsupported`.

### 5.3 Invariants

- `N1` No step changes the file's coordinates: every loader runs with scaling disabled.
- `N2` A format that cannot carry an attribute (STL carries no material) drops it; a target that cannot hold the
  content answers `Failed` with the exporter's reason.
- `N3` `NotApplicable` is not a failure: the CLI maps it to exit 3, distinct from success and failure.
- `N4` Interactive sequences are the REPL (it re-resolves the current document per line); a one-shot invocation
  resolves its target once, so it uses `open_document` plus session commands, or the explicit standalone `convert`
  action, rather than a chain.
- `N5` A dirty viewer document may still close: the product installs no close question and keeps no undo history, so
  a refusing `canClose()` would trap the user (`../backlog/meshstudio.md` M5); its content can be written through the
  shell's save/save-as formats or kept by an explicit export.
- `N6` After simplification a mesh's texture coordinates and colours are its representative corner's: a cluster is
  a cell of space, not a place on the surface the mapping was authored for, so the mapping is not re-parameterised.
- `N7` A smooth normal is derived from the triangles that exist after the last geometry change; a reduced mesh
  whose source carried normals is re-authored rather than left with normals of removed triangles.
- `N8` Visibility is a hard gate on a node's whole subtree, while a row's checkbox states that node's OWN flag:
  a visible child under a hidden parent stays checked (and stays invisible until the parent is shown).
- `N9` A chain stops at the first refusal and `changed` is the logical or of the steps that ran; `runOperations`
  never broadcasts, so a caller that owns a document announces the summed change once.
- `N10` The progress fraction is an estimate, not a promise: the bar may jump at a pass boundary, and a mesh the
  grid cannot reduce reports no finer granularity than the passes it actually runs. The read is measurable per byte
  (the IO proxy counts them and reports every 256 KiB, so even a format that asks for the whole file in one call -
  binary STL - moves the bar), while assimp's PARSE between those reads is not: the `kReadShare` split is stated,
  not measured.
- `N11` `MeshLoader` reports progress and cancellation through the range it is handed, and the stop is observed on the
  paths the loader itself runs: the IO proxy checks it before every 256 KiB slice (every file format, whatever the
  importer does), the stream drain checks it between 64 KiB chunks, and the build checks it per mesh and per 64 Ki
  items of a channel. assimp's own hook adds a step boundary only for the importers that report through it (OBJ
  does; STL and the rest do not), and a post-processing pass over an already-read file cannot be interrupted - that
  is the residual. A stopped read answers `Cancelled`, produces no model and caches nothing - "opened" and
  "cancelled" never leave a half-open document.
- `N12` A command's install stage is a band of its scale, not a measurement: its share (what is left after
  `kWorkerStageShare`) is an estimate, and while it runs the application thread is busy, so the bar holds its
  position instead of animating. 100 % still means the picture exists, never merely that the parse finished.
- `N13` A read answers a model of its own: the product's loader keeps no content cache (`2.18`), so two opens of one
  file are two models and an edit to either cannot reach the other. Object identity is not a handle to the file's
  content, and a cache hit's aliasing is meshio's contract, not the viewer's.
- `N14` The launch files are opened after the boot, so a second launch while the first process runs opens its own
  process and its own documents; there is no single-instance hand-off. The files are read while the window paints,
  not before it is shown (no off-screen pre-warm for a launched file - that is `--open`'s).
- `N15` A model document created from `kit::ModelDocumentPayload` records no source: the payload states none, so
  `reload_document` refuses it and Save requires a Save As into a registered format; a document opened through
  `openFormat()` records the source and the format.
- `N16` A STEP read is cancellable before it starts, inside the OCCT translation (its progress indicator's break
  check) and before the face tessellation starts; OCCT's file parse (`ReadFile` / `ReadStream`) and
  `BRepMesh_IncrementalMesh` have no cooperative stop, so a stop arriving inside one of those is answered after it
  returns. Progress: the STEP parse reports the bytes OCCT's scanner pulls through the stream, the translation
  reports OCCT's own progress, and a BREP read reports OCCT's read progress (`meshio-brepio-design.md` 2.7 / `N7`).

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

### 6.3 P3 A declared operation that reads as a failure

- **How it fails**: an operation this build does not implement (`implemented == false`) is reported as `Failed`,
  the CLI exits 1, and a script treats a declared-but-unbuilt feature as a broken one.
- **How to detect it**: the exit code is 1 rather than 3, and the log carries an error.
- **How to prevent it**: map `implemented == false` to `NotApplicable`; only a real refusal is `Failed`. The same
  care applies to `changed == false`: that is a `Success` with a reason, not a failure.

### 6.4 P4 A conversion that silently rescales

- **How it fails**: the loader's default `ScaleMode::Auto` multiplies a model a couple of metres across by 1000.
- **How to detect it**: compare a vertex before and after.
- **How to prevent it**: `kit::loadModel()` and the opener use `loadOptions()` (scaling disabled).

### 6.5 P5 The plugin is not loaded, so the commands are missing

- **How it fails**: `meshstudio-cli simplify` reports an unknown command because the product plugin was not
  discovered (wrong product id, wrong plugin root).
- **How to detect it**: `meshstudio-cli --list-plugins` omits `meshstudio`.
- **How to prevent it**: the id comes from `vn_add_product` (`apps::kProductId`) and the plugin installs under
  `plugins/vine/meshstudio`; `--list-commands` is the smoke test.

### 6.6 P6 The ratio is a target, not a count

- **How it fails**: a caller expects `--ratio 0.5` to halve the triangle count exactly, and reads the grid's
  granularity as a bug.
- **How to detect it**: the result is the resolution whose count is closest to the target; a small mesh may not
  move at all (`changed == false`).
- **How to prevent it**: state the contract as a target (`F3`, `N6`); to hit an exact budget, simplify and then
  check the count, or wait for the edge-collapse replacement behind the same `kit::simplify()` contract (`D7`).

### 6.7 P7 Flat normals change the counts

- **How it fails**: `generate_normals --mode flat` triples the vertex count (one per corner) and drops indices,
  which looks like corruption in the info panel but is the only way a face can carry its own normal.
- **How to detect it**: the vertex count is exactly three times the triangle count afterwards.
- **How to prevent it**: use the default smooth mode when the counts must stay put; document that flat is a
  geometry change (`R11`).

### 6.8 P8 A reduced mesh keeps its representative's texture coordinates

- **How it fails**: a textured model simplified at a coarse ratio shows stretched or misplaced texture, because the
  cluster's coordinate is one of its vertices' rather than a re-parameterised one.
- **How to detect it**: compare the reduced mesh's `texcoords()` length and values with the source's.
- **How to prevent it**: simplify after transferring the mapping at the resolution needed, or keep the ratio high;
  re-parameterisation is out of scope (`N6`, §1.3).

### 6.9 P9 An operation carries its configuration, not the live selection

- **How it fails**: a caller configures `DeleteTrianglesOperation` from the view's selection, edits the model, and
  then applies the operation; it removes the triangles it was configured with, not what is selected now. Likewise
  `MergeOperation::apply()` cannot report the merged node's index, because the base returns only `OperationResult`.
- **How to detect it**: `triangles()` / `roots()` differ from the view's current selection; the caller looks for a
  node index that never comes back.
- **How to prevent it**: configure the operation immediately before `apply()` (or `setTriangles()` again); call
  `mergeNodes()` directly when the merged node's index is needed.

### 6.10 P10 STEP precision is in model units and radians, and invalid configured values fall back

- **How it fails**: `deflection` is an absolute length in the model's units, so the same value means different
  things in a millimetre and a metre file (`brep-operations.md` P1); `angle` is in radians, not degrees; and a
  hand-edited configuration file can carry a zero, negative or past-pi value the editor's range would reject.
- **How to detect it**: the mesh is either visibly faceted or far denser than expected, or the precision change in
  the Settings window appears to do nothing.
- **How to prevent it**: the two items state their units in the description and constrain the editor range; the
  reader validates the values and falls back to the brep defaults (`stepTessellationOptions()`), matching the
  unknown-choice rule elsewhere. Reopen the file (or reload it) after changing the values - an already open model is
  not re-tessellated.

## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | Processing commands that take an input and output path | `G1`/`G4`: bypasses the open document and duplicates open/export; the operation has no business naming files | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D2 | Choosing the format on the operation instead of on `export` | `G4`: the document is format-agnostic; the format is a property of the export request | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D3 | Hard-coding open -> process -> export in `main.cpp` or a second orchestration layer | `G1`/`G7`: the kit owns the batch composition and both the GUI and CLI call it; putting a second pipeline in the front end duplicates it | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D4 | A separate operation registry beside the command system | `G1`: session operations already have names, parameters, requirements and dispatch; a standalone CLI job is one explicit declared `CliProductAction`, not a registry/framework | `ADR-2026-12-01-meshstudio-cli-and-operations.md`, `appfw-cli.md`, `app-vntest-cli.md` 2.15 |
| D5 | A framework-level `dirtyChanged` event | `appfw-document-model.md` D5: the document type raises its own change event and the host subscribes | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D6 | A filter graph / pipeline language | `G8`: a REPL sequence plus `convert`'s fixed chain composes the same steps | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D7 | Quadric-error edge collapse as the simplification | `G10`: it needs adjacency, a validity check per candidate and a tie-break that is easy to get wrong, for a closer ratio; vertex clustering is linear, deterministic and cannot add defects, and it sits behind the same contract the collapse can replace it from | `ADR-2026-12-01-meshstudio-simplification-is-vertex-clustering.md` |
| D8 | A per-command format/encoding on the in-memory operations | `G4`: the document is format-agnostic; only the export (and the batch composition) names a target format | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D9 | One class per algorithm as the ONLY API (remove the free functions) | `G1`/`G8`: the function is what the class calls, and a one-shot call would need an object it never reuses; the function stays the algorithm | `ADR-2026-12-04-meshstudio-operations-are-configured-objects.md` |
| D10 | `std::function` as the step type | `G10`: the callable type would cross the installed ABI, pinning an STL type in a product package, and a third-party algorithm could not carry its own options as a type | `ADR-2026-12-04-meshstudio-operations-are-configured-objects.md` |
| D11 | `Step` / `Pass` / `Filter` / `Pipeline` as the operation's name | `G1`/`G6`: `Step` names a position in a process, and the other three already mean a render pass, a sampler/file filter and a compiled pipeline in this repository | `ADR-2026-12-04-meshstudio-operations-are-configured-objects.md` |
| D12 | Progress and cancellation folded into `SimplifyOptions` / `NormalsOptions` | `G14`: the run lives for one call, the options live for the operation's lifetime; mixing them leaves a configured operation carrying a dead sink | `ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md` |
| D13 | The kit links `vn::progress` and borrows a `ProgressIndicator` | `G8`/`G10`: a whole module edge for a leaf callback; `geometry.md` G14 already said try a dependency-free callback first | `ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md` |
| D14 | `cancelled` added to `OperationResult` | `G4`: the command owns the shared stop source and reads its own token; a second status vocabulary is two answers to one question | `ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md` |
| D15 | A second open command or a per-open precision dialog | `G1`/`G8`: the shell's `open_document` is the one open flow and the format's `read` is its slow half; a product command naming the path would duplicate it, and the precision is persistent settings state the Settings window already edits | - |
| D16 | Keeping the `BrepShape` in the document for later re-meshing | `G10`/`G14`: the model is the document's content; holding the solid would keep a parse product alive for the whole session and make edits and lifetime rules depend on the backend type | - |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | `meshstudio-cli --version` prints `Vine Mesh Studio CLI <version>` and exits 0 | `meshstudio_cli_version` (CTest) |
| T2 | `--list-commands` lists `open_document`, `simplify`, `generate_normals`, `export`; `convert` is an explicit action (not a command), listed by `help` and reachable as `convert --help` | `meshstudio_cli_list_commands`, `meshstudio_cli_convert_usage` (CTest) |
| T3 | `convert` OBJ -> ASCII STL writes a real STL that reads back as one triangle and reports `format: stl` on stdout | `MeshOperationsTest.ConvertsObjToAsciiStl`, `meshstudio_cli_convert` |
| T4 | Smooth normals point out of a known plane and leave the counts alone | `MeshOperationsTest.SmoothNormalsPointOutOfThePlaneWithoutMovingTheCounts` |
| T5 | A content change raises `changed` once, marks dirty and updates the counts | `MeshStudioTest.AContentChangeAnnouncesItselfAndUpdatesTheCounts` |
| T6 | `open_document` opens a document and reports its name/type; a processing command with none refuses | `meshstudio_cli_open_document_reports_the_document`, `meshstudio_cli_simplify_needs_document` |
| T7 | The info panel re-reads the counts when the current document changes | `MeshStudioTest.TheInfoPanelFollowsAContentChange` |
| T8 | The format defaults to the extension; the option wins; an unknown extension is refused; a text encoding for a binary-only format is refused | `MeshOperationsTest.DefaultsTheFormatFromTheOutputExtension`, `MeshOperationsTest.ResolvesTheFormatFromTheOptionOrTheExtension`, `MeshOperationsTest.RefusesAnUnknownOutputFormat`, `meshstudio_cli_convert` (refusal case) |
| T9 | The `--format` choices are the exporter's vocabulary | `MeshOperationsVocabularyTest.TheFormatChoicesAreTheExporterVocabulary` |
| T10 | Flat normals give one vertex per corner with that face's normal | `MeshOperationsTest.FlatNormalsGiveEveryCornerItsOwnFaceNormal` |
| T11 | Simplification lowers the triangle count, stays in the source's box and is deterministic | `MeshOperationsTest.SimplificationReducesTheTriangleCount`, `MeshOperationsTest.SimplificationIsDeterministic` |
| T12 | A ratio outside (0, 1] is refused and a mesh the grid cannot reduce answers `changed == false` | `MeshOperationsTest.SimplificationRefusesARatioOutsideTheRange`, `MeshOperationsTest.SimplificationOfATwoTriangleQuadChangesNothing` |
| T13 | A reduced mesh whose source had normals is re-authored | `MeshOperationsTest.SimplificationKeepsTheNormalChannelTheSourceHad` |
| T14 | `convert --simplify --normals` writes fewer triangles than the source had | `MeshOperationsTest.ConvertSimplifiesAndAuthorsNormalsBeforeWriting`, `meshstudio_cli_convert_chain` |
| T15 | The chain is part of the action usage/help | `meshstudio_cli_convert_usage` |
| T16 | The Edit tab exists after the View tab with `Document` and `Mesh` groups; the camera preference is the application's, not a group this product contributes; the Export page carries `export`, is role-placed and withdraws by provider, while Open is the shell's page built from the model type's readable formats with a file suffix | `MeshStudioRibbonTest.AddsTheEditTabAfterTheShellsViewTab`, `AppShellCatalogueTest.TheStoredPreferenceAndTheLiveOneFollowEachOther`, `MeshStudioBackstageTest.AddsTheExportPageWithACommandBoundEntry`, `MeshStudioBackstageTest.WithdrawsOnlyItsOwnPage` |
| T17 | The panel lists the nodes in pre-order with their own triangle counts, the size and the selection | `MeshStudioStructureTest.ThePanelListsTheNodesAndReadsTheSelection` |
| T18 | Clicking a row selects that node and ticking a row hides it without dirtying the document | `MeshStudioStructureTest.ThePanelListsTheNodesAndReadsTheSelection`, `MeshStudioTest.HidingAPartIsViewStateThatOutlivesARebuildAndLeavesTheDocumentClean` |
| T19 | A selection survives a content rebuild and is cleared when its part disappears | `MeshStudioTest.SelectionIsAModelIndexAndSurvivesAContentChange` |
| T20 | `frame_selection` refuses without a selection and aims the camera at the part's box with one | `MeshStudioStructureTest.TheFrameSelectionCommandRefusesWithoutASelectionAndFramesWithOne`, `MeshStudioTest.FramingAPartAimsTheCameraAtItsBox`, `CameraManipulatorTest.FittingABoxFramesThatBoxNotTheScene` |
| T21 | An operation applies the same algorithm its function runs, with its parameters settable | `MeshOperationsOperationTest.AnOperationRunsTheSameAlgorithmItsFunctionRuns`, `MeshOperationsOperationTest.ANormalsOperationKeepsItsSettingBetweenRuns` |
| T22 | A set-taking operation keeps the references after the caller drops them | `MeshOperationsOperationTest.ADeleteOperationKeepsTheReferencesAfterTheCallerDropsThem` |
| T23 | A chain applies in order, stops at the first refusal and names it; an empty list is an unchanged success | `MeshOperationsOperationTest.RunOperationsAppliesEveryStepInOrderAndReportsTheSummedChange`, `MeshOperationsOperationTest.RunOperationsStopsAtTheFirstRefusalAndNamesTheStep`, `MeshOperationsOperationTest.AnEmptyOperationListIsAnUnchangedSuccess` |
| T24 | The navigation preference reaches a document view's manipulator: the picture opens in it, a change reaches a live picture at once, and neither dirties the document | `MeshStudioTest.TheNavigationPreferenceReachesTheViewsManipulator` |
| T25 | `simplify` reports a monotonic fraction that reaches 1.0 and stops early when the context's token is requested | `MeshOperationsContextTest.SimplifyReportsAMonotonicFractionThatReachesOne`, `MeshOperationsContextTest.CancellingSimplifyLeavesTheModelUntouched`, `MeshOperationsContextTest.AnAlreadyCancelledSimplifyReturnsWithoutTouchingTheModel` |
| T26 | a chain is one monotonic scale across its steps, and normals observe an empty context | `MeshOperationsContextTest.RunOperationsReportsOneMonotonicScaleAcrossItsSteps`, `MeshOperationsContextTest.AnAlreadyCancelledNormalsRunDoesNothing`; the command half is not automated (the plugin is not loaded by `test_gui`) |
| T27 | reading a model reports byte-level progress between the endpoints and answers `Cancelled` when stopped before the read, during it or during the build | `MeshOperationsTest.LoadingABinaryStlReportsByteLevelProgress`, `MeshOperationsTest.CancellingALoadAnswersCancelledAndReturnsNoModel`, `MeshOperationsTest.CancellingALoadMidReadStopsBeforeTheWholeFileIsRead`, `MeshOperationsTest.CancellingALoadDuringTheBuildAnswersCancelledAndReturnsNoModel` (`test_meshstudio`); the command half is not automated for the T26 reason |
| T28 | one command's scale reserves its install stage: the worker stage closes at `kWorkerStageShare`, the install stage takes the scale to 1.0, and both are inert when there is no host | `MeshStudioTest.ACommandScaleKeepsItsInstallStageBelowTheWorkerStage` |
| T29 | an in-place edit's four outcomes answer from one place, and a model that changed is announced exactly once while a no-op is not announced at all | `MeshStudioTest.AModelEditAnswersAndAnnouncesFromOnePlace` |
| T30 | every launched file becomes one `open_document` run (type `model`) in argument order; a failed file does not stop the rest; a cancelled run stops the sequence | `MeshStudioLaunchedFilesTest.*` (`test_gui`) |
| T31 | the launch subscription is made only in a windowed host, so a console run's `open_document ...` command line is not read as files | `MeshStudioPlugin::load()` (`subscribeLaunchedFiles()` is called only inside its `Widgets` branch); the console front end is covered by `test_cli` |
| T32 | a conversion the caller stops writes no output, answers not-ok with the cancellation message, and reads that fact from the run's range rather than from a step's message | `MeshOperationsTest.CancellingAConversionWritesNothingAndAnswersNotOk` |
| T33 | a plugin-built `Model` opens as the ordinary `model` document through `kit::ModelDocumentPayload` and the `model` type's opener; a null model and a model with no triangle mesh are refused with nullptr; the document records no source; the type's `content` callback returns a payload carrying the document's current model | planned - `MeshStudioTest.APluginModelPayloadOpensAModelDocument` |
| T34 | a STEP file reads into one solid node over bounded face/edge chunk entries with a paired `brep::TopologyMap` and normals, the solid is released inside the load, `convert` reads a STEP input, and the format registers for `model` only by its suffixes when the backend is present | `MeshOperationsTest.ReadsAStepFileIntoOneSolidNodeWithATopologyMap`, `MeshOperationsTest.ConvertsAStepInputToStl`, `MeshOperationsTest.CancellingAStepLoadAnswersCancelled`; `MeshStudioStepTest.AReadStepModelCarriesChunksAndATopologyMap`, `MeshStudioStepTest.TheStepFormatRegistersForTheModelTypeAndResolvesByItsSuffixes` |
| T35 | the precision configured before the open reaches the tessellation, and the settings register with the brep defaults | `MeshOperationsTest.ReadsAStepFileWithThePrecisionItIsGiven`, `MeshStudioStepTest.TheReaderUsesThePrecisionSetBeforeTheOpen`, `MeshStudioStepTest.ThePrecisionSettingsAreRegisteredWithBrepDefaults` |
| T36 | a stop requested inside the OCCT translation of a STEP read answers `Cancelled` from the load band | `MeshOperationsTest.CancellingAStepLoadDuringTheTranslationAnswersCancelled` |
| T37 | the headless selection state applies the shared selection modes and domain-group rules with one change value and pairs/resets element selection across topology-map sync | `ModelSelectionTest.PointAndElementDomainsStayExclusiveWhileFaceAndEdgeBitsetsRetain`, `ModelSelectionTest.TopologySyncPairsSelectionAndAppliesTheOpeningKind` |
| T38 | `export --scope selected` writes only the selected node subtree, selected triangles or selected faces and refuses an empty or edge-only selection | `MeshStudioTest.ExportCommandExportsSelectedNodeAndTriangle`, `BrepSelectionTest.ExportCommandExportsSelectedFaceAndRefusesEdgeSelection` |

## 9. Status and Evolution

### 9.1 Current state

`open_document` (the shell's flow over the registered formats), `simplify`, `generate_normals`, `export`
and the standalone `convert` action all work. Processing commands act on the current document, announce a change once, and stay silent
(no dirty flag) when nothing changed. The GUI has a product-owned Edit tab beside the shell's View tab for editing
commands - including `reload_document` in its `Document` group - and the shell's Open/Save pages plus the product's
Export page on the Backstage, and the console front end is installed as `meshstudio-cli`. The camera's metaphor is not here: the shell states it as an
application preference (`graphics-navigation.md` 2.13).
The standalone `convert` CLI action is not a `CommandManager` command: it runs the same operations
as the document commands, in the fixed order simplify then normals, before the host exists; the kit still honours
progress/cancellation when a caller supplies a range.
The standalone `convert` action and a C++ consumer compose through `kit::runOperations()` over `Operation` objects (§2.15); the free
functions remain the algorithms.
The algorithms those commands call are the library `meshstudio::Kit` (§2.11); `ModelDocument` is the plugin's own
header, because a document type exists only inside this host. The plugin registers and the suites link the same
compiled image. The GUI reads the model's
structure: a Structure panel lists the current document's nodes with per-part visibility, the selection domain and the
selection readout, shows the model's size, and selection is view state addressed by model index (§2.12, §2.13);
`frame_selection` aims the camera at the selected part. The Edit tab also selects and deletes triangles (Ctrl+click) and merges
parts; both operations rewrite the model's own arrays and are specified in `meshstudio-editing.md`. The ribbon reaches every declared parameter through the framework's
generated form (§2.14), so a GUI run and a CLI run send the same values. Progress and cancellation are the
`vn::progress::ProgressRange` seam (§2.16, F15), landed with `simplify` as the reference implementation: the command
is `LongRunning`, hops to a worker, hands the worker stage's range to the kit and maps a stop request it reads back
to `Cancelled`; the ambient bar and cancel button it reports into are `appfw-progress.md`. Opening a model takes the
same shape through the shell's format flow (§2.17, F16): the format `read` runs on the worker, reports real byte
progress through that range, and the document is created back on the application thread from the read's
`ModelDocumentPayload`, so the opener stays the only door into a `ModelDocument`. Progress and cancellation now have ONE vocabulary end to end: the loader,
the kit and the commands all speak `ProgressRange`. Every command that hops reports into ONE scale with two stages - the worker stage
and the install stage that covers the application-thread half - so 100 % is reached with the picture, not with the
parsed bytes (§2.17, `N12`). STEP files open through the `model` type's readable `step` format (F19, §2.21): the
read goes through `kit::loadModel()` (`BrepLoader`, which reports the STEP parse's bytes and the OCCT translation's
progress and observes the stop through the read band's range, + `tessellateToModel()`, the `BrepShape` released before returning), the precision comes
from `meshstudio.step.deflection` / `meshstudio.step.angle` registered in the Settings window, and `convert` reads a
STEP input through the same loader.

The product plugin is layered by subject (`2.22`): `ModelDocument`/`ModelRead`/`ModelDocumentOpeners.hpp` own data and
one document door, `ModelSelection` owns all headless selection state and domain rules, `ModelScene`/`ModelHighlight`
own scene building and highlight resources, `ModelPickTool` owns click/key routing, and `ModelRenderView` only wires
the render control and public signals; `ModelCommandSupport.hpp` gives commands one target/refusal/commit vocabulary.

### 9.2 Known gaps

- `convert` is a standalone CLI action composing the kit rather than the commands, because a child execution inherits
  its parent's target and a file flow has none; per-step history therefore does not exist and the pre-host action has no
  command stop source (`../backlog/meshstudio.md` M3). The kit composition reports through one `ProgressRange` in
  three bands (load, processing, export) and its load reports real byte progress, but the export still reports nothing
  (meshio's exporter has no seam).
- Simplification is vertex clustering, so the ratio is a target rather than an exact count (`D7`); an
  edge-collapse replacement would land behind the same `kit::simplify()` contract (`../backlog/meshstudio.md`
  M4).
- Texture coordinates are not re-parameterised by simplification (`N6`); a textured model needs a high ratio.
- `export` writes a new file and does not update the document's source; its optional `scope` parameter defaults to
  `all`, so existing invocations are unchanged. The shell's `save_document` /
  `save_document_as` write through the registered formats and record the source. There is no undo and no close
  question yet, so a dirty document still closes freely (`N5`, `../backlog/meshstudio.md` M5). The workbench
  decision (`ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` 4) fixes the shape: a bounded stack of
  shallow models in `ModelDocument`, snapshot at the start of an Undoable command's body, and the rule that such a
  command replaces entries instead of mutating a mesh a snapshot shares.
- Element editing is in place: triangle selection/deletion and part merging are specified in
  `meshstudio-editing.md`; undo and a close question are still `M5`, so an edit is not undoable yet and a dirty
  document still closes freely (`N5`).
- Reload from the document's source is implemented (`meshstudio-reload.md`): a file-opened document records
  `DocumentSource{u8"file", <path>}`, `reload_document` resolves the readable format by the source's suffix and
  re-reads it through the same `read` the open flow uses, and the memory opener records no source.
- The plugin model payload (`2.20`, F18) and the mesh formats registered through the document-format registry
  (appfw-document-model.md 2.12) are in the tree (2026-12-22): the `content` callback returns a `ModelDocumentPayload`
  for the document's current paired content value, so a foreign format reads and writes a `model` document without an
  appfw-aware accessor, and `open_document` is the open flow (`open_mesh` is retired).
- Large B-rep display/selection is in the tree (2026-12-25): one solid node over bounded face/edge chunk entries
  paired with `brep::TopologyMap`, product display/edge-scene partition, headless display map/selection/highlight
  planner, `Ctrl+A`, lazy chunk-BVH picking and generic line picking, selection-domain switching through the structure
  panel's combo and keys `1`-`4`, exclusive point/element selection domains and structural map validation
  (`brep-display.md`); the fixed-fixture benchmark and chunk tuning remain in `../backlog/brep.md` item 3.

### 9.3 Compatibility / migration

The product was renamed from `model-viewer` to `meshstudio` (see
`ADR-2026-12-01-model-viewer-product-is-meshstudio.md`); the CLI is new, so no caller migrates. The product library
`MeshStudioCore` (then `vn::MeshStudioCore`) became the kit `meshstudio::Kit`, which holds the algorithms only -
nothing outside this repository linked it, so no caller migrates; the target was renamed once more when the package
took its own namespace (`ADR-2026-12-04-a-package-names-its-own-targets`). The kit is that library's SDK: its headers
install under `include/meshstudio/kit/`, it exports `meshstudio::Kit` from `find_package(MeshStudio)` (the product's
one package, which every library of the product joins), and `MESHSTUDIO_KIT_ABI_VERSION` states its binary contract
(an out-of-tree plugin rebuilds when it changes).
`MergeScope` states `std::uint8_t` because the value crosses that boundary in `MergeOptions`. `export`'s `output`
parameter is declared `File` with `require_existing = false` (a path the command writes), which changes the prompt a
GUI shows and the usage label, not the token's syntax; the standalone CLI `convert` action parses and validates its
own input/output/format/encoding configuration. A caller outside the repository reaches the same I/O through
`vn::meshio` directly. The operation classes and `runOperations` are additive symbols,
so an existing plugin keeps loading; `Operation`'s vtable is append-only, and a change to its existing order bumps
`MESHSTUDIO_KIT_ABI_VERSION`.

- Landed 2026-12-22 (plugin ABI 47u): the document-format registry (`appfw-document-model.md` 2.12) makes the
  plugin payload the type's content payload (`DocumentTypeRegistration::content`), registers the meshio formats for
  `model` (read -> `ModelDocumentPayload`, write -> `kit::exportModel` over the content payload), retires `open_mesh`
  (the shell's `open_document type=model input=file:<path>` is the open flow; `LaunchedFiles` dispatches it
  with `{type, input: sourceText}`), moves `reload_document` onto `readerForExtension()` + `read` + the document's
  adopt path, and removes the type's `open_entry` (the readable formats are its open door - the shell's Open page
  lists it while it has a readable format with a file suffix).

- Product-internal module split (2026-12-26): `ModelSelection.hpp`, `ModelScene.hpp`, `ModelHighlight.hpp` and
  `ModelPickTool.hpp` were extracted from `ModelRenderView.hpp`; `openModelDocument()` and
  `readModelFormatPayload()` became the single document-creation and format-read doors. These are header-only
  product modules: no framework, kit ABI, payload or command declaration changed.

## 10. References

- Product source: `src/apps/meshstudio/` (`kit/`, `gui/`, `cli/` including `cli/CliActions.*`, `plugins/meshstudio/`).
- STEP format and precision settings: `src/apps/meshstudio/plugins/meshstudio/src/ModelStepFormat.hpp`, `ModelRead.hpp`;
  the B-rep load is `src/apps/meshstudio/kit/src/ModelIO.cpp`; the OCCT runtime RPATH is `cmake/VineOpenCASCADE.cmake`.
- Ribbon contribution: `src/apps/meshstudio/plugins/meshstudio/src/MeshStudioRibbon.cpp`, `res/res.qrc`.
- Backstage contribution: `src/apps/meshstudio/plugins/meshstudio/src/MeshStudioBackstage.cpp`.
- Algorithm kit and commands: `src/apps/meshstudio/kit/sdk/meshstudio/kit/Operation.hpp`,
  `.../Operations.hpp`, `.../SimplifyOperation.hpp`, `.../GenerateNormalsOperation.hpp`,
  `.../DeleteTrianglesOperation.hpp`, `.../MergeOperation.hpp`, `src/apps/meshstudio/kit/src/`,
  `src/apps/meshstudio/plugins/meshstudio/src/commands/`.
- Workbench: `src/apps/meshstudio/plugins/meshstudio/src/ModelStructurePanel.hpp`, `ModelRenderView.hpp`,
  `commands/FrameSelectionCommand.cpp`; the model-node table is `graphics::SceneBuild::nodes` (`graphics-scene.md`)
  and the framing rule is `OrbitCameraManipulator::fitToBox` (`graphics-navigation.md` F8).
- Mesh I/O: `src/loaders/meshio/sdk/vine/meshio/`; design in `meshio-brepio-design.md`.
- Selected export subset: `src/base/models/sdk/vine/models/ModelSubset.hpp`; design in `models-subset.md`.
- Host contract: `appfw-app-hosts.md`; command kinds and prompting: `appfw-command-arguments.md`; console
  front-end shape in `app-vntest-cli.md`; ribbon placement in `appfw-ribbon.md`.
- The product-template contract this product is the reference for: `apps-product-template.md` (declaration, standard
  boot, library, content plugin, shell contributions, test seams).
- Decisions: `.ai/decisions/ADR-2026-12-01-meshstudio-cli-and-operations.md`,
  `.ai/decisions/ADR-2026-12-01-meshstudio-simplification-is-vertex-clustering.md`,
  `.ai/decisions/ADR-2026-12-01-meshstudio-business-is-a-product-library.md`,
  `.ai/decisions/ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md`.
- Editing design: `meshstudio-editing.md`; decision
  `../decisions/ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md`.
- Operation objects: `../decisions/ADR-2026-12-04-meshstudio-operations-are-configured-objects.md`.
- Progress and cancellation: `../decisions/ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`.
- Open work: `.ai/backlog/meshstudio.md` (a flow composed of child commands, edge-collapse simplification, undo
  and a refusing close).
- Tests: `tests/test_meshstudio`, `tests/test_gui`, `tests/test_cli`, `tests/test_graphics` (the conversion's node
  table and the box framing).
