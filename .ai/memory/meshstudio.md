# meshstudio

> Current design and decisions: `../design/meshstudio.md`, `../design/meshstudio-editing.md`,
> `../design/meshstudio-workbench.md`, `../design/meshstudio-reload.md`, `../design/meshstudio-box-selection.md`,
> `../design/base-progress.md`,
> `../decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md`,
> `../decisions/ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md`,
> `../decisions/ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`,
> `../decisions/ADR-2026-12-27-convert-is-format-conversion-not-processing.md`,
> `../decisions/ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`.

- **MeshStudio is mesh-only** (`ADR-2026-12-27-meshstudio-is-mesh-only.md`): the `mesh` document type registers only
  `vn::meshio` formats; STEP/IGES/BREP are BrepStudio's `brep` type through `brepio`. MeshStudio's kit and plugin
  link no `vn::Brep`/`vn::BrepIO`; `kit::loadModel()` returns `vn::io::Result<vn::sptr<vn::models::Model>>` and
  answers `IoError::Unsupported` for a B-rep suffix.
- **One document, one payload, one opener** (`ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md`):
  `MeshDocument` (`kTypeId = u8"mesh"`) owns one mutable `models::Model`; its types carry the `Mesh*` subject prefix
  (`MeshDocument`, `MeshScene`, `MeshSelection`, `MeshSelectionPopulation`, `MeshHighlight`, `MeshPickTool`,
  `MeshRegionTypes`, `MeshRegionSelection`, `MeshRegionOverlay`, `MeshRenderView`, `MeshInfoPanel`,
  `MeshStructurePanel`, `MeshRead`, `MeshDocumentOpeners`, `MeshCommandSupport`, `MeshEditSupport`,
  `MeshViewSupport`). `MeshDocumentPayload`
  (`display_name` + `model`) is the kit SDK's one value for open, content and format hand-over; the plugin registers
  ONE opener (`openMeshDocumentPayload` -> `openMeshDocument`) and the meshio formats. The retired
  `MeshPayload`/`MeshFilePayload`/`LoadedModelPayload` types and `open_test_model` command are gone; test mesh
  fixtures live in `tests/test_gui/TestMeshData.hpp`.
- **Vocabulary is the model's own**: a node is a structural placement, an entry is one mesh + material, and a
  triangle is an entry-local ordinal. No "part" alias: selection domains are `Node`/`Triangle`
  (`SelectionDomain::Node`), the info panel counts `meshCount()` entries ("Meshes"), and the structure panel labels
  its rows "Node".
- The kit's binary contract is `MESHSTUDIO_KIT_ABI_VERSION` **8**: revision 2 was the `OperationContext`
  progress/cancellation seam, revision 3 replaced it with `vn::progress::ProgressRange`, revision 4 briefly returned
  a paired B-rep tessellation result, revision 5 removed MeshStudio's B-rep path, revision 6 drops
  `OperationResult::implemented`, renames `NormalsOptions` to `GenerateNormalsOptions`, makes in-place cancellation
  atomic and names the payload `MeshDocumentPayload`, revision 7 moves `ConvertOptions` to `MeshFileOptions` and
  adds `simplifyFile()` / `generateNormalsFile()` while `convert()` stays format-only, and revision 8 adds
  `GenerateNormalsOptions::{shading, crease_angle_degrees, weighting}`, `SimplifyOptions::boundary` and
  `WeldOptions::{uv_seams, colour_seams}`.
- **Algorithm and history hardening (2026-12-31)**: `kit::simplify` clusters only vertices valid triangles name
  (unreferenced vertices never stretch the grid or steer cell averages/attributes) and compacts the result to the
  clusters surviving triangles use. `kit::modelBounds` boxes only triangle corners and line segment ends (drawn
  vertices), ignoring stored unreferenced ones; local bounds are cached per entry. `generateNormals` progress is
  weighted by triangle count. `mergeNodes` avoids per-placement exact reserve (geometric growth), reuses one remap
  table across material groups (global ids are disjoint per group), uses traversal stamps for effective roots and
  `invert()` for normal/attachment matrices; empty groups are skipped. `MeshVisibility::visibleNodes` lists shared
  DAG nodes once. `MeshDocument::EditRequest` carries `owner`; `commitEdit()` refuses foreign, empty-document or
  null-edit requests; the multi-edit/redo branch and redo-clearing adoption cases are pinned in `test_gui` and the
  new cleanup/bounds/merge cases in `test_meshstudio`.
