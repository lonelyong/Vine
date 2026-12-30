# BrepStudio: the B-rep editing product

> **Status**: draft (the product and its editing rounds are landed: `brepstudio::Kit` read/edit/export/convert
> operations, `BrepDocument` with atomic source+projection install/undo/redo/baseline dirty state and a worker
> `EditRequest` + main-thread `commitEdit` seam, `brep` document type and STEP/IGES/BREP readers, split face/edge view
> with occurrence/body/face/edge selection/highlight/status summary and the per-view Edge/TopoDS_Face/Edge+Face
> display-mode status switcher, delete/modify-face/undo/redo/reload/frame/export_mesh
> commands with progress/cancellation and the standalone CLI convert action, structure/information panels with
> assembly/part/body rows, stable-id shared-subassembly product structure, derived mesh export with
> all/visible/selected scopes and single/per-part materials plus the Export Backstage page, the Edit ribbon and the View page's panel toggles, the
> `brepstudio-cli` console front end, STEP source save/save-as through the registered `step` format, truthful dirty
> baseline and the product close/quit question; arbitrary replace-face remains backlog `BS8`)
> **Last verified**: 2026-12-30
> **Scope**: the `brepstudio` product: GUI and console front ends, a product library, a content plugin, one `brep`
> document type owning an editable assembly source and its derived display, element selection and face editing
> (delete, planar normal offset; arbitrary replace-face is backlog `BS8`), asynchronous edit pipeline and progress
> reporting, the assembly tree and command/panel surfaces, and the reuse boundaries against MeshStudio and the B-rep
> source model. It excludes the source-model/editing contracts (`brep-source.md`), generic
> tessellation/display (`brep-operations.md`, `brep-display.md`), file format internals (`meshio-brepio-design.md`)
> and framework composition rules (`apps-product-template.md`).
> **Sources**: `src/apps/brepstudio/`, `src/apps/meshstudio/` (reference product composition),
> `src/base/brep/`, `src/loaders/brepio/`, `tests/test_brepstudio`, `tests/test_gui` (BrepStudio cases),
> `tests/test_cli` (BrepStudio CLI cases),
> `.ai/decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md`,
> `.ai/decisions/ADR-2026-12-27-brep-face-offset-is-a-normal-offset-edit.md`,
> `.ai/decisions/ADR-2026-12-27-brep-operations-observe-progress-on-a-worker.md`,
> `.ai/decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md`.
> **Backlog**: `../backlog/brepstudio.md`

## 1. Overview

### 1.1 Problem and background

`src/apps/brepstudio/` now holds a GUI front end, a `brepstudio::Kit` read/edit/projection library, a content
plugin, the `brep` document type with STEP/IGES/BREP formats, a product-owned split face/edge view with element
selection/highlight, information/structure panels and an Edit ribbon. The product exists because MeshStudio is a
mesh inspection/processing viewer: it has no editable B-rep source and no way to change the solid, and is mesh-only
(`meshstudio.md` 2.21, `ADR-2026-12-27-meshstudio-is-mesh-only.md`). A user of a B-rep editor needs to open a multi-part STEP
assembly, see its shared-subassembly product structure, select a face and delete or offset it, keep selection and
undo coherent, see only the changed part re-tessellated with progress/cancel, and save the edited source back to
STEP. This round establishes the stable-id source graph, read/edit/undo/occurrence-path selection pipeline,
worker-computed/main-thread-committed edits and the save/dirty/close flow; arbitrary surface/body face replacement
remains backlog `BS8`.

The source model is designed in `brep-source.md`: an immutable `brep::Assembly` tree of shared `Part`
definitions and immutable `Body` revisions with stable `ElementId`s, projected by tessellation into a generic
`models::Model` plus a `brep::AssemblyTopology` sidecar. BrepStudio is the product that owns a `BrepDocument` around
that source and projection, and turns face edits into product-visible operations.

The product template already fixes the composition: one `AppConfig` manifest, one thin GUI leaf, one product
library, one content plugin, document type/format registration, commands declared by name and test seams
(`apps-product-template.md` 2.1-2.9). BrepStudio reuses that mechanism and contributes its own vocabulary.

### 1.2 Goals

- One GUI executable (`BrepStudio`), one console executable (`brepstudio-cli`), one content plugin and one headless
  product library (`brepstudio::Kit`).
- One `brep` document type owning an editable B-rep `Assembly` source, a paired derived display projection
  (`models::Model` + `AssemblyTopology`), one monotonic revision, undo/redo and one `changed` announcement.
- Open STEP assemblies through `brepio`'s product-aware reader, preserving names, transforms and shared part
  definitions; open IGES/BREP through the same source shape with a synthetic product structure.
- Present an assembly/part/body tree and one 3D view; element picking selects faces and edges, with selection state
  and the active mode presented in the status bar, and a temporary per-view Edge/TopoDS_Face/Edge+Face display switch
  mirrored by a right-side status-bar action that follows the current document; selection and display mode are view
  state, not document state.
- Implement `delete_face` and `modify_face` (planar face normal offset by a signed `distance`) against the same
  edit/result/map contract; every edit produces a new source revision, re-tessellates only affected bodies and
  announces one change. Arbitrary replace-face from a named surface/body is backlog `BS8`.
- Run long B-rep edits/projections as `LongRunning` commands over an immutable edit request on a worker, commit the
  validated result on the application thread with a revision guard, report progress and honour cancellation without
  changing the old revision on a stop.
- Export the current display projection as a mesh through `models::ModelSubset` and `meshio`, with all/visible/selected
  scopes (selected occurrences, placed bodies and faces) and an Export Backstage page; export is derived and never
  changes the source, projection or dirty state.
- Provide a headless `brepstudio-cli` console front end whose standalone `convert` product action reads a B-rep file and writes a mesh
  in a chosen format (`--format` or the output extension), with no document open.
- Remap selection through `ElementMap`; drop deleted ids and keep surviving ids selected; undo restores the
  previous assembly snapshot, paired projection and selection without stale maps.
- Keep all B-rep source and edit contracts in `brep`, all generic display in `models`/`graphics`, and this product's
  UI/commands/document in the product root.
- Save the edited source graph to STEP through `brepio`'s assembly writer, preserving shared assembly/part
  definitions, names, occurrences, transforms and bodies; stable ids are in-memory identities and derived mesh export
  remains an explicit lossy artifact (`brep-source.md` 2.11).
- Refuse silent close of a dirty document and offer the product's save / discard / cancel question for document close
  and application quit.

### 1.3 Non-goals

- No parametric feature history/PartDesign-style feature tree; editing operates directly on the B-rep source
  (`brep-source.md` 1.3).
- No second command system, parser, shell, ribbon, document model or property system; use the existing framework and
  shared shell (`apps-product-template.md`).
- No B-rep editing in MeshStudio, and no reverse dependency of `brep`/`models`/`graphics` on BrepStudio.
- No whole-assembly merge or default flattening; no geometry merge across part boundaries (`brep-source.md` 2.8).
- No generic boolean/fuse or sewing tool in this round (`../backlog/brep.md` item 1); the planar face offset uses
  OpenCASCADE feature modeling internally but exposes no boolean API.
- No arbitrary `replace_face`/`replaceFaces` operation until a consumer can name a replacement surface/body (`BS8`);
  `modify_face` is a one-planar-face normal offset, not a general surface replacement.
- No per-instance definition override/unique copy UI until the trigger in `BS3`; the first rule is explicit shared
  definition editing (`brep-source.md` 2.6).
- No second command system or CLI parser: `brepstudio-cli` is a thin host leaf over the shared command system, and
  no new framework selection/element type.
- No B-rep writer/save through `convert`: it writes derived mesh formats only.
- No IGES/BREP product-structure writer, no persistence of in-memory stable ids or body names, and no display state in
  the STEP save; mesh export remains an explicit derived artifact, not a round-trip save (`brep-source.md` 2.11).

### 1.4 One-paragraph conclusion

**BrepStudio is one product over one headless `brepstudio::Kit` with a GUI and a console front end: a `brep`
document owns an immutable `brep::Assembly` source and its paired derived `TessellatedAssembly`; a long B-rep edit
command hands a worker an immutable `EditRequest`, the kit runs the `brep` edit operation and projection with
progress/cancellation, and the application thread commits the validated result under one revision guard, remaps the
view's selection by stable `ElementId`s and announces one change, while `models::Model` remains a generic display tree
and no merge or topology table stands in for the product tree; `brepstudio-cli convert` composes the same kit read
and derived mesh export without a document.**

```mermaid
flowchart LR
    G["BrepStudio GUI<br/>runGuiFrontEnd"] --> S["app_shell"]
    CLI["brepstudio-cli<br/>runCliFrontEnd"] --> S
    G --> P["plugins/vine/brepstudio"]
    CLI --> P
    P --> D["BrepDocument<br/>type id: brep"]
    P --> V["B-rep view<br/>face/edge selection + highlight"]
    P --> C["commands<br/>delete_face / modify_face / ..."]
    C --> K["brepstudio::Kit"]
    D --> K
    K --> B["vn::Brep<br/>Assembly / edits / tessellation"]
    K --> I["vn::BrepIO<br/>XCAF STEP / BREP reader"]
    D --> T["TessellatedAssembly<br/>models::Model + AssemblyTopology"]
    V --> GF["vn::Graphics<br/>generic scene / picker"]
    B --> M["vn::Models<br/>generic Model / BrepShape"]
```

## 2. Design Points

### 2.1 Product composition follows the template, with one stated front-end deviation (G1, G8, G12)

- **What**: `src/apps/brepstudio/` holds a headless product library (`brepstudio::Kit`), a GUI `main.cpp`
  (`runGuiFrontEnd`), a console `main.cpp` (`runCliFrontEnd`, `brepstudio-cli`) and one content plugin
  `plugins/brepstudio/`; `vn_begin_product(brepstudio PACKAGE BrepStudio)` states the id once. The plugin registers
  the `brep` document type, its STEP/IGES/BREP formats, the view, commands, panels, ribbon tab and Backstage
  contribution through the template's existing seams; both front ends scan the same product plugin root, so the
  console leaf declares `convert` as an explicit product action calling the kit, with no second command grammar.
- **Why**: `G1`, `G12` - the template already absorbs boot, crash/log identity, plugin discovery, command dispatch
  and test seams; copying MeshStudio's product shell would fork all of them. One GUI matches the user-facing product
  subject (interactive B-rep editing), the console leaf serves batch conversion, and the headless kit remains the
  testable business seam.
- **Boundary**: the console leaf declares `HostKind::Console` and no `Widgets`/`Render`; GUI contributions branch on
  capability, and no shell component is forked into the product. The plugin still registers document/commands in
  every host, so the console leaf needs no rewrite of business logic.

### 2.2 The document owns the source and one paired display revision (G1, G4, G14)

- **What**: `BrepDocument` (document type id `brep`, plugin-private) owns:

  ```text
  BrepDocument
    current Assembly source snapshot          // editable source of truth
    current TessellatedAssembly projection       // derived models::Model + AssemblyTopology
    TessellationCache                             // derived per-body reuse for edit re-projection
    monotonic document revision
    undo/redo stacks of paired source+projection snapshots
    clean baseline snapshot + DocumentSource
    lastElementTransition()                       // PartId/BodyId + ElementMap of the last linear edit
  ```

  The display projection mirrors the assembly nodes, uses shared chunk entries for shared part definitions, and
  carries one `TopologyMap` per body (`brep-source.md` 2.5). The document sizes its `TessellationCache` to the
  installed assembly's distinct body count within its internal record budget and seeds it from the installed
  projection at construction and reload adoption through `TessellationCache::retain()` (`brep-source.md` 2.5), so
  the first edit after an open already hits every unchanged body; subsequent edits populate the same cache from the
  kit projection. The document is either empty or holds one valid pair
  (`TessellatedAssembly::matches(*assembly)`); a mismatched pair is discarded at construction/opening and refused by
  every install, so source and projection are never observable independently. Its information-panel counts
  (`partCount()`/`bodyCount()`/`faceCount()`/`edgeCount()`/`triangleCount()`) are all placed totals over expanded
  part occurrences; `recount()` derives each part's body, face, edge and triangle totals once from the topology body
  records and multiplies by the part's occurrence count instead of rescanning every occurrence's bodies and entries.
  The Information panel shows Parts, Bodies, Faces, Edges and Triangles from those totals. Every
  content change installs a new source
  snapshot and a new paired projection under one revision and fires one `changed` notification; loading/reloading
  replaces both atomically. Undo/redo restore an exact prior source+projection snapshot; returning to the clean baseline clears
  dirty, any other restored snapshot is dirty. A successful save updates that baseline to the saved snapshot
  (`markSaved()`), so undo away from what the file holds is dirty again and redo back to it is clean. Selection,
  camera and expansion state stay in the view and survive a rebuild when their source identity still exists.
- **Why**: `G1`, `G14` - the source and display describe different subjects (B-rep topology vs generic display
  placement) and have different lifetimes, but they must never be read as two independent revisions. `G4` - one
  document object owns what is saved/dirty/reloaded and what a command sees; a second model copy in the view or a
  sidecar owned by the plugin would be stale after undo.
- **Boundary**: `models::Model` stays generic (`brep-source.md` 2.2); the document stores the partner sidecar
  `AssemblyTopology` beside it, not inside it. A generic mesh document (`MeshDocument`) is MeshStudio's type, not
  reused here; the document type answers B-rep source facts.

### 2.3 An edit computes on a worker and commits atomically on the application thread (G3, G4, G10, G11)

- **What**: a long editing command (`delete_face`, `modify_face`) resolves the selected occurrence-path-qualified
  source element addresses on the application thread, checks they name one stable `PartId`/`BodyId` definition (and
  for `modify_face` exactly one planar face plus a finite non-zero `distance`), and captures
  `BrepDocument::editRequest()`: the immutable source snapshot handle, projection options, document-owned
  `TessellationCache*`, and current revision. The command is `CommandFlags::LongRunning`; it carves a progress range
  through `beginOperationProgress()`/`workerStage()` and runs `brepstudio::Kit` on a worker (`runOnWorker`). The kit
  applies `brep::deleteFaces()` or `brep::offsetFace()` to the immutable body revision through the shared
  shape-to-topology builder, commits one `brep::AssemblyEdit` snapshot replacing only the edited definition/body by
  stable id, and projects the new snapshot through `tessellateToAssembly(assembly, options, &cache, range)` with the
  document-owned cache (seeded from the installed projection, `brep-source.md` 2.5): unchanged body revisions hit
  the cache while the edited body revision misses. The kit returns
  one `AssemblyEditResult` carrying the new source + paired projection + `ElementMap` and stable ids, or a refusal with
  no partial handles; cancellation returns a refusal.
- `BrepDocument::commitEdit(request, result)` runs on the application thread after
  `MainThreadDispatcher::resumeOnMainThread()`. It refuses if the document revision/source handle no longer matches
  the request (a stale background result never overwrites a newer edit/undo/reload), validates
  `TessellatedAssembly::matches(*assembly)`, pushes the prior source+projection snapshot on undo, installs the new
  pair under one revision, records the element transition, advances the revision and fires one `changed`; the view
  applies the transition map and drops addresses gone from the new source. A refusal or cancellation mutates nothing
  and returns the old revision intact. The synchronous `BrepDocument::deleteFaces()`/`offsetFace()` helpers run the
  same compute+commit sequence inline for tests and in-process callers.
