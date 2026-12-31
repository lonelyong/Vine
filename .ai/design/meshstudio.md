# Mesh Studio — the mesh inspection and processing product

> **Status**: current (mesh-only: the `mesh` document type registers meshio formats, has one content payload/opener,
> and the shell's format flow reads meshio files; simplify, generate_normals, export and the standalone CLI file actions
> (convert`, `simplify`, `generate-normals`) work; multi-node/triangle selection with box selection and select-all/invert/clear, hide
> selected/unselected/show all, node rename, triangle deletion and node merging work; the GUI carries document edits on
> an Edit tab, view-only state (selection, visibility, framing, panels) on a View tab, the selection context menu on
> the viewport and Structure panel, and file operations on the shell's Backstage; B-rep formats and views belong to
> BrepStudio)
> **Last verified**: 2026-12-31
> **Scope**: the `meshstudio` product: its two front ends (`meshstudio`, `meshstudio-cli`), the algorithm library
> (`meshstudio::Kit`) they link, the Edit and View ribbon tabs, the viewport box-selection gesture (detailed in
> `meshstudio-box-selection.md`), the shared selection context menu and the Export
> Backstage page (Open/Save are
> the shell's `FilePages`), the document-centric commands (`simplify`, `generate_normals`, `export`), the `mesh` type's
> registered meshio formats and one content payload (`MeshDocumentPayload`), and the standalone `convert`, `simplify` and `generate-normals` CLI file actions. Its vocabulary is the model's own: a node is one structural part/placement, an entry is
> a mesh plus its material, and a triangle is an entry-local ordinal. It excludes mesh I/O itself (see
> `meshio-brepio-design.md`), B-rep source/display (BrepStudio owns it, see `brepstudio.md` and `brep-source.md`)
> and the host contract (see `appfw-app-hosts.md`).
> **Sources**: `src/apps/meshstudio/`, `tests/test_meshstudio`, `tests/test_gui`, `tests/test_cli`,
> `.ai/decisions/ADR-2026-12-01-meshstudio-cli-and-operations.md`,
> `.ai/decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md`,
> `.ai/decisions/ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md` and
> `.ai/decisions/ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`,
> `../decisions/ADR-2026-12-27-convert-is-format-conversion-not-processing.md` and
> `../decisions/ADR-2026-12-27-cli-has-no-one-shot-exec-action.md`.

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
  and an asynchronous body; the CLI host runs session commands only inside its `repl` host command.
- `vn::meshio::MeshLoader` / `MeshExporter` read and write STL, OBJ, PLY, glTF, GLB, FBX, COLLADA and 3MF with one
  format table and value-based failures.

### 1.2 Goals

- Processing commands act on the current `mesh` document and change it in memory; they never name a file.
- One `export` command serializes the current model, and the FORMAT is chosen there.
- Simplification reduces a model's triangle count towards a ratio, and normal generation authors a smooth or a
  flat normal channel - both as in-memory operations on the current document.
- A document reports its own content change, so the view rebuilds and the info panel re-reads the counts.
- The shell's `open_document` opens a file through the type's registered formats without a dialog, so a
  shell can drive the same workflow as the GUI.
- The GUI reaches every command from the product-owned Edit or View ribbon tab, the selection context menu, or the shell's Backstage.
- A `meshstudio-cli` console front end whose explicit standalone file actions `convert`, `simplify` and
  `generate-normals` run one format conversion or one processing operation per file job for scripts without a
  document or GUI host.

### 1.3 Non-goals

- No filter graph / pipeline language; a sequence is a REPL session, while a standalone file action applies at most
  one operation and `convert` only changes format/encoding.
- No quadric error metrics or edge-collapse decimation: simplification is vertex clustering, which cannot
  introduce a self-intersection or a non-manifold result (see `D7`).
- No texture re-parameterisation after simplification; the cluster keeps its representative corner's coordinates
  (see `N6`).
- No point-cloud, B-rep or image processing. MeshStudio is mesh-only: STEP/IGES/BREP reading, B-rep topology
  sidecars, face/edge selection and B-rep editing belong to BrepStudio (`brepstudio.md`,
  `ADR-2026-12-27-meshstudio-is-mesh-only.md`); point clouds and images are separate modules and separate products.
- No second command system or argument parser for session operations; `meshstudio-cli` declares its standalone file actions explicitly in `cli/CliActions.cpp` and runs them before the host, while document commands stay in `CommandManager` and run only in the REPL/GUI.

### 1.4 Conclusion in one sentence

**A mesh operation is a `Command` that transforms the current document's model in memory, `export` serializes
that model with a format chosen at export time, and the CLI's standalone file actions (`convert`, `simplify`,
`generate-normals`) apply one job per invocation through the same kit.**

## 2. Design Points

### 2.1 A product is two front ends, one library and one plugin

- **What**: `src/apps/meshstudio/` holds `kit/` (the algorithm library `meshstudio::Kit`), `gui/` (the
  `meshstudio` executable), `cli/` (the `meshstudio-cli` executable) and `plugins/meshstudio/` (the product plugin).
  `vn_begin_product(meshstudio)` states the id once; both front ends inherit it and scan
  `plugins/vine/meshstudio`. Each front end is a declaration over the shared app-support unit
  (`apps::productConfig`, `apps::runGuiFrontEnd` / `apps::runCliFrontEnd`), so its `main` states only what that front
  end is; the composition contract is `apps-product-template.md` and MeshStudio is its reference implementation. The
  plugin uses every extension point that contract lists (one `mesh` document type with one content payload/opener,
  one view, three dock panels with `meshstudio.dock.*` ids, one tab, its `Export` Backstage page (the shell's
  `FilePages` builds `Open` from the mesh type's registration) and the mesh commands) and edits no shell code to do
  it. The GUI target also ships the product application mark: a transparent regular-hexagon mesh glyph split into six
  alternating teal triangles with vertex nodes and one contrasting lime triangle (`gui/res/meshstudio.svg`, one
  theme-neutral mark with no dark colourway, multi-size `meshstudio.ico` generated with `tools/vnicon` and
  embedded through `gui/res/app.rc`, Qt resources in `gui/res/app.qrc` under `/app`), declared
  through `ProductIdentity` and embedded into the plugin through `vn_product_mark_header()`, so the window icon,
  startup frame, about page and plugin metadata share one identity (`apps-product-template.md` 2.2).
- **Why**: `G1`, `G5` — a command must reach both front ends, so the plugin that registers it cannot belong to one
  executable; and the algorithms both of them run have to be linkable by both, so they cannot live in the plugin
  either (§2.11). The product id is the domain, the executable name is the front end, and the CLI passes only `NAME`.
- **Boundary**: the CLI is not a plugin and does not own a second command system for document operations; it is a host
  leaf (`createCliApplication`) in front of the same `CommandManager`, plus an explicit standalone action table
  (`CliActions`) for the file-based `convert`, `simplify` and `generate-normals` jobs.

### 2.2 The document owns the model; a command transforms it in memory

- **What**: `simplify` and `generate_normals` declare `document_types = { MeshDocument::kTypeId }`, read the
  mesh document the dispatch resolved (`CommandExecutionContext::target()`), transform its `models::Model` through
  `<meshstudio/kit/Operations.hpp>`, and call `MeshDocument::commitChange()`.
- **Why**: `G1`, `G4`, `G12` — the document is the one owner of the open model; a command that took paths would
  duplicate the open/export boundary and could act on a file nobody has open. Typed requirements make "this command
  needs a mesh document" a fact the UI and CLI can see before the click.
- **Boundary**: the kit takes a `vn::models::Model&`; it does not know about documents, views or files.
  A command that needs more than the resolved target refuses with `NotApplicable`.

### 2.3 A content change is announced by the document, once

- **What**: `MeshDocument::commitChange()` recomputes the counts, sets the dirty flag and triggers
  `MeshDocument::changed`; `replaceModel()` replaces the model and then calls it. `MeshRenderView` rebuilds its
  scene and `MeshInfoPanel` re-reads the counts by subscribing to that signal. Undo/redo restore document snapshots
  only and announce through the same `changed`; the view rebuild is the view's reaction (a CLI host has none), never
  part of document history.
- **Why**: `G1`, `G11` — "the document changed" has one publisher and one meaning. The framework deliberately keeps
  no `dirtyChanged` event (`appfw-document-model.md` D5): a document type raises its own change event and the host
  subscribes, so the product owns the vocabulary and the framework owns only the lifecycle.
- **Boundary**: the signal carries the document, not a diff; a listener re-reads what it needs (counts, the model).
  A command calls `commitChange()` exactly once after a successful in-place change.

### 2.4 Export is serialization; the format belongs to the request

- **What**: `export <output> [--format] [--encoding] [--scope all|selected]` reads the current document's `Model`
  and writes it with `kit::exportModel()`. The format defaults to the output extension and `--format` overrides it;
  `kit::resolveFormat()` is the ONE implementation of that rule, called by the file-job helpers (`convert`,
  `simplifyFile`, `generateNormalsFile`), by the export body and by the standalone file actions that report the format
  they wrote. `--encoding text` is refused for a format whose
  `MeshFormatInfo::has_encoding` is false: the exporter would ignore the value, and a parameter that silently does
  nothing is not a value the domain has (`G4`). `--scope selected` derives a temporary `models::Model` through
  `models::ModelSubset` (`models-subset.md`) from the view selection: every selected node's subtree or the selected
  triangles; an empty selection is refused. The derived model is never installed into the document.
- **Why**: `G4`, `G6` — a document holds a format-agnostic model, so the target format is a property of the export
  request, not of the document or of the operation that produced it. `export` is not `save`: it writes a NEW file and
  leaves the document's source and dirty state alone.
- **Boundary**: the format vocabulary is `vn::meshio`'s; `kit::formatNames()` and `kit::formatFromName()` iterate its
  `allFormats()` list, so the choices cannot drift from what can be written - a format added to meshio's table reaches
  the `--format` choice without an edit here. Selection stays view state; the command maps it to `ModelSubset` calls
  and leaves the document source/dirty state untouched.

### 2.5 An operation answers success and change, not availability

- **What**: `kit::OperationResult` carries two facts and a diagnostic: `ok` (the request ran or was refused) and
  `changed` (the model is different), plus `message`. ONE function reads them into a command answer -
  `commitMeshEdit()` (`commands/MeshEditSupport.hpp`) - as `Success` + `commitChange()`, `Success` without a
  change announcement, and `Failed` (a real refusal). Every in-place edit calls it; a command with a post-commit
  action (selecting the node a merge produced) passes one `after` callable instead of copying the mapping, and a
  worker-scaling edit reaches it through `runMeshWorkerEdit()` in the same header.
- **Why**: `G4`, `G8` — "nothing to do" is not a failure and not an edit. A model already at the requested ratio,
  one whose grid cannot remove a triangle without destroying it, or one whose normals already match the request
  answers `ok == true` with `changed == false`, so the document is not marked dirty for an edit that did not happen.
  The former third state (`implemented == false`) had no in-tree producer: a feature is either in the catalogue and
  works, or it is not registered. Removing it leaves one two-valued result the kit and commands can agree on.
- **Boundary**: `changed` is a fact of the kit, not a command status; a refusal is `ok == false` and maps to
  `Failed`; `NotApplicable` remains the command layer's "understood, nothing went wrong, not available here" (exit
  code 3) for missing targets or selections.

### 2.6 The kit does not rescale geometry

- **What**: `kit::loadOptions()` sets `ScaleMode::Disabled`; the one loader (`kit::loadModel()`) uses it, and the
  format-read path calls that loader.
- **Why**: `G4`, `G10` — the loader's default `Auto` mode infers millimetres from the AABB and rescales, which is
  right for a robot package and wrong for an editor: a command must not change a vertex as a side effect.
- **Boundary**: an operation that genuinely needs unit conversion takes it as an explicit option, not as a side
  effect.

### 2.7 Orchestration is a session command, the REPL, or one standalone file action

- **What**: interactive sequences are the REPL (`open_document type=mesh input=file:a.obj` → `simplify
  --ratio 0.5` → `export b.stl`), whose dispatcher re-resolves the current document per line. The one-shot path is
  a set of explicit standalone `CliProductAction`s in `src/apps/meshstudio/cli/CliActions.cpp` (not
  `CommandManager` commands), each run before `Application`, plugins, config or a document exist:
  `meshstudio-cli convert <input> <output> [--format] [--encoding]` is format/encoding conversion only, while
  `simplify <input> <output> [--ratio <r>] [--format] [--encoding]` and `generate-normals <input> <output> [--mode
  smooth|flat] [--format] [--encoding]` apply one operation between load and export. Their typed handlers compose the
  kit (`convert()`, `simplifyFile()`, `generateNormalsFile()`) with `context.progress.range()`; the framework
  parses/helps/renders and owns the lifecycle (`appfw-cli.md`).
- **Why**: `G1`, `G4`, `G12` - the REPL's per-line target resolution is the framework's sequence driver, and session
  commands own the open document. A one-shot file job has no document, opens and exports files explicitly and must
  work on a headless console; declaring it as an explicit product action rather than a command keeps document
  requirements out of the keyless path and keeps the command registry session-only. Keeping conversion and each
  processing operation as separate actions keeps their semantics honest: `convert` never changes geometry.
- **Boundary**: no filter graph or multi-step batch language; an in-memory sequence is `kit::runOperations()` over
  `Operation` objects (§2.15), a list rather than a graph. A command name is never an action and there is no one-shot
  `exec`; session commands need a session (the REPL or GUI).

### 2.8 What the shape borrows from MeshLab and other tools

- **What**: a mesh tool exposes named operations (MeshLab filters, Blender operators, VTK filters) that act on the
  open mesh, plus a batch front end (MeshLab's batch mode) that composes open + filter + export.
- **Why**: `G6`, `G9` — the command model already is the session catalogue (name, parameter declaration, body,
  dispatch), so mapping a document operation to a `Command` gives the GUI a menu entry and the REPL a command; the
  standalone file actions are the one-operation batch counterpart.
- **Boundary**: no filter graph; each command is one operation on the current model, and a CLI file action applies one
  operation (or none for `convert`). A sequence has ONE implementation: `kit::runOperations()` over `Operation` objects
  (§2.15), which a C++ consumer calls directly.

### 2.9 Simplification is vertex clustering, not edge collapse

- **What**: `kit::simplify` clusters the vertices a mesh's valid triangles name into the cells of a grid spanning
  their box; each occupied cell becomes one vertex (the average of the vertices in it), collapsed and repeated
  triangles are dropped, the result stores only the vertices its surviving triangles use, and the grid resolution is
  the one whose triangle count lands closest to `ratio * triangleCount()`. Stored vertices no triangle names are
  ignored while clustering and do not survive a reduction, so a deleted-triangle leftover or a stray far vertex
  cannot stretch the grid or steer a cell's average or attributes. With `boundary == SimplifyBoundary::Preserve`
  every vertex on an open-boundary edge (an edge used by exactly one valid triangle) is locked into a cluster of its
  own, keeping the outline exact while interior vertices still cluster; `Free` is the historic behaviour. Edges are
  matched by endpoint positions, not raw vertex indices, because the loader keeps per-corner vertices: a per-corner
  file is still one surface to the boundary rule.
- **Why**: `G10`, `G11` — a clustering pass is linear, deterministic (same input and ratio, same mesh), cannot
  flip a triangle or create a non-manifold edge, and needs no priority queue or half-edge structure. A greedy edge
  collapse reaches a closer ratio but needs a topology with adjacency, a validity check per candidate and a
  tie-break that is easy to get wrong; that is a later replacement behind the same `kit::simplify()` contract, not
  a prerequisite.
- **Boundary**: the ratio is a TARGET the grid can only approximate; a mesh too small for the grid is left
  untouched and the result says `changed == false`. The source's normal channel is re-authored on the reduced
  triangles when it had one (the old normals describe triangles that no longer exist). `kit::modelBounds` likewise
  boxes only vertices the topology draws (triangle corners and line segment ends), never stored unreferenced ones,
  so the Structure panel's size readout matches the picture.

### 2.10 The product splits document edits from view state across Edit and View tabs, and its file commands on Backstage

- **What**: `installMeshStudioRibbon()` adds two product tabs after the shell's Render tab. **Edit** is grouped by task:
  `Document` (`undo_edit` / `redo_edit` / `reload_document`), `Modify` (`delete_triangles` / `merge`), `Refine`
  (`simplify` / `generate_normals`) and `Cleanup` (`weld_vertices` / `compact_vertices` / `flip_normals`). **View**
  holds every view-only concern in workflow order: `Select` (the checkable `click_select` / `box_select` selection
  tools), `Selection` (`select_all` / `invert_selection` / `clear_selection`), `Visibility` (`hide_selected` /
  `hide_unselected` / `show_all`), `Navigate` (`frame_selection`)
  and `Panels` (one
  `DockPanelToggles` toggle per docked product panel - Structure on the left, Information and Properties on the
  right). Selection is view state, never dirty and never in history, so it shares the View tab with visibility and
  framing; a user selects and immediately hides or frames in the adjacent group instead of changing tabs. The
  viewport and the Structure panel also offer the same selection context menu through
  `MeshSelectionMenu.hpp`'s `populateMeshSelectionMenu()` populating the generic `vn::appfw::gui::Menu` (viewport
  through `RenderControl::setContextMenuProvider()`, which appends `Fit to window`), so the most frequent follow-up
  action is at the pointer (`meshstudio-workbench.md` 2.5, F5, F16). Every ribbon button carries a product icon from
  `res/icons/`. The Properties panel mirrors the selection through the headless `MeshProperties.hpp` snapshot and
  shares `MeshPanelStyle.hpp` with the other two panels (`meshstudio-workbench.md` 2.7, F10).
  `installMeshStudioBackstage()` adds ONE page to the shell's Backstage - `Export` (role `Export`, `export`) - with a
  command-bound entry; the page carries provider `meshstudio` and is withdrawn in the plugin's `unload()`. The `Open`
  page beside it are the shell's (`app_shell::FilePages`): they are built from the mesh type's readable/writable
  formats (`DocumentFileFlow::openFilters()` / `saveFilters()`) and its inline-SVG icon
  (`DocumentTypeRegistration`), so this product contributes no Open or Save page of its own.
- **Why**: `G4`, `G12` — a command already carries its own name, description and requirement; a button or a context-menu
  entry that binds the name inherits the enabled state, the tooltip and the refusal reason, so neither surface has a
  second copy of "can this run now". `G5` — the presentation lives in the product plugin, next to the commands it
  names. `G1` / `G12` — the tab split follows the state owner: Edit owns document state (dirty, history), View owns
  view state (selection, visibility, framing, panels); `G7` — the context menu is one framework mechanism shared by
  both surfaces rather than a `QMenu` built per panel. A button that CHOOSES a file is a file operation, which is what
  the Backstage is for (`.ai/design/appfw-backstage.md` roles `Open`/`Export`). Nothing about the camera metaphor is
  here: "turntable or trackball" is an application PREFERENCE (`graphics-navigation.md` 2.13) that the shell states
  in the configuration window, so a product with a 3D area contributes no camera control (`appfw-app-hosts.md` 2.17).
- **Boundary**: the plugin declares `app_shell` as a dependency, so the shell's tabs and Backstage exist before the
  product contributes to them; a host without a main window (the console) builds neither and reaches the same
  commands through `CommandManager`. A host whose shell builds no Backstage gets no pages (the installer returns
  empty owners) rather than a second navigation surface. Product tabs keep the document/view split: a document concern
  stays with this plugin and its edits, while view state stays out of the document. The product's pages own no
  commands: `removePages("meshstudio")` leaves the shell's pages alone. The icons are the product's own resources
  (`res/res.qrc`, prefix `/meshstudio/icons`; panel pictures in `MeshPanelIcons.hpp`).

### 2.11 The algorithms are a library; a command is only an entry point

- **What**: the mesh algorithms are compiled into `meshstudio::Kit` (`src/apps/meshstudio/kit`), which the content
  plugin, both front ends and the suites link. `MeshDocument` is NOT part of it: the document type belongs to the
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
  CMakeLists states only the link line. It links `vn::Models`, `vn::MeshIO` and `vn::Progress` publicly, and
  `vn::Geom` privately (the bounds walk), and NOT `vn::Brep`/`vn::BrepIO`, `vn::Appfw` or `vn::Graphics` - those
  absences let a test, a tool or a third-party plugin run a mesh algorithm with no document, no scene and no B-rep
  backend (`ADR-2026-12-27-meshstudio-is-mesh-only.md`). It is marked
  `VN_HOST_SHIPPED`, so the host carries the one copy in `lib/` instead of a plugin-private one. No action layer sits
  above `Command`: the two levels are distinguished by what an execution targets, not by a second table (`M3` is what
  a real flow needs). The in-memory composition a C++ caller gets is `Operation` + `runOperations` (§2.15); it is not
  an action layer - it has no name resolution, no requirements and no history, which stay `Command`'s.

### 2.12 Selection and visibility are view state addressed by a model index

- **What**: `MeshRenderView` holds an ordered set of selected model node indices (`selectedNodes()`, one or more),
  an ordered set of selected triangles and the active domain; both sets live in the headless `MeshSelection`.
  Visibility is a separate headless `MeshVisibility` holding the hidden model node indices and walking effective
  visibility, and `MeshFraming::selectionFrameBox()` computes the world box of the current selection from the model,
  built scene and selection. A click maps the hit geometry to the model node that draws it and replaces the node
  selection; a modified click in Node mode uses the triangle chord. Box selection resolves `Picker::pickRegion()`
  geometry facts through the headless `MeshRegionSelection.hpp` resolver and applies the same `SelectionMode` batch
  path; its gesture, overlay and future point-cloud/batch extension seams are in `meshstudio-box-selection.md`. The
  view highlights every leaf every selected node draws, and re-applies the highlight after a rebuild. The structure panel reads and writes the same selection
  state through an extended-selection tree, and multi-node commands (merge, hide, hide unselected, frame, selected
  export) act on the whole set; the viewport and Structure panel share one command-bound selection context menu. `graphics::SceneBuild::nodes` is the table that makes the mapping possible: one scene node per model node,
  by the model's own index.
- **Why**: `G4`, `G11`, `G12` — the scene is rebuilt on every content change, so a scene-node pointer held as "the
  selection" would dangle; the model index survives, and the view re-resolves and prunes the set when a node is gone.
  `G1`, `G5` — selection, visibility, framing and the property snapshot are separate headless subject modules, so
  multi-node selection and its rules are testable without a camera, scene backend or widget and commands never keep a
  second copy. `G13` — clicking, hiding and framing are "how the model is looked at", not "what the model is": the
  document stays clean and no undo entry is spent on them.
- **Boundary**: no selection state enters `graphics`, `models` or the document. Domain-agnostic mechanics live in
  `appfw` (`appfw-selection.md`): `SelectionMode`, the shared modifier mapping, `SelectionDomainLayout`/
  `SelectionDomainState`, `SelectionSet` and `SelectionChange`. A command obtains the view as an ability
  (`gui::targetView(target)` then `dynamic_cast<MeshRenderView*>`) and refuses with `NotApplicable` when the target
  is not one. Triangle selection is designed in `meshstudio-editing.md` 2.2 (`(entry index, triangle ordinal)`);
  B-rep face/edge selection belongs to BrepStudio (`brepstudio.md` 2.4, `brep-source.md` 2.4) and is not a
  MeshStudio domain. `MeshSelection` uses the framework domain layout with two exclusive groups: `Node` and
  `Triangle`. `Replace`/`Add`/`Toggle` clear the other group and activate their domain, `Remove` only deletes from its
  domain, and the explicit `selectTriangleChord()` keeps `Node` active for Control-click; the domain is switchable by
  keys `1`-`2`, the shared status mode button/menu (`appfw-selection.md` 2.11), or the `SelectionDomains`
  ability's `setActiveSelectionDomain(id)`. Both domains have batch setters (`selectNodes()` / `selectTriangles()`);
  `select_all` and `invert_selection` replace the active domain with its effectively visible population or complement
  (visible nodes, or every triangle of entries drawn by visible nodes), `clear_selection` clears both sets keeping the
  domain, and `Ctrl+A` selects all visible elements of the active domain (`meshstudio-workbench.md` F12).
  `MeshRenderView` derives `SelectionDomains` with one ordered option
  table `node`/`triangle` (labels `Node`, `Triangle` and product picker icons from
  `:/meshstudio/icons/select_*.svg`) and `SelectionSummary` for the status bar's left-side selection-summary readout
  (a single node's name, `%1 node(s)` for several nodes, or a short count-and-noun triangle phrase such as
  `2 triangles` / `2三角形` with no total, from singular/plural `%1` translation templates); keys read that table, and
  the typed state uses `activeDomain()` / `setActiveDomain(SelectionDomain)`. The structure panel's combo and readouts
  are retired and the shared `app_shell` selection mode action (right side) and summary readout (left side) mirror
  the current view's active id and summary across document open/switch/close. The typed state and selection remain
  `MeshSelection`/`MeshVisibility`/`MeshFraming`/`MeshRenderView` product state; `MeshProperties` reads it for the
  snapshot (`meshstudio-workbench.md` 2.6, 2.7, F10).

### 2.13 The structure panel reads the model's own node tree

- **What**: `MeshStructurePanel` is a dock `Control` (panel id `meshstudio.dock.structure`, registered with the
  window's `DockPanelManager`) that lists the CURRENT document's node tree in pre-order — the node's name, the
  triangles that node itself draws, and a visibility checkbox — plus the model's box-size readout in the source's
  units (`kit::modelBounds`). It carries no selection-domain or selected-item readout: the view's `SelectionDomains`
  + `SelectionSummary` abilities and the shared status mode button/summary own that presentation. The tree uses
  extended selection: the selected rows are the view's node set (`selectNodes(..., Replace)`), clicking a row replaces
  the selection with that node, and the panel mirrors the view's node set into row selection on `changed` and the
  view's `selectionChanged` signal; mirroring changes row selection flags only. The tree expands its rows on rebuild,
  alternates row colours and right-aligns the triangle counts, and the size readout sits in a caption/value footer;
  `follow()` also binds `CentralDocumentHost::currentViewChanged` so a lazily built view still reaches the panel
  (`meshstudio-workbench.md` 2.7). Dock extent stays the docking library's (`appfw-dock-panels.md` 2.10). Toggling a
  checkbox hides or shows that node's subtree.
- **Why**: `G1` — the open set already has its UI (the tab strip) and the structure already has its owner (the
  model's node tree), so a second list of documents or a scene-derived node list would be a copy. `G11`, `G12` —
  the panel is where "what is this file made of" is answered, and it is the first reader of `model->nodes()`.
- **Boundary**: the panel owns no state. It resolves the current view through the window on every refresh (it
  stores no view pointer), and it acts on nothing when the central area shows a different document. Measurement is
  a read-only query on the model; the box of a built scene stays `graphics::Scene::boundingBox()`.

### 2.14 The GUI reaches a command's parameters through the declaration

- **What**: a ribbon button runs its command through `vn::appfw::gui::executeCommandFromUi()`, which asks for the
  declared parameters through the framework's generated form: `simplify` asks for its `ratio` and `boundary`
  (`free`/`preserve`), `generate_normals` for its `mode` (`smooth`/`auto`/`flat`), `crease_angle` in degrees and
  `weighting` (`area`/`angle`/`uniform`), `weld_vertices` for its `tolerance` in model units and its `uv_seams` /
  `colour_seams` policies, `merge` for its scope, `export` for its output path (a save dialog filtered to that
  format's own extension) and, in the formats that have both encodings, its encoding. `export` declares one
  parameter SET per writable format (`meshio::allFormats()`, each spelled by `meshio::formatName()`), so the form's
  set drop-down IS the format picker and the chosen set's name is the format the command writes
  (`CommandArguments::setName()`; `appfw-command-arguments.md` 2.16 / F8) - a spelling never shows an option it
  would ignore. The product contributes only the declaration (`parameterSets()`: name, kind, default, label,
  description, choices, path filters) and reads `CommandArguments` in its body exactly as the CLI does. Labels
  caption rows, descriptions state intent and units and appear as tooltips on every row, and numeric bounds stay in
  the constraint (no duplicated numbers in prose); the per-algorithm policy and industry comparison live in
  `meshstudio-workbench.md` 2.10 / F15. `compact_vertices`, `flip_normals`, `delete_triangles` and the view commands
  declare no parameters and run without a form.
- **Why**: `G1`, `G7` — the declaration already states name, kind, default and choices for four readers (dispatch,
  usage, the console prompt, completion); a dialog written per command would be a second declaration that drifts.
  `G5` — the values a click sends are the values the CLI can send, so the product states no widget.
- **Boundary**: the form is the framework's (`appfw-command-arguments.md` F16); the product states defaults and
  bounds, and a bound such as `ratio` in (0, 1] stays in the command body, where it answers `InvalidArguments`.
  `frame_selection` declares no parameters, so it runs without a form. The declaration also carries the
  user-facing captions/labels and tooltips fixed in `meshstudio-workbench.md` 2.10 (parameter support audit and
  industry defaults), and the face-scaling algorithms join the live availability check there. The shell's `open_document` is reached
  from the Backstage's Open page rather than a ribbon button, where the shell's `OpenDocumentForm` (the file picker
  with the app-wide readable formats) answers `--input file:<path>` and the suffix selects the `mesh` type and
  format; `export` is reached from the Export page — the generated form is the same one a ribbon button would have
  opened (§2.10). There is ONE open command: a second command that asked for the path itself would be a second
  declaration of the same parameter collection, so the Open page binds `open_document` with no values.

### 2.15 An operation binds an algorithm to its parameters

- **What**: `kit::Operation` (`Operation.hpp`, which also holds `OperationResult`) is one configured algorithm: a
  `name()` and a `const apply(Model&)`. The built-ins are one class per header — `SimplifyOperation`,
  `GenerateNormalsOperation`, `DeleteTrianglesOperation`, `MergeOperation`, `WeldVerticesOperation`,
  `CompactVerticesOperation`, `FlipNormalsOperation`, `RenameNodeOperation` — each holding its options value (and a
  COPY of the references/names the set-taking operations use) and applying the free function.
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
  helpers (the band lambda in `runOperations`, another in `convert`, `readMeshFile`'s `×0.8`, `runOnWorker`'s
  monotonic clamp) all re-derived what `ProgressScope::next()` already owns. `G10` - the reader is the one that knows
  where it is, so it owns the split: `MeshLoader` reports byte-level read progress and reports its build per mesh,
  while `simplify` and `generateNormals` weight their work by triangles. Every size-scaling edit command
  (`simplify`, `generate_normals`, `delete_triangles`, `merge`, `weld_vertices`, `compact_vertices`, `flip_normals`)
  shares `runMeshWorkerEdit()` with the worker/install stages; the kit's other edit functions expose the same
  `ProgressRange` overloads and batch their progress (`meshstudio-workbench.md` 2.9). Document undo/redo do not open
  a progress scale: their content swap is cheap and their view rebuild belongs to the view reaction.
- **Boundary**: the seam is NOT a second `ProgressHost` - no registry, no stack, no signal - and neither a
  `ProgressIndicator&` nor a `ProgressScope&` appears in a public signature: an indicator OWNS a scale, and a scope
  would push an operation's internal phase split back onto its caller. The kit may depend on the base progress module
  directly (`base-progress.md` 2.7 names a loader and a kernel as consumers); `MESHSTUDIO_KIT_ABI_VERSION` 3 marked
  the change from the previous `OperationContext` (revision 2); revision 4 briefly returned a paired B-rep
  tessellation result; revision 5 removes MeshStudio's B-rep path, so `loadModel()` returns the model handle
  alone and payloads carry no topology-map sidecar (`ADR-2026-12-27-meshstudio-is-mesh-only.md`); revision 6 drops
  the hollow `implemented` result flag, renames `NormalsOptions` to `GenerateNormalsOptions`, and makes every
  in-place operation's cancellation atomic (`ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`). `export`
  stays non-`LongRunning` until meshio's exporter grows a seam of its own.

### 2.17 Opening a model: read on a worker, create the document on the application thread

- **What**: the shell's `open_document` is `LongRunning`. It resolves the source's readable format
  (`DocumentFileFlow::readerForOpen()`, the type's registered meshio format selected by a named format or the file
  suffix) and runs that format's `read` on a
  worker (`MeshRead.hpp`: `readMeshFormatPayload(source, range)` calls `readMeshFile(path, range)` - the kit's
  `loadModel(path, range)` plus the viewer's read rules: the triangle-mesh acceptance and the smooth-normal fill),
  and then resumes on the application
  thread to install the document through `openFormatPayload()`. The payload that carries the result is
  `MeshDocumentPayload` (`MeshDocumentPayload.hpp`): the already-read `Model` plus the display name the read
  computed, opened by its registered opener. `reload_document` resolves the same reader through
  `DocumentFileFlow::readerForOpen()` with the document's recorded format (falling back to the type-scoped suffix when
  none was recorded) and runs the same `read`, so opening and reloading cannot disagree about the
  slow half (`G1`, `G5`). A successful open reports the document it created as two declared outputs - `document`
  (title) and `type` (type id) - so `meshstudio-cli open_document mesh bunny.obj` prints `document: ...` /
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
  into. The read rules are NOT duplicated for the worker: `readMeshFile()` is the one implementation, shared by the
  format `read` and `reload_document`, and the payload only carries its result (`G1`). The acceptance rule itself
  (`prepareModelForViewer()`, `MeshRead.hpp`) is enforced at every document door, so no payload can carry a model the
  viewer cannot draw, whatever produced it (`G1`, `G4`).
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
  {type = "mesh", input = sourceText(fileSource(path))})` and shows a non-success answer through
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

### 2.20 A plugin's `Model` becomes a `mesh` document through the kit's one payload (G1, G5, G9, G13)

- **What**: `meshstudio::Kit` publishes `MeshDocumentPayload` (`<meshstudio/kit/MeshDocumentPayload.hpp>`, in
  `meshstudio::kit`): a `vn::Object` payload carrying `display_name` and `vn::sptr<vn::models::Model> model`. It is
  the `mesh` type's **one content payload** and its **one opener**: the plugin registers the opener
  (`openMeshDocumentPayload()` -> `openMeshDocument(display_name, model)`: a null model is refused, the model goes
  through the ONE viewer acceptance rule `prepareModelForViewer()`, and the opener builds the `MeshDocument` with no
  source) and registers the type's `content` callback (`DocumentTypeRegistration::content`) returning a payload
  wrapping the document's current `Model`. A plugin that read a `Model` with its own API opens it with
  `DocumentManager::open(&payload)` and, when it wants the new document selected, `setCurrent()`; a plugin that
  writes a format for `mesh` registers it through `DocumentManager::registerFormat()` with `read` returning a
  `MeshDocumentPayload` and `write` receiving one (`appfw-document-model.md` 2.12). MeshStudio registers the meshio
  formats for `mesh` the same way (`read` = `readMeshFormatPayload()` -> `MeshDocumentPayload`; `write` =
  `kit::exportModel` over the content payload); the shell's `open_document` is the open flow (suffix ->
  `readerForExtension()`, worker read, `openFormatPayload()` + `setCurrent()`), and `reload_document` resolves the
  format through the document source, reads on a worker and adopts the payload's model into the existing document.
  There are no separate memory/file/already-read payload types: the format registry owns file reading, and the kit
  payload owns both in-memory hand-over and format content.
- **Why**: `G13` - the format implementation stays the plugin's, but "a `Model` becomes a `mesh` document" is the
  type owner's question and the owner is MeshStudio; publishing the payload in the product's SDK (`meshstudio::Kit`,
  which a plugin already links for the algorithms) is the one seam that lets another plugin hand over a `Model` or
  take one for writing without learning `MeshDocument`, without appfw learning a format, and without meshio becoming
  a plugin registry. `G1` - the opener stays the only door that builds a `MeshDocument` and
  `prepareModelForViewer()` stays the one acceptance rule; `G9` - the SDK gains a value type, not a format list. The
  old `MeshPayload`/`MeshFilePayload`/`LoadedModelPayload` trio duplicated that door and is removed
  (`ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md`).
- **Boundary**: the payload carries NO source: a format-opened document records its origin in `openFormat()`
  (`meshstudio-reload.md` 2.2), and a document built from the bare payload has no origin; a plugin whose format owns
  its save/reload runs those as its own commands with its own API (reading again and opening again through this
  payload). The kit stays appfw-free: the payload is a plain `Object` value and the open/format registration is appfw
  on the application thread - no appfw header in the kit and no document class in the SDK; `open()` does not change
  `current()`, so the caller decides whether to select. `MeshDocumentPayload` carries one content value (a
  `models::Model`) for one document type - it is not a registry: no extension, no format id, no reader or writer.
- **Price**: `G10` - one `Object` type, one opener registration and one `content` callback; nothing per format.
  `G14` - the type carries its own metadata (`VN_OBJECT_META_DECL` in the SDK header, `VN_OBJECT_META_IMPL` in one
  kit translation unit) so the opener and every caller see the one `Type` it was registered under; revision 6
  carries the payload rename and the field-free result cleanup.

### 2.21 MeshStudio registers mesh formats only; B-rep formats belong to BrepStudio

- **What**: the `mesh` type registers only `vn::meshio`'s formats. Their `read` runs `readMeshFormatPayload()`,
  which calls `readMeshFile()` -> `kit::loadModel()` (meshio only) and applies the viewer acceptance rule; their
  `write` runs `kit::exportModel()` over the content payload. MeshStudio registers no `step`/`stp`/`igs`/`iges`/`brep` format, owns no STEP precision
  settings, and links no `vn::Brep` or `vn::BrepIO`. `kit::loadModel()` answers `IoError::Unsupported` for a B-rep
  suffix before any file work. STEP/IGES/BREP opening, saving and B-rep display are BrepStudio's `brep` document type
  and source layer (`brepstudio.md` 2.3, `brep-source.md` 2.7-2.8).
- **Why**: `G1`, `G2`, `G5`, `G13` — one owner per product and format. Keeping a second single-shape B-rep reader in a
  mesh product duplicates format ownership, drags the B-rep backend into MeshStudio's kit/plugin, and leaves a second
  B-rep viewer with an incompatible ordinal address model beside BrepStudio's occurrence/body/element model. The
  decision and rejected options are in `ADR-2026-12-27-meshstudio-is-mesh-only.md`.
- **Boundary**: the shared libraries keep the generic foundations (`models::Model` stays topology-free,
  `brep::TopologyMap` and the `tessellateToAssembly()`/`TessellatedAssembly` projection remain `brep` capabilities
  consumed by BrepStudio); MeshStudio simply does not consume them. A B-rep file opened through the shell resolves to
  BrepStudio's registered
  `brep` type; if only MeshStudio is installed, the suffix is not claimable by the `mesh` type.

### 2.22 The product plugin is layered by subject: document, selection, visibility, scene, highlight, view

- **What**: the meshstudio plugin keeps one owner per subject, all header-only product code:
  - **Data**: `MeshDocument` is the only content owner (model plus counts, change broadcast); `MeshRead` owns the
    single "a mesh file becomes a viewer model" rule (`readMeshFile()`), the viewer acceptance rule
    (`prepareModelForViewer()`) and the one format-read packaging (`readMeshFormatPayload()`);
    `MeshDocumentOpeners.hpp` exposes the one document door `openMeshDocument()`, through which the one payload
    opener passes (`singleMeshModel()` wraps a memory mesh into the one model shape). There is no separate payload
    header: the payload ships in the kit as `MeshDocumentPayload`.
  - **View state**: `MeshSelection` owns the complete headless selection state (`SelectionDomain` `Node`/
    `Triangle`, the ordered `SelectionSet<std::uint32_t>` node set, `SelectionSet<TriangleRef>` triangles),
    composing the shared `appfw::SelectionDomainState`/`SelectionMode`/`SelectionChange` mechanics
    (`appfw-selection.md`); `MeshSelectionPopulation` derives the visible node/entry/triangle populations and hidden
    selection pruning from the model, scene and visibility; `MeshVisibility` owns the hidden node set and effective
    visibility traversal; `MeshFraming::selectionFrameBox()` computes the world box of the current selection;
    `MeshProperties` extracts the selection/node/entry snapshot from the model and the caller's selected spans (no view
    or Qt dependency). `MeshRegionTypes.hpp`/`MeshRegionSelection.hpp` own the box-region values and typed resolver,
    `MeshRegionOverlay.hpp` owns the HUD content, `MeshSelectionTool.hpp` owns the persistent tool value (`Click` /
    `Box`), and `MeshPickTool` reads it on every left press for click/key and box routing.
    `MeshRenderView` only installs the tool, resolves a hit through the scene placement table, forwards selection
    operations, and turns `SelectionChange` into its public signals, highlight refresh and frame request.
  - **Rendering**: `MeshScene` builds the single generic scene root from `graphics::sceneFromModel()`, its model
    node table and `{geometry, node, entry}` placements, and applies the neutral material; `MeshHighlight` owns
    every scene mutation of highlighting (node bindings, triangle overlays, restore) and its caches.
  - **Editing**: `MeshCommandSupport.hpp` owns the command-side document target cast (`targetMeshDocument()`),
    the shared mesh-document requirements builder (`meshDocumentRequirements()`), the standard no-document refusal
    (`noMeshDocument()`), the document availability evaluator `meshDocumentAvailability()` and the shared face check
    `requireMeshFaces()`; `MeshEditSupport.hpp` owns the one `OperationResult` -> command-answer mapping
    `commitMeshEdit()` and the worker/progress skeleton `runMeshWorkerEdit()`; `MeshViewSupport.hpp` owns
    `targetMeshView()` and `meshViewAvailability()` so document-only commands never pull the view into their
    translation units. Each view/document command states its live-state refusal once and feeds the same function to
    both `availability()` and its body. Commands keep only their declaration, parameters and kit call. Each command is
    a thin entry point over `meshstudio::Kit`; `RenameNodeCommand` is the metadata edit (node-structure working copy)
    and dispatches from both the console and the Properties panel.