- **Strict operation contracts** (`ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`):
  `OperationResult` carries `ok`, `changed`, `message` (two-valued outcome, no placeholder third state); a no-op is
  `ok == true, changed == false` (simplify no-reduction, normals already matching) and cancellation is all-or-nothing
  (`generateNormals` stages computed normals before writing any back). `simplify`'s resolution search clamps its
  candidate grids to `[2, 4096]`, so a huge target still measures the finest legal grid instead of collapsing to
  resolution 2.
- The product reads UNCACHED: `kit::loadOptions()` sets `MeshLoader::Options::content_cache = false`. A hit answers
  the same mutable model the document edits in place, so a shared loader would hand a reload the edited model; and
  with the cache off the content fingerprint is skipped, so an open reads the file once instead of twice
  (`meshstudio.md` 2.18 / `N13`).
- The plugin's open chain: `MeshRead.hpp` owns "a mesh file becomes a viewer model" (`readMeshFile()` plus the one
  acceptance rule `prepareModelForViewer()`: at least one entry drawing triangles through `Mesh::triangleCount()`
  (so `QuadMesh`/`MixedMesh` pass), smooth normals where missing, and the `kLoaderShare` 0.9/0.1 split) and the one
  format-read packaging `readMeshFormatPayload()`. `MeshDocumentOpeners.hpp` owns the ONE document door
  `openMeshDocument(display_name, model)` applied by the payload opener; `singleMeshModel()` wraps a memory mesh into
  the one-node model shape. The framework records a format-opened document's `DocumentSource` in
  `DocumentManager::openFormatPayload()`, not the opener.
- `meshio::MeshLoader` reports REAL byte-level read progress and honours cancellation through the same
  `ProgressRange`: an assimp `IOSystem` proxy counts read bytes against the main file's size and checks the stop
  before each 256 KiB slice (assimp's own `ProgressHandler` only fires for importers that call it - OBJ does, STL
  and the rest do not), and the build checks it per mesh and per 64 Ki items of a channel, answering null rather
  than a partial model. A stopped read answers `IoError::Cancelled` and caches nothing. Current design:
  `meshstudio.md` 2.16 / 2.17.
- The open flow's COMMAND half is the shell's `open_document`: it resolves the source's readable format through the
  appfw file flow (`DocumentFileFlow`), runs that format's `read` on a worker and installs the payload through
  `openFormatPayload(reader, ...)` + `setCurrent()`; `reload_document` resolves the same reader and runs the same
  `read` + `adoptSourceModel()` (`meshstudio.md` 2.17).
- An in-place edit's ANSWER has one home: `commitMeshEdit()` (`commands/MeshEditSupport.hpp`) reads
  `kit::OperationResult` as the command result (refusal -> `Failed`, `ok` with nothing done -> `Success` carrying the
  kit's message, changed -> commit + optional `after` -> `Success`), and `runMeshWorkerEdit()` in the same header
  opens the install band before the commit and runs `after` after it. The document door is
  `commands/MeshCommandSupport.hpp` (`targetMeshDocument()`, `meshDocumentRequirements()`, `noMeshDocument()`,
  `meshDocumentAvailability()`, `requireMeshFaces()`); `MeshViewSupport.hpp` owns `targetMeshView()` and
  `meshViewAvailability()`. Each view/document command states its refusal once and feeds the same function to
  `availability()` and its body, so the greyed reason and dispatch refusal cannot drift
  (`meshstudio.md` 2.5 / 2.22 / T29).
- **A launched file is opened by `open_document`, after the boot**: `MeshStudioPlugin::subscribeLaunchedFiles()`
  connects to `Application::bootFinished()` (`load()` calls it only inside its `Widgets` branch and the helper does
  not re-ask that capability), and the handler starts `openLaunchedFiles()` (`LaunchedFiles.hpp`, header-only so
  `test_gui` drives it): one awaited
  `executeCommandAsync("open_document", {type = "mesh", input = sourceText(fileSource(path))})` per path in
  command-line order, each answer shown through `presentCommandResult()`. A failed file continues, a `Cancelled`
  run stops the sequence, and the last file that opened is current. The point is the command's worker read,
  progress bar, cancel and history - there is no second reader (`meshstudio.md` 2.19 / F17).
- The arguments come from `appfw::gui::parseGuiInvocation()` (`QCoreApplication::arguments()`, not `argv()`);
  the CLI host must not use them, because `meshstudio-cli open_document ...` would open the file twice.
- MeshStudio's standalone file actions are `convert` (format/encoding only), `simplify` (`--ratio`) and
  `generate-normals` (`--mode`), sharing `apps::meshFileParameters/Outputs/Values/ArgumentProblem/Success` from
  `vine/apps/CliMeshFile.hpp`; `--simplify`/`--normals` are NOT options of `convert`. `convert`'s format rule is
  `kit::resolveFormat()` (option, else the output extension), and every action's success result declares `output` and
  `format`. `--encoding text` for a format whose `MeshFormatInfo::has_encoding` is false is `InvalidArguments`,
  refused before any work. `<action> --result-format json` (or any later position after the action) prints one document
  `{schema,status,message,outputs}`.
  `convert()`/`simplifyFile()`/`generateNormalsFile()` each own their progress/cancellation boundary; `--quiet` and
  machine result mode mute progress (`meshstudio.md` 2.4 / 2.7 / F6 / C4).
- A conversion the caller stops writes NO file: `kit::convert()` reads the stop from the `ProgressScope` it opened
  over the caller's range (never from a step's message, per ADR-2026-12-05 `D14`) and answers not-ok, and the command
  maps its own `context->isCancelled()` to `Cancelled` (exit 130) before the failure mapping. The processing file
  helpers share the same postcondition: `MeshOperationsTest.CancellingASimplificationFileJobWritesNothing` covers the
  stop inside the operation band (`meshstudio.md` C16 / T32).