- **Why**: `G3`, `G4`, `G11` - the user sees one edit action with one result; a failure cannot leave half a body or
  half a model pressed into the document. `G10` - the immutable snapshot lets the backend work leave the UI thread,
  so the progress bar paints and Cancel works; the cache is internally synchronized and only derived entries cross
  the thread boundary; re-tessellating only changed bodies keeps a multi-part edit proportional to the changed part.
  The explicit map makes selection update deterministic instead of guessing by index.
- **Boundary**: the command/UI does not run OpenCASCADE, touch the document's source/projection/history from a worker
  or rewrite `models::Model`; the backend operation lives in `brep` and the only worker-visible document data is the
  immutable request plus the synchronized derived cache. Only the completed, revision-checked result is installed;
  cancellation leaves the old revision intact (`brep-source.md` 2.5, `appfw-command-manager.md` 2.9).

### 2.4 Selection is a domain-addressed view state over stable source identity (G1, G4, G11, G14)

- **What**: the view owns one `BrepSelection` with a small, explicit vocabulary:
  - **Selection domain** (`SelectionDomain`): `Occurrence`, `Body`, `Vertex`, `Edge`, `Face`, `Shell`. `Occurrence`
    is the product placement domain (its option label is `Part`); `Body` selects a `brep::PlacedBody`
    (`occurrence`, `PartId`, `BodyId`); the element domains mirror source `ElementKind`. The current display table
    addresses `Face` and `Edge`; vertex/shell domains already exist in the state machine for source-parity and future
    display paths. `BrepRenderView` derives the `SelectionDomains` ability (`appfw-selection.md` 2.10-2.11) with one
    ordered option table `part`/`face`/`edge`/`body` (labels `Part`, `Face`, `Edge`, `Body` and product picker icons
    from `:/brepstudio/icons/select_*.svg`; internal `Vertex`/`Shell` stay unoffered and report an empty active id
    when active), and its typed state uses `activeDomain()` /
    `setActiveDomain(SelectionDomain)`. The view's `1`-`4` shortcuts read that same table. The view also derives
    `SelectionSummary`: the active domain's translated selection summary (single occurrence name, or a short
    count-and-noun form such as `3 faces` / `3面` from a singular/plural `%1` translation template with no total,
    empty when nothing selected) is computed in the view and shown in the shared `app_shell` left-side selection
    summary readout; the icon-only mode button that opens a popup list of the offered options is a separate
    right-side action item from the same presenter. The structure panel keeps only the tree, visibility and
    row-selection mirror with no mode/selection readout, and both status items follow the current view across
    document open/switch/close (the selection state and typed APIs remain product-owned).
  - **Selection mode** (`SelectionMode`, framework `appfw::SelectionMode`): `Replace`, `Add`, `Remove`, `Toggle`.
    Every mutation takes one explicit mode and returns `appfw::SelectionChange<SelectionDomain, 6>` with exact
    active-domain and per-domain content bits describing what actually changed. The shared
    `appfw::SelectionDomainState` owns the group transition rule: `Occurrence`, `Body` and the four element domains
    are three exclusive groups, with the element domains retaining each other, and `Remove` is a pure deletion that
    never switches the active domain or clears another group (`appfw-selection.md` 2.3-2.4). View clicks/panels map
    modifiers through the one framework
    `selectionModeFor()` helper: plain click = `Replace`, `Shift` = `Add`, `Ctrl` = `Toggle`, `Ctrl+Shift` =
    `Remove`. A plain click on empty space clears the active domain only; modified empty clicks are no-ops. Structure
    panel clicks share the mode mapping and `Shift` extends an occurrence range from the last plain-click anchor
    (`Ctrl+Shift` removes the range).
  - **Selection sets**: the occurrence set is `appfw::SelectionSet<OccurrencePath>` and the body set is
    `appfw::SelectionSet<PlacedBody>` (both sorted unique, deterministic batch assign/apply); each element domain has
    its own element address set addressed by `brep::ElementAddress { owner: PlacedBody { occurrence, part, body },
    ElementKind, ElementId }`. `BrepDisplayMap.hpp` imports the source-owned `ElementKind`, `PlacedBody` and
    `ElementAddress` names directly (`brep-source.md` 2.4, `C11`) instead of defining product-local structs or
    prefixed aliases; element storage groups by placed-body owner and keeps sorted `ElementId`s per kind, so counts
    are O(1), enumeration is deterministic (owner order, then ascending id), repeated placed-body context is stored
    once, and no selection operation uses an ordinal or display node index as identity. `BrepDisplayMap` stores the
    resolved `PlacedBody` once per placement (`BrepDisplayPlacement::owner`), while each `BrepDisplayRange` stores
    only `ElementId`, `first_ordinal` and `count`. `BrepDisplayMap` stores one shared range table per `(body entry,
    kind)`; the range tables are materialized lazily on the first query for a `(body, kind)` and indexed by model
    node, so repeated occurrences of one part reuse the same table, and `placementsOf()`/`anyPlacement()` resolve the
    occurrence node plus the body's `ElementSpan` and filter that node's placements. Visibility checks stay
    allocation-free, display-map build is O(placements + entries) without scanning untouched bodies' faces and edges,
    and table memory is O(elements of queried bodies) rather than O(occurrences x elements). `BrepScene` retains the
    node tree and `Geometry` leaves for placements whose model node structure and source `(mesh, material)` entry are
    unchanged across a content revision, converting only changed entries and relinking affected groups; a structural
    change falls back to a full build. Select-all gathers and sorts each owner's elements once instead
    of inserting one by one into a sorted vector; element counts and `forEachSelectedElement(owner, kind, ...)`
    expose per-owner selection to the highlight planner. Large consumers iterate selections through
    `forEachSelectedElement()`/`forEachSelectedOwner()` (placed body reference + element id) rather than
    materialising every `ElementAddress`; `selectedElements(kind)` remains the value-returning convenience for
    smaller callers.
  - **Domain exclusivity**: `Occurrence`, `Body` and the element domains are mutually exclusive groups through the
    framework group layout. Selecting an occurrence or body with `Replace`/`Add`/`Toggle` clears the other groups and
    makes that domain active; selecting an element the same way clears occurrence and body selection and makes its
    kind's domain active. Switching between two element domains keeps both element sets; switching to another group
    clears it. `clearAll()`/Escape clears every set and keeps the active domain.
  - **Picking and visibility**: a click resolves through `BrepDisplayMap` (`resolve(geometry, primitive, ordinal)`)
    to a source address, or an occurrence/body hit resolves through `AssemblyNodeRecord::path` and the placement
    owner. Only visible projected occurrences/bodies/elements are selectable; hidden or untessellated hits behave as
    empty space. Hiding an occurrence (including an ancestor) prunes selected occurrences, bodies and elements whose
    placements are all hidden; `Ctrl+A` selects every visible item of the active domain (visible part-instance
    occurrences, visible placed bodies or visible face/edge elements).
  - **Edit/reload reconciliation**: after a linear edit the view applies
    `BrepDocument::lastElementTransition()`'s `ElementMap` to every selected owner of the edited
    `PartId`/`BodyId` (so both occurrence paths of a shared definition follow old->new ids), drops deleted ids and
    keeps untouched bodies' ids; alive checks use the new display map index. Body selection keeps its stable owner
    context across the edit and is pruned when no visible placement remains. Undo/redo/reload reconcile by source
    identity alone. Selection never enters the document, source snapshot or `models::Model`.
- **Why**: `G1`, `G4`, `G14` - selection is view state with stable source identity across revisions; domain and mode
  are first-class facts, shared as framework mechanics (`appfw-selection.md`) rather than product booleans or a
  misleading pick-kind enum. `G11` - explicit modes, deterministic sets, multi-occurrence sets and source-id reconciliation let a user inspect or edit a shared
  definition without silent drift while two placements remain independently selectable/hideable. `G10` - grouping by
  owner context, O(1) counts, sorted enumeration and an address-indexed display map keep large selections affordable
  and avoid per-element source-ordinal scans.
- **Boundary**: no selection state enters graphics or models; `appfw::Selection.hpp` owns only domain-agnostic
  mechanics (mode, layout/state, sets, change delta). `ElementKind` is the shared source vocabulary;
  `SelectionDomain` adds the product occurrence domain, never a second source element enum; the typed view API and
  ownership/display map stay product code. Commands consume only the element kind they declare (`delete_face` reads selected faces
  regardless of the active filter; `frame_selection` frames the union of visible bounds under selected occurrences,
  selected placed bodies' occurrences and occurrences containing selected elements); no command interprets an
  arbitrary mixed selection. Highlight applies the
  product material-switch/overlay policy to every selected occurrence/element placement, never per-element overlay
  storms. View selection changes emit one `selectionChanged` signal after the state mutation. 3D box/window selection
  and hover preselection remain future view capabilities; the headless selection vocabulary is their seam.

### 2.5 Reuse the generic display, not MeshStudio's private plugin (G2, G5, G8, G12)

- **What**: the generic layers remain the only shared display path: `models::Model`, `brep::TopologyMap` /
  `AssemblyTopology`, `graphics::SceneBuild`/scene/picker/material roots. MeshStudio is mesh-only and no longer
  carries B-rep display or element-selection modules (`meshstudio.md` 2.21-2.22,
  `ADR-2026-12-27-meshstudio-is-mesh-only.md`); BrepStudio must not include MeshStudio plugin headers and has no
  second B-rep product viewer to converge with.
- **Why**: `G2`, `G5`, `G8` - product roots do not depend on each other, `graphics`/`models` stay free of B-rep and
  selection vocabulary, and no shared product B-rep viewer abstraction is invented without a second consumer. The
  generic pieces that are genuinely shared (topology map, chunked entries, lazy BVH, line picking, framework
  selection mechanics) already live in their owning modules.
- **Boundary**: reusable facts stay in the existing SDKs; BrepStudio's assembly-aware view modules (`BrepScene`,
  `BrepDisplayMap`, `BrepSelection`, `BrepHighlight`, `BrepPickTool`) are plugin-private product code over
  `occurrence path + PartId/BodyId + kind + ElementId` and per-body topology maps. MeshStudio's private modules cover
  only its mesh model (`MeshScene`, `MeshSelection`, `MeshHighlight`, `MeshPickTool`); no product-to-product
  include or shared B-rep viewer module exists.

### 2.6 Commands are the vocabulary; surfaces bind names (G4, G12)

- **What**: the planned first-round command surface is small and stated by name:

  | Command | Kind | Meaning |
  | --- | --- | --- |
  | `delete_face` | edit | implemented: delete selected faces of one stable `PartId`/`BodyId` definition on a worker with progress/cancel; needs a face selection and a view |
  | `undo_edit` / `redo_edit` | document | implemented: restore the previous/next source+projection snapshot |
  | `frame_selection` | view | implemented: frame the union of visible bounds under selected occurrences, selected placed bodies and element owners |
  | `reload_document` | document | implemented: reread the recorded source on a worker, replacing source and display only on success |
  | `export_mesh` | export | implemented: derive a mesh model from the current display projection for `all`/`visible`/`selected` scope and `single`/`per_part` materials and write it through `meshio`; selected occurrences, placed bodies and faces are additive; edge-only selection is refused; never mutates the document |
  | `modify_face` | edit | implemented: offset one selected planar face along its outward normal by the declared required `distance` number (positive adds material, negative recesses it); runs on a worker with progress/cancel and the same atomic install path |

  `convert` is not a session command: it is a standalone `brepstudio-cli` product action (F8) taking explicit input,
  output and configuration, orchestrating the kit's read-and-export behavior without a document, plugin host or GUI; it
  is not registered in `CommandManager`; session commands run only in the REPL.

  Open/save/close are the shell's document flow and registered formats, not product-owned duplicate commands. The
  Edit ribbon tab binds these names and the structure panel shows the expanded assembly/occurrence/body rows with
  occurrence-path visibility and row-selection mirror only; the view's selection mode/state lives in the status
  bar, and the panel selects rows/ranges through the view and never mutates the document directly. The body rows are non-checkable leaves under each part occurrence
  (visibility belongs to the occurrence path) and a body-row click selects that placed body (`occurrence`, `PartId`,
  `BodyId`), so a multi-body part can export one body. The product contributes an Export Backstage page bound to
  `export_mesh`; the shell's Open page stays built from the `brep` type's readable formats. `brepstudio-cli` exposes
  `convert` as an explicit product action (F8) and reaches the session commands only through the REPL; no
  command name is treated as an action. `modify_face`'s `distance` parameter is a declared command parameter; its
  generated form/dialog comes from the declaration, not from a per-command widget. Arbitrary `replace_face` is not a
  current command; it returns through backlog `BS8` when a replacement input exists.
- **Why**: `G4`, `G12` - a command name is the one identity shared by GUI button, console/script and history; a panel
  that writes state directly creates a second path around the document's atomic install. Command declarations keep
  parameters and requirements in one place and let the console front end exist without a second grammar.
- **Boundary**: a panel reads the document/view and sends a command or view selection; it keeps no document copy.
  A live field (if later added for a parameter) writes through the same document/kit verb, never a second source
  mutation. UI text/resources/translations use product-owned ids/prefixes (`apps-product-template.md` 2.11).

### 2.7 Shared definitions and instances have explicit edit semantics (G1, G4, G11)

- **What**: a part-instance occurrence references a shared `Part` by stable id, and an assembly occurrence references
  a shared `AssemblyDefinition` by stable id. An edit launched on a selected face changes that part definition (every
  occurrence path that reaches it updates); a
  per-occurrence exception requires an explicit "make unique" operation creating a new part definition for one
  occurrence (`BS3`), never an implicit clone. Assembly occurrences hold names/transforms and no geometry; body rows
  are the geometry leaves beneath a part occurrence. Display projection expands shared assembly definitions into
  occurrence paths, shares part entries and topology maps across occurrences, and keeps visibility per occurrence
  path.
- **Why**: `G1`, `G11` - sharing definitions is what makes assembly data small and instances consistent; silently
  copying a part on every edit destroys sharing and surprises other instances. Naming the rule in the command/panel
  removes ambiguity about which nodes changed.
- **Boundary**: first-round editing targets definitions; per-instance overrides are backlog (`BS3`). Assembly
  hierarchy is never flattened into one shape or encoded in `TopoDS_Compound` ranges (`brep-source.md` 2.8).

### 2.8 Kit, plugin and library boundaries (G2, G5, G12, G13)

