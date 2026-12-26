# meshstudio

> Current design and decisions: `../design/meshstudio.md`, `../design/base-progress.md`,
> `../decisions/ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`.

- The kit's binary contract is `MESHSTUDIO_KIT_ABI_VERSION` **4**: revision 2 was the `OperationContext`
  progress/cancellation seam, revision 3 replaced that context with `vn::progress::ProgressRange`, and revision 4
  makes `loadModel()` return `brep::TessellatedModel` (the model plus an optional `brep::TopologyMap` sidecar). Generic kit
  operations remain topology-free; only the read result and payloads transport the map.
- The product reads UNCACHED: `kit::loadOptions()` sets `MeshLoader::Options::content_cache = false`. A hit answers
  the same mutable model the document edits in place, so a shared loader would hand a reload the edited model; and
  with the cache off the content fingerprint is skipped, so an open reads the file once instead of twice
  (`meshstudio.md` 2.18 / `N13`).
- The plugin's open chain: `ModelRead.hpp` owns "a file becomes a viewer model" (`readModelFile()` plus the one
  acceptance rule `prepareModelForViewer()`: at least one entry drawing triangles through `Mesh::triangleCount()`
  (so `QuadMesh`/`MixedMesh` pass), smooth normals where missing, and the `kLoaderShare` 0.9/0.1 split;
  `ModelFileReadResult` also carries the optional `brep::TopologyMap`) and the one format-read packaging
  `readModelFormatPayload()`. `ModelDocumentOpeners.hpp` owns the ONE document door `openModelDocument()`, which
  every payload opener and format payload calls (applying `prepareModelForViewer()` once) and passes
  `{model, topology_map}` into `ModelDocument`'s paired slot; `singleMeshModel()` wraps a memory mesh into the one
  model shape. Commands include `ModelRead.hpp`, not the opener header. STEP opens request edges too
  (`stepTessellationOptions`), so B-rep models display face and line chunks.