- **Workbench framework (2026-12-30, harden 2026-12-31, `meshstudio-workbench.md`)**: edits run on an isolated
  working copy from `MeshDocument::beginEdit()` (structure copy sharing meshes/materials) and install only through
  `commitEdit(request, model)`, which requires `request.owner == this` and `request.revision == document.revision()`
  with non-null request/edited models (foreign/stale/null -> false, nothing changes), pushes the prior snapshot,
  clears redo and announces once. A direct `commitChange()` bumps revision too;
  commands use the working-copy path. History is document-owned, shallow, bounded (`kMaxHistoryDepth = 64`); dirty is
  derived from structure equality with the saved baseline (`markSaved` updates it; `adoptSourceModel` clears both
  stacks and makes the adopted content baseline). The replace-only rule is load-bearing: `generateNormals` smooth
  copies the mesh around the new normals (`meshWithNormals`) instead of mutating a shared mesh. `commitMeshEdit()`
  maps `OperationResult` and commits (stale -> `Failed` with the shared sentence); `simplify` does the same inside its
  install stage, computing on the copy on the worker.
- **Close/quit and view actions (2026-12-30)**: `MeshDocument` inherits the base close rule (`canClose() ==
  !isDirty()`); `MeshCloseQuestion` supplies the product wording over `vn::apps::CloseQuestion` and `askToQuit`, the
  plugin installs both in widget hosts and clears both on unload (`MeshCloseQuestion.{hpp,cpp}` - keep the filename
  distinct from RobotStudio's `CloseQuestion.hpp`). The ribbon adds Edit (`Document`: Undo/Redo/divider/Reload;
  `Modify`: Delete Triangles/Merge Nodes; `Refine`: Simplify/Generate Normals; `Cleanup`: Weld Vertices/Compact
  Vertices/Flip Normals) and one View tab (`Selection`: Select All/Invert Selection/Clear Selection; `Visibility`:
  Hide Selected/Hide Unselected/Show All; `Navigate`: Frame Selection; `Panels` dock toggles);
  `installMeshStudioRibbon` returns the `DockPanelToggles` owner and the plugin keeps it + sets panel icons from
  `MeshPanelIcons.hpp`. `frame_selection` frames the selected node or triangle world box; `Escape` clears a non-empty
  selection keeping the domain; `hide_selected`/`hide_unselected`/`show_all` are view-only. View and selection
  commands never dirty the document. New product `*` filenames must not collide with BrepStudio/RobotStudio headers in
  `test_gui`'s flat include search (hence `MeshUndoEditCommand` etc.).
- **Cleanup operations (2026-12-30)**: `kit::weldVertices` (`WeldOptions{tolerance=1e-4}`), `kit::compactVertices`
  and `kit::flipNormals` live in `Operations.hpp` with matching `*Operation` classes and Undoable commands
  `weld_vertices` (`--tolerance`), `compact_vertices`, `flip_normals` in the Edit/Mesh group. Weld preserves
  UV/colour seams (exact channel match required to merge), drops collapsed faces, refuses total collapse, and
  re-authors smooth normals when the source had them; compact preserves triangle/quad/mixed layout via
  `kit/src/MeshEdit.hpp`; flip reverses per-face corner order and negates valid normals. All replace entries, so they
  work on the undo snapshots unchanged.