- **Why**: `G1`, `G5`, `G11`, `G12` - before this split one 1,800-line view owned scene construction, material
  policy, selection state, domain transitions, highlight overlays and signal interpretation, while document creation
  and format reading each repeated the acceptance and payload steps. One subject per type makes a change land in one
  file, makes the headless rules testable without Qt or a render backend, and makes the view a presentation adapter
  rather than a second state owner.
- **Boundary**: these are product-internal headers, not framework types (`G8`); `MeshSelection` and `MeshVisibility`
  are headless and know neither Qt nor graphics, `MeshFraming` reads `MeshScene` but no camera or render control,
  `MeshHighlight`/`MeshScene` know graphics scene facts but not documents or widgets, and only `MeshRenderView`
  touches the render control and emits view signals. Selection mechanics come from `appfw::Selection.hpp`;
  MeshStudio owns no B-rep element domains, display map or edge scene
  (`ADR-2026-12-27-meshstudio-is-mesh-only.md`). `MeshRenderView`'s typed selection API is
  `selectedNodes()`/`selectNode(index, mode)`/`selectNodes(indices, mode)`,
  `activeDomain()`/`setActiveDomain(SelectionDomain)`, `selectTriangle(entry, triangle, SelectionMode)` and
  `clearSelection()`, which clears every selection fact and keeps the active domain; its `SelectionDomains` ability
  supplies the ordered `node`/`triangle` options, string-id active getter/setter and the one active-domain event
  (the product-local `activeSelectionDomainChanged` signal is retired and the panel combo is gone).

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Console front end | `meshstudio-cli` declares its standalone `convert`, `simplify` and `generate-normals` file actions explicitly, runs them before the host, and boots the framework/plugin/`CommandManager` for session commands in the REPL | in place |
| F2 | Open a document | `open_document type=mesh input=file:<path>` opens a mesh file through the `mesh` type's registered formats as the current `mesh` document | in place |
| F3 | Simplify the current model | `simplify [--ratio] [--boundary free\|preserve]` clusters the current document's triangles towards the ratio, optionally locking open-boundary vertices | in place |
| F4 | Generate normals | `generate_normals [--mode smooth\|auto\|flat] [--crease_angle] [--weighting area\|angle\|uniform]` authors normals on the current document on a worker with progress and cancellation | in place |
| F5 | Export the current model | `export <output> [--format] [--encoding] [--scope all\|visible\|selected]` serializes the current document, its visible nodes or its selection (`meshstudio-workbench.md` F9) | in place |
| F6 | Standalone file actions | `convert <input> <output> [--format] [--encoding]`, `simplify <input> <output> [--ratio] [--boundary] [--format] [--encoding]` and `generate-normals <input> <output> [--mode] [--crease_angle] [--weighting] [--format] [--encoding]` are explicit declared `CliProductAction`s (not commands) composing load → (one operation) → export with framework parsing/help/result/lifecycle (`appfw-cli.md`) | in place |
| F7 | Content-change broadcast | `commitChange()` pushes the previous snapshot, recounts, derives dirty from the saved baseline and triggers `changed`; view rebuilds, panel refreshes (`meshstudio-workbench.md` F2) | in place |
| F8 | Algorithm kit and registration | `kit::loadModel` / `exportModel` / `simplify` / `generateNormals` / `smoothNormals`; `VN_DECLARE_COMMAND` registers each session command | in place |
| F9 | Edit/View ribbon tabs and file Backstage | the product adds an Edit tab (`Document`: Undo/Redo/Reload; `Modify`: Delete Triangles/Merge Nodes; `Refine`: Simplify/Generate Normals; `Cleanup`: Weld Vertices/Compact Vertices/Flip Normals) and a View tab (`Selection`: Select All/Invert Selection/Clear Selection; `Visibility`: Hide Selected/Hide Unselected/Show All; `Navigate`: Frame Selection; `Panels` toggles), every button with a product icon, plus its `Export` Backstage page (`Export…`); the shell's `FilePages` builds `Open` from the mesh type's readable formats with a file suffix (`meshstudio-workbench.md` F5) | in place |
| F10 | Structure panel | the current document's node tree (expanded on open, retaining user-collapsed branches across same-document rebuilds) with per-node visibility, multi-row selection mirror, double-click node framing, the shared selection context menu on row right-click and right-aligned triangle counts, plus the model's size footer | in place |
| F11 | Frame the selection | `frame_selection` (and its `F` window shortcut or a Structure double-click) aims the camera at the selected nodes' union or selected triangles' world box (`meshstudio-workbench.md` F4) | in place |
| F12 | Select and delete triangles | Ctrl+click toggles a triangle in the view; `delete_triangles` rebuilds each affected entry from its survivors and prunes an entry whose last triangle went | in place |
| F13 | Merge nodes | `merge --scope selection\|model` flattens the selected node subtrees or the whole model into one node with one entry per material | in place |
| F14 | Composable operations | `kit::Operation` and its concrete classes hold their parameters and apply the free functions; `kit::runOperations` runs an ordered list and names the step that refused | in place |
| F15 | Simplification progress and cancellation | `simplify` reports per-mesh/per-pass progress and honours the ambient host's cancel token; `SimplifyCommand` is `LongRunning`; other scalable edits share `runMeshWorkerEdit()` (`meshstudio-workbench.md` F14) | landed |
| F16 | Opening progress | `open_document` reads through the type's format on a worker into the first stage of one scale (loader, validation, normals) and installs the document, its scene and the first frame in the second, so the bar reaches 100 % with the picture; the document is created back on the application thread from the format's `MeshDocumentPayload` | landed |
| F17 | Files launched with the process | the GUI opens each positional file by running `open_document` once (type `mesh`), in order, from `Application::bootFinished()`; the command supplies progress, cancel, history and the failure sentence | landed |
| F18 | Plugin mesh payload | `meshstudio::kit::MeshDocumentPayload` + the `mesh` type's only opener and `content` callback: a plugin hands over a `Model` and gets the ordinary mesh document, or takes the `Model` of one to write its own format | landed; revision 6 consolidated it as the one payload |
| F19 | Weld vertices | `weld_vertices [--tolerance] [--uv_seams preserve\|merge] [--colour_seams preserve\|merge]` welds coincident vertices, preserving UV/colour seams by default, and re-authoring smooth normals (`meshstudio-workbench.md` F6) | in place |
| F20 | Compact vertices | `compact_vertices` drops unreferenced vertices of indexed triangle/quad/mixed entries (`meshstudio-workbench.md` F7) | in place |
| F21 | Flip normals | `flip_normals` reverses face winding and negates the normal channel (`meshstudio-workbench.md` F8) | in place |
| F22 | Rename node | `rename_node` (and the Properties panel's Name field) renames a node on a working copy; undoable (`meshstudio-workbench.md` F11) | in place |
| F23 | Selection commands | `select_all`, `invert_selection` and `clear_selection` act on the active domain's visible population; `Ctrl+A` selects all visible and `Ctrl+I` inverts it; view state only (`meshstudio-workbench.md` F12) | in place |
| F24 | Live command availability | undo/redo/reload/selection/frame/hide/hide-unselected/show-all commands grey out with their refusal reason before the click; the same binding serves ribbon buttons and context-menu entries; face-scaling algorithms grey out on a model with no faces; hiding prunes hidden selection and mirrors the Structure checkboxes (`meshstudio-workbench.md` F13, F15) | in place |
| F25 | Selection context menu | the viewport and Structure panel populate one shared generic menu with command-bound entries (Frame Selection, Hide Selected, Hide Unselected, Show All); the viewport appends `Fit to window` from the framework and both surfaces apply the product command policy before adding entries (`meshstudio-workbench.md` F16) | in place |
| F26 | Box selection | persistent `SelectionTool` (`Click`/`Box`): `box_select`/`click_select` commands, View tab `Select` buttons, status-bar `Selection tool` menu; Box drag over `Picker::pickRegion()`, `MeshRegionSelection` candidates and the shared `SelectionMode` path in Node/Triangle domains; `B` shortcut, HUD overlay (`meshstudio-box-selection.md` F1-F6) | in place |

### 3.2 F1 Console front end

- **Behaviour**: `src/apps/meshstudio/cli/main.cpp` passes its declared `convert` product action table to
  `apps::runCliFrontEnd()`, which supplies the product crash hook to `appfw::runCliFrontEnd()`. The framework runner
  validates/parses the invocation, answers `version` / `help` / product-action help and runs declared product
  actions before an application exists, installs console logging, builds the console host for session actions and maps
  results to exit codes (`appfw-cli.md` 2.6). The host declares `HostKind::Console` and no `Widgets`; the product plugin
  loads and registers its session commands only for the REPL/GUI.
- **Constraints**: `C1`, `C2`.
- **Requirements**: `R1`, `R2`.
- **Acceptance**: `T1`, `T2`.

### 3.3 F2 Open a document

- **Behaviour**: `open_document type=mesh input=file:<path>` reads the file (on a worker through the model
  type's format `read`, reporting progress - `2.17`, F16), opens the payload through the type's registered opener
  (`MeshDocumentPayload`) and sets the document current (`openFormatPayload()` + `setCurrent()`). The command
  declares no document requirement. The success result names what it created: `document` (title) and `type` (type
  id) declared outputs.
- **Constraints**: `C6`, `C17`.
- **Requirements**: `R3`, `R19`.
- **Acceptance**: `T6`, `T27`.

### 3.4 F3/F4 Processing commands

- **Behaviour**: `simplify [--ratio]` clusters the current document's meshes towards `ratio`; `generate_normals
  [--mode]` replaces each mesh's normal channel (smooth) or rebuilds it as a flat-normal triangle soup (flat).
  Both declare `document_types = { "mesh" }` and `LongRunning | Undoable`, read the resolved mesh document, run the
  kit operation on an isolated working copy on a worker under one progress scale through `runMeshWorkerEdit()`, and
  commit through the install stage only when the operation reports `changed`. `simplify` leaves the model untouched
  when cancelled and reports no change on a no-op; `generate_normals` stages its normals and commits only a complete,
  unstopped run (`ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`).
- **Constraints**: `C3`, `C4`, `C9`.
- **Requirements**: `R4`, `R5`, `R10`, `R11`.
- **Acceptance**: `T4`, `T5`, `T7`, `T11`, `T12`, `T13`.

### 3.5 F5 Export the current model

- **Behaviour**: `export <output> [--format] [--encoding] [--scope all|visible|selected]` serializes the current
  document's model. The format is `--format`, else the output extension; `--encoding text` picks a text variant where
  the format offers both. `--scope selected` exports every selected node's subtree or the selected triangles through
  `models::ModelSubset`; `--scope visible` exports the nodes not hidden by the view (hidden subtrees excluded) through
  the same subset builder; an empty selection or no visible geometry is refused with `NotApplicable`.
- **Constraints**: `C4`, `C10`.
- **Requirements**: `R6`.
- **Acceptance**: `T8`, `T38`.

### 3.6 F6 Standalone file actions

- **Behaviour**: `meshstudio-cli` declares three explicit standalone `CliProductAction`s in `CliActions.*`, not
  `CommandManager` commands. `convert <input> <output> [--format] [--encoding]` converts format/encoding only;
  `simplify <input> <output> [--ratio <r>] [--format] [--encoding]` loads a model, runs `kit::simplifyFile()` and
  exports it; `generate-normals <input> <output> [--mode smooth|flat] [--format] [--encoding]` loads a model, runs
  `kit::generateNormalsFile()` and exports it. All three share `apps::meshFileParameters()`/`apps::meshFileOutputs()`
  and declare `output`/`format` outputs; the framework parses/helps/renders them before
  `Application`/QCoreApplication/plugin load/config/document and passes `context.progress.range()`. The format is
  `--format`, else the output extension (`kit::resolveFormat()`); a path that names neither is a caller error (exit
  2) before any work starts, and `--encoding text` for a format without a text variant is refused the same way.
  `--simplify` and `--normals` are not options of `convert`; they are rejected as undeclared options leaving
  `--ratio`/`--mode` to their own actions. The framework validates/renders the declared result, so a caller learns
  what the bytes are even when the extension chose the format; a kit read/process/write refusal exits 1.
  `meshstudio-cli help` / `help <action>` / `<action> --help` expose generated action help; session commands run
  only in the REPL.
- **Constraints**: `C5`, `C9`, `C16`.
- **Requirements**: `R6`, `R9`, `R12`.
- **Acceptance**: `T3`, `T8`, `T14`, `T15`, `T32`.

### 3.7 F7 Content-change broadcast

- **Behaviour**: `MeshDocument::commitChange()` recounts the model, sets dirty, and triggers `changed`;
  `MeshRenderView` clears its selection, clears the scene root and rebuilds; `MeshInfoPanel` re-reads the counts.
- **Constraints**: `C7`.
- **Requirements**: `R7`.
- **Acceptance**: `T5`, `T9`

### 3.8 F8 Algorithm kit and registration

- **Behaviour**: `meshstudio/kit/Operations.hpp` is the API of `meshstudio::Kit` (§2.11), compiled once and
  linked by the commands, the opener and the suites; `MeshDocument.hpp` is the plugin's own header, beside the
  files that construct it. Each command registers itself through `VN_DECLARE_COMMAND`, so the plugin manager flushes
  the module's queue when the product plugin loads. `smoothNormals()` and `generateNormals()` share the kit's one
  weighted smooth-normal accumulation: `smoothNormals()` is the area-weighted single-mesh helper the reduced result
  of `simplify`, the document door's "a source without normals still needs some to be drawn" and default smooth
  generation use, while `generate_normals` additionally exposes auto-smooth crease splitting and angle/uniform
  weighting. There is ONE content payload opener (`openMeshDocumentPayload()` -> `openMeshDocument()`,
  `MeshDocumentOpeners.hpp`), which applies the viewer acceptance and normal rule, because the built-in SMOOTH
  content stage reads vertex location 1 unconditionally: a mesh without normals would leave the stage with an input
  the geometry cannot satisfy, and the Vulkan pipeline would not be created. File reading belongs to the registered
  meshio formats, not to a second payload type; `singleMeshModel()` wraps a memory mesh into the same single-node
  model shape. The test-only `open_test_model` command was removed (`ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md`).
- **Constraints**: `C8`.
- **Requirements**: `R8`.
- **Acceptance**: `T4`, `T5`, `T10`.

### 3.9 F9 Edit and View ribbon tabs and file Backstage

- **Behaviour**: `installMeshStudioRibbon()` adds the Edit and View tabs after the shell's Render tab: Edit carries
  `Document` (`Undo`, `Redo`, divider, `Reload`), `Modify` (`Delete Triangles`, `Merge Nodes`), `Refine`
  (`Simplify`, `Generate Normals`) and `Cleanup` (`Weld Vertices`, `Compact Vertices`, `Flip Normals`); View carries
  `Select` (`Click`, `Box Select`), `Selection` (`Select All`, `Invert Selection`, `Clear Selection`), `Visibility` (`Hide Selected`,
  `Hide Unselected`, `Show All`), `Navigate` (`Frame Selection`) and `Panels` (dock-panel toggles) in that order. Every ribbon button
  carries an icon from `res/icons/` (`res.qrc`), and the
  Backstage entry reads `Export…`. The details are in `meshstudio-workbench.md` F5 / 2.5.
  `installMeshStudioBackstage()` adds the `Export` page to the shell's Backstage; the `Open` and `Save` pages beside
  it are the shell's `FilePages`, built from the mesh type's readable and writable formats with a file suffix (and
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
  row each: the node's name (`(unnamed node)` when the source named none), the triangles that node itself draws,
  and a checkbox stating that node's own visibility. One readout sits under the tree: the model's box size in the
  source's units (three numbers, or `— (empty)`). Selection domain and selected-item state are not shown here; they
  live in the view's `SelectionDomains`/`SelectionSummary` abilities and the shared status bar mode button/summary
  (`appfw-selection.md` 2.11). The node-name column takes the remaining tree width while the Triangles column sizes to
  its content (the last section is not stretched), and counts are right-aligned; rows are expanded on rebuild and
  alternate row colours are enabled. The tree uses extended selection: the selected rows are the view's node set,
  mirrored in both directions, while a click replaces the set with that row. `follow()` binds it to the document
  manager's current document and to the host's `currentViewChanged`; a content change rebuilds the rows and the size
  readout, and the view's selection change updates the row-selection mirror. A row right-click selects an unselected
  row first and populates the shared selection context menu as command-bound `RibbonAction`s in the generic
  `vn::appfw::gui::Menu` under the product command policy; an empty policy-filtered menu is not shown. The panel style is `MeshPanelStyle.hpp`
  (`meshstudio-workbench.md` 2.7).
- **Constraints**: `C12`, `C13`.
- **Requirements**: `R14`, `R15`.
- **Acceptance**: `T17`, `T18`, `MeshSelectionTest.*`, `MeshStudioStructureTest.ThePanelListsTheNodesAndMirrorsSelection`,
  `MeshStudioStructureTest.ThePanelAndViewCarryAMultiNodeSelectionSet`,
  `MeshStudioStructureTest.ThePanelTrianglesColumnFitsItsContent`.

### 3.11 F11 Frame the selection

- **Behaviour**: `frame_selection` reads the selection from the resolved view and frames it: a non-empty node set
  uses the union of the selected nodes' world boxes (`Node::boundingBox()` fed to
  `OrbitCameraManipulator::fitToBox`), and with no node selected a triangle selection frames the union of its triangles
  transformed by every placement's accumulated node transform (`meshstudio-workbench.md` 2.5, F4, `MeshFraming.hpp`).
  It declares `needs_view` beside the mesh document type, refuses with `NotApplicable` when the target view is not a
  mesh view, when nothing is selected, or when the selection outlived its scene content, and answers `Success`
  otherwise. The `F` window shortcut dispatches this command (`frameSelection()`), and double-clicking a Structure
  node row selects and frames that node through `frameNode()`; both stay view state only
  (`meshstudio-workbench.md` F4).
- **Constraints**: `C14`.
- **Requirements**: `R16`.
- **Acceptance**: `T19`, `T20`.

### 3.12 F12 Select and delete triangles

- **Behaviour**: Ctrl+click toggles the triangle under the cursor; a plain click still selects its node. The view
  keeps a `(entry index, triangle ordinal)` set and draws it as an overlay that shares the leaf geometry's
  channels, on its own layer with a polygon offset. `delete_triangles` (group `Mesh`, the mesh document type,
  `needs_view`) calls `kit::deleteTriangles()`, prunes an entry whose last triangle went and remaps the node
  references; the view clears the selection in the rebuild the change causes.
- **Constraints**: `meshstudio-editing.md` `C1`-`C3`, `C5`.
- **Requirements**: `meshstudio-editing.md` `R1`-`R5`.
- **Acceptance**: `meshstudio-editing.md` `T1`-`T5`, `T8`.
- **Caveats**: `meshstudio-editing.md` `P1`-`P3`, `P5`, `P7`.

### 3.13 F13 Merge nodes

- **Behaviour**: `merge` declares a `Choice` parameter `scope` (`selection` default, `model`). `selection`
  flattens the selected node set's subtrees and needs a view; `model` flattens the root. `kit::mergeNodes()` bakes
  each placement's transform, groups triangles by material identity, compacts each group's vertices, prunes
  entries no surviving node references, and answers the merged node's index; the command selects it when a view
  is present.
- **Constraints**: `meshstudio-editing.md` `C4`, `C6`.
- **Requirements**: `meshstudio-editing.md` `R6`-`R9`.
- **Acceptance**: `meshstudio-editing.md` `T6`, `T7`, `T9`.
- **Caveats**: `meshstudio-editing.md` `P4`, `P8`, `P9`.

### 3.14 F14 Composable operations

- **Behaviour**: `kit::SimplifyOperation`, `kit::GenerateNormalsOperation`, `kit::DeleteTrianglesOperation`,
  `kit::MergeOperation` and the cleanup/rename operations (`WeldVerticesOperation`, `CompactVerticesOperation`,
  `FlipNormalsOperation`, `RenameNodeOperation`) each hold their parameters (a constructor, `options()` or typed
  accessors such as `setRatio()`, `setSmooth()`, `setTolerance()`, `setNode()`), and `apply(Model&)` runs the
  corresponding free function. A caller composes a
  sequence with `kit::runOperations(Model&, std::span<const Operation* const>)`, which applies the steps in order,
  stops at the first `ok == false`, prefixes the message with the step's name and ORs `changed`. The standalone file actions call the same free operations (`simplify()`, `generateNormals()`) through the kit helpers, not a second algorithm.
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
  (`DocumentFileFlow::readerForOpen()`) and runs that format's `read` (`readMeshFile(path, range)`) on a worker;
  back on the application thread after `MainThreadDispatcher::resumeOnMainThread()`, `openFormatPayload()` opens the
  returned `MeshDocumentPayload` through the type's registered opener and `setCurrent()` selects the document. The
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
  `executeCommandAsync("open_document", {type = "mesh", input = sourceText(fileSource(path))})` per file in
  argument order, shows a non-success answer through `presentCommandResult()`, and returns when the list ends or a
  run is cancelled. Each successful open already makes its document current, so the last file opened is the one on
  screen.
- **Constraints**: `C18`.
- **Requirements**: `R20`.
- **Acceptance**: `T30`, `T31`.
- **Caveats**: `N14`.

### 3.18 F18 Plugin mesh payload

- **Behaviour**: a plugin that links `meshstudio::Kit` fills `kit::MeshDocumentPayload` (`display_name`, `model`),
  calls `DocumentManager::open(&payload)` on the application thread and `setCurrent()` when it wants the document
  shown; the `mesh` type's one registered opener applies `prepareModelForViewer()` and creates the `MeshDocument`
  with no source. A null model, or a model the viewer refuses, answers nullptr (the reason is logged). The document
  is an ordinary `mesh` document - the MeshStudio view, commands and export work on it; `reload_document` refuses it
  (no source). The same payload is the type's content payload: the `mesh` type registers a `content` callback
  returning it for the document's current `Model`, so a `mesh` format's `read` returns this payload and a format's
  `write` receives it (`appfw-document-model.md` 2.12) - a plugin's own format reads and writes a `mesh` document
  without knowing `MeshDocument`.
- **Constraints**: `C19`.
- **Requirements**: `R21`.
- **Acceptance**: `T33`.
- **Caveats**: `N15`.

### 3.19 F22 Rename node

- **Behaviour**: `kit::renameNode(model, node, name)` and `RenameNodeOperation` copy the node array, set one node's
  name and replace the array while sharing meshes/materials; an out-of-range node is refused and an unchanged name
  answers `changed == false`. `rename_node` declares required `node` (Integer >= 0) and `name` (String, min length 1),
  runs on a working copy through `commitMeshEdit()`, and declares `Undoable`. The Properties panel's single-node Name
  field dispatches `rename_node` synchronously; an empty/unchanged value is ignored and a refusal restores the field
  (`meshstudio-workbench.md` F11).
- **Constraints**: `meshstudio-workbench.md` `C15`.
- **Requirements**: `meshstudio-workbench.md` `R19`.
- **Acceptance**: `MeshOperationsTest.RenameNodeChangesTheNodeNameAndReportsNoOpAndRefusal`,
  `MeshStudioWorkbenchTest.PropertiesPanelRenamesTheSelectedNodeThroughTheUndoableCommand`.

### 3.20 F23 Selection commands

- **Behaviour**: `select_all`, `invert_selection` and `clear_selection` are view-state commands on the View tab's
  `Selection` group (`meshstudio-workbench.md` F12). `MeshRenderView::selectAll()` / `invertSelection()` compute the
  active domain's effectively visible population — visible model nodes, or every triangle of every entry drawn by a
  visible node — and replace that domain's selection with the population or its complement; hidden nodes and their
  subtrees are excluded. `MeshSelection::selectTriangles()` provides the batch replacement, `clear_selection` clears
  both node and triangle sets while keeping the active domain, `Ctrl+A` in the view selects all visible elements and
  `Ctrl+I` inverts them. All three declare `needs_view` and no `Undoable`; a missing view, empty visible population or empty selection
  answers `NotApplicable` with a reason, and the document stays clean with no history entry.
- **Constraints**: `meshstudio-workbench.md` `C16`.
- **Requirements**: `R24`, `meshstudio-workbench.md` `R20`.
- **Acceptance**: `T44`, `MeshStudioWorkbenchTest.SelectAllInvertAndClearCommandsCoverTheVisibleActiveDomain`.

## 4. Public Interface

### 4.1 Algorithm kit (`meshstudio/kit/`, in `meshstudio::Kit`)

Shipped as the library `meshstudio::Kit` (`src/apps/meshstudio/kit`): one compiled image, marked
`VN_HOST_SHIPPED` and installed into `lib/`, so the plugin, both front ends and the suites link the same
functions (§2.11). Its headers are the product's SDK: they install to `<prefix>/include/meshstudio/kit/` and the
target is exported as `meshstudio::Kit` in the product's package `lib/cmake/MeshStudio/` (`find_package(MeshStudio)`).

| Interface | Contract | Notes |
| --- | --- | --- |
| `MESHSTUDIO_KIT_ABI_VERSION` | 8 (`std::uint32_t` literal) | bumped by a signature, a struct layout or an enum width; adding a function does not; revision 3 was the `vn::progress::ProgressRange` seam; revision 4 briefly returned a paired B-rep tessellation result; revision 5 made `loadModel()` return `Result<sptr<Model>>` and removed the topology-map field from `MeshDocumentPayload`; revision 6 drops `OperationResult::implemented`, makes cancellation atomic across built-in operations and renames `NormalsOptions` to `GenerateNormalsOptions`; revision 7 replaces `ConvertOptions` with `MeshFileOptions` and adds the standalone file helpers while `convert()` stays format-only; revision 8 adds shading/crease-angle/weighting to `GenerateNormalsOptions`, boundary to `SimplifyOptions` and UV/colour seam policies to `WeldOptions` |
| `vn::progress::ProgressRange` | a move-only portion of the caller's scale, consumed by the call; `isCancelled()` forwards the indicator's stop state | the run-scoped seam; an empty range = unobserved (detached scope, every report a no-op); comes from the base `vn::Progress` module (`base-progress.md`) |
| `OperationResult` | `ok`, `changed`, `message` | `ok` requested operation ran; `changed` the model differs; a cancelled in-place run answers `ok == true`, `changed == false` |
| `SimplifyOptions` | `ratio` in (0, 1], `boundary` (`Free`/`Preserve`) | a target the grid approximates; `Preserve` locks open-boundary vertices in their own clusters |
| `GenerateNormalsOptions` | `shading` (`Smooth`/`Auto`/`Flat`), `crease_angle_degrees` in [0, 180], `weighting` (`Area`/`Angle`/`Uniform`) | `Smooth` keeps the vertex set; `Auto` splits vertices where connected faces exceed the crease angle; `Flat` rebuilds as a soup; `Flat` ignores crease angle/weighting and `Smooth` ignores the crease angle |
| `NormalShading` / `NormalWeighting` | `std::uint8_t` enums | value types inside `GenerateNormalsOptions`; declared widths are part of the layout |
| `SimplifyBoundary` / `WeldSeamMode` | `std::uint8_t` enums | value types inside `SimplifyOptions` / `WeldOptions` |
| option-token helpers | `simplifyBoundaryName(s)` / `FromName`, `normalShadingName(s)` / `FromName`, `normalWeightingName(s)` / `FromName`, `weldSeamName(s)` / `FromName` | header-only inline vocabulary: GUI and CLI declarations share one spelling list and default mapping (`Operations.hpp`) |
| `MeshFileOptions` | input, output, format (`Unknown` = from extension), `text` | common file-job request for `convert`/`simplifyFile`/`generateNormalsFile` |
| `loadModel` | path (+ a `ProgressRange`) -> `Result<sptr<Model>>`, scaling disabled; a meshio format goes through `MeshLoader` (byte progress + cancellation forwarded); a B-rep suffix is unclaimed and answers `IoError::Unsupported` | one mesh loader; a stopped read answers `IoError::Cancelled`; no `Brep`/`BrepIO` dependency |
| `exportModel` | `Model` + path + format + text -> `IoError` | the serialization |
| `ModelBounds` | `minimum`, `maximum`, `empty`, `size()` | the world-space extent of what the model draws |
| `modelBounds` | `Model` -> `ModelBounds` | walks the node transforms, boxes only topology-referenced triangle/segment vertices; read-only, cyclic references cut |
| `simplify` | `Model&` + options (+ a `ProgressRange`) -> `OperationResult` | vertex clustering, deterministic; `boundary=Preserve` locks open-boundary vertices; a cancelled run leaves the model untouched |
| `generateNormals` | `Model&` + `GenerateNormalsOptions` (+ a `ProgressRange`) -> `OperationResult` | smooth/auto/flat channel with area/angle/uniform weighting; normals and crease adjacency are keyed by geometric position so per-corner loader output smooths as one surface; `Auto` splits vertices across faces sharper than the crease angle; smooth replaces the entry's mesh object; a run that changes nothing reports `changed == false`; cancellation leaves the model untouched |
| `weldVertices` | `Model&` + `WeldOptions` (+ `ProgressRange`) -> `OperationResult` | merges near-coincident vertices per entry; UV/colour seams preserved unless the corresponding `WeldSeamMode` is `Merge`; normals re-authored, total collapse refused; progress/cancellation overload staged atomically |
| `compactVertices` | `Model&` (+ `ProgressRange`) -> `OperationResult` | drops unreferenced vertices of indexed meshes, remapping indices and preserving layout/channels; progress/cancellation overload staged atomically |
| `flipNormals` | `Model&` (+ `ProgressRange`) -> `OperationResult` | reverses face winding and negates normals for triangle/quad/mixed entries; progress/cancellation overload staged atomically |
| `renameNode` | `Model&` + node index + name -> `OperationResult` | copies/replaces the node array with the new name; keeps shared meshes/materials; refuses out-of-range node and no-ops on the same name |
| `smoothNormals` | `Mesh&` -> replaces the normal channel | the one smooth-normal implementation |
| `TriangleRef` | entry index + triangle ordinal | the triangle address |
| `deleteTriangles` | `Model&` + refs (+ `ProgressRange`) -> `OperationResult` | rebuilds each affected entry's index stream; prunes empty entries; progress/cancellation overload staged atomically |
| `MergeOptions` / `MergeResult` | scope / merged node index | `MergeScope::Selection` or `Model` |
| `mergeNodes` | `Model&` + roots + options (+ `ProgressRange`) -> `MergeResult` | flatten, bake, group by material; progress/cancellation overload covers placements and per-material compaction |
| `Operation` | one configured algorithm: `name()`, `apply(Model&, vn::progress::ProgressRange)` (virtual) and `apply(Model&)` (convenience); no model, no run state | `Operation.hpp`; copy disabled; vtable append-only |
| `SimplifyOperation` / `GenerateNormalsOperation` / `DeleteTrianglesOperation` / `MergeOperation` / `WeldVerticesOperation` / `CompactVerticesOperation` / `FlipNormalsOperation` / `RenameNodeOperation` | one operation per header; options + accessors; `apply()` calls the function | `kit/sdk/meshstudio/kit/*Operation.hpp` |
| `runOperations` | `Model&` + `std::span<const Operation* const>` (+ a `ProgressRange`) -> `OperationResult` | in order; stops at the first refusal; `changed` ORed; the chain is one monotonic progress scale; no broadcast |
| `convert` / `simplifyFile` / `generateNormalsFile` | load, optional one operation, export; diagnostic on failure | `convert` is format conversion only (load [0, 0.9], export rest); processing actions use load [0, 0.1], operation [0.1, 0.9], export [0.9, 1.0] |
| `formatNames` | one name per writable format, from meshio | the `--format` choices |
| `formatFromName` | name -> `MeshFormat`, `Unknown` when absent | the inverse of `formatName` |
| `pathText` | path -> `vn::String` in the platform's local encoding | the diagnostic text an operation result carries |
| `loadOptions` | loader options with scaling disabled and the content cache off | a read never rescales, and it answers a model of its own (`2.18`) |
| `MeshDocumentPayload` | `display_name` + `vn::sptr<vn::models::Model>`; the payload a plugin hands to `DocumentManager::open()` to get the ordinary mesh document, and the `mesh` type's content payload a format's `write` receives | `meshstudio/kit/MeshDocumentPayload.hpp`; own metadata (`VN_OBJECT_META_DECL` + one kit `VN_OBJECT_META_IMPL`); no source (`2.20`) |

### 4.2 Commands

| Interface | Contract | Notes |
| --- | --- | --- |
| `open_document` (app_shell) | `open_document`, group `Document`, the shell's one open flow: `type` optional `String`, `input` optional `Source`, `format` optional `String` (named only) | no target requirement; the file suffix (or the shell's `OpenDocumentForm` file picker) selects the `mesh` type and format, and the launched-file flow dispatches `{type: mesh, input: sourceText(fileSource(path))}` |
| `ReloadDocumentCommand` | `reload_document`, group `Document`, `document_types = {"mesh"}` | re-reads the document's source into the same document; clears history; dynamic availability refuses a source-less or unreadable document before the click (`meshstudio-reload.md`) |
| `MeshUndoEditCommand` / `MeshRedoEditCommand` | `undo_edit` / `redo_edit`, group `Document`, `document_types = {"mesh"}` | restore the document's previous/undone snapshot; `NotApplicable` on an empty stack, reported before the click by `availability()` (`meshstudio-workbench.md` F2, F13) |
| `SimplifyCommand` | `simplify`, group `Mesh`, `document_types = {"mesh"}`, `LongRunning \| Undoable` | `--ratio` in (0, 1], `--boundary free\|preserve`; computes on a working copy on a worker, reports through one `ProgressScope`, maps a stop to `Cancelled` (§3.15) |
| `GenerateNormalsCommand` | `generate_normals`, group `Mesh`, `document_types = {"mesh"}`, `LongRunning \| Undoable` | `--mode smooth\|auto\|flat`, `--crease_angle` in [0, 180] degrees, `--weighting area\|angle\|uniform`; runs on a working copy on a worker with progress/cancellation |
| `FrameSelectionCommand` | `frame_selection`, group `View`, `needs_view = true` | frames the selected node set or selected triangles; availability greys it when nothing is selected |
| `ExportCommand` | `export`, group `Mesh`, `document_types = {"mesh"}`, `Choice` `scope` (`all` / `visible` / `selected`) | serialization, not save; `visible` reads the view's effective visibility; `selected` covers every selected node subtree or selected triangles |
| `DeleteTrianglesCommand` | `delete_triangles`, group `Mesh`, `document_types = {"mesh"}`, `needs_view = true`, `LongRunning \| Undoable` | removes the view's triangle selection from a working copy on a worker with progress/cancellation; availability greys it until a triangle is selected |
| `RenameNodeCommand` | `rename_node`, group `Mesh`, `document_types = {"mesh"}`, `Undoable` | required `node` (Integer >= 0) and `name` (non-empty String); working-copy metadata edit (`meshstudio-workbench.md` F11) |
| `MergeCommand` | `merge`, group `Mesh`, `document_types = {"mesh"}`, `Choice` `scope`, `LongRunning \| Undoable` | `selection` needs a view and merges every selected node subtree; `model` flattens the root; worker progress and post-commit selection |
| `HideSelectedCommand` / `HideUnselectedCommand` / `ShowAllCommand` | `hide_selected` / `hide_unselected` / `show_all`, group `View`, `needs_view = true` | view-only visibility actions; `hide_selected` hides every selected node, `hide_unselected` keeps selected subtrees and ancestor paths and hides every other branch, `show_all` refuses when nothing is hidden; availability reports all three before the click (`meshstudio-workbench.md` F4, F13) |
| `SelectAllCommand` / `InvertSelectionCommand` / `ClearSelectionCommand` | `select_all` / `invert_selection` / `clear_selection`, group `Selection`, `needs_view = true` | view-only selection commands over the active domain's visible population; clear keeps the active domain; availability greys empty populations/selection before the click (`meshstudio-workbench.md` F12, F13) |
| `BoxSelectCommand` / `ClickSelectCommand` | `box_select` / `click_select`, group `Selection`, `needs_view = true` | `box_select` toggles the view's `Box` selection tool (returns to `Click` when already Box); `click_select` selects the default `Click` tool; both available with any mesh view (`meshstudio-box-selection.md` F6) |
| `MeshAvailabilityRefresh` | refreshes bound command items on current-view selection/domain/selection-tool/visibility changes and `currentViewChanged` | owned by `MeshStudioPlugin`; calls `CommandManager::notifyAvailabilityChanged()` (`meshstudio-workbench.md` 2.8) |
| `WeldVerticesCommand` / `CompactVerticesCommand` / `FlipNormalsCommand` | `weld_vertices` / `compact_vertices` / `flip_normals`, group `Mesh`, `LongRunning \| Undoable` | `weld_vertices` takes `--tolerance`, `--uv_seams preserve\|merge`, `--colour_seams preserve\|merge`; working-copy cleanup edits on a worker with progress/cancellation (`meshstudio-workbench.md` F6-F8) |

### 4.3 Document and view

| Interface | Contract | Notes |
| --- | --- | --- |
| `MeshDocument` | mutable model, counts, revision, `beginEdit()`/`commitEdit()` working-copy edits, bounded `undo()`/`redo()` history, saved baseline dirty state, `replaceModel`, `adoptSourceModel` | the one mesh content owner; no topology-map sidecar; `MeshDocument.hpp` beside the plugin's sources (the kit does not know a document); details in `meshstudio-workbench.md` 4.1 |
| `openMeshDocument` / `singleMeshModel` | `(display_name, model)` or a memory mesh -> `MeshDocument` through the one acceptance door | the one payload opener calls `openMeshDocument()`, which applies `prepareModelForViewer()` once; `MeshDocumentOpeners.hpp` |
| `readMeshFormatPayload` | `(source, progress)` -> `MeshDocumentPayload` | the single format-`read` implementation for meshio; `MeshRead.hpp` |
| `MeshSelection` / `SelectionChange` | headless selection state: active `SelectionDomain` (`Node`/`Triangle`), ordered `SelectionSet<std::uint32_t>` node set, ordered `SelectionSet<TriangleRef>`; batch `selectNodes()` / `selectTriangles()` with the shared modes; composes `appfw::SelectionDomainState`/`SelectionChange` (`appfw-selection.md`) | every mutator returns domain-exact changed facts; `MeshSelection.hpp`; no Qt or graphics dependency |
| `MeshVisibility` | headless hidden-node set, effective visibility walk (`visibleNodes(Model)`, hidden subtree excluded) and isolation plan (`unselectedNodesToHide()` - selected subtrees plus ancestor paths kept, every other branch hidden at its topmost unselected node) | view state only; `MeshVisibility.hpp`; no Qt/scene dependency |
| `selectionpopulation` | visible node/entry/triangle populations from model, scene and visibility; `hasVisiblePopulation()`, `boxSelectablePlacements()`/`hasBoxSelectablePlacement()` (one visible, addressable triangle-bearing placement predicate including folded opacity and placement mapping) and `pruneHiddenSelection()` keep the active domain | `MeshSelectionPopulation.hpp`; scene-aware headless view-state rule used by selection commands, box selection and hiding |
| `MeshRegionTypes` / `MeshRegionSelection` / `MeshRegionOverlay` | box-region value vocabulary (`MeshRegionRule`/`MeshRegionRequest`/`MeshBoxPreview`), typed headless `regionNodeCandidates()`/`regionTriangleCandidates()` resolver over visible triangle-bearing placements, and display-only HUD content | product-local headers; `MeshRenderView` owns the overlay row on the live chain; contracts in `meshstudio-box-selection.md` §2.3-§2.7 |
| `selectionFrameBox` | `(model, scene, selection)` -> world box of the selected node set union or selected triangles, or none | `MeshFraming.hpp`; no camera/render control |
| `MeshProperties` / `describeSelection` | headless `MeshPropertiesView` snapshot (kind None/Nodes/Triangles, node list with index/name/transform/entries, triangle count) from `(document, selectedNodes, selectedTriangles)` | `MeshProperties.hpp`; no view or Qt dependency; feeds the Properties panel |
| `MeshScene` / `MeshHighlight` | single generic scene builder (root, node table, `{geometry, node, entry}` placements, placement-path model-node occurrences, effective visibility/opacity and single-triangle-list mapping queries, neutral material) and highlight pass (node material bindings across every recorded occurrence of a selected node, triangle overlays, restore) | product rendering internals split out of the view; `MeshScene.hpp`, `MeshHighlight.hpp` |
| `MeshDocumentPayload` + `openMeshDocumentPayload` | a plugin's `Model` and its display name; the only payload opener refuses a null model, applies `prepareModelForViewer()` and builds the `MeshDocument` with no source | the public creation entry (`2.20`), opened by `DocumentManager::open(&payload)`; the same payload is what the `mesh` type's `content` callback returns |
| `MeshRenderView::selectedNodes` / `selectNode` / `selectNodes` / `clearSelection` | ordered model node index set; `selectNode(index, mode)` and `selectNodes(indices, mode)` apply `SelectionMode` | selection is view state owned by `MeshSelection`; survives a rebuild, stale indices are pruned; `clearSelection()` clears nodes and triangles and keeps the active domain |
| `MeshRenderView::selectedTriangles` / `selectTriangle` / `clearTriangleSelection` | a sorted `(entry, triangle)` set, or empty; `selectTriangle(entry, triangle, SelectionMode)` | view state owned by `MeshSelection`; cleared on every content change |
| `MeshRenderView::selectAll` / `invertSelection` / `hasVisiblePopulation` | replace the active domain's selection with every effectively visible element or its complement; false when the visible population is empty; the predicate checks the same population without building the triangle list | delegates the population to `MeshSelectionPopulation`; view state only (`meshstudio-workbench.md` F12, F13); `Ctrl+A` / `Ctrl+I` chords |
| `MeshRenderView::hideSelectedNodes` / `hideUnselectedNodes` | snapshot and hide every selected node (`hideSelectedNodes`), or hide every branch outside the selected subtrees and ancestor paths (`hideUnselectedNodes`); both apply their hidden set in one batch with one prune, one `visibilityChanged` and one frame; false when nothing is selected | shared by `hide_selected` / `hide_unselected` and their `H` / `Shift+H` window shortcuts (`meshstudio-workbench.md` F4) |
| `MeshRenderView::selectionChanged` / `triangleSelectionChanged` / `visibilityChanged` | `Signal<MeshRenderView&>` | selection or triangle selection changed; visibility changed after hiding/pruning/show-all (the Structure panel and `MeshAvailabilityRefresh` subscribe) |
| `MeshRenderView::activeDomain` / `setActiveDomain` | one typed active `SelectionDomain` (`Node`/`Triangle`); the `SelectionDomains` ability exposes the ordered `node`/`triangle` options, `activeSelectionDomain()`/`setActiveSelectionDomain(const String&)`, and `activeSelectionDomainChanged`; `SelectionSummary` exposes the translated current selection summary and its event | keys `1`-`2` and the shared status mode button/menu switch domains, `Ctrl+A` selects all visible, `Ctrl+I` inverts; exclusive groups (`appfw-selection.md`); the older product signal and panel combo/readouts are retired |
| `MeshRenderView::setNodeVisible` / `isNodeVisible` / `hasHiddenNodes` / `showAll` | hide or show a node's subtree (pruning hidden selection with `SelectionMode::Remove`), report own visibility or hidden state, show every hidden node (delegates to `MeshVisibility`) | view state; never dirties the document; `visibilityChanged` fires after state/pruning is final; the `H`/`Shift+H`/`Alt+H` window shortcuts dispatch `hide_selected`/`hide_unselected`/`show_all` |
| `MeshRenderView::frameNode` / `frameSelection` | frame one node's world box across every scene-node occurrence; frame the selected node set's union or the selected triangles' world box | `frame_selection` and the `F` chord call `frameSelection()`; a Structure double-click calls `frameNode()`; `Escape` clears a non-empty selection |
| `MeshRenderView::selectInRegion` / `selectionTool` / `setSelectionTool` / `hasBoxSelectablePlacement` / `cancelRegionGesture` | one region request through the context's `picker()` and the typed resolver into `MeshSelection`/`applySelectionChange()`; persistent per-view `SelectionTool` (`Click`/`Box`, `selectionToolChanged`) read by `MeshPickTool` on every left press; `cancelRegionGesture()` ends a running box gesture; live box-selectable placement query | view state only; `MeshSelectionTool.hpp`, `meshstudio-box-selection.md` §4.2, F3/F4/F6 |
| `MeshRenderView::selectionChanged` | `Signal<MeshRenderView&>` | the panel follows the selection through it |
| `MeshRenderView` | rebuilds its scene on `changed`; wires `MeshPickTool`, `MeshScene`, `MeshSelection`, `MeshVisibility`, `MeshFraming` and `MeshHighlight` to render control and public signals; populates its render control context menu through `populateMeshSelectionMenu()` | one view per document; thin presentation adapter for the product modules (`2.22`) |
| `hasMeshSelectionMenuCommands(policy)` / `populateMeshSelectionMenu(menu, policy)` | shared selection context menu builder: Frame Selection, divider, Hide Selected, Hide Unselected, Show All as command-bound `RibbonAction`s in a generic `Menu` | `MeshSelectionMenu.hpp`; used by the viewport provider and the Structure panel; product policy is checked before creating an action |
| `MeshCommandSupport.hpp` / `MeshEditSupport.hpp` / `MeshViewSupport.hpp` | `MeshCommandSupport`: `targetMeshDocument` / `meshDocumentRequirements` / `noMeshDocument` / `meshDocumentAvailability` / `requireMeshFaces`; `MeshEditSupport`: `commitMeshEdit(document, request, result[, after])` / `runMeshWorkerEdit(context, labels, work[, after])` / `staleMeshEditRefusal`; `MeshViewSupport`: `targetMeshView` / `meshViewAvailability` | command-side document target, requirements/availability, working-copy commit/worker-progress and view target vocabulary (`2.22`, `meshstudio-workbench.md` F1, F14); view casts and async edit machinery are included only where used |
| `MeshCloseQuestion` | `closeQuestion()` / `askToQuit()` for the product's dirty-document Save/Discard/Cancel question | installed by the plugin in widget hosts; cleared on unload (`meshstudio-workbench.md` F3) |
| `MeshInfoPanel` | `Document` (title, type) and `Geometry` (vertices/triangles/meshes) sections with muted captions and right-aligned counts; re-reads on `changed` | follows the current document; shares `MeshPanelStyle.hpp` |

### 4.4 Console front end

| Interface | Contract | Notes |
| --- | --- | --- |
| `MeshStudioCli` | the console product target, output name `meshstudio-cli` | `vn_add_product(... CONSOLE NAME meshstudio-cli)` |
| `createCliApplication` | builds the console host from the product config | the framework's leaf, not this product's |

### 4.5 GUI presentation

| Interface | Contract | Notes |
| --- | --- | --- |
| `installMeshStudioRibbon` | adds the Edit (Document/Modify/Refine/Cleanup) and View (Select/Selection/Visibility/Navigate/Panels) tabs after `vine.tab.render`; returns the View tab's `DockPanelToggles` owner | called from the plugin's `load()`; panel pictures in `MeshPanelIcons.hpp`, button icons in `res/icons/`; the camera preference is the shell's |
| `MeshSelectionToolStatusPresenter` | product-owned status-bar item `meshstudio.statusbar.selection_tool` (right side, title `Selection tool`): an icon-only menu of `kSelectionToolOptions` whose check/icon follow the current mesh view's `selectionTool()`; hidden without a current mesh view, withdrawn by `removeItems("meshstudio")` on unload | `MeshSelectionToolStatusPresenter.{hpp,cpp}`; mirrors the shell's selection-mode presenter (`meshstudio-box-selection.md` §2.8, F6) |
| `MeshCloseQuestion` | product wording over `vn::apps::CloseQuestion`; close and quit ask the same save/discard/cancel question | `MeshCloseQuestion.hpp` |
| `installMeshStudioBackstage` / `removeMeshStudioBackstage` | adds the Export page (role Export) with one command-bound `Export…` entry; withdraws it by provider `meshstudio` | the plugin holds the page and action owners; `unload()` removes the page before releasing them; the Open page is the shell's `FilePages` |
| `MeshStructurePanel` | the current document's node tree (expanded on open, retaining user-collapsed branches across same-document content rebuilds, extended selection, double-click frame, right-click selection context menu, right-aligned counts), per-node visibility mirroring `visibilityChanged`, multi-row selection mirror, and the size footer | a `Control`; receives the product command policy from the plugin; resolves the current view through the window and rebinds on `CentralDocumentHost::currentViewChanged`, owns no selection/visibility state; no domain switcher or selection/domain readout (retired) |
| `MeshPropertiesPanel` / `describeSelection` | the current selection, single-node name editor/transform grid/divider-separated entries or per-node multi-node summary, and entry mesh/material/count/channel facts in a scrollable section sheet (scrolls to top on selection change, explains an empty document, no clear button on the name field) | `MeshProperties.hpp` headless snapshot; panel is a thin Control dispatching `rename_node` and following the current view (`meshstudio-workbench.md` F10, F11); right dock `meshstudio.dock.properties` |
| `MeshPanelStyle.hpp` | shared palette-driven panel style helpers | used by `MeshInfoPanel`, `MeshStructurePanel` and `MeshPropertiesPanel` |
| `res/res.qrc` | the product's icons at `:/meshstudio/icons` (including `select_all`, `invert_selection`, `clear_selection`) | a product-owned prefix, so app_shell's `/icons` cannot collide |
| `gui/res/app.qrc` / `gui/res/app.rc` | the one theme-neutral application mark at `:/app/meshstudio.svg`, and the Windows executable icon `meshstudio.ico` | compiled into the GUI executable, available before plugins load; every surface uses the same mark |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

- `C1` `meshstudio-cli` is a console target (`WIN32_EXECUTABLE FALSE`) so stdout/stderr stay attached on Windows.
- `C2` `version`, `help` and the standalone file actions (`convert`, `simplify`, `generate-normals`) construct no
  application, create no data directory and read no configuration; they also load no plugin and build no
  QCoreApplication.
- `C3` A processing command declares `document_types = { "mesh" }` and acts on `CommandExecutionContext::target()`;
  it never takes an input or output path.
- `C4` `export` and the standalone file actions take the format from `--format`, else the output extension
  (`kit::resolveFormat()`); a path that names neither is refused before anything is written, `--encoding text` is
  refused for a format without a text variant, and each file-action result names the resolved format it wrote.
- `C5` Session commands act on the open document and name no file paths; `convert`, `simplify` and `generate-normals`
  are explicit standalone CLI product actions (not commands), because a file job has no document to act on.
- `C6` `open_document` opens through the type's registered format and opener, so "what a file becomes"
  has one answer.
- `C7` A successful edit commits its working copy through `MeshDocument::commitEdit()` (or a replace-only
  `commitChange()`); one accepted content change announces `changed` exactly once. The working-copy protocol,
  revision check and snapshot rules are `meshstudio-workbench.md` C1-C6.
- `C8` `meshstudio/kit/Operations.hpp` includes base-module headers only (meshio, models, progress, io) and states no
  GUI or document type; the library it ships in therefore links no `vn::Appfw`, no `vn::Graphics`, no `vn::Brep` and
  no `vn::BrepIO`, so a suite or a tool drives the mesh algorithms without a window, a document, a scene or a B-rep
  backend.
- `C9` `simplify` is deterministic (same mesh and ratio, same result), never increases a mesh's triangle count,
  and leaves a mesh untouched when its grid cannot remove a triangle without destroying it.
- `C10` A path the command WRITES is declared `CommandParameterKind::File` with `require_existing = false`: the token
  needs no pre-existing file, and a host that asks (a save dialog) asks because the declaration says so.
- `C11` The product's Edit and View tabs are placed by id after `vine.tab.render` and the plugin declares
  `app_shell` as a dependency; a command button binds a command name and carries no logic of its own; selection and
  view actions never dirty the document (`meshstudio-workbench.md` C8, C10).
- `C12` A selection is an ordered set of model node indices (and/or triangle addresses) held by the view, never a
  scene-node pointer: the view re-resolves it after every rebuild and prunes indices that are gone
  (`SceneBuild::nodes` is the table it resolves through).
- `C13` Selecting, hiding and framing never dirty the document: they change what is looked at, not the model.
- `C14` `frame_selection` declares `needs_view` and answers `NotApplicable` when the target view is not a model
  view, when nothing is selected, or when the selected node or triangle has no scene geometry.
- `C15` An `Operation` owns configuration only: `apply(Model&)` is `const`, the class holds no model and no per-run
  state, and its implementation calls the free function rather than restating it. A query (`modelBounds`), a
  per-`Mesh` helper (`smoothNormals`) and I/O (`loadModel` / `exportModel` / `convert`) are not operations.
- `C16` A kit algorithm reads progress and cancellation only through the `vn::progress::ProgressRange` it is handed
  (consumed by the call); the kit never includes appfw or graphics and never requests a stop (it observes the
  range's cancellation), and a command maps cancellation by reading its own stop source after the call. Every
  in-place operation is atomic on cancellation: a stopped run answers `ok == true`, `changed == false` and leaves
  the model exactly as it was, including `generate_normals`. `convert()` is I/O, so a run the caller stops writes
  nothing and answers `ok == false` with a message - its postcondition is the file, unlike an in-place edit - and the
  fact is read from the range's own cancellation, never from a step's message.
- `C17` Opening reads on a worker and creates the document on the application thread: after the hop the body awaits
  `MainThreadDispatcher::resumeOnMainThread()` before it touches the document manager, and the format `read`
  (`readMeshFile()`) stays the one read rule (its payload carries the result and display name, never a second
  parse).
- `C18` A launched file is opened by the `open_document` command (with `type` `mesh`), one top-level run per
  file in argument order, started from `Application::bootFinished()`; the product adds no second reader, no second
  progress surface and no single-instance forwarding. `load()` subscribes only in a host with
  `HostCapability::Widgets`, and the subscription helper does not re-ask that capability.
- `C19` A plugin hands a `Model` to the `mesh` document, and takes one from it, only through
  `meshstudio::kit::MeshDocumentPayload` (display name + `sptr<vn::models::Model>`, no source): the type registers
  that payload's ONE opener (the only door that builds a `MeshDocument` and applies `prepareModelForViewer()`) and a
  `content` callback returning it; the kit names no appfw type, and MeshStudio registers no second payload type.
- `C20` MeshStudio registers only `vn::meshio` formats for the `mesh` document type: it claims no STEP/IGES/BREP
  suffix, registers no B-rep reader or precision settings, and `kit::loadModel()` answers `IoError::Unsupported` for
  a B-rep suffix before any file work.
- `C21` MeshStudio's kit, plugin and document carry no B-rep state: no `vn::Brep`/`vn::BrepIO` link dependency, no
  `brep::TopologyMap` sidecar or slot revision, and `MeshDocument`/`MeshDocumentPayload` carry the generic
  `models::Model` alone.
- `C22` Selection/visibility/history-dependent commands answer the same `NotApplicable` status and detail from
  `availability()` as their body refusal, read live state without mutating it, and are refreshed through
  `CommandManager::notifyAvailabilityChanged()` without polling.
- `C23` Hiding prunes hidden selection with `SelectionMode::Remove` (active domain retained), keeps triangles whose
  entry is still drawn by a visible node, announces `visibilityChanged` after state/pruning, and keeps each row's
  checkbox on its own visibility flag (`N8`); `hide_selected` (a multi-node selection included) and `hide_unselected`
  (which keeps selected subtrees and ancestor paths) each apply their hidden set in one batch with one prune, one
  announcement and one frame, and re-running `hide_unselected` with the same selection announces nothing.
- `C24` Every size-scaling edit command runs on a worker under one progress scale and commits in the install stage
  (`meshstudio-workbench.md` C19); `MeshDocument::undo()`/`redo()` own content snapshots only, never a view rebuild
  or progress host, and the kit's progress overloads remain atomic on cancellation.

### 5.2 Requirements

- `R1` `meshstudio-cli version` prints the display name and exits 0; `meshstudio-cli help` prints the grammar and exits 0.
- `R2` Both front ends provide the shell's `open_document`; the product plugin registers session commands
  `simplify`, `generate_normals` and `export`; `meshstudio-cli` explicitly declares the standalone `convert`, `simplify`
  and `generate-normals` file actions.
- `R3` `open_document type=mesh input=file:<file>` opens a `mesh` document and makes it current.
- `R4` `simplify` / `generate_normals` with no current mesh document answer `NotApplicable` (exit 3).
- `R5` `simplify` / `generate_normals` on a mesh document run their operation and announce the change once; a
  cancelled normals run leaves the model untouched and a second smooth run reports no change (`T39`).
- `R6` `export` writes the current model in the chosen format; `convert a.obj b.stl` writes a real STL and reports
  `output` and `format`.
- `R7` An accepted edit commits its working copy, derives dirty from the saved baseline and triggers `changed` once;
  the view rebuilds and the panel re-reads the counts.
- `R8` A new session operation is one operation function plus one command class; a standalone CLI product action is
  listed explicitly in the front end's `CliActions` table and is not a command.
- `R9` The `--format` choices equal the exporter's names, and `formatFromName(formatNames()[i])` round-trips.
- `R10` `simplify --ratio r` lowers the triangle count of a reducible mesh towards `r`, and `--boundary preserve`
  keeps every open-boundary vertex at its original position; a run that reduces nothing answers `Success` with a
  reason and leaves the document clean (exit 0).
- `R11` `generate_normals --mode smooth` replaces the channel without changing the counts; `--mode flat` gives one
  vertex per corner with that face's normal; `--mode auto` splits vertices wherever connected faces exceed
  `--crease_angle`, and `--weighting` selects area, corner-angle or uniform smooth weights.
- `R12` `convert` is format/encoding conversion only (`--simplify`/`--normals` are refused); `simplify --ratio <r>`
  reduces the triangle count and `generate-normals --mode smooth|auto|flat` authors normals, each writing its output
  file.
- `R13` The GUI shows Edit and View tabs whose command buttons are greyed out (with the refusal reason) while no
  mesh document is current; selection and visibility commands grey consistently in the ribbon and the context menu.
- `R14` The structure panel lists the current document's nodes in pre-order with each node's own triangle count,
  shows the model's box size in the source's units, mirrors the view's node set with extended selection, and reports
  the active domain's selection through the shared summary.
- `R15` The structure panel's selected rows match the view's node set; clicking a row replaces it with that node,
  several selected rows replace it with that set, and toggling a row's checkbox hides or shows the node's subtree.
- `R16` `frame_selection` puts the camera in front of the selected node set's union world box or the selected
  triangles' world box, and keeps it still on refusal.
- `R17` A caller with no command layer composes steps: `kit::runOperations` applies an ordered list to one model,
  stops at the first refusal, and its message names the step that refused.
- `R18` `simplify` reports a monotonic fraction in [0, 1] and stops early when the range's cancellation is
  requested; a run with an empty range is the unchanged algorithm, and a `LongRunning` `simplify` command reports
  into the ambient host and answers `Cancelled` when the user requests it.
- `R19` `open_document` is `LongRunning`, reports its format `read` as real byte progress inside the worker
  stage (then validation and normals inside the same stage), answers `Cancelled` when the range's cancellation was
  requested even mid-read or mid-build, and leaves the open set unchanged on every refusal or cancellation.
- `R20` Each file named on the GUI command line becomes exactly one `open_document` run (type `mesh`); a
  failed file does not stop the rest, a cancelled run stops the sequence, and the last file that opened is the
  current document.
- `R21` A plugin that links `meshstudio::Kit` and has a `Model` opens it as the ordinary `mesh` document through
  `DocumentManager::open(&payload)` (and `setCurrent()` when it wants it selected): the document records no source,
  MeshStudio's view and commands accept it, and a model the viewer refuses answers nullptr; a format registered for
  `mesh` reads a `MeshDocumentPayload` and writes the one the type's `content` callback returns.
- `R22` `kit::loadModel()` on a `.step` / `.stp` / `.igs` / `.iges` / `.brep` path answers `IoError::Unsupported`,
  and MeshStudio's `mesh` type registers no format with those suffixes; BrepStudio owns those formats.
- `R23` MeshStudio's plugin and kit link no `vn::Brep`/`vn::BrepIO`, and its document/payload values carry only the
  mesh model (no topology-map sidecar, revision or element selection).
- `R24` `select_all` / `invert_selection` / `clear_selection` act on the active domain's visible population, refuse
  `NotApplicable` without a view or applicable population/selection, keep the active domain on clear, and leave the
  document clean with no history entry (`meshstudio-workbench.md` F12).
- `R25` `undo_edit`, `redo_edit`, `reload_document`, `select_all`, `invert_selection`, `clear_selection`,
  `delete_triangles`, `frame_selection`, `hide_selected`, `hide_unselected` and `show_all` report `NotApplicable` with
  a detail before the click when their live state is empty; hiding prunes hidden selection, `hide_unselected` keeps
  the selected subtrees and ancestor paths visible, and the Structure checkboxes mirror Hide/Hide Unselected/Show All
  and direct view calls (`meshstudio-workbench.md` F13, R21, R22).
- `R26` The viewport and Structure panel populate the shared generic selection menu from
  `populateMeshSelectionMenu()`; the viewport appends the framework's `Fit to window`; the product command policy
  withholds hidden commands before an action is created; a right-click on an unselected Structure row selects it first
  (`meshstudio-workbench.md` F16, R26).

### 5.3 Invariants

- `N1` No step changes the file's coordinates: every loader runs with scaling disabled.
- `N2` A format that cannot carry an attribute (STL carries no material) drops it; a target that cannot hold the
  content answers `Failed` with the exporter's reason.
- `N3` `NotApplicable` is not a failure: the CLI maps it to exit 3, distinct from success and failure.
- `N4` Interactive sequences are the REPL (it re-resolves the current document per line); a standalone file action
  applies at most one operation to explicit files and never composes a session chain.
- `N5` A dirty mesh document refuses silent close (`canClose() == false`); the product's installed close question
  asks Save / Discard / Cancel (and the window close gate asks the same before quitting), while a headless host
  answers cancel. Saving updates the dirty baseline; undo back to the saved content is clean; reload clears history
  (`meshstudio-workbench.md` 2.4, F2, F3).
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
- `N15` A mesh document created from `kit::MeshDocumentPayload` records no source: the payload states none, so
  `reload_document` refuses it and Save requires a Save As into a registered format; a document opened through
  `openFormat()` records the source and the format.
- `N16` No B-rep state returns to MeshStudio through a side door: a B-rep format, topology-map field, face/edge
  selection domain or `vn::Brep` link in the `meshstudio` product is a boundary violation, not an extension point
  (`ADR-2026-12-27-meshstudio-is-mesh-only.md`). B-rep files open in BrepStudio's `brep` document type; MeshStudio's
  mesh read cancellation is `N11`.

## 6. Caveats and Traps

### 6.1 P1 A processing command with no document

- **How it fails**: a session `simplify` line in the REPL with no current mesh document has no target; a command that
  read `current()` in its body would crash or silently do nothing. (The standalone file action named `simplify` takes
  explicit paths and does not use a document.)
- **How to detect it**: the command's `requirements()` names the type; `list-commands` shows it, and running it
  answers `NotApplicable` with the reason.
- **How to prevent it**: declare `document_types` and answer `NotApplicable` when `targetMeshDocument()` is null.

### 6.2 P2 The view keeps the old picture

- **How it fails**: a command mutates the model but never calls `commitChange()`, so the document still reports the old
  counts and the view keeps the old scene.
- **How to detect it**: the info panel does not change after a command; the scene does not update.
- **How to prevent it**: every successful in-place change calls `commitChange()` once; the view/panel subscribe to
  `changed` rather than polling.

### 6.3 P3 A cancelled edit that leaves half a model rewritten

- **How it fails**: `generate_normals` or `simplify` observes a stop after authoring the first mesh and writes the
  entries it reached, so the document is marked dirty by a run the user asked to cancel.
- **How to detect it**: a stop before the last mesh leaves the first mesh's normals changed, or a second command sees
  a partially simplified model; the `Cancelled` result and document dirty state disagree.
- **How to prevent it**: every in-place operation stages its result and writes it back only after an unstopped,
  complete run; `generate_normals` compares computed normals before claiming a change, and a no-op is a `Success`
  with `changed == false`, not a failure or a dirty edit.

### 6.4 P4 A conversion that silently rescales

- **How it fails**: the loader's default `ScaleMode::Auto` multiplies a model a couple of metres across by 1000.
- **How to detect it**: compare a vertex before and after.
- **How to prevent it**: `kit::loadModel()` and the opener use `loadOptions()` (scaling disabled).

### 6.5 P5 The plugin is not loaded, so the commands are missing

- **How it fails**: `meshstudio-cli simplify` reports an unknown command because the product plugin was not
  discovered (wrong product id, wrong plugin root).
- **How to detect it**: `meshstudio-cli list-plugins` omits `meshstudio`.
- **How to prevent it**: the id comes from `vn_add_product` (`apps::kProductId`) and the plugin installs under
  `plugins/vine/meshstudio`; `list-commands` is the smoke test.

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

### 6.10 P10 A B-rep format or topology sidecar drifts back into MeshStudio

- **How it fails**: a later change links `vn::BrepIO` in the MeshStudio kit or adds a `brep::TopologyMap` field to
  `MeshDocument`/`MeshDocumentPayload` "to support one STEP file"; MeshStudio then owns a second B-rep format path
  and a topology sidecar whose lifecycle competes with BrepStudio's source revisions.
- **How to detect it**: `rg 'vn::Brep|topology_map|TopologyMap' src/apps/meshstudio` finds a dependency or field; a
  `.step` suffix resolves to the `mesh` type; `MESHSTUDIO_KIT_ABI_VERSION` changes without an ADR.
- **How to prevent it**: keep B-rep formats and topology in BrepStudio (`brepstudio.md`, `brep-source.md`); use the
  generic mesh model for mesh features. If a mesh feature needs a topology sidecar, design that mesh contract rather
  than restoring B-rep vocabulary (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).

## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | Processing commands that take an input and output path | `G1`/`G4`: bypasses the open document and duplicates open/export; the operation has no business naming files | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D2 | Choosing the format on the operation instead of on `export` | `G4`: the document is format-agnostic; the format is a property of the export request | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D3 | Hard-coding open -> process -> export in `main.cpp` or a second orchestration layer | `G1`/`G7`: the kit owns the batch composition and both the GUI and CLI call it; putting a second pipeline in the front end duplicates it | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D4 | A separate operation registry beside the command system | `G1`: session operations already have names, parameters, requirements and dispatch; a standalone CLI job is one explicit declared `CliProductAction`, not a registry/framework | `ADR-2026-12-01-meshstudio-cli-and-operations.md`, `appfw-cli.md`, `app-vntest-cli.md` 2.15 |
| D5 | A framework-level `dirtyChanged` event | `appfw-document-model.md` D5: the document type raises its own change event and the host subscribes | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D6 | A filter graph / pipeline language | `G8`: a REPL sequence plus one-operation file actions compose the steps; a multi-step batch language has no consumer | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D7 | Quadric-error edge collapse as the simplification | `G10`: it needs adjacency, a validity check per candidate and a tie-break that is easy to get wrong, for a closer ratio; vertex clustering is linear, deterministic and cannot add defects, and it sits behind the same contract the collapse can replace it from | `ADR-2026-12-01-meshstudio-simplification-is-vertex-clustering.md` |
| D8 | A per-command format/encoding on the in-memory operations | `G4`: the document is format-agnostic; only the export (and the batch composition) names a target format | `ADR-2026-12-01-meshstudio-cli-and-operations.md` |
| D9 | One class per algorithm as the ONLY API (remove the free functions) | `G1`/`G8`: the function is what the class calls, and a one-shot call would need an object it never reuses; the function stays the algorithm | `ADR-2026-12-04-meshstudio-operations-are-configured-objects.md` |
| D10 | `std::function` as the step type | `G10`: the callable type would cross the installed ABI, pinning an STL type in a product package, and a third-party algorithm could not carry its own options as a type | `ADR-2026-12-04-meshstudio-operations-are-configured-objects.md` |
| D11 | `Step` / `Pass` / `Filter` / `Pipeline` as the operation's name | `G1`/`G6`: `Step` names a position in a process, and the other three already mean a render pass, a sampler/file filter and a compiled pipeline in this repository | `ADR-2026-12-04-meshstudio-operations-are-configured-objects.md` |
| D12 | Progress and cancellation folded into `SimplifyOptions` / `GenerateNormalsOptions` | `G14`: the run lives for one call, the options live for the operation's lifetime; mixing them leaves a configured operation carrying a dead sink | `ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md` |
| D13 | The kit links `vn::progress` and borrows a `ProgressIndicator` | `G8`/`G10`: a whole module edge for a leaf callback; `geometry.md` G14 already said try a dependency-free callback first | `ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md` |
| D14 | `cancelled` added to `OperationResult` | `G4`: the command owns the shared stop source and reads its own token; a second status vocabulary is two answers to one question | `ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md` |
| D15 | A second open command or a per-open B-rep precision dialog in MeshStudio | `G1`/`G8`: the shell's `open_document` is the one open flow and the format's `read` is its slow half; a product command naming the path would duplicate it, and B-rep precision belongs to BrepStudio, not to a mesh product | `ADR-2026-12-27-meshstudio-is-mesh-only.md` |
| D16 | Keeping MeshStudio's single-shape B-rep read path and topology-map display modules after BrepStudio owns B-rep | `G1`/`G5`/`G8`/`G13`: two owners of B-rep formats and two B-rep viewers with incompatible address models; a dead capability and backend dependency in a mesh product | `ADR-2026-12-27-meshstudio-is-mesh-only.md` |
| D17 | Keeping the legacy `MeshPayload`/`MeshFilePayload`/`LoadedModelPayload` doors beside the kit payload | `G1`/`G8`: three extra payload types and openers duplicate "a model becomes a document" and keep dead paths alive after the format registry owns file reading; one payload and one opener state the contract once | `ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md` |
| D18 | Keeping `OperationResult::implemented` as a three-state placeholder and partial cancellation for normals | `G4`/`G8`: no built-in producer for the third state and a base `Operation` cancel rule that the normals operation contradicted; two facts (`ok`, `changed`) plus strict atomic cancellation give every caller one rule | `ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | `meshstudio-cli version` prints `Vine Mesh Studio CLI <version>` and exits 0 | `meshstudio_cli_version` (CTest) |
| T2 | `list-commands` lists `open_document`, `simplify`, `generate_normals`, `export`; `convert` is an explicit action (not a command), listed by `help` and reachable as `convert --help` | `meshstudio_cli_list_commands`, `meshstudio_cli_convert_usage` (CTest) |
| T3 | `convert` OBJ -> ASCII STL writes a real STL that reads back as one triangle and reports `format: stl` on stdout | `MeshOperationsTest.ConvertsObjToAsciiStl`, `meshstudio_cli_convert` |
| T4 | Smooth normals point out of a known plane, leave the counts alone and follow the selected weighting | `MeshOperationsTest.SmoothNormalsPointOutOfThePlaneWithoutMovingTheCounts`, `MeshOperationsTest.SmoothNormalWeightingChangesTheVertexNormal` |
| T5 | A content change raises `changed` once, marks dirty and updates the counts | `MeshStudioTest.AContentChangeAnnouncesItselfAndUpdatesTheCounts` |
| T6 | `open_document` opens a document and reports its name/type; a processing command with none refuses | `OpenDocumentTest.*` / command suites (`open_document` is a session command, not a one-shot CLI action) |
| T7 | The info panel re-reads the counts when the current document changes | `MeshStudioTest.TheInfoPanelFollowsAContentChange` |
| T8 | The format defaults to the extension; the option wins; an unknown extension is refused; a text encoding for a binary-only format is refused | `MeshOperationsTest.DefaultsTheFormatFromTheOutputExtension`, `MeshOperationsTest.ResolvesTheFormatFromTheOptionOrTheExtension`, `MeshOperationsTest.RefusesAnUnknownOutputFormat`, `meshstudio_cli_convert` (refusal case) |
| T9 | The `--format` choices are the exporter's vocabulary | `MeshOperationsVocabularyTest.TheFormatChoicesAreTheExporterVocabulary` |
| T10 | Flat normals give one vertex per corner with that face's normal; auto normals split at the crease angle and stay idempotent | `MeshOperationsTest.FlatNormalsGiveEveryCornerItsOwnFaceNormal`, `MeshOperationsTest.AutoNormalsSplitAtTheCreaseAngleAndStayStable` |
| T11 | Simplification lowers the triangle count, stays in the source's box, ignores unreferenced stored vertices, compacts its result, locks the boundary when asked and is deterministic | `MeshOperationsTest.SimplificationReducesTheTriangleCount`, `MeshOperationsTest.SimplificationIgnoresUnreferencedVerticesAndCompactsTheResult`, `MeshOperationsTest.SimplificationCanLockTheBoundary`, `MeshOperationsTest.SimplificationIsDeterministic` |
| T12 | A ratio outside (0, 1] is refused, a mesh the grid cannot reduce answers `changed == false`, and model bounds count only drawn vertices | `MeshOperationsTest.SimplificationRefusesARatioOutsideTheRange`, `MeshOperationsTest.SimplificationOfATwoTriangleQuadChangesNothing`, `MeshOperationsSimplifyTest.ResolutionCandidatesClampToTheGridCapForHugeTargets`, `MeshOperationsBoundsTest.BoundsIgnoreUnreferencedStoredVertices` |
| T13 | A reduced mesh whose source had normals is re-authored | `MeshOperationsTest.SimplificationKeepsTheNormalChannelTheSourceHad` |
| T14 | `convert` refuses processing switches; `simplify` and `generate-normals` are separate actions that write their output | `meshstudio_cli_convert` (refusal cases), `meshstudio_cli_process_actions` |
| T15 | Each action's usage/help names its own options: `convert` has format/encoding only, `simplify` adds ratio and boundary, `generate-normals` adds mode, crease angle and weighting | `meshstudio_cli_convert_usage`, `meshstudio_cli_simplify_usage`, `meshstudio_cli_generate_normals_usage` |
| T16 | The Edit and View tabs exist after the shell's Render tab; Edit carries `Document` / `Modify` / `Refine` / `Cleanup` groups, View carries `Selection` / `Visibility` / `Navigate` / `Panels` groups, every ribbon button has an icon, and the camera preference is the application's; the Export page carries `export`, is role-placed and withdraws by provider, while Open is the shell's page built from the mesh type's readable formats with a file suffix | `MeshStudioRibbonTest.AddsTheEditAndViewTabsAfterTheShellsRenderTab`, `MeshStudioRibbonTest.EveryRibbonButtonCarriesAPicture`, `MeshStudioRibbonTest.TheViewTabOffersBothPanelsAndFollowsAClose`, `MeshStudioRibbonTest.ACommandTheProductHidesGetsNoButtonAndAnEmptyGroupDropsTheTab`, `AppShellCatalogueTest.TheStoredPreferenceAndTheLiveOneFollowEachOther`, `MeshStudioBackstageTest.AddsTheExportPageWithACommandBoundEntry`, `MeshStudioBackstageTest.WithdrawsOnlyItsOwnPage` |
| T17 | The panel lists the nodes in pre-order with their own triangle counts, the size and mirrors the view selection; the Triangles column fits its content while the node column takes the remaining width; the view's selection summary carries the selected-item state for the status bar | `MeshStudioStructureTest.ThePanelListsTheNodesAndMirrorsSelection`, `MeshStudioStructureTest.ThePanelTrianglesColumnFitsItsContent` |
| T18 | Clicking a row selects that node and ticking a row hides it without dirtying the document | `MeshStudioStructureTest.ThePanelListsTheNodesAndMirrorsSelection`, `MeshStudioTest.HidingANodeIsViewStateThatOutlivesARebuildAndLeavesTheDocumentClean` |
| T19 | A selection survives a content rebuild and is cleared when its node disappears | `MeshStudioTest.SelectionIsAModelIndexAndSurvivesAContentChange` |
| T20 | `frame_selection` refuses without a selection and frames a node's box or a triangle selection's world box | `MeshStudioStructureTest.TheFrameSelectionCommandRefusesWithoutASelectionAndFramesWithOne`, `MeshStudioTest.FramingANodeAimsTheCameraAtItsBox`, `MeshStudioWorkbenchTest.FrameSelectionFramesASelectedTriangleInWorldSpace`, `CameraManipulatorTest.FittingABoxFramesThatBoxNotTheScene` |
| T21 | An operation applies the same algorithm its function runs, with its parameters settable | `MeshOperationsOperationTest.AnOperationRunsTheSameAlgorithmItsFunctionRuns`, `MeshOperationsOperationTest.ANormalsOperationKeepsItsSettingBetweenRuns` |
| T22 | A set-taking operation keeps the references after the caller drops them | `MeshOperationsOperationTest.ADeleteOperationKeepsTheReferencesAfterTheCallerDropsThem` |
| T23 | A chain applies in order, stops at the first refusal and names it; an empty list is an unchanged success | `MeshOperationsOperationTest.RunOperationsAppliesEveryStepInOrderAndReportsTheSummedChange`, `MeshOperationsOperationTest.RunOperationsStopsAtTheFirstRefusalAndNamesTheStep`, `MeshOperationsOperationTest.AnEmptyOperationListIsAnUnchangedSuccess` |
| T24 | The navigation preference reaches a document view's manipulator: the picture opens in it, a change reaches a live picture at once, and neither dirties the document | `MeshStudioTest.TheNavigationPreferenceReachesTheViewsManipulator` |
| T25 | `simplify` reports a monotonic fraction that reaches 1.0 and stops early when the context's token is requested, leaving the model untouched | `MeshOperationsContextTest.SimplifyReportsAMonotonicFractionThatReachesOne`, `MeshOperationsContextTest.CancellingSimplifyLeavesTheModelUntouched`, `MeshOperationsContextTest.AnAlreadyCancelledSimplifyReturnsWithoutTouchingTheModel` |
| T26 | a chain is one monotonic scale across its steps, and triangle-weighted normals report monotonic progress and observe cancellation | `MeshOperationsContextTest.RunOperationsReportsOneMonotonicScaleAcrossItsSteps`, `MeshOperationsContextTest.GenerateNormalsReportsAMonotonicFractionThatReachesOne`, `MeshOperationsContextTest.AnAlreadyCancelledNormalsRunDoesNothing`, `MeshOperationsContextTest.CancellingNormalsMidRunLeavesTheModelUntouched`; the command half is not automated (the plugin is not loaded by `test_gui`) |
| T27 | reading a model reports byte-level progress between the endpoints and answers `Cancelled` when stopped before the read, during it or during the build | `MeshOperationsTest.LoadingABinaryStlReportsByteLevelProgress`, `MeshOperationsTest.CancellingALoadAnswersCancelledAndReturnsNoModel`, `MeshOperationsTest.CancellingALoadMidReadStopsBeforeTheWholeFileIsRead`, `MeshOperationsTest.CancellingALoadDuringTheBuildAnswersCancelledAndReturnsNoModel` (`test_meshstudio`); the command half is not automated for the T26 reason |
| T28 | one command's scale reserves its install stage: the worker stage closes at `kWorkerStageShare`, the install stage takes the scale to 1.0, and both are inert when there is no host | `MeshStudioTest.ACommandScaleKeepsItsInstallStageBelowTheWorkerStage` |
| T29 | an in-place edit's outcomes answer from one place, and a model that changed is announced exactly once while a no-op is not announced at all | `MeshStudioTest.AModelEditAnswersAndAnnouncesFromOnePlace` |
| T30 | every launched file becomes one `open_document` run (type `mesh`) in argument order; a failed file does not stop the rest; a cancelled run stops the sequence | `MeshStudioLaunchedFilesTest.*` (`test_gui`) |
| T31 | the launch subscription is made only in a windowed host, so a console run's `open_document ...` command line is not read as files | `MeshStudioPlugin::load()` (`subscribeLaunchedFiles()` is called only inside its `Widgets` branch); the console front end is covered by `test_cli` |
| T32 | a conversion the caller stops writes no output, answers not-ok with the cancellation message, and reads that fact from the run's range rather than from a step's message | `MeshOperationsTest.CancellingAConversionWritesNothingAndAnswersNotOk` |
| T33 | a plugin-built `Model` opens as the ordinary `mesh` document through `kit::MeshDocumentPayload` and the `mesh` type's one opener; a null model and a model with no triangle mesh are refused with nullptr; the document records no source; the type's `content` callback returns a payload carrying the document's current model | `MeshStudioTest.AFilePayloadReachesTheRenderSceneInTheSourceUnits`, `MeshStudioTest.AMemoryPayloadGetsTheVertexNormalsTheForwardStageReads`, `MeshStudioTest.ALoadedPayloadIsHeldToTheViewerRulesAtTheDocumentDoor`, `MeshStudioTest.ALoadedQuadModelPassesTheSameViewerDoorAsATriangleMesh` |
| T34 | MeshStudio is mesh-only: `kit::loadModel()` answers `Unsupported` for a `.step` path and the product registers no B-rep format or dependency | `MeshOperationsTest.DoesNotClaimBrepFileExtensions`; build link lines in `src/apps/meshstudio/kit/CMakeLists.txt` and `plugins/meshstudio/CMakeLists.txt` |
| T35 | `MeshScene` builds one generic root from `sceneFromModel()`, maps leaves to `(node, entry)` placements, applies the neutral material, addresses node visibility/framing by model index across every shared-node occurrence and clears cleanly | `MeshSceneTest.BuildsNodesPlacementsAndDefaultMaterialFromTheGenericModel`, `MeshSceneTest.VisibilityAndFramingAddressModelNodesById`, `MeshFramingTest.SharedNodeSelectionFramesEverySceneOccurrence` |
| T36 | MeshStudio selection state has Node/Triangle exclusive domains, applies the shared selection modes with one change value, keeps `Remove` pure and keeps Node active for the triangle chord | `MeshSelectionTest.NodeAndTriangleDomainsStayExclusive`, `MeshSelectionTest.RemoveIsPureAndTheTriangleChordKeepsTheActiveDomain` |
| T37 | triangle selection/highlight and the structure panel's node selection/visibility mirror and keys 1-2 work without B-rep element domains | `MeshStudioTest.CtrlClickSelectsATriangleAndTheOverlayDoesNotStealThePick`, `MeshStudioStructureTest.ThePanelListsTheNodesAndMirrorsSelection`, `MeshStudioStructureTest.ThePanelAndKeysSwitchNodeAndTriangleDomains`, `MeshSelectionTest.*` |
| T38 | `export --scope selected` writes every selected node subtree or the selected triangles and refuses an empty selection | `MeshStudioTest.ExportCommandExportsSelectedNodeAndTriangle` |
| T39 | `generate_normals` reports `changed == false` when smooth normals already match and leaves every mesh untouched on cancellation | `MeshOperationsTest.GeneratingSmoothNormalsTwiceReportsNoChangeOnTheSecondRun`, `MeshOperationsContextTest.CancellingNormalsMidRunLeavesTheModelUntouched` |
| T40 | the clustering resolution search clamps candidates into the legal grid cap instead of collapsing a huge target to resolution 2 | `MeshOperationsSimplifyTest.ResolutionCandidatesClampToTheGridCapForHugeTargets` |
| T41 | node vocabulary and one-payload door: the view's Node/Triangle domains/summary and structure-panel mirror, node selection/highlight and the single `MeshDocumentPayload` opener work without the retired payload types | `MeshStudioStructureTest.ThePanelAndKeysSwitchNodeAndTriangleDomains`, `MeshSceneTest.*`, `MeshSelectionTest.*`, `MeshStudioTest.ALoadedPayloadIsHeldToTheViewerRulesAtTheDocumentDoor` |
| T42 | multi-node selection is an ordered set mirrored by the structure panel; frame, hide, hide unselected, merge and selected export act on every selected node; visibility/framing/isolation are headless modules | `MeshSelectionTest.NodesFormADeterministicSetWithTheSharedModes`, `MeshStudioStructureTest.ThePanelAndViewCarryAMultiNodeSelectionSet`, `MeshStudioStructureTest.FrameAndHideActOnEverySelectedNode`, `MeshStudioStructureTest.HideUnselectedKeepsTheSelectedSubtreeAndMirrorsThePanel`, `MeshStudioStructureTest.MergeCommandFlattensSeveralSelectedNodesIntoOne`, `MeshStudioTest.ExportCommandExportsSelectedNodeAndTriangle`, `MeshVisibilityTest.*`, `MeshFramingTest.*` |
| T43 | node rename is a working-copy undoable edit preserving mesh identity, and the Properties panel dispatches it and restores on refusal | `MeshOperationsTest.RenameNodeChangesTheNodeNameAndReportsNoOpAndRefusal`, `MeshStudioWorkbenchTest.PropertiesPanelRenamesTheSelectedNodeThroughTheUndoableCommand` |
| T44 | selection commands cover the visible active-domain population (nodes or triangles), exclude hidden subtrees, invert within it, clear while keeping the domain, bind `Ctrl+A`, and leave the document clean | `MeshSelectionTest.TrianglesFormADeterministicSetWithTheSharedModes`, `MeshStudioWorkbenchTest.SelectAllInvertAndClearCommandsCoverTheVisibleActiveDomain` |
| T45 | selection/visibility/history-dependent commands grey out with their refusal before the click, re-ask on view selection/domain/visibility changes, and hiding prunes hidden selection while mirroring the Structure checkboxes | `MeshStudioWorkbenchTest.CommandsGreyOutWhenTheirSelectionVisibilityOrHistoryIsEmpty`, `MeshStudioWorkbenchTest.TheAvailabilityRefreshAnnouncesViewStateChanges`, `MeshStudioStructureTest.HidingMirrorsIntoThePanelAndPrunesTheHiddenSelection`, `MeshStudioWorkbenchTest.HideUnselectedIsolatesTheSelectedSubtreeAndLeavesTheDocumentClean` |
| T46 | cleanup algorithms preserve quad and mixed face layouts, channels and collapsed-face rules; merge bakes every placement of a shared node | `MeshOperationsTest.CompactVerticesPreservesQuadLayoutAndChannels`, `MeshOperationsTest.WeldVerticesPreservesMixedLayoutAndDropsCollapsedFaces`, `MeshOperationsEditTest.MergingTheWholeModelBakesEveryPlacementOfASharedNode` |
| T47 | progress-aware kit edits report monotonic fractions and cancel atomically; all scalable edit commands declare `LongRunning \| Undoable` and run through `runMeshWorkerEdit()` | `MeshOperationsContextTest.WeldVerticesReportsAMonotonicFractionThatReachesOne`, `MeshOperationsContextTest.ProgressAwareEditsReportMonotonicFractionsThatReachOne`, `MeshOperationsContextTest.ProgressAwareEditsCancelWithoutTouchingTheModel`, `MeshStudioWorkbenchTest.ScalableEditCommandsDeclareLongRunningAndUndoable`, `MeshStudioWorkbenchTest.SimplifyRunsOnAWorkingCopyAndUndoesTheCommit`, `MeshStudioWorkbenchTest.CleanupCommandsCommitThroughTheWorkbenchAndUndo`, `MeshStudioStructureTest.DeleteTrianglesConsumesTheViewSelectionAndPrunesTheEntry`, `MeshStudioStructureTest.MergeTheSelectedNodeAndSelectTheMergedNode` |
| T48 | the `F`/`H`/`Shift+H`/`Alt+H` window shortcuts and the `Ctrl+I` view chord frame, hide, isolate, show and invert in view state; Structure double-click frames a node and collapsed branches survive a same-document content rebuild | `MeshStudioWorkbenchTest.ViewChordsFrameHideShowAndInvertWithoutTouchingTheDocument`, `MeshStudioStructureTest.DoubleClickingANodeRowFramesItInTheView`, `MeshStudioStructureTest.CollapsedBranchesSurviveAContentRebuild` |
| T50 | the selection context menu is shared by the viewport and Structure panel through the product builder and generic `Menu`, appends `Fit to window` in the viewport, applies the product policy, and a right-click on an unselected row selects it | `MeshStudioWorkbenchTest.TheViewportRightClickOffersTheSelectionCommandsAndFitToWindow`, `MeshStudioStructureTest.RightClickSelectsAnUnselectedRowAndOpensTheSelectionMenu`, `MenuTest.*` |
| T49 | algorithm declarations expose the new simplify boundary, normals shading/crease-angle/weighting and weld seam parameters with kit-owned defaults and constraints, the option-token helpers round-trip, and the kit applies them on indexed and per-corner meshes | `MeshStudioWorkbenchTest.AlgorithmParametersCarryLabelsAndSafeDefaults`, `MeshOperationsVocabularyTest.OptionTokensRoundTripToTheirEnums`, `MeshOperationsTest.SimplificationCanLockTheBoundary`, `MeshOperationsTest.SmoothNormalWeightingChangesTheVertexNormal`, `MeshOperationsTest.SmoothNormalsJoinPerCornerVerticesAtTheSamePosition`, `MeshOperationsTest.AutoNormalsSplitAtTheCreaseAngleAndStayStable`, `MeshOperationsTest.WeldVerticesCanMergeAcrossUvSeamsWhenAsked` |

## 9. Status and Evolution

### 9.1 Current state

`open_document` (the shell's flow over the registered formats), `simplify`, `generate_normals`, `export`
and the standalone file actions (`convert`, `simplify`, `generate-normals`) all work. Processing commands act on the current document, announce a change once, and stay silent
(no dirty flag) when nothing changed. The GUI has product-owned Edit (`Document`: Undo/Redo/Reload; `Modify`: Delete
Triangles/Merge Nodes; `Refine`: Simplify/Generate Normals; `Cleanup`: Weld Vertices/Compact Vertices/Flip Normals)
and View (`Selection`: Select All/Invert Selection/Clear Selection; `Visibility`: Hide Selected/Hide
Unselected/Show All; `Navigate`: Frame Selection; `Panels` toggles) tabs beside the shell's Render tab, the shared
selection context menu on the viewport and Structure panel, and the shell's Open/Save pages plus the product's
`Export…` page on the
Backstage, and the console front end is installed as `meshstudio-cli`. The
camera's metaphor is not here: the shell states it as an application preference (`graphics-navigation.md` 2.13).
The standalone file actions are not `CommandManager` commands: `convert` changes format/encoding only, and
`simplify`/`generate-normals` each apply one operation before the host exists; the kit honours
progress/cancellation when a caller supplies a range. A C++ consumer composes longer sequences through
`kit::runOperations()` over `Operation` objects (§2.15); the free functions remain the algorithms.
The algorithms those commands call are the library `meshstudio::Kit` (§2.11); `MeshDocument` is the plugin's own
header, because a document type exists only inside this host. The plugin registers and the suites link the same
compiled image. The GUI reads the model's
structure: a Structure panel lists the current document's nodes with per-node visibility, an extended multi-row
selection mirror, double-click framing and the model's size, keeping user-collapsed branches across edits of the same
document; selection is an ordered model-node set plus a triangle set held as view state
and addressed by model indices (`MeshSelection`, `MeshVisibility`, `MeshFraming`; §2.12, §2.13). The shared status
mode button/menu and selection summary present domain and selection state; `frame_selection` (or `F`) aims the camera
at the selected nodes' union or the triangle selection, `hide_selected` (or `H`) hides every selected node,
`hide_unselected` (or `Shift+H`) isolates the selected subtrees and their ancestor paths, `show_all` (or `Alt+H`)
reveals hidden nodes, `Escape` clears a non-empty selection, and `select_all` /
`invert_selection` / `clear_selection` (plus `Ctrl+A` / `Ctrl+I`) shape the visible active-domain selection; the
viewport and the Structure panel open the same command-bound selection context menu. Hiding a
node prunes hidden selection and fires `visibilityChanged` so the Structure
checkboxes follow every visibility path; selection/visibility/history-dependent commands override `availability()` and
the plugin's `MeshAvailabilityRefresh` re-asks the ribbon's bound items on view state changes, greying actionless
buttons with their reason before the click. The Structure, Information and Properties panels share
`MeshPanelStyle.hpp`; the Properties panel presents the selection through the headless `MeshProperties` snapshot as a
scrollable sheet (returning to the top on selection change and explaining an empty document) and renames a single
selected node through the undoable `rename_node` command (`MeshStudioWorkbenchTest.*`). The View tab supplies
select-all/invert/clear for nodes or triangles, and the Edit tab deletes selected triangles (Ctrl+click) and merges
selected node subtrees; both edits rewrite the model's own arrays through the working-copy protocol and are specified in `meshstudio-editing.md` and
`meshstudio-workbench.md`. Box selection (`meshstudio-box-selection.md`) resolves `Picker::pickRegion()` hits through
`MeshRegionSelection` and applies the active-domain candidates through the same `MeshSelection`/`SelectionMode` path;
its `click_select`/`box_select` commands, the View tab `Select` buttons (`B` toggles Box) and the status-bar
`Selection tool` menu switch the view's persistent selection tool and leave the document clean. The ribbon reaches every declared parameter through the framework's
generated form (§2.14), so a GUI run and a CLI run send the same values. Progress and cancellation are the
`vn::progress::ProgressRange` seam (§2.16, F15), shared by every size-scaling edit through `runMeshWorkerEdit()`
(`meshstudio-workbench.md` F14): the command is `LongRunning`, hops to a worker, hands the worker stage's range to
the kit and maps a stop request it reads back to `Cancelled`; the ambient bar and cancel button it reports into are
`appfw-progress.md`. Opening a model takes the same shape through the shell's format flow (§2.17, F16): the format
`read` runs on the worker, reports real byte
progress through that range, and the document is created back on the application thread from the read's
`MeshDocumentPayload`, so the opener stays the only door into a `MeshDocument`. Progress and cancellation now have ONE vocabulary end to end: the loader,
the kit and the commands all speak `ProgressRange`. Every command that hops reports into ONE scale with two stages - the worker stage
and the install stage that covers the application-thread half - so 100 % is reached with the picture, not with the
parsed bytes (§2.17, `N12`). MeshStudio is mesh-only: the `mesh` type registers the meshio formats and links no
B-rep module; STEP/IGES/BREP opening, saving and B-rep display belong to BrepStudio (`2.21`,
`ADR-2026-12-27-meshstudio-is-mesh-only.md`).

The product plugin is layered by subject (`2.22`): `MeshDocument`/`MeshRead`/`MeshDocumentOpeners.hpp` own data and
one document door, `MeshSelection`/`MeshSelectionPopulation`/`MeshVisibility`/`MeshFraming`/`MeshProperties` own the
headless view-state and property rules, `MeshRegionTypes`/`MeshRegionSelection`/`MeshRegionOverlay` own the box
region values, resolver and HUD content, `MeshScene`/`MeshHighlight` own scene building and highlight resources,
`MeshSelectionTool` owns the selection-tool value and option table and `MeshSelectionToolStatusPresenter` the
status-bar `Selection tool` menu, `MeshPickTool` reads the view's tool on every left press for click/key and box
routing, and `MeshRenderView` only wires the render control, its `SelectionDomains`
option table and public signals; `MeshCommandSupport.hpp` gives commands one document-target/requirements/availability
vocabulary, `MeshEditSupport.hpp` owns the working-copy commit and worker-progress skeleton, and `MeshViewSupport.hpp`
gives view-reading commands their one `targetMeshView()`/`meshViewAvailability()`. The Properties panel's name editor
dispatches `rename_node` through the application's command manager, so the panel has no write path of its own.

### 9.2 Known gaps

- The standalone file actions compose the kit rather than the commands, because a child execution inherits its
  parent's target and a file flow has none; per-step history therefore does not exist and the pre-host action has no
  command stop source (`../backlog/meshstudio.md` M3). `convert` uses two progress bands (load, export); the processing
  actions use three (load, operation, export). The load reports real byte progress, but the export still reports nothing
  (meshio's exporter has no seam).
- Simplification is vertex clustering, so the ratio is a target rather than an exact count (`D7`); an
  edge-collapse replacement would land behind the same `kit::simplify()` contract (`../backlog/meshstudio.md`
  M4).
- Texture coordinates are not re-parameterised by simplification (`N6`); a textured model needs a high ratio.
- `export` writes a new file and does not update the document's source; its optional `scope` parameter defaults to
  `all`, so existing invocations are unchanged. The shell's `save_document` / `save_document_as` write through the
  registered formats and record the source. Edit safety is in place (`meshstudio-workbench.md`): `MeshDocument` owns
  a bounded shallow-snapshot undo/redo history and a saved baseline, commands edit an isolated working copy and commit
  against the document revision, a dirty document refuses silent close through the product's shared Save/Discard/Cancel
  question and quit gate, and `reload_document` clears the history into a new clean baseline. Reload itself is still
  unconfirmed and not undoable (workbench P5).
- Element editing is in place: triangle selection/deletion, multi-node selection, selection commands and node
  merging are specified in `meshstudio-editing.md` and `meshstudio-workbench.md`; every content edit (including
  cleanup and `rename_node`) commits through the working-copy protocol with `CommandFlags::Undoable`. The Properties
  panel, node rename, selection commands and box selection (`meshstudio-box-selection.md`) are implemented;
  grow/shrink selection, transform editing (`M15`) and material editing (`M23`) remain open.
- Reload from the document's source is implemented (`meshstudio-reload.md`): a format-opened document records
  `DocumentSource{u8"file", <path>}` (recorded by the framework), `reload_document` resolves the readable format
  through the document source and re-reads it through the same `read` the open flow uses, and an in-memory payload
  records no source.
- The plugin mesh payload (`2.20`, F18) and the mesh formats registered through the document-format registry
  (`appfw-document-model.md` 2.12) are in the tree: the `content` callback returns the one `MeshDocumentPayload` for
  the document's current model, so a foreign format reads and writes a `mesh` document without an appfw-aware
  accessor, and `open_document` is the open flow (`open_mesh`, `open_test_model` and the legacy payloads are retired).
- B-rep support was removed from MeshStudio on 2026-12-27 (`ADR-2026-12-27-meshstudio-is-mesh-only.md`): B-rep
  formats, topology-map payloads and B-rep element display/selection now live only in BrepStudio and the `brep`/`brepio`
  libraries (`brepstudio.md`, `brep-source.md`). MeshStudio's remaining scene/selection modules cover only its generic
  mesh model (`MeshScene.hpp`, `MeshSelection.hpp`).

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
GUI shows and the usage label, not the token's syntax; each standalone CLI file action parses and validates its own
input/output/format/encoding configuration. A caller outside the repository reaches the same I/O through
`vn::meshio` directly. The operation classes and `runOperations` are additive symbols,
so an existing plugin keeps loading; `Operation`'s vtable is append-only, and a change to its existing order bumps
`MESHSTUDIO_KIT_ABI_VERSION`.

- Landed 2026-12-22 (plugin ABI 47u): the document-format registry (`appfw-document-model.md` 2.12) makes the
  plugin payload the type's content payload (`DocumentTypeRegistration::content`), registers the meshio formats
  (read -> `MeshDocumentPayload`, write -> `kit::exportModel` over the content payload), retires `open_mesh`
  (the shell's `open_document type=mesh input=file:<path>` is the open flow; `LaunchedFiles` dispatches it with
  `{type, input: sourceText}`), moves `reload_document` onto `readerForExtension()` + `read` + the document's adopt
  path, and removes the type's `open_entry` (the readable formats are its open door - the shell's Open page lists it
  while it has a readable format with a file suffix).

- Product-internal module split (2026-12-26): `MeshSelection.hpp`, `MeshScene.hpp`, `MeshHighlight.hpp` and
  `MeshPickTool.hpp` were extracted from `MeshRenderView.hpp`; `openMeshDocument()` and
  `readMeshFormatPayload()` became the single document-creation and format-read doors. These are header-only
  product modules: no framework, kit ABI, payload or command declaration changed.

- MeshStudio mesh-only boundary (2026-12-27, `ADR-2026-12-27-meshstudio-is-mesh-only.md`,
  `MESHSTUDIO_KIT_ABI_VERSION` 5u): removed the STEP/IGES/BREP read path, STEP precision settings, `vn::Brep`/`vn::BrepIO`
  links, `brep::TopologyMap` sidecar/revision from `MeshDocument` and payloads, and the product-private B-rep
  display/selection modules (display map/partition, face/edge domains, edge scene, `Ctrl+A`). `kit::loadModel()`
  returns `Result<sptr<Model>>`; `MeshDocumentPayload` carries `display_name` + `Model`;
  `MeshScene`/`MeshSelection`/`MeshHighlight` handle mesh root, Node/Triangle selection and node/triangle
  highlight only. The deleted B-rep suites were replaced by `MeshSceneTest.cpp`, Node/Triangle
  `MeshSelectionTest.cpp` and the mesh-only format rejection case in `MeshOperationsTest.cpp`.

- MeshStudio vocabulary and one-payload iteration (2026-12-27,
  `ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md`,
  `ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`, `MESHSTUDIO_KIT_ABI_VERSION` 6u):
  the document type id is `mesh`, the product types carry the `Mesh*` subject prefix (`MeshDocument`,
  `MeshScene`, `MeshSelection`, `MeshHighlight`, `MeshPickTool`, `MeshRenderView`, `MeshInfoPanel`,
  `MeshStructurePanel`, `MeshRead`, `MeshDocumentOpeners`, `MeshCommandSupport`), the model's node/entry/triangle
  vocabulary replaces the overloaded "part" alias (`SelectionDomain::Node`, `meshCount()`, `MeshStructurePanel`
  Node/Triangle combo), the single `MeshDocumentPayload` + one opener replaces `MeshPayload`/`MeshFilePayload`/
  `LoadedModelPayload`, and the test-only `open_test_model` command is removed. `OperationResult` drops the hollow
  `implemented` flag, `NormalsOptions` becomes `GenerateNormalsOptions`, `generateNormals()` stages normals for
  atomic cancellation and no-op reporting, and the clustering search clamps its candidate grid to the legal cap
  instead of collapsing huge targets to resolution 2. The product plugin comments/UI strings are English only and
  the test mesh generator lives under `tests/test_gui/TestMeshData.hpp`.

- MeshStudio standalone file actions (2026-12-27, `ADR-2026-12-27-convert-is-format-conversion-not-processing.md`, `MESHSTUDIO_KIT_ABI_VERSION` 7u): `convert` is format/encoding conversion only; `simplify` and `generate-normals` are separate CLI file actions, `MeshFileOptions` replaces `ConvertOptions`, and `simplifyFile()` / `generateNormalsFile()` own the load -> one operation -> export orchestration.

- Workbench availability/visibility polish (2026-12-30): `MeshRenderView` gained `hasVisiblePopulation()`,
  `hasHiddenNodes()` and `visibilityChanged`, hiding prunes hidden selection and fires the signal, the Structure
  panel mirrors visibility, the ten selection/visibility/history commands override `availability()`,
  `MeshAvailabilityRefresh.hpp` announces view state changes to the command manager, and the Properties panel drops
  its clear button, resets scroll on selection change, separates entry blocks and explains an empty document. These
  are additive; the kit ABI stayed 7 in that round.

- Algorithm and history hardening (2026-12-31): `kit::simplify` ignores vertices no triangle references and compacts
  the reduced mesh; `kit::modelBounds` measures only topology-referenced triangle/segment vertices; `generateNormals`
  reports triangle-weighted progress; merge avoids per-placement reserve reallocations and per-material remap tables,
  and `MeshVisibility::visibleNodes` lists shared DAG nodes once. `MeshDocument::EditRequest` carries its issuing
  `owner`, and `commitEdit()` refuses foreign, empty-document or null-edit requests. Signatures and the kit ABI
  stayed 7 in that round; the behavior changes are confined to the product's algorithms and document protocol.

- Progress-aware edit commands (2026-12-31): `simplify`, `generate_normals`, `delete_triangles`, `merge`,
  `weld_vertices`, `compact_vertices` and `flip_normals` are `LongRunning | Undoable` and share
  `runMeshWorkerEdit()` (working copy captured on the application thread, worker stage 0.8, install stage 0.2).
  The kit operations gain `ProgressRange` overloads with batched `WorkMeter` progress and atomic cancellation
  (additive symbols; kit ABI stayed 7). Undo/redo remain document-owned synchronous snapshot moves with no view
  rebuild inside; the view reacts to `changed` (`meshstudio-workbench.md` 2.9, C19, F14).

- Algorithm parameter expansion (2026-12-31): `SimplifyOptions` gains `boundary` (`SimplifyBoundary`),
  `GenerateNormalsOptions` replaces the boolean smooth flag with `shading`, `crease_angle_degrees` and
  `weighting` (`NormalShading`, `NormalWeighting`), and `WeldOptions` gains `uv_seams` / `colour_seams`
  (`WeldSeamMode`). The kit implements boundary locking, auto-smooth crease splitting with per-group normals,
  area/angle/uniform weighting and optional seam-crossing weld; the GUI and CLI declarations expose the same
  parameters with kit-owned defaults and constraints. `MESHSTUDIO_KIT_ABI_VERSION` moves 7u -> 8u
  (`meshstudio-workbench.md` 2.10 / F15).

## 10. References

- Product source: `src/apps/meshstudio/` (`kit/`, `gui/`, `cli/` including `cli/CliActions.*`, `plugins/meshstudio/`).
- Mesh read/format boundary: `src/apps/meshstudio/plugins/meshstudio/src/MeshRead.hpp`,
  `src/apps/meshstudio/kit/src/ModelIO.cpp`; B-rep stays in `src/apps/brepstudio/`, `src/base/brep/` and
  `src/loaders/brepio/` (`brepstudio.md`, `brep-source.md`).
- Ribbon contribution: `src/apps/meshstudio/plugins/meshstudio/src/MeshStudioRibbon.cpp`, `res/res.qrc`.
- Box selection: `src/apps/meshstudio/plugins/meshstudio/src/MeshRegionTypes.hpp`, `MeshRegionSelection.hpp`,
  `MeshRegionOverlay.hpp`, `MeshPickTool.hpp`, `commands/BoxSelectCommand.{hpp,cpp}`; design in
  `meshstudio-box-selection.md`.
- Backstage contribution: `src/apps/meshstudio/plugins/meshstudio/src/MeshStudioBackstage.cpp`.
- Algorithm kit and commands: `src/apps/meshstudio/kit/sdk/meshstudio/kit/Operation.hpp`,
  `.../Operations.hpp`, `.../SimplifyOperation.hpp`, `.../GenerateNormalsOperation.hpp`,
  `.../DeleteTrianglesOperation.hpp`, `.../MergeOperation.hpp`, `.../WeldVerticesOperation.hpp`,
  `.../CompactVerticesOperation.hpp`, `.../FlipNormalsOperation.hpp`, `.../RenameNodeOperation.hpp`,
  `src/apps/meshstudio/kit/src/`, `src/apps/meshstudio/plugins/meshstudio/src/commands/`.
- Workbench and view state: `src/apps/meshstudio/plugins/meshstudio/src/MeshStructurePanel.hpp`,
  `MeshRenderView.hpp`, `MeshSelection.hpp`, `MeshSelectionPopulation.hpp`, `MeshVisibility.hpp`, `MeshFraming.hpp`,
  `MeshProperties.hpp`, `MeshPanelStyle.hpp`, `MeshInfoPanel.hpp`, `MeshPropertiesPanel.hpp`,
  `MeshAvailabilityRefresh.hpp`, `commands/MeshCommandSupport.hpp`, `commands/MeshEditSupport.hpp`,
  `commands/MeshViewSupport.hpp`, `commands/FrameSelectionCommand.cpp`, `commands/RenameNodeCommand.cpp`,
  `commands/SelectAllCommand.cpp`, `commands/InvertSelectionCommand.cpp`, `commands/ClearSelectionCommand.cpp`;
  the model-node table is `graphics::SceneBuild::nodes` (`graphics-scene.md`) and the framing rule is
  `OrbitCameraManipulator::fitToBox` (`graphics-navigation.md` F8).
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
- Workbench mechanisms: `meshstudio-workbench.md` (working-copy edit/commit, undo/redo history and baseline,
  close/quit question, ribbon tabs and view/selection commands, live command availability, shared panel style).
- Editing design: `meshstudio-editing.md`; box selection: `meshstudio-box-selection.md`; decision
  `../decisions/ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md`.
- Operation objects: `../decisions/ADR-2026-12-04-meshstudio-operations-are-configured-objects.md`.
- Progress and cancellation: `../decisions/ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`.
- Mesh document vocabulary and one payload: `../decisions/ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md`.
- Strict operation result and atomic cancellation: `../decisions/ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`.
- Open work: `.ai/backlog/meshstudio.md` (a flow composed of child commands, edge-collapse simplification, derived
  adjacency, weld/compact vertices, append, stable element ids, transform/section, multi-node selection and reload
  confirmation).
- Tests: `tests/test_meshstudio`, `tests/test_gui`, `tests/test_cli`, `tests/test_graphics` (the conversion's node
  table and the box framing).