- `ModelDocument::installSlot()` rejects a structurally mismatched topology map via
  `brep::TopologyMap::matchesModel()` (span entry/count must fit the paired mesh's triangle/segment count) and
  discards it with a warning instead of resolving stale records. The part-count policy stays node-based once a
  topology map was supplied, even if the map is invalidated or discarded.
- `meshio::MeshLoader` reports REAL byte-level read progress and honours cancellation through the same
  `ProgressRange`: an assimp `IOSystem` proxy counts read bytes against the main file's size and checks the stop
  before each 256 KiB slice (assimp's own `ProgressHandler` only fires for importers that call it - OBJ does, STL
  and the rest do not), and the build checks it per mesh and per 64 Ki items of a channel, answering null rather
  than a partial model. A stopped read answers the new `IoError::Cancelled` and caches nothing. Current design:
  `../design/meshstudio.md` 2.16 / 2.17.
- The open flow's COMMAND half is the shell's `open_document`: it resolves the source's readable format
  through the appfw file flow (`DocumentFileFlow::readerForSource()`), runs that format's `read` on a worker and
  installs the payload through `openFormatPayload(reader, ...)` + `setCurrent()`; `reload_document` resolves the same
  reader through `DocumentFileFlow::readerForSource()` and runs the same `read` + `adoptSourceModel()`
  (`meshstudio.md` 2.17).
- An in-place edit's ANSWER has one home: `commitModelEdit()` (`commands/ModelCommandSupport.hpp`) reads
  `kit::OperationResult` as the command result (not implemented -> `NotApplicable`, refusal -> `Failed`, `ok` with
  nothing done -> `Success` carrying the kit's message, changed -> `Success` after ONE announcement); the
  default announcement is `ModelDocument::commitChange()` (invalidate topology) and the three-argument overload
  takes an explicit `TopologyUpdate` (`generate_normals` uses `Preserve`). `delete_triangles` uses the default;
  `simplify` (the install band opens BEFORE the commit) and `merge` (the produced node is selected AFTER the
  rebuild) pass their own `announce`. The same header owns `targetModel()`, `targetRenderView()` and the standard
  `noModelDocument()` refusal, so command bodies do not repeat target casts or the missing-document result
  (`meshstudio.md` 2.5 / 2.22 / T29).

- **A launched file is opened by `open_document`, after the boot**: `MeshStudioPlugin::subscribeLaunchedFiles()`
  connects to `Application::bootFinished()` (`load()` calls it only inside its `Widgets` branch and the helper does
  not re-ask that capability), and the handler starts
  `openLaunchedFiles()` (`LaunchedFiles.hpp`, header-only so `test_gui` drives it): one awaited
  `executeCommandAsync("open_document", {type = "model", input = sourceText(fileSource(path))})` per path in
  command-line order, each answer shown through `presentCommandResult()`. A failed file continues, a `Cancelled`
  run stops the sequence, and the last file that opened is current. The point is the command's worker read,
  progress bar, cancel and history - there is no second reader (`meshstudio.md` 2.19 / F17).
- The arguments come from `appfw::gui::parseGuiInvocation()` (`QCoreApplication::arguments()`, not `argv()`);
  the CLI host must not use them, because `meshstudio-cli open_document ...` would open the file twice.
- `convert`'s format rule is `kit::resolveFormat()` (option, else the output extension), and its success result
  declares `output` and `format`. `--encoding text` for a format whose `MeshFormatInfo::has_encoding` is false is
  `InvalidArguments`, refused before any work. `--json convert` prints one document `{schema,status,message,outputs}`;
  a text command's `putString` goes to stderr under `--json`. The kit's own "no format" diagnostic names no command
  flag - the command adds "pass --format" (`meshstudio.md` 2.4 / F6 / C4).
- A conversion the caller stops writes NO file: `kit::convert()` reads the stop from the `ProgressScope` it opened
  over the caller's range (never from a step's message, per ADR-2026-12-05 `D14`) and answers not-ok, and the command
  maps its own `context->isCancelled()` to `Cancelled` (exit 130) before the failure mapping
  (`meshstudio.md` C16 / T32).
- **Plugin layering (2026-12-26)**: `ModelSelection` owns the complete headless selection state (active
  `SelectionDomain`, node, deterministic `SelectionSet<TriangleRef>`, face/edge `OrdinalSelectionSet`, topology
  pairing) and composes `appfw::SelectionDomainState`/`SelectionMode`/`SelectionChange` (`appfw-selection.md`);
  `ModelPickTool` owns click/key routing; `ModelScene` builds face/edge roots, node tables,
  placements, display map and the depth/line state; `ModelHighlight` owns highlight bindings, overlays and restore;
  `ModelRenderView` is the thin adapter wiring render control/lifecycle and emitting public signals. `ModelElements`
  keeps the display map/highlight planner and `ModelDisplay` the face/edge partition. No Qt or graphics dependency
  enters `ModelSelection`.
- **Selected export (2026-12-26)**: `export --scope selected` maps the view selection to `models::ModelSubset`
  (`models-subset.md`): selected node subtree, selected triangles or selected faces; edge-only or empty selection is
  `NotApplicable`. The derived model is temporary and never installed into the document.
- **B-rep selection is view state with a framework domain layout**: `ModelSelection` holds `Part` (node singleton),
  `Triangle` (`SelectionSet<TriangleRef>`), and `Face`/`Edge` (`OrdinalSelectionSet` topology-map bitsets);
  `Face`/`Edge` share one retention group while `Part` and `Triangle` are each exclusive groups. `Replace`/`Add`/
  `Toggle` clear other groups and activate their domain through `appfw::SelectionDomainState`; `Remove` is a pure
  deletion. MeshStudio's Part-mode Ctrl-shortcut selects a triangle through explicit `selectTriangleChord()` while
  keeping Part active. A topology-backed document opens in `Face` (a solid is one node, so a click must address a
  face); a topology-less model keeps `Part`, and losing the map returns an element domain to `Part`. The structure
  panel carries a selection-domain combo and a selection readout (`selected / total` for elements); keys `1`-`4`
  (top row or numpad) switch Part/Face/Edge/Triangle through `ModelRenderView::handleKey()` and
  `activeSelectionDomainChanged`. Selection uses `SelectionDomain`/`SelectionMode`, `appfw::SelectionDomainState`/
  `SelectionChange`, and is paired with the `TopologyMap` instance,
  so a `Preserve` edit/scene rebuild keeps it and a map replacement, invalidation or discarded mismatch clears it.
  Partial highlight spans coalesce adjacent selected ranges; `ModelHighlight` caches bindings per leaf and builds
  `MaterialInstance`s over the base material, preserving culling/alpha for element and node highlight.
  `ModelScene` wraps the split face root with `PolygonOffset{-1,-2}` (reverse-Z pushes faces away) and the edge
  root with `DepthState{test=true, write=false, compare=LessEqual}` and `lineWidth=1.5`, so visible edges draw
  over coincident face boundaries while hidden edges stay occluded; face overlays use `PolygonOffset{-1,-1}`
  between the base face (`-1,-2`) and the zero-offset edge.
- **STEP opens through the `model` type's readable `step` format (`stp`, `step`)**, registered only while
  `vn::brepio::BrepLoader::supportedExtensions()` is non-empty. `ModelStepFormat.hpp` (header-only so `test_gui` drives it)
  owns the registration, the precision keys `meshstudio.step.deflection` / `meshstudio.step.angle` (product tab
  `Mesh Studio` → group `STEP`, defaults from `vn::brep::TessellationOptions`), and `stepTessellationOptions()` (values
  outside finite/positive fall back to the brep defaults). `kit::loadModel()` routes a B-rep suffix through
  `BrepLoader` + `tessellateToModel()`: loader local to the call, `clearCache()` right after the conversion, so the
  `BrepShape` is released before the model returns; progress is two bands (read 0.4, tessellation 0.6); the read
  band's range goes to `BrepLoader`, which reports the STEP parse's bytes and the OCCT translation and stops the
  translation through `UserBreak()` (`BRepMesh_IncrementalMesh` has no hook) (`meshstudio.md` 2.21 / F19 /
  C20-C21 / N16).
- **OCCT runtime on Linux**: `vn_link_opencascade` appends `VN_OCCT_LIBRARY_DIR` to the backend targets'
  `INSTALL_RPATH` and adds `-Wl,--disable-new-dtags` (inherited `DT_RPATH`). The switch is load-bearing: the OCCT
  `.so` files carry no RUNPATH, so plain `DT_RUNPATH` leaves `libTKShHealingd.so.8.0` and `libTKG3dd.so.8.0`
  unresolved when running `build/bin/meshstudio`; `CMAKE_BUILD_WITH_INSTALL_RPATH` is ON, so one property covers both
  trees. Do not copy the OCCT `.so` files into `build/lib`.