- **Ribbon layout and panels (2026-12-30, tab merge 2026-12-31)**: Edit tab groups document edits only, left to
  right: `Document` (Undo/Redo, divider, Reload), `Modify` (Delete Triangles/Merge Nodes), `Refine`
  (Simplify/Generate Normals), `Cleanup` (Weld Vertices/Compact Vertices/Flip Normals). View is the single
  view-state tab (selection is view state): groups left to right `Selection` (`meshstudio.selection`: Select
  All/Box Select/Invert Selection/Clear Selection), `Visibility` (`meshstudio.visibility`: Hide Selected/Hide Unselected/Show
  All), `Navigate` (`meshstudio.navigate`: Frame Selection), `Panels` (`meshstudio.panels`). Tab order after the
  shell's Render tab is Edit (`meshstudio.tab.mesh`), View (`meshstudio.tab.view`); there is no Select tab
  (`meshstudio.tab.select` retired). `hide_unselected` (Shift+H) keeps selected nodes' subtrees and their ancestor
  paths visible and hides every other branch at its topmost unselected node (`MeshVisibility::unselectedNodesToHide`,
  `MeshRenderView::hideUnselectedNodes` announces/prunes once); `MeshSelectionMenu.hpp` owns
  `hasMeshSelectionMenuCommands(policy)` and `populateMeshSelectionMenu(Menu&, policy)` (Frame Selection | Hide
  Selected, Hide Unselected, Show All) populating the generic `vn::appfw::gui::Menu` with command-bound
  `RibbonAction`s; the viewport reaches it through `RenderControl::setContextMenuProvider()` (framework appends
  `Fit to window` through a divider) and `MeshStructurePanel::showContextMenuAt()` uses it directly with
  `setCommandPolicy` (right-click on an unselected row selects it first). `MeshSelectionMenu.hpp` is header-only;
  `isolate.svg` and `box_select.svg` are the new icons. View-state shortcuts are product-local `MeshShortcut`
  owners from `MeshShortcuts.hpp` (window-level `QAction`s over command-bound `RibbonAction`s,
  `F`/`H`/`Shift+H`/`Alt+H`/`B` -> `frame_selection`/`hide_selected`/`hide_unselected`/`show_all`/`box_select`),
  filtered by `CommandPolicy::isShown`, owned by the plugin and cleared on unload; `MeshRenderView::handleKey` no
  longer handles those command chords (it keeps `Ctrl+A`/`Ctrl+I`/`Escape` and `1`/`2`). Structure docks LEFT (navigation), Information and Properties RIGHT
  (readout/properties); panels vector order Structure, Information, Properties. `MeshPanelStyle.hpp` holds the
  shared palette-driven panel margins, section labels, muted captions, selectable wrapping values and dividers.
  Info panel shows `Document` (bold title, type) and `Geometry` (right-aligned vertices/triangles/meshes) sections;
  Structure panel expands its tree on open, retains user-collapsed branches across same-document content rebuilds
  (collapsed model node indices in `collapsed_nodes_`, reset on document switch), selects and frames a node on
  double-click (`frameRow` -> `frameNode`), alternates row colours, right-aligns triangle counts and puts the
  Size readout in a caption/value footer; both follow `CentralDocumentHost::currentViewChanged` so lazily built views
  rebind. The Properties panel is a scrollable thin Control over the headless `MeshProperties.hpp`
  (`describeSelection()` returning `MeshPropertiesView` with a node list, `singleNode()`/`node()`), with no
  selection state of its own; it follows document `changed`, host `currentViewChanged` and view
  `selectionChanged`/`triangleSelectionChanged`. Sections: Selection header, Name editor (single node; Escape
  restores), monospaced 4x4 Transform grid, Entries blocks (mesh/material/counts/channels) or per-node multi-node
  summaries. A single-node Name field dispatches `rename_node` synchronously through
  `Application::current()->commandManager()` and restores on refusal/empty input; multi-node selection shows
  `%1 nodes` and per-node summaries with the editor hidden. `export --scope visible` uses
  `MeshRenderView::visibleNodes()` (delegates to headless `MeshVisibility`, hidden node hides its whole subtree) and
  builds a temporary `ModelSubset` with per-node entry inclusion so hidden ancestors contribute no geometry.
  Icons (`res/icons/*.svg`, `res.qrc`, `check_icons.py` palette) were redrawn as one 24-grid set; new
  `select_all`/`invert_selection`/`clear_selection` icons; `MeshStudioRibbonTest.EveryRibbonButtonCarriesAPicture`
  checks every button resolves its icon. Backstage Export entry text is `Export…`.