- **What**: `brepstudio::Kit` (headless product library, no `vn::Appfw`/`vn::Graphics`, installed as the product's
  package with its ABI constant, currently 4u) holds the product-level operations: `readBrepFile()` (file -> source +
  paired projection), `deleteFacesInAssembly()`/`offsetFaceInAssembly()` (`Editing.hpp`: immutable body edits by
  stable `PartId`/`BodyId`/`ElementId` -> new assembly snapshot + paired projection + `ElementMap`, using a
  caller-owned bounded `TessellationCache` and accepting a `ProgressRange`), `buildMeshExportModel()`/`exportMesh()`
  (`Export.hpp`) and `convertBrepFile()`/`resolveMeshFormat()` (`Operations.hpp`: headless one-shot B-rep file ->
  derived mesh file).
  Algorithms and backend operations stay in `brep`/`brepio`; the plugin holds `BrepDocument`, view, panels, session
  commands, format registration and resource/translation wiring. The CLI action table (`src/apps/brepstudio/cli/CliActions.cpp`)
  is product-front-end code that calls the kit directly; it is not a command registration and loads no plugin or GUI.
  `BrepDocument` remains plugin-private like MeshStudio's `MeshDocument`.
- **Why**: `G2`, `G5` - the kit is linkable by suites without Qt or a window; the plugin is the registration image
  and cannot be linked by tests; `brep` owns B-rep algorithms and OCCT linkage PRIVATE, so the product's public
  surface never leaks OCCT (`brep-source.md` 2.9). `G12`, `G13` - product edits and B-rep operations have different
  owners and names.
- **Boundary**: no framework module, no B-rep source type defined in the product kit, and no direct OCCT header in
  product headers. The kit's result types carry reason strings/status values, matching MeshStudio/RobotStudio edit
  conventions, without inventing a second error taxonomy.

### 2.9 Saving and reload state truthfully what the formats store (G4, G6, G11)

- **What**: the `brep` document type registers readable `step`/`iges`/`brep` formats plus a writable `step` format.
  `step`'s write half receives the type's content payload (`BrepDocumentPayload` from `brepDocumentPayload()`),
  validates the source snapshot through `brepio::BrepExporter::exportAssembly()` (shared definitions/parts, names,
  occurrence names/transforms, body shapes; `brep-source.md` 2.11) and writes to a file source; `iges` and `brep`
  stay readable-only because their single-shape writer cannot carry the edited product graph. The shell's Save page /
  `save_document` and save-as use the format registry: `DocumentManager::save()` writes in place when the recorded
  format is writable and the source is valid, `saveAs()` writes through a chosen writable format and records the new
  source/format only on success. `BrepDocument` overrides `markSaved()` to advance its clean baseline to the current
  source+projection snapshot before clearing dirty, so undo/redo report dirty relative to what was actually written;
  a failed save changes neither content, baseline nor dirty flag.
- **What (reload/export)**: `reload_document` resolves the recorded format, reads on a worker and calls
  `BrepDocument::adoptSource()`, which replaces source + projection, makes that snapshot the new baseline, clears
  undo/redo and announces one change while keeping document/view identity; a failed read leaves everything untouched.
  `export_mesh` is the explicit derived mesh export: it derives a generic `models::Model` through
  `models::ModelSubset` (all/visible/selected occurrences, placed bodies and faces) and writes it through
  `meshio::MeshExporter`; it never installs the derived model, changes the source or clears dirty state, and states
  its loss of B-rep structure. `MeshExportMaterialMode::Single` (the default) leaves the projection's material-less
  entries unchanged so one writer-default material covers the file; `PerPart` assigns each exported part-occurrence
  node one derived `ColorMaterial` shared by all of its face entries, with a deterministic unique name
  (`part_<ordinal>[_<sanitized node name>]`) and a palette color. For a flat format such as OBJ that makes one
  `usemtl`/`newmtl` group per part while shared part definitions still share the mesh data; it is a flat grouping
  label and adds no hierarchy or transform. `brepstudio-cli convert` is the same derived mesh artifact for a file
  with no document open: it reads through `readBrepFile()` and writes through `exportMesh()` in the resolved format,
  with the same `--materials single|per_part` choice.
- **What (close/quit)**: `BrepDocument` inherits the base `Document::canClose()` rule (`!isDirty()`), so a dirty
  document is refused a silent close. The GUI plugin installs the application close question and window quit gate
  through the shared product-session policy (`vn::apps::CloseQuestion` in `ProductSession`) with BrepStudio's own
  wording: save (in place or through a save-as picker), discard or cancel; an unattended host cancels and never
  discards content. The quit gate checks busy commands first, asks every dirty document once, and re-checks busy work
  after a modal; unload clears both the manager callback and the window gate.
- **Why**: `G4`, `G6` - a save that silently drops assembly hierarchy, names or edits is worse than no save; the
  format capability, dirty baseline and close question must state the same truth the file stores. `G11` - one
  install/reload/save rule keeps failure from corrupting the live document and gives undo/dirty one source of truth.
- **Boundary**: the `step` writer persists the source graph only; stable ids, body names and display/selection state
  are not file facts and a reload assigns fresh ids (`brep-source.md` `N17`). `iges`/`brep` originals save through a
  save-as to `step`, not through a fake writable format. `BrepExporter`'s existing single-shape contract stays
  unchanged; close/quit prompting is product-session support, not framework policy. The shared question policy takes
  product-owned wording (`CloseQuestionTexts`) so translation catalogs stay per product.

### 2.10 Merge/export is a derivative; the source stays assembly-structured (G1, G10, G13)

- **What**: the document never merges assembly parts to speed rendering or to "simplify" save; rendering uses shared
  chunk entries/instances (`brep-source.md` 2.5), and `mergeNodes`-style generic merges are not applied to a paired
  B-rep document because they drop face/edge identity (`brep-display.md` 2.9; `meshstudio-editing.md` 2.5).
  `export_mesh` builds a derived generic `models::Model` through `models::ModelSubset` from the current display model
  and leaves the document and topology sidecar untouched; selected faces become per-occurrence triangle subsets,
  selected bodies keep only their face entries, and selected occurrences keep their subtree. A geometric union of
  bodies is an explicit `brep` boolean edit (`../backlog/brep.md` item 1, `BS4`), not a display performance
  operation.
- **Why**: `G1`, `G13` - assembly structure and element identity are source facts; a display/export optimization must
  not rewrite them. `G10` - bounded chunk/instance draws are already the scale answer; flattening does not remove
  per-draw cost without breaking picking/identity.
- **Boundary**: export commands are separate from editing and state their loss of structure; no automatic backend or
  model-level merge enters the shared layers.

### 2.11 Display tessellation precision is a config-backed default and a per-open read parameter pinned on the document (G1, G4, G14)

- **What**: BrepStudio owns its display tessellation policy. It registers `brepstudio.display.deflection` and
  `brepstudio.display.angle` as product configuration items (product category/group, translated labels and
  descriptions, defaults from `brep::TessellationOptions` - 1.0 and 0.5 radians - ranges from the product precision
  constants `[1e-6, 1e6]` and `[1e-6, pi]`, steps; no restart requirement because the values are read when an open
  begins). One product field table (`displayPrecisionFields()`) owns each precision's config key, read-parameter
  name, label, description, default, inclusive range and settings step; the config items, the `step`/`iges`/`brep`
  read-parameter declaration (optional `Double` parameters `deflection` and `angle` with the same defaults, constraints
  and product labels), the config/default reader (`brepDisplayOptions(config)` / `brepReadDefaults()`) and the option
  conversion are all built from it. The `read_defaults` provider reads the two config keys on the application thread
  once per open and returns typed values; a stored value outside the valid domain falls back to the tessellation
  default (hand-edited configuration must not break opening). The format `read` consumes the canonical read values
  only - never the configuration - maps them to `TessellationOptions` with `edges = true`, and calls the existing
  `readBrepFormatPayload()`; the mechanism is `appfw-format-read-parameters.md`.
- **Payload and document**: `BrepDocumentPayload` carries the exact `TessellationOptions` used for its projection;
  `readBrepFormatPayload()` fills them from the read values and the opener passes them into `BrepDocument`, which
  already stores the options for `editRequest()`, edit re-projection and the revision cache key. The content
  payload callback copies them with the pair. `reload_document` resolves the document's stored options as read
  values through the same framework funnel and format read (no prompt; the supplied document values override any
  provider defaults so current config cannot change the reload); a successful reload keeps the options. Options are
  fixed for a document's lifetime, so undo/redo snapshots stay source+projection pairs; a future command that changes
  precision belongs in its own snapshot/undo design (non-goal here).
- **Interaction**: in an interactive host, `open_document` asks the generated `CommandParameterDialog` after the file
  and format are resolved, pre-filled from the current config values; accepting applies the values to this open only
  and does not write config; cancelling cancels the open. Interactive Recent rows and launched files go through the
  same command path, while non-interactive hosts, programmatic `openFormat()` and reload use the defaults without a
  prompt. `brepstudio-cli convert` is not a document open and keeps its current default options. This follows the
  common neutral-format import pattern: choose the file, confirm the format's pre-filled options, then read
  (`appfw-format-read-parameters.md` 2.7).
- **Why**: `G1` the framework owns the generic read-parameter mechanism while BrepStudio owns every name, default
  and constraint; `G4` the values in the dialog are the values the read receives and the accepted range is checked
  once; `G14` the config value is a default for the next open, while the chosen options describe the open document
  and live on its payload/document; `G3` open -> display -> edit/reload is one coherent precision state.
- **Boundary**: no `deflection`/`angle` field enters `open_document`'s declaration or a product-owned second open
  command; configuration seeds the prompt/next open only; the format read never consults `ConfigManager`; the
  document does not re-tessellate when config changes mid-session.

### 2.12 A closed panel keeps a place on the View page (G1, G7, G12)

- **What**: `installBrepStudioRibbon()` adds the product's View page (`brepstudio.tab.view`, title `View`, role `View`)
  after the Edit tab (`brepstudio.tab.brep`) and places one `Document` group on it whose `DockPanelToggles` offer the
  docked Information and Structure panels (`DockPanelToggles`, `appfw-dock-panels.md` 2.6). Each panel states its own
  picture through `DockPanel::setIcon()` using the two paths in `BrepPanelIcons.hpp`; the plugin keeps the returned
  toggle owner (`BrepStudioPlugin::panel_toggles_`) for the window's lifetime. A page whose panels all failed to dock
  is not added, and a host without a ribbon bar installs nothing.
- **Why**: `appfw-dock-panels.md` 2.3 makes closing a panel hide it instead of destroying it, so the window owes the
  user the way back; the product's editing tab is the subject of edits, not the window's arrangement, and the shell's
  `vine.tab.render` page is the render pipeline rather than product docks. One toggle group is enough because both
  panels show the current document (`G12`); the panel's own toggle rule and the toggle's subscription to
  `onScreenChanged` keep the check state truthful after the panel's X button.
- **Boundary**: the group, its buttons and their labels stay the product's surface; `DockPanelToggles` only wires them
  and owns the subscriptions; the plugin owns the toggle object and must not outlive its panels or buttons. The panels
  keep their existing start state (docked and on screen at launch), unlike RobotStudio's start-hidden panels.

### 2.13 Display mode is temporary per-view scene visibility mirrored by a status-bar switcher (G1, G4, G8, G13, G14)

- **What**: `BrepRenderView` owns one temporary `BrepDisplayMode` with three values: `Edge` (edges only), `Face`
  (faces only, offered as `TopoDS_Face`) and `EdgeAndFace` (the default). `BrepDisplayMode.hpp` holds only the typed
  enum, its default and `brepDisplayKinds()` (the face/edge visibility meaning of each mode; no appfw UI text or
  resources); `BrepDisplayStatusPresenter` owns the one ordered menu table for the status action (ids
  `edge`/`face`/`edge_face`, translated labels and product icons). `BrepScene` keeps the built face and edge roots
  separately; `build(assembly, display, mode)` takes the view's mode and `setDisplayMode()` applies
  `brepDisplayKinds()` to those roots (`Edge` hides the face root, `Face` hides the edge root, `EdgeAndFace` shows
  both), so no tessellation, document edit, model rebuild, undo entry, dirty flag or revision change is involved. The
  renderer and picker already read the scene visibility gate, so hidden-kind placements are not drawn or picked, and
  `BrepScene::hasVisibleNode()`/`visibleBounds()` respect the visible roots and hidden node paths;
  `BrepRenderView::setDisplayMode()` also runs the existing selection-visibility pruning (selections whose placements
  are hidden or gone are dropped like hidden-occurrence selections, while occurrence/body/element selections with a
  remaining visible placement stay) and refreshes highlight, then fires `displayModeChanged` once per actual change.
  `buildScene()` re-applies the view's mode after every edit/undo/redo/reload. The product plugin
  owns `BrepDisplayStatusPresenter`: it registers one right-side `StatusBarItem`
  `brepstudio.statusbar.display_mode` (role `Document`, title `Display mode`, provider `brepstudio`, overflow
  priority `kOverflowPriorityAction`) placed after `app_shell.statusbar.selection_mode`, with an icon-only
  `QToolButton` popup menu modeled on the selection-mode button (option icon, translated label, check mark on the
  active mode). It follows `CentralDocumentHost::currentViewChanged`, reads `currentView()` once at construction,
  hides the registered item for no current view or a non-`BrepRenderView`, repopulates and mirrors the bound view's
  mode immediately on every document switch, calls `BrepRenderView::setDisplayMode()` on a menu pick, and is withdrawn
  with `removeItems("brepstudio")` before the plugin releases it on unload.
- **Why**: `G1`, `G14` - display presentation is per-document view state like selection, visibility and camera; a
  display switch is temporary and must not dirty or save the document. `G4` - one option table and one status item
  identity keep menu order, labels, icons, active mirror and default aligned; switching the current document reads the
  new view instead of keeping a global mode. `G2`, `G8`, `G13` - the mode and its status control stay in the
  BrepStudio plugin over the generic scene's existing visibility gate; no framework display-mode ability, config key
  or model field is invented for one product consumer.
- **Boundary**: the document/source/model/payload and format save carry no display-mode field; the mode is not written
  to configuration, does not change the active selection domain and creates no geometry or overlays. It is per-view:
  switching away and back keeps an open view's own mode, and a new document's view starts at `EdgeAndFace`. Selection
  pruning is one-way like hidden occurrences (showing a hidden kind again does not restore dropped selections). The
  presenter owns its status item and content wrapper, caches no mode, borrows the window/host/view and guards the
  native status bar with `QPointer<QWidget>` for window-first teardown.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Product skeleton and tests seams | product root, kit, plugin, GUI and console boot, package/ABI, build registration | in place |