- **Live availability and visibility mirror (2026-12-30)**: `MeshRenderView::setNodeVisible()` prunes selected nodes
  that are no longer effectively visible and selected triangles whose entry no visible node draws (`SelectionMode::Remove`,
  active domain unchanged), then fires `visibilityChanged`; `showAll()` fires it when it clears hidden nodes. Hiding via
  the ribbon `hide_selected` command, Structure checkbox or viewport `H` shortcut therefore clears hidden selection and
  keeps checkboxes in step (children keep their own checked flags per `meshstudio.md` N8);
  `MeshRenderView::hideSelectedNodes()` snapshots the selected node span before mutating and is shared by
  `HideSelectedCommand` and `H`. View chords also include `Ctrl+I` invert active visible selection (with `Ctrl+A`,
  `Escape`, `1`/`2`); the view keys `F`/`H`/`Shift+H`/`Alt+H` are product `MeshShortcut` window actions
  (`MeshShortcuts.hpp`) over command-bound `RibbonAction`s dispatching
  `frame_selection`/`hide_selected`/`hide_unselected`/`show_all` and are no longer in
  `MeshRenderView::handleKey`. Command descriptions name the matching shortcuts. New view helpers
  `hasVisiblePopulation()`, `hasBoxSelectablePlacement()` and `hasHiddenNodes()` feed dynamic
  `Command::availability()` overrides on `undo_edit`, `redo_edit`, `reload_document`, `select_all`, `box_select`,
  `invert_selection`, `clear_selection`, `delete_triangles`, `frame_selection`, `hide_selected`, `hide_unselected` and `show_all` (same
  `NotApplicable` detail as the body; `show_all` execute refuses when nothing is hidden). `MeshAvailabilityRefresh`
  (plugin-owned, reset on unload, `MeshAvailabilityRefresh.hpp`; its host is the window's adopted host or the
  `GuiApplication` central host while the first document has not adopted it yet) binds the current view's
  `selectionChanged`/`triangleSelectionChanged`/`activeSelectionDomainChanged`/`visibilityChanged` plus
  `CentralDocumentHost::currentViewChanged` and calls `CommandManager::notifyAvailabilityChanged()`; `CommandBinding`
  then greys the button and appends the reason to its tooltip. `MeshPropertiesPanel` drops the Name clear button
  (empty names are invalid), scrolls to the top when the
  selection identity changes (not on a same-selection content refresh), separates entries with dividers and shows
  `Open a mesh document to inspect its properties.` for an empty document.
- **Multi-node selection and rename (2026-12-30)**: `MeshSelection` holds an ordered
  `SelectionSet<std::uint32_t>` node set + `SelectionSet<TriangleRef>` + active `SelectionDomain`; `MeshRenderView`
  exposes `selectedNodes()`, `selectNode(index, mode)`, `selectNodes(indices, mode)` (unknown/unsafe indices dropped;
  `Replace` with empty clears the set in Node domain); `MeshStructurePanel` uses `ExtendedSelection`, selected rows =
  view node set, `clickRow` replaces, `selectRows` for tests; `frameSelection` frames the union of selected node
  boxes via headless `MeshFraming::selectionFrameBox(model, scene, selection)`, `hide_selected` hides all selected
  nodes, `merge --scope selection` passes every selected node index, `export --scope selected` includes every
  selected subtree. `MeshVisibility` owns hidden node indices and `visibleNodes(model)`. `kit::renameNode` +
  `RenameNodeOperation` copy/replace the node array keeping mesh identity; `RenameNodeCommand` (`rename_node`, group
  Mesh, Undoable, required Integer `node` >=0 and String `name` min length 1) runs on a working copy; kit ABI was 7 at
  that point
  (additive function/class). Selection commands (`select_all`, `invert_selection`, `clear_selection`, group
  `Selection`, `needs_view`, no `Undoable`): `MeshSelection::selectTriangles()` batches triangle modes,
  `MeshRenderView::selectAll()` / `invertSelection()` replace the active domain with the effectively visible
  population (visible nodes via `visibleNodes()` filtered by `scene_.hasNode`, or every triangle of entries drawn by
  visible nodes) or its complement; `clearSelection()` clears both sets keeping domain; `Ctrl+A` / `Ctrl+I` in the
  view call `selectAll()` / `invertSelection()`. Empty population / no view / empty selection answers
  `NotApplicable`. The View tab's `Selection` group carries these commands.
- **Progress-aware edit commands (2026-12-31)**: `simplify`, `generate_normals`, `delete_triangles`, `merge`,
  `weld_vertices`, `compact_vertices` and `flip_normals` declare `LongRunning | Undoable` and share
  `runMeshWorkerEdit()` (`commands/MeshEditSupport.hpp`): working copy captured on the app thread, kit call on a
  worker under one `OperationProgress` scale (worker 0.8, install 0.2), main-thread resume, cancellation/refusal/
  stale mapping, commit inside the install stage, optional post-commit action (merge selects the produced node).
  Kit edit functions have `ProgressRange` overloads backed by internal `WorkMeter` (batched reporting ~16K units,
  atomic staged cancellation); `DeleteTrianglesOperation` etc forward progress. `MeshDocument::undo()/redo()` stay
  document-only synchronous snapshot moves with NO view rebuild/progress host - the view rebuild is
  `MeshRenderView::onDocumentChanged()` (CLI has none); this is intentional ownership (`meshstudio-workbench.md`
  2.9). `SimplifyCommand` also uses the helper; new stage labels are translated in `meshstudio_zh_CN.ts`;
  `ScalableEditCommandsDeclareLongRunningAndUndoable` pins the command flags; kit progress/cancellation cases live
  in `MeshOperationsContextTest.ProgressAwareEditsReportMonotonicFractionsThatReachOne`,
  `MeshOperationsContextTest.ProgressAwareEditsCancelWithoutTouchingTheModel` and
  `MeshOperationsContextTest.WeldVerticesReportsAMonotonicFractionThatReachesOne`.
- **Split-vertex topology (2026-12-31)**: `meshio::MeshLoader` keeps per-corner vertices (a 32-triangle OBJ loads as 96
  vertices, no shared indices), so any normal/boundary topology must key by geometric position, not raw indices.
  `OperationDetail.hpp` owns `floatBits` / `PositionKey` / `positionKey()` / `EdgeKey` / `edgeKey()` (exact float bits,
  both zeroes folded); smooth and auto normals key accumulation by `PositionKey`/`(PositionKey, group)`, auto output is
  indexed and deduped by `(position, group, UV bits, colour bits)`, and simplify boundary detection counts edges by
  endpoint positions. Without this, smoke tests on indexed fixtures pass while real loaded files return flat normals
  or lock every vertex (`SimplifyBoundary::Preserve` did no reduction at ratio 0.5). Boundary-preserve resolution
  candidates replace the finer candidate with `upper/2` so locked boundaries still reduce; soup grid tests and CLI
  `--boundary preserve` pin it. `weldVertices` shares `detail::floatBits`.
- **Parameter usability (2026-12-31, expanded)**: algorithm declarations expose supported decisions and the kit
  honors every declared one: `simplify` (`ratio` label "Triangle ratio", default `SimplifyOptions::ratio`; `boundary`
  label "Boundary", choices `free`/`preserve`, default `free`; `preserve` locks open-boundary vertices as singleton
  clusters), `generate_normals` (`mode` label "Shading", choices `smooth`/`auto`/`flat`, default `smooth`;
  `crease_angle` label "Crease angle", degrees in [0, 180] from `kMinimumCreaseAngleDegrees` /
  `kMaximumCreaseAngleDegrees`, default 30, used by `auto`; `weighting` label "Normal weighting", choices
  `area`/`angle`/`uniform`, default `area`), `weld_vertices` (`tolerance` label "Tolerance", description names model
  units, default `WeldOptions::tolerance`; `uv_seams` / `colour_seams` labels "UV seams"/"Colour seams", choices
  `preserve`/`merge`, default `preserve`), `merge` (`scope`, default selection), `export` (output/encoding/scope
  labels; format via parameter sets). `compact_vertices`, `flip_normals`, `delete_triangles` declare no parameters.
  `NormalShading`, `NormalWeighting`, `SimplifyBoundary`, `WeldSeamMode` are `std::uint8_t` enums in the option
  structs; auto smooth connects faces across shared edges within the crease angle and splits vertices into
  (source vertex, group) keys, area/angle/uniform weighting changes the per-corner accumulation. Bounds stay in
  `constraint`, not description text; the generated form shows description as tooltip on every row kind.
  `requireMeshFaces()` in `MeshCommandSupport.hpp` greys simplify/normals/weld/compact/flip/merge on a model with no
  faces (detail "The model has no faces"). CLI `simplify` and `generate-normals` declarations mirror the new
  parameters. The enum token spelling/default mapping lives in `Operations.hpp` helpers
  (`simplifyBoundaryNames/Name/FromName`, `normalShading...`, `normalWeighting...`, `weldSeam...`), used by both
  the commands and `CliActions.cpp`; `GenerateNormals.cpp` splits auto normal into build/connect/accumulate/emit
  helpers sharing `advanceNormalStage`. Policy: `meshstudio-workbench.md` 2.10 / F15 / T27.