| F2 | `brep` document | `BrepDocument` owns source snapshot + paired projection + revision + undo/dirty | in place (source/projection/counts/undo/redo/baseline dirty/reload adoption/save baseline advancement/close refusal) |
| F3 | Assembly open and structure panel | XCAF STEP/single-format open, definition/occurrence graph, expanded assembly/part/body tree, occurrence-path visibility/selection mirror | in place (formats, shared-subassembly graph, hierarchy tree with body leaves, occurrence visibility, row-selection mirror) |
| F4 | 3D view and selection | generic scene view over `TessellatedAssembly`, occurrence/body/face/edge selection domains, explicit modes, status-bar summary, highlight | in place (split face/edge scenes, Replace/Add/Remove/Toggle, multi-occurrence + body + range + Ctrl+A/Escape, occurrence-path source-address selection, address-indexed display map, highlight, hidden/ancestor pruning) |
| F5 | Delete face edit and undo | `delete_face` command, `brep::deleteFaces` edit by stable ids, worker compute + main-thread commit, progress/cancel, atomic install, element-map selection remap, undo | in place (`delete_face`, `undo_edit`, `redo_edit`, cache reuse, selection retarget by occurrence path/ids, shared-definition propagation) |
| F6 | Modify face edit | `modify_face` (planar normal offset with required `distance`) on the same edit/map/revision/worker contract; arbitrary replace-face is backlog `BS8` | in place |
| F7 | Reload and truthful save/export | reload source on success; STEP source save/save-as; derived mesh export with all/visible/selected scope and single/per-part materials; dirty close/quit question | in place (reload, writable `step` format/save baseline, `export_mesh`, close/quit question) |
| F8 | Console front end and standalone convert action | `brepstudio-cli` declares `convert <input> <output> [--format] [--encoding] [--materials]` as an explicit standalone product action (not a command); it reads a B-rep file and writes a derived mesh in the resolved format without a document/plugin/GUI host | in place |
| F9 | Display tessellation precision | product config items supply read defaults; `step`/`iges`/`brep` declare optional `deflection`/`angle` read parameters; interactive open prompts after file selection; chosen options travel in the payload/document and govern edits and reload | in place |
| F10 | View page and panel toggles | product View page (`brepstudio.tab.view`) after Edit carries a `Document` group with one checked toggle per dock panel (Information, Structure); closing hides a panel and its toggle restores it with the panel's icon | in place |
| F11 | Display-mode status switcher | per-view Edge/TopoDS_Face/Edge+Face visibility over the built face/edge scene roots plus a right-side status-bar icon button following the current B-rep view and syncing across document switches; temporary, not saved | in place |

### 3.2 F1 Product skeleton and test seams

- **Behaviour**: `brepstudio` product root builds one GUI `BrepStudio`, one console `brepstudio-cli`, one
  `brepstudio::Kit` library into the product package and one content plugin `brepstudio`; a headless kit suite, a
  GUI shell test seam and the CLI process tests are available without a display where the framework supports them.
  Resources and translations use `brepstudio` prefix/context. The GUI front end compiles the application mark: a
  transparent cube filling the 256 canvas edge to edge with flat planar faces in three brighter blue tonal steps
  (light `#A8D5FF`, medium `#5AA3FF`, deep `#1C55B8`), its edges and corners rounded through rounded-corner face
  paths over an opaque low-contrast bevel border (`#7FBAFF`) so abutting faces leave no transparent raster seam and
  keeping the cube
  legible down to 16 px — no tile background, gradients or stroke lines
  (`gui/res/brepstudio.svg`, one theme-neutral mark used by the window/taskbar/executable icon and the in-app
  surfaces with no dark colourway, multi-size `brepstudio.ico` generated with `tools/vnicon` and embedded through
  `gui/res/app.rc`, Qt resources in `gui/res/app.qrc` under `/app`); `ProductIdentity` declares it and the plugin
  embeds the same artwork through `vn_product_mark_header()`, so the window icon, startup frame, about page and
  plugin metadata share one identity (`apps-product-template.md` 2.2).
- **Constraints** (C1, C5, C8): template composition, plugin-private document, no framework change, OCCT private.
- **Requirements** (R1, R6): product id/manifest/plugin domain one spelling; no second framework/command system;
  kit has no Appfw/Graphics link.
- **Acceptance** (T1): `brepstudio_product_layout` CTest, `tests/test_brepstudio` kit suite and the
  `brepstudio_cli_*` CTest cases; the kit links no Appfw/Graphics and the product builds two front ends, one library
  and one plugin.
- **Caveats** (N1): a target named `brepstudio` clashes with executable basename (template 2.10); use prefixed target
  names.

### 3.3 F2 `brep` document

- **Behaviour**: `BrepDocument` registers type id `brep`, holds a `Assembly` snapshot and its paired
  `TessellatedAssembly` projection under one revision, a document-owned `TessellationCache`, undo/redo paired
  snapshots, clean-baseline dirty state and `DocumentSource`; commit installs both halves atomically and fires one
  change; failed load/edit leaves current state, history and revision untouched. `markSaved()` advances the clean
  baseline to the current snapshot after a successful save, so undo/redo dirty state follows the saved revision.
  `lastElementTransition()` carries the stable `PartId`/`BodyId` and explicit element map of the most recent linear
  edit for view selection retarget. A dirty document refuses silent close through the base `canClose()` rule; the
  product close question handles save/discard/cancel (2.9).
- **Constraints** (C1, C2, C3, C4): source/projection pairing, atomic install, source stays in `brep`, no B-rep
  fields on `models::Model`.
- **Requirements** (R2, R4, R5): single revision for source+projection; success/failure reason; undo restores source
  and derived state coherently.
- **Acceptance** (T2): `BrepStudioTest.DocumentDeleteFaceUndoRedoAndRefusalsKeepStateCoherent`,
  `BrepStudioTest.EditingASharedDefinitionUpdatesBothInstancesAndRemapsSelection`,
  `BrepStudioTest.ReloadDocumentReplacesContentOrLeavesItUnchanged`,
  `BrepStudioTest.StepFormatIsWritableAndSaveAdvancesTheCleanBaseline`,
  `BrepStudioTest.DirtyBrepDocumentRefusesSilentCloseAndQuitQuestionDecides` (plus
  `BrepStudioKitTest.ReadBrepFileReturnsSourceAndProjectedHierarchy` for paired projection).
- **Caveats** (N2): display projection is derived; never edit it as source. Cache invalidation follows revision.

### 3.4 F3 Assembly open and structure panel

- **Behaviour**: open a STEP assembly via XCAF product reader or IGES/BREP via synthetic product tree; shared
  subassembly and part definitions stay shared in the source graph while the panel shows the expanded occurrence-path
  tree with assembly/part/body rows and names (display fallback only for empty names); row selection drives
  occurrence-path view selection and the view's selection mirrors back into row selection only (it does not expand or
  collapse the tree, and the pane's extent stays dock-layout state: `appfw-dock-panels.md` 2.10); per-occurrence
  visibility toggles view/projection placement visibility without editing source. Every host current-view
  announcement releases the old view selection connection and rebinds the selection/visibility mirror to the current
  view. The name column takes the remaining tree width while the Type column sizes to its content (the last section
  is not stretched, so the short kind labels never absorb half the panel).
- **Constraints** (C1, C6): hierarchy from source product tree; no flattening; names optional; panel owns no document
  copy.
- **Requirements** (R1, R7): open preserves the definition/occurrence graph, transforms and shared subassembly/part
  definitions; stale views refresh on current document, host view announcements and view selection changes; empty
  names still selectable.
- **Acceptance** (T3): `BrepStudioKitTest.ReadBrepFileReturnsSourceAndProjectedHierarchy` covers the shared-part
  STEP hierarchy and paired projection; `BrepStudioTest.StructurePanelShowsTreeSelectionAndHidesElements`
  covers tree rows including body leaves, kinds, visibility, row selection mirror and the view's selection summary;
  `BrepStudioTest.SharedSubassemblyOccurrencesKeepDistinctSelectionAndVisibilityPaths` covers expanded occurrence
  paths through a shared subassembly definition; `BrepStudioTest.StructurePanelTypeColumnFitsItsContent` covers the
  compact Type column; `BrepStudioTest.StructurePanelSelectionSyncDoesNotResizeOrExpandItsDockPane` covers the
  selection mirror leaving expansion and dock extent unchanged.
- **Caveats** (N3): names are not unique ids; a compound is not an assembly.

### 3.5 F4 3D view and element selection