- **Internal structure pass (2026-12-31)**: kit internals split by subject: `OperationProgress.hpp` holds
  `WorkMeter`, `kCancelledMessage`, `kProgressBatch` and `cancelledResult()`; `OperationDetail.hpp` holds only
  geometry/addressing helpers (`Corners`, `kNoIndex`, `edgeKey`, `clusterResolutionCandidates`, vector math). Commands:
  `MeshCommandSupport.hpp` no longer includes `MeshRenderView.hpp`; `MeshViewSupport.hpp` owns `targetMeshView()`
  for the nine view-reading commands, and every command's `requirements()` goes through
  `meshDocumentRequirements(needs_view)`. Worker edits (`simplify`, `generate_normals`, `weld`, `compact`, `flip`)
  rely on `runMeshWorkerEdit()` for the document/model refusal instead of repeating it; `generate_normals` defaults
  read `GenerateNormalsOptions{}` in both command and CLI. `MeshDocument::snapshotOf()` owns the null-safe
  structure snapshot (adopt seals current and baseline from the same immutable snapshot); `MeshStructurePanel` reads
  row node indices through one `kNodeIndexRole` helper and check state through `visibilityState()`.
- **Second structure pass (2026-12-31)**: `MeshSelectionPopulation.hpp` owns the scene-aware visible node/entry/triangle
  populations and `pruneHiddenSelection()`; `MeshRenderView` selection/visibility methods delegate to it (one entry
  traversal instead of three copies). `MeshProperties::describeSelection(document, selectedNodes, selectedTriangles)`
  no longer includes `MeshRenderView.hpp` (pure document + selection spans). Commands split
  `MeshCommandSupport.hpp` (target/requirements/availability/face check) from new `MeshEditSupport.hpp` (commit +
  worker skeleton); `meshDocumentAvailability()`/`meshViewAvailability()` evaluate requirements then the command's
  one refusal function shared by availability and body. `MeshSelection` uses one templated set-mode helper;
  `MeshDocument::undo()/redo()` share `restoreSnapshot()`; panels use `panelstyle::textOf` instead of local copies;
  `MeshStudioPlugin.cpp` separates `registerMeshType`/`registerMeshOpener`/`registerMeshFormats`.
  `MeshStudioWorkbenchTest.VisibleSelectionPopulationCountsASharedEntryOnceAndPrunesOnlyWhenNoVisibleNodeDrawsIt`
  covers a shared entry and hidden-selection pruning.