- **Behaviour**: one view draws `TessellatedAssembly`'s generic model with face chunks and edge overlay; left-drag
  navigation uses the shared `OrbitCameraManipulator` and pivots about the picked point under the cursor
  (`graphics-navigation.md` 2.11); face/edge picking uses generic picker + product display map; active selection domain
  switches via UI/keys 1/2/3/4
  (Occurrence/Face/Edge/Body; UI labels Occurrence as Part); clicks use explicit Replace/Add/Remove/Toggle modes
  mapped from modifiers (plain/Shift/Ctrl/Ctrl+Shift), empty clicks clear only on Replace, Ctrl+A selects every
  visible item of the active domain and Escape clears all selection while keeping the domain; multiple occurrences
  and placed bodies can be selected and structure-panel Shift ranges extend/remove occurrence selection; the view's
  `SelectionSummary` feeds the left status readout with a single name or a simple count-and-noun phrase (no total); highlight uses material switch for all-selected
  placements/selected occurrences (including an assembly occurrence's descendant placements) and selected bodies, and
  overlay for partial element selection; occurrence and body clicks resolve the nearest visible face or edge
  placement, so Edge mode and edge silhouettes stay pickable; hidden occurrences/ancestors and placements gate
  visibility, selection pruning and pickability; frame_selection frames the union of visible geometry bounds under
  selected occurrences, selected placed bodies and element owners, excluding hidden ancestor or descendant geometry.
- **Constraints** (C3, C7): selection view state only; no selection state in graphics/models (framework mechanics in `appfw`); no per-element draw
  storm; product-private view code under `BrepDisplayMap.hpp` / `BrepSelection.hpp` / `BrepScene.hpp` / `BrepScenePartition.hpp` / `BrepHighlight.hpp` (MeshStudio is mesh-only).
- **Requirements** (R3, R6): element resolution includes occurrence path + stable part/body ids; same definition
  under two occurrence paths (including through a shared subassembly) selects/hides independently; no clicks select
  hidden elements.
- **Acceptance** (T4): `BrepStudioTest.AClickPicksAFaceAndCtrlASelectsAllVisibleFacesWithHighlight`,
  `BrepStudioTest.EdgeSelectionUsesTheTransparentLineSceneAndChordsSwitchDomains`,
  `BrepStudioTest.OccurrenceAndBodyPickingUseTheVisibleEdgeSceneInEdgeMode`,
  `BrepStudioTest.AssemblyOccurrenceHighlightCoversDescendantPlacements`,
  `BrepStudioTest.EditingASharedDefinitionUpdatesBothInstancesAndRemapsSelection`,
  `BrepStudioTest.StructurePanelShowsTreeSelectionAndHidesElements`,
  `BrepStudioTest.SelectionModesAndModifiersApplyReplaceAddToggleRemove`,
  `BrepStudioTest.MultipleOccurrencesSelectIndependentlyAndPanelReflectsTheSet`,
  `BrepStudioTest.DisplayMapStoresOwnerPerPlacementAndStableElementPerRange`,
  `BrepStudioTest.DisplayMapSharesOneRangeTablePerBodyEntryAcrossOccurrences`,
  `BrepStudioTest.HighlightPlanMarksACompleteOwnerAllWithoutTouchingOtherOccurrences`,
  `BrepSelectionModelTest.OccurrenceSelectionAppliesModesAndClearsElementDomain`,
  `BrepSelectionModelTest.ElementSelectionModesRetainOtherKindsAndDomainRules`,
  `BrepSelectionModelTest.ElementStorageIsDeterministicAndRetargetsOnlyEditedBody`,
  `BrepSelectionModelTest.PerOwnerCountsAndVisitsReadTheSelectedStorage`,
  `BrepSelectionModelTest.BodySelectionIsExclusiveAndRemoveIsPure`,
  `BrepStudioTest.HiddenPlacementsAreNotPickableAndBecomePickableWhenShown`,
  `BrepStudioTest.SharedSubassemblyOccurrencesKeepDistinctSelectionAndVisibilityPaths` (occurrence-path addresses,
  explicit selection modes, multi-occurrence range/Ctrl+A, status summary, highlight, hidden pruning and picking refusal),
  `BrepStudioTest.LeftDragRotatesAboutThePickedPoint` (left-drag navigation pivots about the picked face point).
- **Caveats** (N4): selection survives rebuild only through element map; do not store raw ordinals across edits.

### 3.6 F5 Delete face edit and undo

- **Behaviour**: `delete_face` is a `LongRunning` command: it consumes selected face ids of the active stable
  `PartId`/`BodyId` body, hands a worker the immutable `EditRequest`, calls `brep::deleteFaces()` through
  `brepstudio::Kit` with the command's progress range, then resumes on the application thread to commit the validated
  new body/part/assembly snapshot and projection under the request's revision guard; cancellation returns
  `Cancelled` and leaves the old revision intact. It remaps selection by `ElementMap`, pushes undo entry, selects
  remaining kept faces, and announces one change; undo/redo restores snapshots/projection and selection mapping;
  refusal (stale/unknown id, backend/validation failure, would empty body) leaves document/view unchanged and reports
  reason.
- **Constraints** (C2, C4, C8): immutable source revision, explicit element map, shared definition semantics, no
  OCCT in command/UI.
- **Requirements** (R2, R4, R5, R8, R12): one atomic edit; open-shell results legal; unchanged bodies/parts shared;
  worker progress/cancel and revision-checked commit; undo/redo returns exactly prior source/projection.
- **Acceptance** (T5):
  `BrepStudioKitTest.DeleteFacesInAssemblyReplacesOneBodyAndReusesUnchangedProjection`,
  `BrepStudioKitTest.DeleteFacesInAssemblyRefusesInvalidTargetsWithoutMutatingInput`,
  `BrepStudioTest.DocumentDeleteFaceUndoRedoAndRefusalsKeepStateCoherent`,
  `BrepStudioTest.EditingASharedDefinitionUpdatesBothInstancesAndRemapsSelection`,
  `BrepStudioTest.DeleteFaceUndoRedoAndFrameCommandsDriveTheDocumentAndView` (kit edit/cache, refusal, undo/redo,
  selection retarget and command wiring; open-shell result is the body edit's legal result).
- **Caveats** (N5, N6): deleting a face can open the shell and rebuilds the body's wires/coedges/adjacency; editing a
  shared definition changes all instances.

### 3.7 F6 Modify face edit (planar normal offset)

- **Behaviour**: `modify_face` is a `LongRunning` command with one required declared `distance` number (finite and
  non-zero) and a one-selected-planar-face rule. It uses the same `BrepDocument::editRequest()`/`commitEdit()` worker
  pipeline, `ElementMap` remap, undo entry, selection retarget and one-change install as F5: `brep::offsetFace()`
  moves the selected face along its outward normal by the signed distance (positive grows material, negative removes
  it), unifies coplanar faces split by the backend, and rebuilds a new immutable body revision with complete
  incidence and all-kind map. `brepstudio::Kit::offsetFaceInAssembly()` performs the assembly transaction and paired
  projection with the document cache and progress range; a refusal/cancellation/stale revision leaves document and
  view unchanged. Arbitrary `replace_face` from a named surface/body is not part of this feature; it is backlog
  `BS8`.
- **Constraints** (C2, C4, C8, C9): same source/revision contract; one planar face and one finite signed distance;
  no second edit path; OCCT stays in `brep`.
- **Requirements** (R3, R4, R5, R8, R12): edited body valid or refusal; identity map complete; one worker-computed,
  revision-checked revision installed; cancellation preserves old state.
- **Acceptance** (T6): `BrepStudioKitTest.OffsetFaceInAssemblyReplacesOneBodyAndReusesUnchangedProjection`,
  `BrepStudioKitTest.OffsetFaceInAssemblyRefusesNonPlanarAndInvalidRequests`,
  `BrepStudioTest.DocumentModifyFaceUndoRedoAndCommandKeepStateCoherent`.
- **Caveats** (N6): the backend feature operation can split/create/rebuild faces and edges; mapping marks fresh ids
  and selection never guesses by ordinal; offset is planar normal only, not arbitrary surface replacement.

### 3.8 F7 Reload and truthful save/export

- **Behaviour**: `reload_document` rereads the recorded source, replaces source+projection on success, keeps
  document/view identity, clears stale selection according to source ids available after reload, and announces one
  change; a failed read leaves document untouched. The `brep` type's content payload is the source+display
  `BrepDocumentPayload`; its `step` format registers a writer over `BrepExporter::exportAssembly()` (shared
  definitions/parts, names, occurrences/transforms, bodies), while `iges`/`brep` declare no write callback. Shell
  save/save-as write through those registrations; a successful write calls `BrepDocument::markSaved()` (advancing the
  clean baseline and clearing dirty), while a failed write leaves source, format and dirty unchanged. `export_mesh`
  derives a mesh model from the current display projection for `all`/`visible`/`selected` scope and `single`/
  `per_part` materials and writes it through `meshio`; selected occurrences, placed bodies and faces are additive,
  edge-only selection is refused, and the document source/projection/revision/dirty state stay unchanged. Per-part
  mode gives every exported part-occurrence node one derived named/palette material shared by its face entries
  (`part_<ordinal>[_<sanitized node name>]`), so flat OBJ/MTL preserves which faces belong to which part without
  claiming hierarchy; the derived entries keep sharing each placement's source mesh pointer. Model node names stay
  UTF-8 from XCAF open through glTF/OBJ export, and the derived per-part material name keeps valid UTF-8 text while
  replacing unsafe ASCII bytes with `_`, so `外壳 α` gives `part_1_外壳_α` and `Cover甲` gives `part_2_Cover甲`.
  `BrepStudioKitTest.BrepOpenAndExportPreserveUtf8NamesAndSanitizePartMaterials` pins the STEP open,
  display-projection, glTF/OBJ export and material-name path with Unicode names and a Unicode output path.
- **Constraints** (C1, C5, C8): source truth vs saved bytes; only a writer that stores the edited structure is
  registered writable; failed operation no mutation; no product message in a framework catalog.
- **Requirements** (R4, R5, R9): reload atomic; dirty/save baseline and format capability truthful; export does not
  modify document; dirty close/quit can save, discard or cancel and never silently loses content.
- **Acceptance** (T7): `BrepStudioTest.ReloadDocumentReplacesContentOrLeavesItUnchanged` (successful reload clears
  dirty/history and replaces source/view; failed read leaves revision/content/dirty intact);
  `BrepStudioTest.StepFormatIsWritableAndSaveAdvancesTheCleanBaseline` (step write capability, save-as and in-place
  save, saved STEP reload, undo/redo dirty baseline and later in-place save);
  `BrepStudioTest.DirtyBrepDocumentRefusesSilentCloseAndQuitQuestionDecides` (dirty close refusal, quit ask/cancel/
  discard); `AssemblyLoadTest` writer round-trip/refusal cases (`brep-source.md` T10).
  `BrepStudioKitTest.BuildMeshExportModel*`, `BrepStudioKitTest.ExportMeshWritesSelectedOccurrenceToStl`,
  `BrepStudioKitTest.ExportMeshWritesPerPartMaterialsAsObjGroups`,
  `BrepStudioTest.ExportMeshCommandExportsSelectedOccurrenceBodyAndFace`, and `BrepStudioBackstageTest.*` cover the
  derived mesh export and its Backstage page.
- **Caveats** (N7): STEP save preserves the source graph but not in-memory ids/body names/display state; do not
  silently save a flattened result as round-trip.

### 3.9 F8 Console front end and standalone convert action

- **Behaviour**: `brepstudio-cli` is the product's console front end (`apps::runCliFrontEnd()` supplying the product
  crash hook to `appfw::runCliFrontEnd()`, `HostKind::Console`, no `Widgets`/`Render`). It declares `convert` in its own
  explicit CLI action table (`brepstudio::cli::cliActions()`, passed to `runCliFrontEnd`); `convert` is a standalone
  `CliProductAction`, not a `CommandManager` command. Its declared `CommandParameterSet` parameters are positional
  `input`/`output` files plus `--format`, `--encoding` and `--materials` choices; its declared outputs are `output` and
  `format`; its typed handler receives canonical `CommandArguments` and `context.progress.range()`. The framework
  parses/helps/renders and enforces the pre-host lifecycle; the handler reads the material mode into the kit options,
  validates kit-dependent format facts and orchestrates `brepstudio::Kit`: read a STEP/IGES/BREP file, resolve the
  output mesh format (`--format` overrides the output extension) and write the derived mesh. A format without a text
  variant refuses `--encoding text`, an output path naming no format without `--format` is refused, and
  unknown/duplicate/missing/out-of-domain arguments are caller errors (exit 2) that write nothing; a read/write
  refusal exits 1. `brepstudio-cli help`/`help convert`/`convert --help` expose generated action help; session
  commands remain in the plugin registry and are reachable only with the REPL on an open document; `exec` is no
  longer a CLI action.
- **Constraints** (C1, C5, C8): thin console leaf; explicit product action, no second command system; conversion is a
  derived mesh artifact, never a B-rep/STEP save.
- **Requirements** (R1, R6, R11): one product id/plugin root for both front ends; `convert` owns its explicit
  input/output/configuration validation; invalid encoding/format or material choice is refused before work and writes
  nothing.
- **Acceptance** (T10): `brepstudio_cli_version`, `brepstudio_cli_list_commands`, `brepstudio_cli_convert_usage`,
  `brepstudio_cli_convert`; `BrepStudioKitTest.ConvertBrepFile*`; `CliOptionsTest.*ProductAction*`.
- **Caveats** (N7): `convert` is lossy mesh export; STEP source save is the separate `brep` format/save flow.

### 3.10 F9 Display tessellation precision

- **Behaviour**: BrepStudio registers the display configuration items (`registerBrepDisplayConfig()`), derives the
  configured defaults through `brepDisplayOptions(config)` / `brepReadDefaults()`, round-trips stored options through
  `brepReadValues()` and converts canonical read values through `brepTessellationOptions()`; one
  `displayPrecisionFields()` table owns the key/name/label/description/default/range/step so settings and read
  parameters cannot drift. `step`/`iges`/`brep` declare `deflection`/`angle` read parameters, their `read` maps
  canonical values to `TessellationOptions` (`edges = true`) and stores them in `BrepDocumentPayload`. The opener
  passes the payload options into `BrepDocument`; edit re-projection and `reload_document` use those stored options
  (reload without prompt and independent of current configuration).
  Interactive `open_document` shows the generated two-field parameter dialog after file selection, pre-filled from
  current configuration; accept applies to this open only, cancel opens nothing. Non-interactive/programmatic opens
  use the configured defaults through the same framework resolution. The framework mechanism is
  `appfw-format-read-parameters.md`; no product-specific dialog or open command is added.
- **Constraints** (C1, C5, C8, C10): product vocabulary and config keys stay in BrepStudio; no framework/shell
  product parameters; read parameters remain the framework's mechanism; document options stay immutable for the
  document lifetime.
- **Requirements** (R1, R4, R5, R9, R13): config defaults are read at open preparation, invalid stored values fall
  back to tessellation defaults, dialog values equal read values, payload/document carry chosen options through
  edit/reload, cancel/refusal leaves document state unchanged.
- **Acceptance** (T12):
  `BrepStudioTest.DisplayPrecisionConfigFeedsReadParametersAndDocumentOptions`,
  `BrepStudioTest.ConfigDefaultsReachPreparedReadParametersAndReloadKeepsDocumentOptions`,
  `OpenDocumentTest.ReadParametersArePromptedAfterFileSelectionAndCancelledCleanly` (generated dialog prefill and
  cancel behavior through the shared mechanism).
- **Caveats** (N10, N11): precision options are fixed per document; changing them requires a future explicit
  re-tessellation/undo design. The angle is in radians consistently in config, dialog, declaration and read values.

### 3.11 F10 View page and panel toggles

- **Behaviour**: `installBrepStudioRibbon()` builds the Edit tab as before and adds `brepstudio.tab.view` (`View`,
  role `View`) after `brepstudio.tab.brep`. The View page carries one `Document` group built with
  `DockPanelToggles`, offering the docked Information and Structure panels in install order; a toggle is checked while
  its panel is on screen, a click calls `DockPanel::toggleOnScreen()`, and the panel's `onScreenChanged` updates the
  check state when the panel closes itself. The plugin sets each panel's icon from `BrepPanelIcons.hpp`, keeps the
  returned toggle owner, and adds no View page when no panel was docked.
- **Constraints**: `C11`.
- **Requirements**: `R14`.
- **Acceptance**: `T13`.
- **Caveats**: `N12`.

### 3.12 F11 Display-mode status switcher

- **Behaviour**: each `BrepRenderView` starts in `EdgeAndFace` and exposes `displayMode()` /
  `setDisplayMode(BrepDisplayMode)` / `displayModeChanged`. `Edge` hides faces and shows edges, `Face` (`TopoDS_Face`)
  shows faces and hides edges, and `EdgeAndFace` shows both by toggling the already-built face/edge scene roots; the
  display map, meshes and document are untouched. Hidden-kind placements become unpickable and selections with no
  remaining visible placement are pruned on the switch; occurrence/body selections with visible placements stay.
  Content edits, undo/redo and reload rebuild the scene and re-apply the current view mode. `BrepDisplayStatusPresenter` registers the right-side
  status action `brepstudio.statusbar.display_mode` (role `Document`, title `Display mode`, provider `brepstudio`,
  overflow priority action) after the shell's selection-mode action; its icon-only popup button offers `Edge`,
  `TopoDS_Face` and `Edge + Face` with icons and a check mark on the current mode. The presenter follows
  `CentralDocumentHost`: it binds only a `BrepRenderView`, reads the initial current view once, hides for non-B-rep or
  no view, rebinds and mirrors the new view on document switches, and forwards picks to `setDisplayMode()`. The mode is
  temporary per-view state: no config key, payload/STEP field, dirty/undo change or global remembered preference.
- **Constraints** (`C3`, `C12`): presentation-only view state; no framework/model/source change; one product option
  table and provider-owned status item.
- **Requirements** (`R15`): default `EdgeAndFace`, visibility/picking/selection consistency, document-switch mirror,
  temporary non-persisted state.
- **Acceptance** (`T14`): `BrepStudioTest.DisplayModeGatesRenderedKindPickingAndSelection`,
  `BrepStudioTest.DisplayModePrunesOccurrenceWhenNoShownGeometryRemains`,
  `BrepDisplayStatusPresenterTest.FollowsCurrentViewAndSyncsAcrossDocuments`,
  `BrepDisplayStatusPresenterTest.PlacesItsActionAfterTheSelectionModeAction` and
  `BrepDisplayStatusPresenterTest.OutlivesItsWindowAfterExternalRemoval`.
- **Caveats** (`N13`): switching to a mode that hides a selected element kind drops those selections like hiding an
  occurrence; switching back does not restore them.

## 4. Public Interface

### 4.1 Existing framework and library contracts

BrepStudio uses existing framework contracts rather than defining parallel ones: `Document`,
`DocumentManager`, `DocumentFormatRegistration`, `Command`, `CommandRequirements`, `CommandParameterSet`,
`CommandExecutionContext`, `AppConfig`, the shared shell and `vn::Graphics` scene/render view. The B-rep source and
edit contracts are defined in `brep-source.md` 4.2; the generic model is `models::Model` and the current display
projection is `brep::TessellatedAssembly` with `AssemblyTopology`/per-body `TopologyMap`
(`brep-operations.md` 2.12, `brep-display.md` 2.3).
Full signatures live in the owning headers when implemented; this table records the product's planned surface.

### 4.2 Planned product surface

| Interface | Contract | Notes |
| --- | --- | --- |
| `brepstudio::Kit` | headless product library: `readBrepFile()`, `deleteFacesInAssembly()`/`offsetFaceInAssembly()` by stable ids with progress overloads, `buildMeshExportModel()`/`exportMesh()`, `convertBrepFile()`/`resolveMeshFormat()` | implemented; no Appfw/Graphics; ABI 4u (payload carries projection options and export options carry material mode) |
| `brepstudio::kit::AssemblyEditResult` | ok/changed/reason + new source snapshot + paired display + `ElementMap` + `PartId`/`BodyId` | implemented in `Editing.hpp`; refusal carries null handles |
| `BrepDocument` | plugin-private document: source + paired projection + revision + undo/redo/baseline dirty + `DocumentSource` + `lastElementTransition()`; `markSaved()` advances the saved baseline; base close rule refuses dirty; `editRequest()` captures an immutable source/options/cache/revision base and `commitEdit()` installs a validated worker result on the application thread with a revision guard; initial options come from the payload and stay pinned for edits/reload | implemented; type id `brep` |
| `brepDocumentPayload()` | document -> `BrepDocumentPayload` content payload (paired source+display+projection options) for the type's `content` callback and format writers | implemented in `BrepDocumentOpeners.hpp`; inverse of the payload opener |
| `brepDisplayOptions` | product display-options owner: one `displayPrecisionFields()` table drives config items/registration, config-backed read defaults, read values and conversion to `TessellationOptions` with `edges = true` | implemented in `BrepDisplayOptions.hpp` |
| `BrepDocumentPayload` | carries the exact `TessellationOptions` used for the paired display projection (in addition to display name, assembly and display) | implemented; field added in kit ABI 3u |
| `read_parameters` / `read_defaults` format declarations | `step`/`iges`/`brep` format registrations declare optional `deflection`/`angle` `Double` parameters, constraints and product labels; defaults provider reads `brepstudio.display.deflection`/`brepstudio.display.angle` | implemented in `BrepRead.hpp`; framework mechanism `appfw-format-read-parameters.md` | <!-- drift-ok -->
| `step` writer registration | writable `step` format over `brepio::BrepExporter::exportAssembly()`; `iges`/`brep` readable-only | implemented in `BrepRead.hpp`; selected by the shell save/save-as flow |
| `CloseQuestion` / `closeQuestion()` / `askToQuit()` | product wording over the shared `ProductSession` save/discard/cancel policy for document close and window quit | plugin-private (`BrepCloseQuestion.hpp`); wording in `brepstudio` catalog, policy in `src/apps/common` |
| `SelectionDomain` / `SelectionMode` | product domain (`Occurrence`/`Body`/element kind) and framework action mode (`Replace`/`Add`/`Remove`/`Toggle`) | `SelectionDomain` in `BrepSelection.hpp`; `SelectionMode` aliases `appfw::SelectionMode`; group layout/state/change use `appfw-selection.md` |
| `PlacedBody` / `ElementAddress` | source-owned placed body `{occurrence, PartId, BodyId}` used for body selection/export and as element owner context, plus `{PlacedBody, ElementKind, ElementId}`; display placement stores the placed body once and range stores element id only | implemented in `brep` SDK (`Address.hpp`); BrepStudio imports the names directly, address built on demand, no per-element occurrence-path copy |
| `BrepSelection` | view state: active domain (`appfw::SelectionDomainState`), `SelectionSet<OccurrencePath>`, `SelectionSet<PlacedBody>`, per-kind placed-body-grouped element sets, `SelectionChange`, `forEachSelected*` viewer and per-owner count/visit | implemented; deterministic enumeration, O(1) counts, batched select-all; `Remove` pure; no selection state in graphics/models |
| `brepstudio::kit::MeshExportOptions` / `MeshExportSelection` / `MeshExportScope` / `MeshExportMaterialMode` | derived mesh export scope (`All`/`Visible`/`Selected`), material mode (`Single`/`PerPart`), and explicit occurrence/body/face/hidden selection | implemented in `Export.hpp`; `PerPart` assigns one deterministic named/palette material per part-occurrence node; product maps view selection to it |
| `brepstudio::kit::MeshExportModelResult` / `MeshExportResult` | ok/reason/model/counts or ok/reason/counts; refusal carries reason | implemented in `Export.hpp`; derived model never installed |
| `export_mesh` | command: derive and write a mesh file for `all`/`visible`/`selected` scope and `single`/`per_part` materials; edge-only selection refused | implemented; one parameter set per mesh format; Backstage Export page |
| `brepstudio::kit::ConvertOptions` / `ConvertResult` | headless one-shot B-rep file -> mesh file options (`input`, `output`, `format`, `text`, `material_mode`) and result (`ok`, `reason`, `nodes`, `triangles`) | implemented in `Operations.hpp`; `material_mode` added in kit ABI 4u |
| `resolveMeshFormat()` / `convertBrepFile()` | resolve explicit format or output extension; read a B-rep file and write the derived mesh with progress/cancellation | implemented in `Operations.hpp`; derived artifact, never a B-rep writer |
| `convert` | explicit standalone `CliProductAction` (`brepstudio::cli::cliActions()`): declared `input`/`output`/`--format`/`--encoding`/`--materials` parameters and `output`/`format` outputs; typed handler reads a B-rep file and writes the derived mesh; not a `CommandManager` command | implemented in `src/apps/brepstudio/cli/CliActions.*`; shared action/grammar/runner in `appfw-cli.md` |
| `brepstudio-cli` | console front end: same product plugin for the session, explicit standalone `convert ...` action and version/help/list-commands/REPL; commands via REPL only | implemented in `src/apps/brepstudio/cli/` |
| `delete_face` | command: delete selected faces through `brep::deleteFaces` by stable ids, worker compute + main-thread commit, progress/cancel, one atomic document install | implemented; requires one `PartId`/`BodyId` face selection/view |
| `undo_edit` / `redo_edit` | document commands: restore previous/next paired snapshot | implemented; `NotApplicable` when no history |
| `modify_face` | command: offset one selected planar face along its outward normal by a signed `distance` through `brep::offsetFace` and `offsetFaceInAssembly`, same worker/commit/edit/map path | implemented; requires one planar face, one `PartId`/`BodyId` body, view and non-zero `distance`; arbitrary replace-face is backlog `BS8` |
| `frame_selection` | command: frame the union of visible bounds under selected occurrences, selected placed bodies and occurrences containing selected elements | implemented; view-only |
| `reload_document` | command: reread recorded source on worker; replace source+projection only on success | implemented; product document command |
| `installBrepStudioRibbon()` | installs the Edit tab and the product's View page (`brepstudio.tab.view`) with one `Document` group of `DockPanelToggles` for the docked Information/Structure panels; returns the toggle owner, or nullptr when no panel docked | implemented in `BrepStudioRibbon.hpp/.cpp`; icons in `BrepPanelIcons.hpp`; installed by `BrepStudioPlugin::installGuiContributions()` |
| `BrepDisplayMode` / `BrepRenderView::displayMode()` / `setDisplayMode()` / `displayModeChanged` | per-view temporary display mode (`Edge`, `Face` labeled `TopoDS_Face`, default `EdgeAndFace`): `BrepDisplayMode.hpp` owns the typed enum, default and face/edge visibility mapping; hides the unused face/edge scene root, prunes selections with no remaining visible placement, preserves the mode across scene rebuilds; `BrepScene::build(assembly, display, mode)` applies the initial mode and `setDisplayMode()` switches it live | implemented plugin-private; no config, payload, STEP or framework ABI field |
| `BrepDisplayStatusPresenter` | registers right-side status item `brepstudio.statusbar.display_mode` (title `Display mode`, role `Document`, provider `brepstudio`, overflow priority action) after the selection-mode action with an icon-only popup menu; owns the ordered option table (ids/labels/icons), follows `CentralDocumentHost` current view and syncs on document switches | implemented plugin-private (`BrepDisplayStatusPresenter.hpp/.cpp`); installed by `BrepStudioPlugin::installGuiContributions()`, withdrawn by `removeItems("brepstudio")` on unload |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- `C1` B-rep source/assembly/edit contracts live in `brep` and are owned by the product document; they do not enter
  `models::Model`, `models::Mesh` or `graphics::Geometry`.
- `C2` A source `Body` is immutable; an edit replaces a body and installs one new `Assembly` snapshot; stable
  definition ids and occurrence paths identify source facts across snapshots/edits, never dense vector positions.
- `C3` Selection and camera/visibility state are view state, never stored on the document, source or model.
  Selection has explicit domains and modes; `Occurrence`, `Body` and element sets are mutually exclusive groups,
  while domains in one retention group retain their own sets across a domain switch.
- `C4` An edit carries an explicit `ElementMap` and stable `PartId`/`BodyId`; selection remaps through it for the
  linear edit transition, and undo/redo/reload reconcile by source occurrence path + `PartId`/`BodyId` + `ElementId`
  and visibility; ordinals and display node indices are never selection identity.
- `C5` The product composes the existing product template; no second command system, parser, document model, shell,
  panel system or framework selection type.
- `C6` Assembly hierarchy and shared subassembly/part definitions come from the source definition/occurrence graph; the
  product never flattens an assembly into one shape/topology table, copies shared definitions per placement in source,
  or encodes hierarchy in `TopoDS_Compound`.
- `C7` Generic mesh merge operations are not applied to a paired B-rep document; display uses shared chunk entries
  and instances, export flattening is a derived uninstalled artifact.
- `C8` OpenCASCADE headers/linkage stay private to `brep`/`brepio`; product kit/plugin public headers expose only
  `brep`/`models` values. The product kit links no `vn::Appfw`/`vn::Graphics`.
- `C9` A worker edit receives only an immutable `EditRequest` (snapshot, options, synchronized derived cache pointer,
  revision); it never mutates `BrepDocument`, its history, selection or view. Installation happens on the application
  thread through `commitEdit()`, which refuses a stale revision/source or mismatched source/projection pair.
- `C10` Display tessellation options are product policy: the config keys and defaults are BrepStudio's, format read
  parameters are declared through the framework mechanism (`appfw-format-read-parameters.md`), and the document
  payload/document owns the chosen options for its lifetime. No `deflection`/`angle` parameter or config lookup enters
  appfw, `open_document`'s declaration, or the format `read` callback's config access.
- `C11` BrepStudio docks its Information and Structure panels, states their pictures in `BrepPanelIcons.hpp`, and
  offers them through one `Document` group of `DockPanelToggles` on `brepstudio.tab.view` after the Edit tab; the
  plugin keeps the toggle owner for the window lifetime.
- `C12` Display mode is temporary per-view presentation state (`Edge`/`Face`/`EdgeAndFace`) applied as visibility over
  the built face/edge scene roots; it is never written to config, payload, STEP or dirty/undo state, and its
  status-bar action is owned by the BrepStudio plugin with provider `brepstudio`.

### 5.2 Requirements (R#)

- `R1` One product root builds one GUI executable, one console executable, one headless kit and one content plugin;
  the product id, package name and plugin domain are stated once and agree.
- `R2` Open/reload of a STEP assembly preserves product nodes, names (or empty names), transforms, shared part
  definitions and bodies; IGES/BREP uses the synthetic product structure.
- `R3` Picking and selection resolve through the current `TessellatedAssembly` display map to an occurrence path plus
  stable `PartId`/`BodyId`/`ElementId`; two occurrence paths of one shared definition (including through a shared
  subassembly) remain independently selectable and hideable.
- `R4` Every edit/reload/save failure is a value with a reason and leaves document source, projection, revision,
  dirty/undo and selection unchanged.
- `R5` A successful edit installs source and paired projection under one revision, re-tessellates only changed
  bodies through the revision cache, and fires one change; undo/redo restores the exact prior source+projection
  snapshots and reconciles selection by source identity (the linear edit transition remaps through `ElementMap`).
- `R6` Commands and surfaces use declared command names/parameters; the structure panel/view read state from the
  document/view and never mutate source directly; no hard-coded per-command dialog duplicates a declaration.
- `R7` Empty/duplicate STEP names never become identity; display fallback text is viewer-owned and still permits
  selection/edit of unnamed nodes.
- `R8` Deleting faces may legally produce an open shell; offsetting one planar face moves it by the signed normal
  distance and reports the rebuild honestly; refusal (would leave no faces, stale/unknown/non-planar face, non-finite
  or zero disallowed input, backend failure, cancellation) changes nothing and reports why.
- `R9` Product surfaces state save/export capability truthfully from registered formats/writers: `step` save writes
  the source graph through `brepio`'s assembly writer, `iges`/`brep` stay readable-only, a successful save advances
  the clean baseline, a failed save changes nothing and a dirty document cannot close silently; `export_mesh` is an
  explicit derived mesh export and never claims round-trip source preservation.
- `R10` MeshStudio remains a working mesh-only document/view product without B-rep modules
  (`ADR-2026-12-27-meshstudio-is-mesh-only.md`); BrepStudio does not include MeshStudio plugin-private headers.
- `R11` `brepstudio-cli convert` reads a B-rep file and writes the requested mesh format (explicit `--format` or
  output extension) with `--materials single|per_part`, refuses invalid encoding/unknown format as caller errors
  without writing, and never claims B-rep round-trip save.
- `R12` A long edit command declares `LongRunning`, reports through the execution's progress range, runs backend
  computation on a worker and maps a cancellation to `CommandStatus::Cancelled`; only a revision-matching, valid
  result is committed on the application thread, and a stale/failed/cancelled edit leaves document, view, undo and
  dirty state unchanged.
- `R13` BrepStudio registers its display config items and format read parameters: interactive open prompts only for
  B-rep formats with current config defaults pre-filled, accepted values apply to that document only and are not
  written back to config, cancel/refusal installs nothing, non-interactive/programmatic opens use defaults,
  invalid stored config falls back to the tessellation defaults, and edit/reload keep the document's stored options
  (reload never re-reads config or prompts).
- `R14` The BrepStudio View page offers one checked toggle per docked Information/Structure panel with the panel's
  title and picture; a click hides or restores its panel, a panel closed by its own X unchecks its toggle, and no View
  page is added when no panel was docked.
- `R15` BrepStudio offers a right-side status-bar display-mode button with `Edge`, `TopoDS_Face` and `Edge + Face`
  options (default `Edge + Face`); it mirrors the current `BrepRenderView` across document switches, hides for
  non-B-rep/no view, changes only view visibility/picking/selection of the hidden kind, and never dirties the document,
  adds history, writes config or enters the document payload/save.

### 5.3 Invariants (N#)

- `N1` A target named `brepstudio` collides with the executable basename; library/plugin target names must be
  prefixed as the template requires.
- `N2` The display projection is derived; editing `models::Model` entries directly creates a second truth.
- `N3` XCAF/STEP names are optional non-unique metadata; tree identity is occurrence path + stable part/body ids, not a
  name string.
- `N4` Selection ordinals and display node indices are revision-local; after an edit only occurrence path + stable
  `PartId`/`BodyId` + `ElementId`/`ElementMap` is valid.
- `N5` Editing a shared part definition affects every occurrence path reaching it; per-occurrence changes need explicit
  unique copy (`BS3`).
- `N6` A B-rep face edit can open a shell or split/create faces; repair/patch/boolean operations are separate
  operations and must be explicit.
- `N7` Only STEP is writable for `brep` and it stores the source graph, not in-memory stable ids/body names/display
  state; `iges`/`brep` originals save through save-as to STEP. `export_mesh` and `brepstudio-cli convert` are
  explicitly lossy derived mesh exports and do not write back the source. A dirty `BrepDocument` refuses silent close;
  the product close/quit question can save, discard or cancel, and an unattended host cancels.
- `N8` A document/model revision pair is atomic; a stale `AssemblyTopology`/`TopologyMap` from another revision is
  refused, never resolved.
- `N9` `modify_face`/`offsetFace` is a one-planar-face signed normal translation with backend coplanar-face
  unification; it is not an arbitrary surface/body replacement (`BS8`), and its rebuilt faces/edges are defined only
  by the returned `ElementMap`, never by old ordinals or face counts.
- `N10` A document's tessellation options are fixed at open and carried by its payload/document: every later edit
  re-projection, cache lookup and reload uses the same options; changing config affects the next open only, and
  undo/redo snapshots carry no options because no current operation changes them.
- `N11` `TessellationOptions::angle` and the product config/dialog/read parameter `angle` are radians everywhere; the
  product does not expose a second degree spelling.
- `N12` The plugin keeps the View page's `DockPanelToggles` owner alive until the window and its buttons are gone; the
  toggle object is destroyed no earlier than its buttons and no later than its panels.
- `N13` Switching to a display mode that hides a selected element kind prunes those element selections like hiding an
  occurrence; switching back does not restore them. The mode survives edit/undo/redo/reload in the same view and
  starts at `Edge + Face` for each new view.

## 6. Caveats and Traps

### 6.1 P1 The view holds stale ordinals after an edit

- **How it fails**: a delete shifts the table and the view still highlights face ordinal 3 from the old revision.
- **How to detect it**: selection snapshot contains ordinals without body/revision, or a command looks up an ordinal
  after install without remapping.
- **How to prevent it**: store occurrence path + stable `PartId`/`BodyId` + `ElementId` in view selection; retarget
  through `ElementMap` and prune against the new source/visibility after every content change; never reuse an ordinal or
  display node index (2.4, 2.3).

### 6.2 P2 A failed edit leaves half a revision

- **How it fails**: the body is tessellated/replaced or the view updated before the backend validates, and a refusal
  leaves source and projection from different edits.
- **How to detect it**: asymmetric mutation of `BrepDocument` source/projection/revision or a refusal that still
  fires `changed`.
- **How to prevent it**: the kit computes the immutable new body, new assembly snapshot and paired projection first
  and returns them only when all succeeded; `BrepDocument` validates `TessellatedAssembly::matches(*assembly)` and
  installs source+projection together under one revision only after success (2.2, 2.3).

### 6.3 P3 Editing one occurrence silently changes every placement of a shared definition

- **How it fails**: a user deletes a face on one placement of a shared part and every other placement changes.
- **How to detect it**: every occurrence path reaching the definition loses the face after commit.
- **How to prevent it**: label shared-definition edit in the command/status summary; require explicit unique copy for one
  occurrence (`BS3`); test shared edit semantics (2.7, `N5`).

### 6.4 P4 The product advertises a save it cannot write

- **How it fails**: user saves an edited assembly to STEP via the existing single-shape exporter, losing hierarchy,
  names or edits silently.
- **How to detect it**: `brep` type registers a write format whose writer only consumes one `BrepShape`.
- **How to prevent it**: register the writable `step` format over the source-graph writer only; keep `iges`/`brep`
  readable-only and `export_mesh` explicitly separate and derived; pin the format callbacks and round-trip in the
  format/save test (2.9, `N7`).

### 6.5 P5 BrepStudio imports MeshStudio's plugin-private display code

- **How it fails**: a product target includes MeshStudio plugin headers, coupling two products and bypassing the
  shared SDK boundaries; one product's build breaks the other.
- **How to detect it**: include paths/target dependencies from `brepstudio` to `meshstudio` plugin; duplicate
  `MeshSelection`/display definitions inside a product dependency graph.
- **How to prevent it**: use generic SDKs and BrepStudio's product-local assembly-aware view modules; MeshStudio is
  mesh-only and has no B-rep product display to share, so no product-to-product include or shared B-rep viewer module
  is introduced (2.5, `ADR-2026-12-27-meshstudio-is-mesh-only.md`).

### 6.6 P6 Names or node rows are used as identity

- **How it fails**: a component with an empty or duplicate XCAF name resolves to the wrong node in the tree/panel or
  after reload.
- **How to detect it**: lookup keyed by label string; two fixtures with unnamed components collide.
- **How to prevent it**: identity is occurrence path + stable `PartId`/`BodyId` + `ElementId`; names are display-only
  with UI fallback (2.4, `N3`).

### 6.7 P7 Reload or undo restores source but not the paired projection

- **How it fails**: undo puts back old `Assembly` but the view still has new entries/topology map; picks resolve
  against wrong triangles or crashes on stale ids.
- **How to detect it**: source revision and projection revision differ; `AssemblyTopology` structural validation
  fails against model.
- **How to prevent it**: every undo/redo/reload snapshot pairs source + derived projection; validate the pair at
  install; one revision/broadcast (2.2, 2.3, `N8`).

### 6.8 P8 A background edit commits onto a newer document or blocks the UI

- **How it fails**: an edit worker finishes after the user undid/reloaded/changed the document and overwrites the
  newer revision; or a synchronous edit/projection freezes the application thread so the bar cannot paint and
  Cancel cannot be clicked.
- **How to detect it**: `commitEdit()` called with a request whose revision/source differs from the document; or an
  edit command that does not declare `LongRunning` and runs `brepstudio::Kit` directly on the application thread.
- **How to prevent it**: capture `editRequest()` before the hop and refuse commit when its revision/source differs;
  declare edit commands `LongRunning` and use the shared progress/worker/commit bridge; make the cache borrow safe
  with its internal lock and never mutate document state from the worker (2.3, `C9`, `R12`).

### 6.9 P9 Display precision silently switches after an edit or reload

- **How it fails**: the open read uses the chosen deflection/angle, but edit re-projection or reload falls back to
  `brepDisplayOptions()` or re-reads the current config, so a later face edit or reload changes the triangle count
  and screen appearance of a document the user did not re-open.
- **How to detect it**: compare `BrepDocument::tessellationOptions()` with the payload options and the config after
  config change/reload; triangle counts change after an edit with the same body geometry or after reload.
- **How to prevent it**: `BrepDocumentPayload` carries the options used for its projection, the opener passes them
  into `BrepDocument`, reload resolves `document->tessellationOptions()` through the format read (2.11, `N10`);
  tests assert edit/reload preserve options and config changes do not touch the open document.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Create a separate `BrepModel` replacing `models::Model` for display | duplicates every loader/exporter/`SceneBuild`/kit path and two model identities drift (`G1`, `G5`, `G6`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D2 | Let BrepStudio edit `models::Model` entries directly and skip a B-rep source | loses `TopoDS_Shape`, stable element identity and edit validation; display becomes a second source (`G1`, `G13`) | `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md` |
| D3 | Flatten assembly parts into one shape/one node on open | loses part names/instances/shared definitions and per-part visibility/editing; topology ranges duplicate product structure (`G1`, `G13`, `G14`) | `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md` |
| D4 | Make `brepstudio` a mode of MeshStudio instead of its own product | two document/edit identities and two model semantics in one product; MeshStudio stays a mesh viewer/processor (`G1`, `G5`, `G12`) | `../decisions/ADR-2026-12-01-model-viewer-product-is-meshstudio.md` |
| D5 | Put the B-rep view/selection logic into `graphics` or a framework selection type | graphics must stay B-rep/selection-free; framework selection has no second consumer and would lock a product policy into the SDK (`G2`, `G8`, `G13`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D6 | Copy MeshStudio's plugin-private B-rep display/selection modules into BrepStudio | plugin-to-plugin coupling or divergent product code; MeshStudio's B-rep path was removed as mesh-only, so there is no second B-rep viewer to share (`G5`, `G8`) | `../decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md` |
| D7 | Use dense source/display node indices as product identity and expand shared subassemblies in the source | Indices break on structural edits and cannot distinguish placements of one shared definition; source expansion loses DAG scale (`G1`, `G4`, `G14`) | `../decisions/ADR-2026-12-26-brep-product-structure-is-a-definition-occurrence-dag.md` |
| D8 | Export by flattening the source assembly or mutating the display model | loses assembly structure/identity and makes a derived artifact a second source; `models::ModelSubset` builds a temporary derived model instead (`G1`, `G13`, `G14`) | `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md` |
| D9 | Run B-rep edits/projections synchronously on the application thread | UI cannot paint progress or receive Cancel during a long backend operation (`G3`, `G10`) | `../decisions/ADR-2026-12-27-brep-operations-observe-progress-on-a-worker.md` |
| D10 | Let a worker mutate `BrepDocument`/history or commit without a revision guard | A stale result could overwrite a newer edit/undo/reload and document mutations would race the view (`G4`, `G11`, `G14`) | `../decisions/ADR-2026-12-27-brep-operations-observe-progress-on-a-worker.md` |
| D11 | Add an arbitrary `replace_face`/`replaceFaces` operation before a replacement input exists | No consumer can name a surface/body replacement; invents an unused stitching/replacement contract (`G8`) | `../decisions/ADR-2026-12-27-brep-face-offset-is-a-normal-offset-edit.md` |
| D12 | Read config inside every edit/reload or re-read config from the format callback instead of pinning options on the document | A config change would silently re-tessellate an open document, changing appearance/triangle count without a user action; the dialog's accepted values could disagree with later edits (`G1`, `G4`, `G14`). The document payload/document carries the chosen options (2.11, `N10`). | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | Product skeleton builds one executable, one kit and one plugin; kit links no Appfw/Graphics; headless suite runs | `brepstudio_product_layout` CTest, `tests/test_brepstudio` |
| T2 | `BrepDocument` installs a validated source+projection pair atomically and refuses mismatched pairs; place-based counts (including the Information panel's Edges row) agree with the structure/status summary; undo/redo and failed edits/reloads leave coherent state; saved baseline advancement and dirty close/quit behavior are truthful | `BrepStudioTest.DocumentRefusesMismatchedPairsAndInfoPanelCountsPlacedElements`, `BrepStudioTest.DocumentDeleteFaceUndoRedoAndRefusalsKeepStateCoherent`, `BrepStudioTest.ReloadDocumentReplacesContentOrLeavesItUnchanged`, `BrepStudioTest.StepFormatIsWritableAndSaveAdvancesTheCleanBaseline`, `BrepStudioTest.DirtyBrepDocumentRefusesSilentCloseAndQuitQuestionDecides` |
| T3 | STEP assembly opens into the expected expanded tree, shared subassembly/part definitions, transforms and body rows; occurrence paths stay stable; empty names selectable; the Type column fits its short values while the name column takes the remaining width | `BrepStudioKitTest.ReadBrepFileReturnsSourceAndProjectedHierarchy`, `BrepStudioTest.StructurePanelShowsTreeSelectionAndHidesElements`, `BrepStudioTest.StructurePanelTypeColumnFitsItsContent`, `BrepStudioTest.SharedSubassemblyOccurrencesKeepDistinctSelectionAndVisibilityPaths` |
| T4 | Picking/selection resolves occurrence path + stable part/body/element ids through `PlacedBody`/`ElementAddress`; explicit domain/mode rules, multi-occurrence/body selection/range/Ctrl+A/summary/highlight work without per-element draws and shared subassembly placements select/hide independently; per-kind `BrepScenePartition` keeps the face/edge tables and base material, and `BrepRenderView` dispatches picking by domain over one scene-selection helper and installs scene roots/lighting/recipe through one path; display map stores placed-body context once per placement, materializes shared body/kind range tables lazily and retains unchanged placement leaves/node groups across a revision (including one-kind projections and per-partition material identity) | `BrepStudioTest.AClickPicksAFaceAndCtrlASelectsAllVisibleFacesWithHighlight`, `BrepStudioTest.EdgeSelectionUsesTheTransparentLineSceneAndChordsSwitchDomains`, `BrepStudioTest.SelectionModesAndModifiersApplyReplaceAddToggleRemove`, `BrepStudioTest.MultipleOccurrencesSelectIndependentlyAndPanelReflectsTheSet`, `BrepStudioTest.DisplayMapStoresOwnerPerPlacementAndStableElementPerRange`, `BrepStudioTest.DisplayMapSharesOneRangeTablePerBodyEntryAcrossOccurrences`, `BrepStudioTest.SceneReusesUnchangedPlacementsAcrossARevisionAndDisplayMapBuildsRangesLazily`, `BrepStudioTest.SceneReusesUnchangedPlacementsWhenTheProjectionHasOneKind`, `BrepStudioTest.SceneReconcileKeepsConvertedMaterialIdentityPerPartition`, `BrepStudioTest.SceneReconcileConvertsANewSourceMaterialForChangedEntries`, `BrepStudioTest.EditingASharedDefinitionUpdatesBothInstancesAndRemapsSelection`, `BrepStudioTest.StructurePanelShowsTreeSelectionAndHidesElements`, `BrepStudioTest.HiddenPlacementsAreNotPickableAndBecomePickableWhenShown`, `BrepStudioTest.SharedSubassemblyOccurrencesKeepDistinctSelectionAndVisibilityPaths`, `BrepStudioTest.DocumentRefusesMismatchedPairsAndInfoPanelCountsPlacedElements`, `BrepSelectionModelTest.*` |
| T5 | Delete face on a box yields five faces with map; stale id/refusal unchanged; undo restores six; selection remaps by occurrence path + stable ids | `BrepStudioKitTest.DeleteFacesInAssemblyReplacesOneBodyAndReusesUnchangedProjection`, `BrepStudioKitTest.DeleteFacesInAssemblyRefusesInvalidTargetsWithoutMutatingInput`, `BrepStudioTest.DocumentDeleteFaceUndoRedoAndRefusalsKeepStateCoherent`, `BrepStudioTest.DeleteFaceUndoRedoAndFrameCommandsDriveTheDocumentAndView` |
| T6 | Modify face (planar normal offset) uses the same worker/commit revision/map/install path, moves the selected face by the signed distance, refuses non-planar/invalid/cancelled requests, and remaps selection/undo/dirty correctly; arbitrary replace-face is backlog `BS8` | `BrepStudioKitTest.OffsetFaceInAssemblyReplacesOneBodyAndReusesUnchangedProjection`, `BrepStudioKitTest.OffsetFaceInAssemblyRefusesNonPlanarAndInvalidRequests`, `BrepStudioTest.DocumentModifyFaceUndoRedoAndCommandKeepStateCoherent` |
| T7 | Reload failed/success semantics and truthful save/export format surface: writable `step` writes the edited source and reloads, `iges`/`brep` are readable-only, save advances the baseline, dirty close/quit asks save/discard/cancel | `BrepStudioTest.ReloadDocumentReplacesContentOrLeavesItUnchanged`, `BrepStudioTest.StepFormatIsWritableAndSaveAdvancesTheCleanBaseline`, `BrepStudioTest.DirtyBrepDocumentRefusesSilentCloseAndQuitQuestionDecides`, `AssemblyLoadTest.StepAssemblyExport*` (`brep-source.md` T10) |
| T8 | MeshStudio's mesh suites remain green and it owns no B-rep path; no product-to-product include exists | `test_meshstudio`, MeshStudio/MeshScene/MeshSelection GUI suites; no `meshstudio` include/dependency in `brepstudio` sources |
| T9 | Derived mesh export covers all/visible/selected occurrence/body/face scopes, single/per-part materials with distinct deterministic per-part names/colors in OBJ/MTL, per-occurrence face selection of a shared part, additive selected scopes, STL writing, command selection mapping and Export Backstage page; edge-only selection and a source/display mismatch are refused | `BrepStudioKitTest.BuildMeshExportModelAllPreservesHierarchyAndSkipsEdgeEntries`, `BrepStudioKitTest.BuildMeshExportModelPerPartAssignsDistinctStructureMaterials`, `BrepStudioKitTest.BuildMeshExportModelSelectedOccurrenceExportsOnlyThatSubtree`, `BrepStudioKitTest.BuildMeshExportModelSelectedBodyExportsOnlyThatBody`, `BrepStudioKitTest.BuildMeshExportModelSelectedFacesArePerOccurrenceForSharedPart`, `BrepStudioKitTest.BuildMeshExportModelSelectedScopesCombineAdditively`, `BrepStudioKitTest.BuildMeshExportModelVisibleExcludesHiddenOccurrenceAndDescendants`, `BrepStudioKitTest.BuildMeshExportModelRefusesEmptyAndInvalidSelections`, `BrepStudioKitTest.BuildMeshExportModelRefusesMismatchedSourceAndDisplay`, `BrepStudioKitTest.ExportMeshWritesSelectedOccurrenceToStl`, `BrepStudioKitTest.ExportMeshWritesPerPartMaterialsAsObjGroups`, `BrepStudioKitTest.BrepOpenAndExportPreserveUtf8NamesAndSanitizePartMaterials`, `BrepStudioTest.ExportMeshCommandExportsSelectedOccurrenceBodyAndFace`, `BrepStudioBackstageTest.*` |
| T10 | Console front end and standalone convert action: version/list session commands, generated action usage/help, STEP->STL by extension, explicit `--format` override, `--materials per_part` OBJ/MTL grouping, invalid encoding/no-format caller errors write nothing, a stopped kit run writes nothing; convert is not a session command | `brepstudio_cli_version`, `brepstudio_cli_list_commands`, `brepstudio_cli_convert_usage`, `brepstudio_cli_convert`; `BrepStudioKitTest.ConvertBrepFileDefaultsFormatToOutputExtensionAndWritesMesh`, `BrepStudioKitTest.ConvertBrepFileHonoursExplicitFormatAndResolvesUnknownExtension`, `BrepStudioKitTest.ConvertBrepFileHonoursPerPartMaterialMode`, `BrepStudioKitTest.ConvertBrepFileRefusesMissingPathsUnknownFormatAndUnreadableInput`, `BrepStudioKitTest.ConvertBrepFileRefusesAStoppedRunBeforeWriting` |
| T11 | A worker edit request commits only against its original revision; a stale result is refused; a cancelled read/edit maps to Cancelled with the document unchanged; projection progress/cancel reaches kit read/edit | `BrepStudioTest.DocumentEditRequestCommitRefusesStaleRevision`, `BrepStudioKitTest.ReadBrepFileRefusesAStoppedRun`, `BrepStudioKitTest.DeleteFacesInAssemblyReportsProgressAndStopsOnCancellation`, `BrepStudioTest.DeleteFaceUndoRedoAndFrameCommandsDriveTheDocumentAndView` |
| T12 | Display precision config/read parameters: config defaults seed the prepared declaration/dialog, accepted values apply to that document only (config unchanged), cancel opens nothing, invalid stored config falls back, non-interactive/programmatic opens use defaults, edit/reload keep document options and reload does not prompt or take current config | `BrepStudioTest.DisplayPrecisionConfigFeedsReadParametersAndDocumentOptions`, `BrepStudioTest.ConfigDefaultsReachPreparedReadParametersAndReloadKeepsDocumentOptions`, `OpenDocumentTest.ReadParametersArePromptedAfterFileSelectionAndCancelledCleanly` |
| T13 | The View page sits after Edit and offers both panels with icons; clicking a toggle hides/restores its panel, a panel collapsed by itself unchecks its toggle, no View page is added without a docked panel, and both panel icon paths resolve | `BrepStudioRibbonTest.TheViewTabOffersBothPanelsAndFollowsAClose`, `BrepStudioRibbonTest.NoViewPageWithoutADockedPanel`, `BrepStudioRibbonTest.EveryPanelPictureResolves` |
| T14 | Display mode switches Edge/TopoDS_Face/Edge+Face over the built face/edge scene roots, hides the unused kind from rendering/picking/selection (occurrence and body picks included), prunes occurrences with no remaining visible placement, survives a content rebuild, and the right-side status-bar action sits after the selection-mode action, follows the current B-rep view, syncs across document switches, hides for non-B-rep/no view, outlives window teardown and changes no config/document state | `BrepStudioTest.DisplayModeGatesRenderedKindPickingAndSelection`, `BrepStudioTest.OccurrenceAndBodyPickingUseTheVisibleEdgeSceneInEdgeMode`, `BrepStudioTest.DisplayModePrunesOccurrenceWhenNoShownGeometryRemains`, `BrepDisplayStatusPresenterTest.FollowsCurrentViewAndSyncsAcrossDocuments`, `BrepDisplayStatusPresenterTest.PlacesItsActionAfterTheSelectionModeAction`, `BrepDisplayStatusPresenterTest.OutlivesItsWindowAfterExternalRemoval` |

## 9. Status and Evolution

### 9.1 Current Status

The product and its first editing round are landed: `src/apps/brepstudio/` builds `BrepStudio` (GUI),
`brepstudio-cli` (console), `brepstudio::Kit` and the `brepstudio` content plugin. The kit reads a file into
`{assembly, display}` (`readBrepFile()`), performs atomic assembly face edits (`deleteFacesInAssembly()`/`offsetFaceInAssembly()`,
`Editing.hpp`) through `brep::AssemblyEdit` and a caller-owned `brep::TessellationCache` so unchanged bodies reuse
their projected meshes, accepts progress/cancellation ranges through the kit and projection, derives/writes mesh
exports (`buildMeshExportModel()`/`exportMesh()`, `Export.hpp`) through `models::ModelSubset` and `meshio`, and
converts a B-rep file to a mesh file headlessly (`convertBrepFile()`/`resolveMeshFormat()`, `Operations.hpp`).
`BrepDocument` owns paired source+projection snapshots, undo/redo, baseline dirty state, reload adoption and the last
edit's element transition; its synchronous `deleteFaces()`/`offsetFace()` helpers compute+commit inline and its
`editRequest()`/`commitEdit()` split lets `LongRunning` commands compute on a worker and install one validated,
revision-checked revision on the application thread. The document-owned `TessellationCache` is bounded with
configurable LRU capacity and internally synchronized (`brep-source.md` F6). The plugin registers the `brep` type,
its `BrepDocumentPayload` content callback, readable `step`/`iges`/`brep` formats and the writable `step` source
writer over `brepio::BrepExporter::exportAssembly()`, installs the shared-product-session close/quit question with
BrepStudio wording, and provides the split face/edge assembly view with face/edge picking, domain/mode-driven
occurrence, body and element selection (`Occurrence`/`Body`/`Vertex`/`Edge`/`Face`/`Shell`,
Replace/Add/Remove/Toggle), multi-occurrence/body selection and range/select-all, occurrence-path
`PartId`/`BodyId`/`ElementId` reconciliation,
one `selectionChanged` signal, material/overlay highlight and hidden-occurrence/ancestor pruning, the structure panel
(expanded assembly/part/body tree, occurrence-path visibility, row-selection mirror rebound on host view
announcements), the view's status-bar mode
button/summary plus the product right-side display-mode action (`Edge`/`TopoDS_Face`/`Edge + Face`, per-view
temporary state synced on document switches), information panel (Parts/Bodies/Faces/Edges/Triangles), Edit ribbon,
View ribbon page with one
toggle per panel (`brepstudio.tab.view`, whose `Document` group restores a closed Information/Structure panel), and
Export Backstage page. The source keeps shared subassembly definitions as a
definition/occurrence DAG and the XCAF reader preserves them without expansion; projection expands occurrence paths
for display. Commands `delete_face`, `modify_face`, `undo_edit`, `redo_edit`, `reload_document`, `frame_selection` and
`export_mesh` are registered (module queue) and covered by GUI tests; `brepstudio-cli` exposes `convert` as an
explicit standalone product action covered by CLI/kit tests; kit tests cover cache reuse, edit refusals, progress and
cancellation, offset-face edits, mesh export scopes/material modes and headless conversion. STEP save/save-as with baseline-aware
undo/dirty and the dirty close/quit question are covered by GUI tests and `test_brepio` round-trip cases. MeshStudio's
single-shape B-rep path was removed on 2026-12-27 (`ADR-2026-12-27-meshstudio-is-mesh-only.md`); B-rep formats,
source and display are BrepStudio's. Projection progress/cancellation (`BS5`) and planar modify-face (F6) are
landed; arbitrary replace-face remains backlog `BS8`. Configurable display tessellation precision (config-backed
defaults, per-open read parameters/dialog, document-pinned options; F9/2.11) is landed through the framework read
parameters (`appfw-format-read-parameters.md`), with `BrepStudioTest.DisplayPrecisionConfigFeedsReadParametersAndDocumentOptions`
and `BrepStudioTest.ConfigDefaultsReachPreparedReadParametersAndReloadKeepsDocumentOptions` covering config defaults,
payload/document options, edit/reload pinning. The temporary per-view display-mode switcher (F11/2.13) is landed with
the right-side `brepstudio.statusbar.display_mode` action over the built face/edge scene roots; it adds no framework
plugin ABI change and no persistence field.

### 9.2 Known Gaps and Backlog

- Remaining gaps: arbitrary replace-face by a named surface/body (`BS8`); planar modify-face, worker progress/cancel,
  the bounded thread-safe cache and configurable display tessellation precision (F9 `/ 2.11`) are landed. Derived
  mesh export and STEP save/close are landed.
- Trigger-gated follow-ups are in `../backlog/brepstudio.md`: per-instance unique copy (`BS3`), boolean/body merge
  (`BS4`), XCAF colors/materials (`BS6`), 3D box selection/hover preselection (`BS7`), replace face (`BS8`).
- Existing `brep.md` backlog remains the home for booleans/sewing and vertex elements.

### 9.3 Compatibility and Migration

Configurable display tessellation precision (2.11, F9) landed: `BrepDocumentPayload` gained the projection options and
`BREPSTUDIO_KIT_ABI_VERSION` moved from 2u to 3u; the `step`/`iges`/`brep` format registrations declare `deflection` /
`angle` read parameters, and messages/panels read the same options. Per-part mesh export materials (F7/T9) moved
`BREPSTUDIO_KIT_ABI_VERSION` from 3u to 4u by adding `material_mode` to `MeshExportOptions` and `ConvertOptions`. Plugin format registrations were updated for the
framework read-parameter signature (`appfw-format-read-parameters.md` 9.3). MeshStudio keeps its mesh-only
`MeshDocument`, view and generic model contracts (topology-map sidecar and B-rep modules removed,
`MESHSTUDIO_KIT_ABI_VERSION` 5u; `ADR-2026-12-27-meshstudio-is-mesh-only.md`); BrepStudio adds its own document type
and view without a dependency between the two product plugins. BrepStudio's selection vocabulary is pre-release: `SelectionDomain`/`SelectionMode` with framework
`appfw::SelectionDomainState`/`SelectionSet`/`SelectionChange`, multiple occurrence paths (`selectedOccurrences()`),
`BrepSelection::selection()` and one `selectionChanged` signal; element
storage remains addressed by occurrence path + stable `PartId`/`BodyId`/`ElementId`, and BrepStudio imports
`brep::PlacedBody`/`ElementAddress` (`brep-source.md` 9.3) instead of defining product-local owner/address types. The
bounded `TessellationCache` keeps the same projection answers with a default capacity of 64 body revisions for
callers that do not size it (BrepDocument sizes its own cache to the installed assembly's body count within its
record budget) and is internally synchronized. The `brep` source/tessellation/cache/progress additions are additive
(`brep-source.md` 9.3); the kit commits source edits through `brep::AssemblyEdit`, and kit ABI 3u adds the
`BrepDocumentPayload::tessellation_options` field (`2.11` / `F9`), while `AssemblyEditResult` / `deleteFacesInAssembly()`
keep their signatures and layouts and `offsetFaceInAssembly()` / progress overloads add functions/symbols. Kit ABI 4u
adds `MeshExportMaterialMode material_mode` to `MeshExportOptions` and `ConvertOptions` (the layout change for the
single/per-part export option); the new enum and `--materials` command/CLI choices are additive. The plugin's
`LongRunning` edit pipeline and `BrepDocument::editRequest()`/`commitEdit()` split are plugin-private and require
rebuilding the plugin but change no framework plugin ABI. BrepStudio's `SelectionDomain` adds `Body` (value 5) and
`SelectionChange` grows from 5 to 6 domains; `Body` is its own exclusive group and the structure panel selects
placed bodies on body rows. `models` gains the additive `ModelSubset` header/source; `graphics` gains the additive
`OrbitCameraManipulator::orbitAbout()`/`tumbleAbout()` pivot verbs (no existing layout or signature changed) and both
rotate drags pivot about the pointer anchor (`graphics-navigation.md` 2.11, 9.1). MeshStudio's STP/IGES/B-rep format
support was removed on 2026-12-27 (`ADR-2026-12-27-meshstudio-is-mesh-only.md`); B-rep files open in BrepStudio's
`brep` document type.

## 10. References

### 10.1 Code

- Product root and front ends: `src/apps/brepstudio/CMakeLists.txt`, `src/apps/brepstudio/gui/main.cpp`,
  `src/apps/brepstudio/cli/main.cpp`, `src/apps/brepstudio/cli/CliActions.hpp/.cpp`.
- Kit: `src/apps/brepstudio/kit/sdk/brepstudio/kit/Operations.hpp`,
  `src/apps/brepstudio/kit/sdk/brepstudio/kit/Editing.hpp`,
  `src/apps/brepstudio/kit/sdk/brepstudio/kit/Export.hpp`,
  `src/apps/brepstudio/kit/sdk/brepstudio/kit/BrepDocumentPayload.hpp`, `src/apps/brepstudio/kit/src/Read.cpp`,
  `src/apps/brepstudio/kit/src/Edit.cpp`, `src/apps/brepstudio/kit/src/Export.cpp`,
  `src/apps/brepstudio/kit/src/Convert.cpp`, `src/apps/brepstudio/kit/src/BrepDocumentPayload.cpp`.
- Plugin product surfaces: `src/apps/brepstudio/plugins/brepstudio/src/BrepDocument.hpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/BrepCloseQuestion.hpp/.cpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/BrepStudioBackstage.hpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/commands/ExportMeshCommand.hpp`,
  `BrepDocumentOpeners.hpp`, `BrepDisplayOptions.hpp`, `BrepRead.hpp`, `BrepDisplayMap.hpp`, `BrepSelection.hpp`,
  `BrepScene.hpp`, `BrepScenePartition.hpp`, `BrepScenePartition.cpp`,
  `BrepHighlight.hpp`, `BrepPickTool.hpp`, `BrepRenderView.hpp`, `BrepInfoPanel.hpp`, `BrepStructurePanel.hpp`,
  `BrepStudioRibbon.hpp/.cpp`, `BrepPanelIcons.hpp`, `BrepStudioPlugin.hpp`, `BrepStudioPlugin.cpp`, and `src/commands/` (`DeleteFaceCommand`,
  `BrepReloadDocumentCommand`, `BrepFrameSelectionCommand`, `UndoEditCommand`, `RedoEditCommand`, `BrepCommandSupport`).
- Product-session close/quit policy shared with RobotStudio: `src/apps/common/vine/apps/CloseQuestion.hpp`,
  `src/apps/common/src/CloseQuestion.cpp` (`ProductSession`).
- Tests: `tests/test_brepstudio/BrepStudioKitTest.cpp`, `tests/test_gui/BrepStudioTest.cpp`,
  `tests/test_gui/BrepStudioRibbonTest.cpp`, `tests/test_cli/BrepStudioConvert.cmake`,
  `tests/test_cli/brep_fixture/BrepStepFixture.cpp`.
- Reference product composition and kit pattern: `src/apps/meshstudio/`, `src/apps/robotstudio/`.
- B-rep source and display edge points: `src/base/brep/sdk/vine/brep/`, `src/loaders/brepio/`, and BrepStudio's own
  `BrepDisplayMap.hpp`/`BrepSelection.hpp`/`BrepScene.hpp`/`BrepScenePartition.hpp`/`BrepHighlight.hpp`/`BrepPickTool.hpp`.

### 10.2 Documents and ADRs

- `appfw-document-model.md` (document identity, formats, open flow).
- `appfw-format-read-parameters.md` (per-open document format read parameters: declaration, runtime defaults, prompt
  and canonical values).
- `brep-source.md` (editable source model, assembly structure, element identity, edit projection).
- `brep-display.md` (B-rep display foundation and product display boundary).
- `brep-operations.md` (runtime operations, tessellation, backend capability).
- `meshio-brepio-design.md` (file format and loader surface).
- `apps-product-template.md` (product composition, kit/plugin/front-end template).
- `meshstudio.md` (reference product and its `MeshDocument`/view layering).
- `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md`.
- `../decisions/ADR-2026-12-26-brep-product-structure-is-a-definition-occurrence-dag.md`.
- `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`.

### 10.3 External Sources

- FreeCAD's `ImportOCAF2`/XCAF STEP importer as a reference for the product-label-to-document-tree mapping.
- OpenCASCADE XCAF shape tool and `TopoDS` product/shape relationships.
- ISO 10303-21/AP214/AP242 product structure as the STEP source of assembly names/instances/transforms.