- **Box selection (2026-12-31, `../design/meshstudio-box-selection.md`)**: `Picker::pickRegion(rect, mask)` returns
  geometry-indexed `RegionGeometryResult` facts (`RegionTriangleResult` with `contained`, per-leaf `fullyContained`)
  using the same presented snapshot/extent/visibility/layer/instance rules as `pick()`, near-plane clipping before
  perspective division, inclusive boundaries, zero-axis closed line, live scene rows and derived bounds cache.
  `MeshRegionTypes.hpp` holds `MeshRegionRule`/`MeshRegionRequest`/`MeshBoxPreview`; `MeshRegionSelection.hpp`
  (`regionselection::regionNodeCandidates`/`regionTriangleCandidates`) maps hits to sorted candidates over
  `MeshSelectionPopulation::placementIsBoxSelectable` - one population predicate combining effective visibility
  (scene/model visibility and non-zero folded opacity), triangle presence and `MeshScene::placementMappingValid`
  (single instance-free triangle-list primitive); both resolvers ask the same predicate. Node Crossing
  is any placement, Node Enclosed is every box-selectable placement `fullyContained`.
  `MeshRenderView::selectInRegion()` calls `context.picker().pickRegion` once with the highlight-excluded mask and
  applies through `MeshSelection`/`applySelectionChange()` with the existing `SelectionMode` (`selectionModeFor`:
  no=Replace, Shift=Add, Ctrl=Toggle, Ctrl+Shift=Remove). `MeshSelectionTool.hpp` holds `SelectionTool { Click, Box }`
  and `kSelectionToolOptions` (id/tool/icon/label: one table for the ribbon and the status menu); the view owns the
  tool as persistent view state (`selectionTool()/setSelectionTool()/selectionToolChanged`, default `Click`), and
  `MeshPickTool` reads it on every left press: `Click` claims `OnRelease` (drag orbits; the armed press is tracked as
  `click_armed_` because the router reports it as a running gesture, so `onKey` leaves Escape to the router's
  `onCancel(Escape)` and consumes every other key like a captured box drag - view chords must not fire between press
  and release), `Box` claims `OnPress` unless Alt is held (Alt+left reaches the manipulator orbit), previews via
  `resolveBoxPreview` (rightward=Enclosed, otherwise Crossing; shared click slop; preview and release agree) and stays
  `Box` after the gesture; cancels (Escape/focus/content/external view mutation/deactivation) end the gesture only.
  `kSelectionToolOptions` drives the status-bar menu; the View tab Select group names `click_select`/`box_select`
  itself. `hide_selected` and `hide_unselected` both apply their hidden set in one batch through
  `MeshRenderView::applyHiddenNodes()` (one prune, one `visibilityChanged`, one frame).
  Tests:
  `RegionPickerTest.*`, `MeshRegionSelectionTest.*` (including zero-opacity and placement-mapping gates),
  `MeshBoxSelectionTest.*` (including shared-node and shared-child highlight, quad triangulation ordinals, overlay
  restoration after viewer recipe rebuild and stale-preview cleanup), `MeshFramingTest.*`, `MeshSceneTest`
  shared-node visibility.
- **Plugin layering (2026-12-27, extended 2026-12-31)**: `MeshSelection`, `MeshSelectionPopulation`, `MeshVisibility`,
  `MeshFraming` and `MeshProperties` own the headless view-state/property rules (no Qt; `MeshSelection`/`MeshVisibility`
  no graphics); `MeshRegionTypes`/`MeshRegionSelection` own box-region values and resolver, `MeshRegionOverlay` owns
  the HUD content; `MeshSelectionTool` owns the tool value and option table;
  `MeshPickTool` owns click/key and box routing from the view's selection tool; `MeshScene` builds one generic scene root from
  `graphics::sceneFromModel()`, its node table, every model-node occurrence and `{geometry, node, entry}` placements,
  owns placement visibility/mapping queries and applies the neutral material; `MeshHighlight` owns node material
  bindings (every own leaf of every occurrence of all selected nodes), triangle overlays and restore;
  `MeshPanelStyle.hpp` is the shared panel presentation vocabulary; `MeshRenderView` is the thin adapter wiring
  render control/lifecycle and emitting public signals.
- **Selected export (2026-12-26; mesh-only scope)**: `export --scope selected` maps the view selection to
  `models::ModelSubset` (`models-subset.md`): selected node subtree or selected triangles; empty selection is
  `NotApplicable`. The derived model is temporary and never installed into the document. B-rep face export belongs to
  BrepStudio.
- **B-rep selection/display is gone from MeshStudio**: the former `ModelDisplay`/`ModelElements` modules, face/edge
  domains, the split face/edge scene, `Ctrl+A` element select-all and the `brep::TopologyMap` pairing were removed
  with the B-rep path (`ADR-2026-12-27-meshstudio-is-mesh-only.md`). BrepStudio owns B-rep display/selection
  (`brepstudio.md` 2.4, `brep-source.md` 2.4-2.6).
- **OCCT runtime on Linux** (BrepStudio / `brep`/`brepio` binaries, not MeshStudio): `vn_link_opencascade` appends
  `VN_OCCT_LIBRARY_DIR` to the backend targets' `INSTALL_RPATH` and adds `-Wl,--disable-new-dtags` (inherited
  `DT_RPATH`). The switch is load-bearing: the OCCT `.so` files carry no RUNPATH, so plain `DT_RUNPATH` leaves
  `libTKShHealingd.so.8.0` and `libTKG3dd.so.8.0` unresolved when running a linked product binary;
  `CMAKE_BUILD_WITH_INSTALL_RPATH` is ON, so one property covers both trees. Do not copy the OCCT `.so` files into
  `build/lib`.
