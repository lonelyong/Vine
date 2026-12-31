# Mesh Studio — the workbench framework: edit transactions, history and view actions

> **Status**: current
> **Last verified**: 2026-12-31
> **Scope**: the product mechanisms that make MeshStudio safe and predictable to edit: the working-copy edit request and
> revision-checked commit, the document-owned undo/redo history and dirty baseline, the close/quit question wiring,
> the View tab's selection and visibility commands (including the command-bound selection-tool actions whose
> pipeline is in `meshstudio-box-selection.md`), its panel toggles and the shared selection context menu, the
> multi-node selection set, the export visible scope, the workbench operations built on that protocol (weld, compact
> vertices, flip normals, node rename), the shared panel presentation style, and the Properties panel over a headless
> property snapshot with an inline node-name editor. Box selection's query/resolver/gesture/overlay is stated in
> `meshstudio-box-selection.md`; this page excludes transform and material editing and B-rep features.
> **Sources**: `MeshDocument.hpp`, `MeshCommandSupport.hpp`, `MeshEditSupport.hpp`, `MeshViewSupport.hpp`,
> `MeshRenderView.hpp`, `MeshSelection.hpp`, `MeshSelectionPopulation.hpp`, `MeshVisibility.hpp`, `MeshFraming.hpp`,
> `MeshProperties.hpp`, `MeshPanelStyle.hpp`, `MeshPropertiesPanel.hpp`,
> `MeshStructurePanel.hpp`, `MeshSelectionMenu.hpp`, `MeshShortcuts.hpp`, `MeshStudioRibbon.cpp`, `MeshStudioPlugin.cpp`, `MeshAvailabilityRefresh.hpp`,
> `BoxSelectCommand.{hpp,cpp}`, `MeshCloseQuestion.cpp`, `GenerateNormals.cpp`, `RenameNode.cpp`, `tests/test_gui/MeshStudioWorkbenchTest.cpp`,
> `tests/test_gui/MeshStudioStructureTest.cpp`, `tests/test_gui/MeshSelectionTest.cpp`, `tests/test_gui/MeshVisibilityTest.cpp`,
> `tests/test_gui/MeshFramingTest.cpp`, `tests/test_gui/MeshStudioRibbonTest.cpp`, `tests/test_gui/MenuTest.cpp`, `tests/test_gui/MeshShortcutsTest.cpp`,
> `tests/test_meshstudio/MeshOperationsTest.cpp`.
> **Backlog**: `../backlog/meshstudio.md` (`M4`, `M10`, `M12`, `M13`, `M15`, `M16`, `M19`, `M22`).

## 1. Overview

### 1.1 Problem and background

MeshStudio already had document commands that transformed the open model in place (`simplify`,
`generate_normals`, `delete_triangles`, `merge`), but the session around them was missing: no undo, no dirty-close
question, no way to reopen a closed dock panel, and no view command to frame a triangle selection. Commands also
mutated the live document model directly from their bodies (even on a worker for `simplify`), so cancellation,
concurrency and history all depended on every algorithm voluntarily leaving the model untouched.

The workbench direction (`ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md`) already settled the
vocabulary: a document owns its content, selection and visibility are view state, and undo belongs to the document.
This page states the mechanisms that make that direction real before adding more algorithms.

### 1.2 Goals

- Every edit command computes on an isolated working copy and commits through one revision-checked door.
- The document owns bounded undo/redo history and derives dirty from a saved baseline instead of a sticky flag.
- Saving updates the baseline; reload/adoption clears history; undo back to the baseline is clean again.
- A dirty document refuses silent close, and the product asks save / discard / cancel through the shared
  `ProductSession` question; quitting asks the same question through the window close gate.
- The View tab gives every view-only state one subject - the selection tools, the working set, visibility, framing
  and panel toggles - selection-scoped actions are reachable at the pointer through one shared context menu, and
  selection and view commands never dirty the document.
- Framing, clearing, selecting all, inverting and clearing selection work for both node and triangle selections over
  the effectively visible population, and all panels present the document's data through one palette-driven style.
- Selection-, visibility- and history-dependent command items reflect the live view and document before the click:
  actionless commands grey out with their reason instead of failing after the click.

### 1.3 Non-goals

- No repair algorithms or transforms in this round; only the three structural cleanup operations (weld, compact,
  flip normals), which exercise the edit protocol end to end. Hole filling, degenerate cleanup and transforms are
  later features.
- No box/rubber-band selection pipeline in this page: box selection and its View tab selection-tool actions are
  designed in `meshstudio-box-selection.md`; grow/shrink selection remains backlog. No transform or material
  editing.
- No reload confirmation or undoable reload; reload clears history and establishes a new baseline.
- No change to the mesh-only product boundary (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).

### 1.4 One-paragraph conclusion

An edit is a working copy taken with its document revision and owner (`beginEdit()`), transformed by a kit operation,
and installed only by `commitEdit()` when the same document still owns that revision and both models exist; the
document then pushes its previous shallow snapshot on a bounded undo stack, derives dirty against the saved baseline
and announces `changed` once. Close and quit ask the product's `CloseQuestion`. Edit holds only document edits; the
View tab holds every view-only state in workflow order - Select (click and box selection tools), Selection (select
all, invert, clear), Visibility (hide selected, hide unselected, show all), Navigate (frame selection) and Panels - and
the viewport and Structure panel
offer the same selection context menu through the shared generic menu and product command entries. Hiding a node or isolating the
selected subtree prunes hidden selection and announces `visibilityChanged`, so the Structure checkboxes mirror every
visibility path; the same view signals drive live command availability, greying ribbon and menu items whose
selection, visibility or history is empty.

## 2. Design Points

### 2.1 One edit door: working copy and revision-checked commit

- **What**: `MeshDocument::beginEdit()` returns an `EditRequest { model, revision, owner }`. `model` is a structure
  copy of the current content sharing mesh and material objects, and `owner` names the issuing document; the command
  applies a kit operation to it and hands it back through `commitEdit(request, edited)`. The commit is accepted only
  when the request belongs to this document, carries a working copy, names a non-null edited model and
  `request.revision == revision()`; a refused or stale request returns false and leaves content, history, dirty and
  revision unchanged. An accepted commit replaces the model, increments the revision and runs the document's normal
  history and broadcast path.
- **Why**: `G1`, `G2`, `G4` - the command cannot forget to snapshot, cannot half-install a failed or cancelled run, and
  cannot overwrite newer work; the document is the one owner of content, revision, history and dirty. `G10` - the copy
  is O(#nodes + #entries) because meshes and materials are shared.
- **Boundary**: the copy is shallow, so the operation contract is replace-only: an operation replaces entries or
  creates a new mesh, never writes through a mesh object an older snapshot shares. `generateNormals` smooth mode
  therefore copies the mesh around the new normal channel (`meshWithNormals()`) instead of calling `setNormals()` on
  the shared object.

### 2.2 The document owns bounded history and derives dirty from a baseline

- **What**: `MeshDocument` keeps a current snapshot (structure copy), a baseline snapshot (the content a save would
  write), a bounded undo stack (`kMaxHistoryDepth = 64`) and a redo stack. `commitChange()` pushes the previous
  current snapshot on undo, trims the oldest beyond the bound, clears redo, advances the revision and snapshots the
  new content; `undo()`/`redo()` both delegate the snapshot move to `restoreSnapshot()`, advance the revision and
  announce once. After every transition dirty is `!sameStructure(model, baseline)`; `markSaved()` replaces the
  baseline; `adoptSourceModel()` clears both stacks and makes the adopted content the new baseline.
- **Why**: `G4`, `G11` - undo back to what was saved is clean and undoing past it is dirty again, with no sticky flag
  that drifts. `G14` - a snapshot is structure-only (nodes/entries shared with meshes), so a click-sized edit pays
  O(#entries), not O(vertices). `G2` - history travels with the document that is restored, not with the framework.
- **Boundary**: equality compares structure and mesh/material identities, not mesh bytes; an operation that mutates a
  shared mesh in place would therefore also corrupt the baseline and older snapshots. This is why the replace-only
  rule is a hard contract and the smooth-normal path is pinned by a kit test. A direct `commitChange()` outside
  `commitEdit()` remains available for tests and direct holders but follows the same replace-only rule.

### 2.3 One result mapping for every edit command

- **What**: `commitMeshEdit(document, request, result[, after])` in `commands/MeshEditSupport.hpp` maps
  `OperationResult` to the command answer: `ok == false` -> `Failed`, `changed == false` -> `Success` with the kit's
  message (no dirty, no history), changed -> commit the working copy (stale -> `Failed` with one sentence) -> optional
  post-commit action. Every edit command (`simplify`, `generate_normals`, `delete_triangles`, `merge`, the cleanup
  operations and `rename_node`) takes a working copy, runs its kit operation on it, and commits through this helper;
  all declare `CommandFlags::Undoable`.
- **What (worker path)**: every size-scaling edit additionally declares `CommandFlags::LongRunning` and goes through
  `runMeshWorkerEdit()` in the same header (`2.9`): it captures the working copy on the application thread, runs the
  kit on the worker without touching the document, resumes on the application thread, checks cancellation, and
  delegates the final mapping and commit to `commitMeshEdit()` inside the install stage.
- **Why**: `G1`, `G5` - the answer, commit and announcement rule has one home; commands contain only declaration,
  parameters and the kit call. `G10`, `G11` - cancellation is simply dropping the working copy, and a background edit
  cannot mutate a document the user is looking at.
- **Boundary**: a no-op does not commit and leaves the document clean; the stale refusal is one product sentence
  shared through `staleMeshEditRefusal()`.

### 2.4 Close and quit ask through the shared ProductSession question

- **What**: `MeshDocument` inherits the base `Document::canClose()` (`!isDirty()`), so a dirty document refuses a
  silent close. `MeshCloseQuestion` supplies the product's translated wording and builds one `vn::apps::CloseQuestion`
  over `makeCloseQuestion()`; the plugin registers it with `DocumentManager::setCloseQuestion()` in a widget host and
  installs the window close gate with `askToQuit()` so the last window's close asks about dirty documents and busy
  commands first. Unload clears both callbacks.
- **Why**: `G2`, `G6`, `G7` - the framework owns the close order (gate, `canClose()`, question, re-asked gate), the
  shared policy owns Save/Discard/Cancel and the save-as flow, and the product owns only wording and installation.
  `G4` - a headless host cannot ask, so the question answers cancel and the document stays open rather than being
  discarded silently.
- **Boundary**: reload is not yet prompted; it remains a deliberate reset that clears the history. The question does
  not replace `canClose()`: a document that can silently close (clean) is never asked.

### 2.5 View state lives on one View tab, and selection actions are reachable at the pointer

- **What**: `installMeshStudioRibbon()` adds an **Edit** tab and a **View** tab after the shell's Render tab. Edit
  holds document edits only, grouped by task left to right: `Document` (Undo, Redo, a divider, Reload), `Modify`
  (Delete Triangles, Merge Nodes), `Refine` (Simplify, Generate Normals) and `Cleanup` (Weld Vertices, Compact
  Vertices, Flip Normals). View holds every view-only concern on one tab, ordered by workflow: `Select` (the two
  checkable selection tools, Click and Box Select), `Selection` (Select All, Invert Selection, Clear Selection),
  `Visibility` (Hide Selected, Hide Unselected, Show All), `Navigate` (Frame Selection) and `Panels` (one
  `DockPanelToggles` per docked product panel; Structure on the left, Information and Properties on the right, each
  with an icon from `MeshPanelIcons.hpp`). Every ribbon button carries an icon from `res/icons/`. Selection commands
  build the working set in the active domain without touching the document; `box_select` toggles the view's Box
  selection tool (`click_select` selects the default Click tool) and changes no selection until a gesture releases
  (`meshstudio-box-selection.md` F6);
  `hide_selected` hides every selected node through `MeshRenderView::hideSelectedNodes()`, `hide_unselected` keeps
  the selected nodes and their subtrees plus their ancestor paths visible and hides every other branch through
  `MeshRenderView::hideUnselectedNodes()`, and `show_all` restores every scene node. `Escape` clears a non-empty
  selection without changing the active domain; `select_all`, `invert_selection` and `clear_selection` operate on
  the effectively visible population of the active domain and keep the domain on clear. `F` (frame), `H` (hide
  selected), `Shift+H` (hide unselected), `Alt+H` (show all) and `B` (box select) are window-level command shortcuts
  (`MeshShortcuts.hpp`, F17), not view-tool chords, so their enabled state follows the command binding, product policy
  and user disable preference; the view's `MeshPickTool` keeps the direct view chords `Ctrl+A` (select all),
  `Ctrl+I` (invert), `Escape` (clear) and `1`/`2` (domain) and no longer handles those command shortcuts. The node
  selection is a set: `MeshRenderView::frameSelection()` frames the union of every selected node's world box or, with
  no node selected, the world-space box of the selected triangles (applying every node placement's transform).
  Node visibility is the headless `MeshVisibility` state, the selection frame box is computed by the headless
  `MeshFraming` helper, and the available/selected population is derived by the view from those tables. Hiding a
  node prunes selected nodes that are no longer effectively visible and selected triangles whose entry no visible
  node draws (`SelectionMode::Remove`, so the active domain stays unchanged) and then fires `visibilityChanged`;
  `hideUnselectedNodes()` applies every new hidden flag before pruning once and firing once; `showAll()` fires it
  when it clears a non-empty hidden set. The Structure panel listens to that signal, so a Hide/Show All command or a
  direct view call wakes its checkboxes even when the user did not click that row.
  The same selection actions are a context menu on both surfaces: `MeshSelectionMenu.hpp` defines
  `populateMeshSelectionMenu(Menu&, policy)` (Frame Selection, divider, Hide Selected, Hide Unselected, Show All)
  once, and each command entry is a product-owned `RibbonAction` bound through `setCommand()`; the 3D viewport
  populates the generic `vn::appfw::gui::Menu` through `RenderControl::setContextMenuProvider()` (the framework
  appends its `Fit to window` action after a divider), and the Structure panel populates the same generic `Menu`
  (`appfw-command-binding.md` §2.13). The product policy is asked before a command action is created. A right-click on
  an unselected Structure row selects that row first; every menu item's enabled state and refusal reason match the
  ribbon through `CommandBinding`.
  The Structure panel mirrors the view's selection and visibility; double-clicking a node row selects and frames
  that node through `frameNode()`, and a content rebuild of the same document keeps the branches the user collapsed
  (a newly opened document expands all rows). All these commands, chords and menus change view state only, declare
  no `Undoable` flag and never dirty the document.
- **Why**: `G1`, `G12` - the tab split follows the state owner: Edit owns document state (dirty and history), View
  owns view state (selection, visibility, framing, panels); merging selection into View removes the seam that made a
  user leave one tab to hide or frame the selection they had just built. `G4`, `G6`, `G7` - the context menu is one
  command-catalogue mechanism shared by viewport and panel instead of a hand-built `QMenu` per surface, and its
  entries are views of the commands rather than a second copy of the enable rules. `G11` - a closed dock panel is
  always recoverable through the toggle, a triangle selection can be framed directly, and "select, then hide" is at
  the pointer wherever the selection is visible.
- **Boundary**: the shell's Render tab still owns shading and render switches; the camera metaphor remains an
  application preference. The View tab is built even when no dock panel was docked (the view command groups remain)
  and a tab/group whose commands are all hidden is omitted (except the panel toggles, which belong to the panels, not
  to the command policy). The context menu carries only view actions; document edits stay on the Edit tab because
  they dirty the document and enter history.

### 2.6 View state lives in headless subject modules, not in the render view

- **What**: every headless fact the view presents has one owner: `MeshSelection` holds the ordered node and triangle
  sets plus the active domain, `MeshVisibility` holds the hidden node set and walks effective visibility over a
  `Model`, `MeshSelectionPopulation` derives the effectively visible node/entry/triangle populations and the hidden
  selection pruning from the model, built scene and visibility, `MeshFraming::selectionFrameBox()` computes the world
  box of a selection from the model, built scene and selection, `MeshVisibility::unselectedNodesToHide()` computes the
  minimal hidden-node plan for isolating the selected subtrees and their ancestor paths, and
  `MeshProperties::describeSelection()` extracts the selection snapshot from the document plus the caller's selected
  node/triangle spans for the Properties panel (without a view or Qt dependency). `MeshRenderView` keeps only render-control wiring, camera/framing requests,
  picking and its public signals; its selection/population and visibility-pruning methods delegate to those modules.
- **Why**: `G1`, `G5`, `G11`, `G12` - one owner per state means a multi-node selection or visibility rule changes in
  one header and is testable without a camera or render backend; the view stays a thin adapter and commands/panels
  never hold a second copy of selection, visibility or property facts. `G13` - these are view-derived facts, not
  model content; the document stays clean.
- **Boundary**: `MeshSelection` and `MeshVisibility` know model indices and `models::Model` only (no Qt, no graphics
  scene), `MeshFraming` reads the built `MeshScene` tables but no camera or render control, and none of them writes a
  document or scene node. The document keeps content only (`N4`).

### 2.7 Panels share one presentation style and follow the lazily built view

- **What**: `MeshPanelStyle.hpp` holds the one set of panel presentation helpers (panel margins, bold section
  labels, muted captions, selectable wrapping values, subtle dividers). `MeshInfoPanel` renders `Document` and
  `Geometry` sections with the title as the heading and right-aligned counts; `MeshStructurePanel` expands its node
  tree on rebuild, aligns triangle counts right, shows the size readout as a caption/value footer and mirrors the
  view's `visibilityChanged` signal into its checkboxes (a child under a hidden parent keeps its own flag, `N8`);
  `MeshStructurePanel` also opens the shared selection context menu on right-click through `showContextMenuAt()`
  with the product command policy it receives from the plugin; `MeshPropertiesPanel` is a scrollable sheet with a
  `Selection` header, an inline `Name` editor for a single node
  (no clear affordance, because an empty name is not a rename), a monospaced 4x4 `Transform` grid and `Entries` blocks
  (mesh, material, counts, channel facts, divider-separated) or a per-node summary for several nodes; it returns to
  the top when the selection identity changes and explains an empty document instead of showing a blank sheet.
  Structure docks left; Information and Properties dock right. Both interactive panels subscribe to
  `CentralDocumentHost::currentViewChanged` beside the document-manager change (connecting once the window has adopted
  its host, which happens with the first shown document), so a view built lazily after its document becomes current
  still binds its selection/visibility signals.
- **Why**: `G1`, `G6`, `G12` - one presentation vocabulary keeps the three panels reading as one family and keeps
  them usable in a narrow dock; `G11` - a scrollable properties sheet does not clip long entry lists or keep an old
  scroll offset across a selection change, and a lazily built view never leaves the panels showing stale selection or
  unchecked rows.
- **Boundary**: panels still own no selection, visibility or document state; they render the headless snapshots
  (`MeshProperties`, `MeshVisibility`, the model and the view) and never write the document. Dock extents stay the
  docking library's (`appfw-dock-panels.md` 2.10).

### 2.8 Ribbon items ask live command availability before the click

- **What**: commands whose action depends on live state override `Command::availability()`: `undo_edit`,
  `redo_edit`, `reload_document`, `select_all`, `invert_selection`, `clear_selection`, `delete_triangles`,
  `frame_selection`, `hide_selected`, `hide_unselected` and `show_all` return `NotApplicable` with the same sentence their body uses when
  the history, source, selection or visible population is empty (`show_all` also refuses in its body when nothing is
  hidden). `simplify`, `generate_normals`, `weld_vertices`, `compact_vertices`, `flip_normals` and `merge` also
  override `availability()` through `requireMeshFaces()`: a model with no faces (`triangleCount() == 0`) answers
  `NotApplicable` with "The model has no faces", so a point cloud or empty document does not launch a worker for a
  guaranteed no-op. `MeshRenderView::hasVisiblePopulation()` and `hasHiddenNodes()` expose the two cheap predicates the
  overrides read without building a triangle list. Each command states its live-state refusal once (a local
  `viewRefusal`/`sourceRefusal` function) and passes it to `meshViewAvailability()` or `meshDocumentAvailability()`,
  which evaluate the declared requirements and then that refusal; `meshDocumentAvailability()` is also the one path
  behind `requireMeshFaces()`. `MeshAvailabilityRefresh` (owned by the plugin beside the panels)
  binds the central document host's current mesh view and announces `CommandManager::notifyAvailabilityChanged()`
  when its selection, active selection domain or visibility changes, or when
  `CentralDocumentHost::currentViewChanged` installs/switches a view; the plugin resolves the host from the window or
  the `GuiApplication` central host (the window adopts its host only on the first shown document), re-creates the
  helper on load and tears it down on unload. Bound ribbon buttons re-ask through the framework and grey with the
  reason appended to their tooltip; no polling and no widget-held shadow state, and a greyed item visibly dims both
  icon and label (the vector icon engine fades `QIcon::Disabled` and `RibbonButton` restores the application disabled
  text colour after the ribbon stylesheet).
- **Why**: `G4`, `G6`, `G11` - an item that looks runnable but always refuses wastes a click and hides the reason;
  the framework's own signed availability channel (`appfw-app-hosts.md` R24) already carries the query and the
  refresh, so the product states only which live facts each command reads. `G1` - the predicate and the refusal share
  one home (the command's one refusal function feeds both `availability()` and its body); a greyed item and a dispatch
  refusal cannot disagree.
- **Boundary**: `availability()` only reads state and never mutates; direct programmatic calls still get the body's
  refusal when they skip the item query (the status is the same `NotApplicable`). `merge` keeps its scope-dependent
  view guard in the body because availability cannot see the chosen `--scope` (`--scope model` can run without a
  view), while joining the face-less refusal; the fixed ribbon verbs join both checks.

### 2.9 Progress belongs to the command, never to document history

- **What**: every edit that can scale with mesh size - `simplify`, `generate_normals`, `delete_triangles`, `merge`,
  `weld_vertices`, `compact_vertices` and `flip_normals` - declares `CommandFlags::LongRunning | Undoable`.
  `runMeshWorkerEdit()` in `MeshEditSupport.hpp` is their one skeleton: it captures the working copy on the
  application thread, opens one progress scale, runs the kit call on a worker with the worker stage (0.8), resumes on
  the application thread, maps `Cancelled` / `Failed` / no-op / stale, and commits inside the install stage (0.2)
  before an optional post-commit action (the merge node selection) runs. The kit operations carry `ProgressRange`
  overloads backed by an internal batched `WorkMeter`; cancellation is atomic because every operation stages its
  result locally and writes the model only after the final `finish()` check.
- **What (undo/redo ownership)**: `MeshDocument::undo()` / `redo()` restore the document's content snapshot only.
  They know no view, no renderer and no progress host, so a console or test host runs them without any rebuild. The
  scene rebuild is `MeshRenderView::onDocumentChanged()`, the view's reaction to `changed`; it stays on the
  application thread because the content world has one writer (`graphics-threading.md` 2.1) and belongs to the view,
  not to document history. Undo/redo therefore stay synchronous cheap operations with no progress bar of their own
  and no `LongRunning` flag: the content swap is O(#nodes + #entries), while the presentation cost after `changed`
  is the view's to measure or optimize. Making undo/redo carry a view-specific progress scale would put a
  presentation concern inside the document, contradict the CLI path where no view exists, and make the document's
  history depend on a host capability (`G2`, `G5`, `G13`).
- **Why**: `G1`, `G4`, `G5` - the worker/progress/cancellation/install protocol has one home, so a new slow edit
  command only says what its kit call is; `G10`, `G11` - long algorithms report real batched progress and poll the
  one stop source on the worker, the view rebuild stays inside the install stage so the bar reaches 100 % with the
  picture, and cancellation or refusal drops the working copy without touching the document (`G3`).
- **Boundary**: progress is the command layer's through `OperationProgress` / `ProgressRange`; `MeshDocument` has no
  progress or graphics dependency, the kit never includes appfw, and the view owns only presentation (`N4`).
  `rename_node` is trivial and remains synchronous; `export` remains synchronous until meshio exposes a progress and
  stop seam (known gap).

### 2.10 Algorithm parameters are limited to decisions the user owns

- **What**: each algorithm declares only a parameter whose value changes the result in a way the user can judge
  before running it, following the common mesh-tool vocabulary (Blender operators' properties and `poll()`, MeshLab
  filter parameters, decimate ratio and merge-by-distance tolerance):

  | Algorithm | Declared parameters | Default / reason |
  |---|---|---|
  | `simplify` | `ratio` — label "Triangle ratio", description "Fraction of triangles to keep"; `boundary` — label "Boundary", choices `free`/`preserve` | `SimplifyOptions::ratio` (0.5) and `SimplifyOptions::boundary` (`free`, the historic behaviour). `preserve` locks every open-boundary vertex into its own cluster so the outline stays exact at the cost of a coarser reachable ratio; the grid search swaps its finer candidate for a half-resolution one so locked boundaries still reduce, and boundary edges are matched by geometric position so per-corner loader output is handled. Target face count, symmetry, quality/planar controls and texture weighting wait for edge-collapse decimation (`M4`); MeshLab/Blender decimate offers them because they change a quadric-collapse result, not a clustering cell. |
  | `generate_normals` | `mode` — label "Shading", choices `smooth`/`auto`/`flat`; `crease_angle` — label "Crease angle", degrees; `weighting` — label "Normal weighting", choices `area`/`angle`/`uniform` | `GenerateNormalsOptions::shading` (`smooth`), `crease_angle_degrees` (30, in [0, 180]) and `weighting` (`area`). `auto` follows Blender's Shade Auto Smooth and Maya's Soften/Harden Edge (both default to 30 degrees): connected faces whose normals differ by at most the crease angle share a vertex normal, sharper edges split it; adjacency and normals key by geometric position, so the loader's per-corner vertices smooth as one surface. `flat` ignores crease angle and weighting; `smooth` ignores crease angle. |
  | `weld_vertices` | `tolerance` — label "Tolerance", description names model units; `uv_seams` — label "UV seams", choices `preserve`/`merge`; `colour_seams` — label "Colour seams", choices `preserve`/`merge` | `WeldOptions::tolerance` (0.0001, >= 0; 0 merges exact duplicates), `uv_seams` (`preserve`) and `colour_seams` (`preserve`, both the historic behaviour). `preserve` keeps vertices with different texture coordinates or colours apart; `merge` welds by position and keeps the first representative's attribute. |
  | `compact_vertices` | none | Deterministic drop of unreferenced vertices; no user decision exists, so the ribbon runs it without a form. |
  | `flip_normals` | none | Deterministic reverse of face winding and normal signs; no options. |
  | `delete_triangles` | none | Acts on the current triangle selection; availability greys it when the selection is empty. |
  | `merge` | `scope` — label "Scope", choices `selection`/`model` | `selection`. Joining the selected subtrees is the safe default; flattening the whole model is explicitly chosen and named. |
  | `export` | `output`, `encoding` (formats with both variants), `scope` | Format is the parameter-set discriminant; `scope` defaults to `all`, `encoding` to `binary`. Labels caption the rows ("Output file", "Encoding", "Scope"). |
  | `rename_node` | `node`, `name` | Panel-driven metadata edit; labels already caption both required fields. |

- **Industry reference**: the parameter set follows the controls a mesh-tool user already knows, not novelty:
  Blender's Decimate modifier (ratio / symmetry / triangulate for collapse; angle limit and delimit for planar),
  MeshLab's Quadric Edge Collapse (target faces or percentage, quality threshold, preserve boundary/normal/topology,
  optimal placement), Blender's Shade Auto Smooth (angle, default 30 degrees), Maya's Soften/Harden Edge (angle,
  default 30 degrees; `polySoftEdge`) and MeshLab's weld/merge-by-distance controls. The controls are admitted only
  when the kit algorithm behind the declaration can honor them today; the remaining decimation controls are listed
  with `M4` rather than shown as dead fields (`G8`).
- **How**: declarations use a short `label` as the form caption and a sentence `description` for intent (units where
  needed and how choice spellings map to behaviour) without repeating numeric bounds: the `CommandNumberInterval`
  constraint remains the one owner of bounds, rendered by usage and refusal text (`appfw-command-arguments.md` N8).
  Defaults come from the kit options struct rather than copied literals; the crease-angle bounds are the kit's
  `kMinimumCreaseAngleDegrees` / `kMaximumCreaseAngleDegrees`. The generated form shows the description as the
  tooltip of every row's caption and editor, not only text placeholders, so Double and Choice rows explain their unit
  or modes on hover (`appfw-command-arguments.md` 2.15 / 2.23).
- **Why**: `G8`, `G4`, `G11`, `G12` — an algorithm the kit cannot honor gets no dead control; a control that does
  exist states its meaning, unit and safe default on the surface where the user answers it, and the same declaration
  feeds the GUI form, console prompt, help and CLI. `G1` — the kit options struct and the command default share one
  value; no second parameter table lives in the GUI.
- **Boundary**: no per-user persisted last-used values or custom per-command dialogs. Algorithmic scope stays
  whole-model except where a selection already owns the address (`delete_triangles`, `merge` selection scope,
  `export` scope); applying a transform to only selected nodes is a separate edit feature.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Edit request and revision commit | Commands edit an isolated working copy and commit only against the matching document revision; stale requests are refused | in place |
| F2 | Document undo/redo and dirty baseline | Bounded shallow-snapshot history; undo/redo announce once, revert/raise dirty against the saved baseline, and clear on reload | in place |
| F3 | Dirty close and quit question | Dirty documents refuse silent close; widget hosts ask save/discard/cancel for close and quit | in place |
| F4 | Selection framing and view commands | Frame the selected node set or triangle set in world space, Escape clears selection, hide selected, hide unselected (isolate) and show all; window command shortcuts F/H/Shift+H/Alt+H, view chords Ctrl+I/Ctrl+A/Escape/1/2 and Structure double-click reach the same view methods | in place |
| F5 | Ribbon tabs, task groups and panel toggles | Product Edit tab grouped Document/Modify/Refine/Cleanup and View tab ordered Select/Selection/Visibility/Navigate/Panels (Select holds the checkable Click and Box Select tools, `meshstudio-box-selection.md` F6); every button carries a product icon | in place |
| F6 | Weld vertices | `weld_vertices [--tolerance] [--uv_seams preserve\|merge] [--colour_seams preserve\|merge]` merges near-coincident vertices per entry, preserving UV/colour seams by default and re-authoring smooth normals | in place |
| F7 | Compact vertices | `compact_vertices` drops unreferenced vertices of indexed triangle/quad/mixed entries and remaps indices | in place |
| F8 | Flip normals | `flip_normals` reverses every face's winding and negates the normal channel | in place |
| F9 | Export visible scope | `export ... --scope visible` writes the nodes no view-hidden ancestor hides; needs a view and visible geometry | in place |
| F10 | Properties panel | scrollable dock panel with shared section style showing the selection set, single-node name editor/transform grid/entries or a per-node multi-node summary, and each entry's mesh/material/counts/channels | in place |
| F11 | Node rename | `kit::renameNode` / `rename_node`, an undoable node-structure edit, edited from the Properties panel and callable from the console | in place |
| F12 | Selection commands | `select_all` / `invert_selection` / `clear_selection` act on the active domain's effectively visible population; `Ctrl+A` selects all visible; view state only | in place |
| F13 | Live command availability | selection/visibility/history-dependent ribbon commands grey out with their refusal reason before the click; the ribbon re-asks when the view's selection, domain, visibility or current view changes | in place |
| F14 | Progress-aware edit commands | every size-scaling edit runs on a working copy on a worker with one progress scale and atomic cancellation through `runMeshWorkerEdit()`; undo/redo remain document-only with no view rebuild inside | in place |
| F15 | Algorithm parameter usability | supported user decisions are declared with short captions, intent descriptions, kit-owned defaults and constraints; simplify boundary, normals shading/crease angle/weighting and weld seam modes join the earlier ratio/tolerance/scope; parameterless cleanup runs without a form; face-scaling commands grey out on a model with no faces | in place |
| F16 | Selection context menus | the viewport and Structure panel both open one command-bound selection menu (Frame Selection, Hide Selected, Hide Unselected, Show All); the viewport gets `Fit to window` from the framework, and the product policy filters both | in place |
| F17 | View-state command shortcuts | `F`/`H`/`Shift+H`/`Alt+H` are product-installed window actions over `RibbonAction`s bound to `frame_selection`/`hide_selected`/`hide_unselected`/`show_all`, available from any panel focus, gated by the same command binding and inactive in text editors | in place |

### 3.2 F1 Edit request and revision commit

- **Behaviour**: `beginEdit()` returns a working copy, the current revision and the issuing document pointer;
  `commitEdit()` installs it only when the same document still owns that revision and both the request's copy and the
  edited model are non-null, otherwise it returns false and changes nothing. Commands run kit operations on the copy
  and map results through `commitMeshEdit()`; a cancelled or refused run drops the copy.
- **Constraints**: `C1`, `C2`, `C3`.
- **Requirements**: `R1`, `R2`, `R3`.
- **Acceptance**: `T1`, `T2`, `T3`.

### 3.3 F2 Document undo/redo and dirty baseline

- **Behaviour**: every accepted edit pushes the previous snapshot on a bounded undo stack (64), clears the redo branch
  and advances the revision; `undo_edit`/`redo_edit` restore document snapshots only and announce once, while each
  view subscribes to `changed` to rebuild its own presentation (a CLI host has no rebuild); a new committed edit after
  undo discards the redo snapshots; dirty follows equality with the saved baseline; `markSaved()` updates the
  baseline; `adoptSourceModel()` clears both history stacks and sets the new baseline.
- **Constraints**: `C4`, `C5`, `C6`.
- **Requirements**: `R4`, `R5`, `R6`.
- **Acceptance**: `T4`, `T5`, `T6`, `T7`.

### 3.4 F3 Dirty close and quit question

- **Behaviour**: a dirty `MeshDocument` reports `canClose() == false`; the plugin installs `MeshCloseQuestion` on the
  document manager and a window close gate asking `askToQuit()`; an unattended ask answers cancel; unload clears the
  callbacks.
- **Constraints**: `C7`.
- **Requirements**: `R7`, `R8`.
- **Acceptance**: `T8`, `T9`.

### 3.5 F4 Selection framing and view commands

- **Behaviour**: `frame_selection` frames the union of the selected node set's world boxes, or with no node selected
  the union world box of the selected triangles; it refuses with `NotApplicable` when nothing is selected or the
  selection names no valid geometry. `Escape` clears a non-empty node or triangle selection and keeps the active
  domain. `hide_selected` hides every selected node through the view's `hideSelectedNodes()` (called by the command and
  its `H` window shortcut), applying the snapshotted set as one batch; hiding prunes every selected node that is no
  longer effectively visible and every selected triangle whose entry no visible node draws, keeping the active domain,
  and fires `visibilityChanged` once.
  `hide_unselected` isolates the selected nodes through `hideUnselectedNodes()`: every selected node keeps its whole
  subtree (the unit `hide_selected` addresses), the ancestors leading to it stay visible, and every other branch is
  hidden at its topmost unselected node; all new flags are applied before one pruning pass and one
  `visibilityChanged`. `show_all` clears a non-empty hidden set, restores every scene node and fires the same signal.
  The window-level command shortcuts `F` (frame selection), `H` (hide selected), `Shift+H` (hide unselected) and
  `Alt+H` (show all) dispatch the commands through the same binding; the view's direct chords `Ctrl+I` (invert
  active-domain visible selection), `Ctrl+A` (select all), `Escape` (clear) and `1`/`2` (domain) call those view
  methods. The Structure panel
  mirrors those own flags into its checkboxes, selects and frames a node on double-click through `frameNode()`, and
  preserves collapsed branches across a content rebuild of the same document. None of them dirties the document.
- **Constraints**: `C8`, `C9`, `C18`, `C21`.
- **Requirements**: `R9`, `R10`, `R11`, `R22`, `R25`.
- **Acceptance**: `T10`, `T11`, `T12`, `T13`, `T25`, `T28`.

### 3.6 F5 Ribbon tabs, task groups and panel toggles

- **Behaviour**: the ribbon installer adds the Edit and View tabs after the shell's Render tab. Edit tab groups by
  task, left to right: `Document` (Undo, Redo, divider, Reload), `Modify` (Delete Triangles, Merge Nodes), `Refine`
  (Simplify, Generate Normals) and `Cleanup` (Weld Vertices, Compact Vertices, Flip Normals). View tab holds every
  view-only group, left to right: `Select` (Click, Box Select), `Selection` (Select All, Invert Selection, Clear
  Selection),
  `Visibility` (Hide Selected, Hide Unselected, Show All), `Navigate` (Frame Selection) and `Panels` (one toggle per
  docked panel, Structure/Information/Properties). Every ribbon button carries a product icon from `res/icons/`; the Backstage
  Export entry reads `Export…`. Commands hidden by the product policy get no button; empty groups and tabs are
  omitted; panel toggles follow panel on-screen state. Structure docks left (navigation) and Information and
  Properties dock right (readout and properties).
- **Constraints**: `C10`.
- **Requirements**: `R12`, `R13`.
- **Acceptance**: `T14`, `T15`.

### 3.7 F6-F8 Cleanup operations

- **Behaviour**: `kit::weldVertices`, `kit::compactVertices` and `kit::flipNormals` transform one working copy each
  and are exposed as `weld_vertices` (with `--tolerance`, default 0.0001, non-negative; `--uv_seams` and
  `--colour_seams`, `preserve` by default / `merge` opt-in), `compact_vertices` and `flip_normals`; all three declare
  `CommandFlags::LongRunning | Undoable` and progress/cancellation overloads on the kit functions. Weld merges
  vertices within tolerance only when the selected seam rules agree, drops collapsed faces and refuses a tolerance
  that would remove every face; compact preserves the triangle/quad/mixed face layout and channels; flip reverses each
  face's corner order and negates valid normals. Each is also an `Operation` subclass (`WeldVerticesOperation`,
  `CompactVerticesOperation`, `FlipNormalsOperation`).
- **Constraints**: `C11`, `C12`.
- **Requirements**: `R14`, `R15`, `R16`.
- **Acceptance**: `T17`, `T18`, `T19`.

### 3.8 F9 Export visible scope

- **Behaviour**: `export --scope visible` builds a temporary model from the entries of every effectively visible node
  (`MeshRenderView::visibleNodes()`: hidden nodes hide their whole subtree), writes it through the same exporter and
  never changes the document. Without a view it answers `NotApplicable`; with nothing visible it answers
  `NotApplicable` with a reason.
- **Constraints**: `C13`.
- **Requirements**: `R17`.
- **Acceptance**: `T20`.

### 3.9 F10 Properties panel

- **Behaviour**: `MeshPropertiesPanel` is a right-docked panel (id `meshstudio.dock.properties`, icon
  `kPropertiesPanelIcon`, toggle in the View tab's `Panels` group) that mirrors the current selection through a
  headless `MeshPropertiesView` (`describeSelection()` in `MeshProperties.hpp`). Its scrollable sheet starts with a
  `Selection` header and, for a single selected node, an editable `Name` field (Escape restores the shown name; no
  clear button because an empty name is rejected), a monospaced 4x4 `Transform` grid, and an `Entries` section with
  one divider-separated block per entry: mesh name, material name or `(no material)`, vertex/triangle counts, and
  channel facts for normals, UVs and colours. For several selected nodes it shows the count and one
  name/entry/triangle summary per node without the single-node editor; for a triangle selection it shows the
  selection summary and asks the user to select a node for details; otherwise (including no document) it shows the
  empty prompt, which names opening a mesh document when there is none. The sheet returns to the top when the
  selection identity changes and keeps its scroll offset across a content refresh of the same selection. It follows
  document changes, the host's current-view change and view selection signals, and owns no selection or document state.
- **Constraints**: `C14`.
- **Requirements**: `R18`.
- **Acceptance**: `T21`.

### 3.10 F11 Node rename

- **Behaviour**: `kit::renameNode(model, node, name)` copies the node array, sets the node's name and replaces the
  array, keeping meshes and materials shared; it refuses an out-of-range index and reports `changed == false` when the
  name already matches. `RenameNodeOperation` wraps it as a configured operation. `rename_node` takes required
  parameters `node` (non-negative int) and `name` (non-empty string), edits a working copy through `beginEdit()` /
  `commitMeshEdit()` and declares `CommandFlags::Undoable`; it is not placed on the ribbon. The Properties panel's
  `Name` field dispatches `rename_node` synchronously through the application's command manager when editing finishes,
  trims the typed text, ignores an empty or unchanged name, and restores the field from the document when the command
  refuses. Undo restores the old node name and dirty state.
- **Constraints**: `C15`.
- **Requirements**: `R19`.
- **Acceptance**: `T22`.

### 3.11 F12 Selection commands

- **Behaviour**: `select_all`, `invert_selection` and `clear_selection` declare the mesh document type and
  `needs_view` and never declare `Undoable`. `MeshRenderView::selectAll()` and `invertSelection()` compute the active
  domain's effectively visible population — every visible model node, or every triangle of every entry drawn by one —
  and replace that domain's selection with the population or its complement; hidden nodes and their subtrees are
  excluded. `clear_selection` clears both node and triangle selections while keeping the active domain, matching
  `Escape`. A missing view, an empty visible population or (for clearing) an empty selection answers `NotApplicable`
  with a reason, and the command's `availability()` reports the same refusal before the click so Select All, Invert
  and Clear grey out when they cannot act. `Ctrl+A` in the view runs `selectAll()` and `Ctrl+I` runs
  `invertSelection()`, and `MeshSelection::selectTriangles()` provides the batch replacement the triangle domain
  needs. The View tab's `Select` group carries the two checkable selection tools (Click, Box Select;
  `meshstudio-box-selection.md` F6); the `Selection` group carries Select All, Invert Selection and Clear Selection.
- **Constraints**: `C16`, `C17`.
- **Requirements**: `R20`, `R21`.
- **Acceptance**: `T24`, `T25`.

### 3.12 F13 Live command availability

- **Behaviour**: `undo_edit`, `redo_edit`, `reload_document`, `select_all`, `box_select`, `click_select`,
  `invert_selection`, `clear_selection`, `delete_triangles`, `frame_selection`, `hide_selected`, `hide_unselected`
  and `show_all` override
  `availability()` to inspect the live document/view: history (`canUndo`/`canRedo`), reloadable source, non-empty
  visible population, any selection, a selected node, a
  selected triangle, or any hidden node. `show_all` also refuses in its body when nothing is hidden.
  Each refusal is `NotApplicable` with the same translated detail its body uses. `MeshAvailabilityRefresh` is owned
  by the plugin (created after the ribbon/pages and reset on unload); it subscribes to the current view's
  `selectionChanged`, `triangleSelectionChanged`, `activeSelectionDomainChanged`, `selectionToolChanged` and
  `visibilityChanged` plus
  `CentralDocumentHost::currentViewChanged`, and calls `CommandManager::notifyAvailabilityChanged()` once per event.
  `CommandBinding` then greys/enables every bound button and entry and appends the detail to the tooltip.
- **Constraints**: `C17`.
- **Requirements**: `R21`.
- **Acceptance**: `T25`.

### 3.13 F14 Progress-aware edit commands

- **Behaviour**: `simplify`, `generate_normals`, `delete_triangles`, `merge`, `weld_vertices`, `compact_vertices` and
  `flip_normals` declare `LongRunning | Undoable` and go through `runMeshWorkerEdit()`. The working copy is taken on
  the application thread, the kit call runs on a worker under one `OperationProgress` scale (worker stage 0.8,
  install stage 0.2), cancellation maps to `Cancelled`, refusals/no-ops stay clean, and a changed commit is installed
  on the application thread before the optional merge selection change. `MeshDocument::undo()`/`redo()` remain
  document-only synchronous snapshot moves and add no progress bar or view rebuild.
- **Constraints**: `C19`.
- **Requirements**: `R23`.
- **Acceptance**: `T26`.

### 3.14 F15 Algorithm parameter usability

- **Behaviour**: declarations expose the supported decisions (table in `2.10`): `simplify` ratio and boundary,
  `generate_normals` mode/crease angle/weighting, `weld_vertices` tolerance/UV seams/colour seams, `merge` scope,
  `export` output/encoding/scope; `compact_vertices`, `flip_normals` and `delete_triangles` declare no parameters and
  run without a form. The kit implements every declared option (`SimplifyOptions::boundary`, `NormalShading` /
  `NormalWeighting` / crease angle, `WeldSeamMode`); the CLI declarations carry the same names and defaults. Captions
  come from `label`, sentences from `description` (units and choice meanings included, numeric bounds left to
  `constraint`), defaults from the kit options; the generated form shows the description as tooltip on every row.
  `requireMeshFaces()` greys `simplify`, `generate_normals`, `weld_vertices`, `compact_vertices`, `flip_normals` and
  `merge` with "The model has no faces" when the open mesh document has no faces.
- **Constraints**: `C20`.
- **Requirements**: `R24`.
- **Acceptance**: `T27`.

### 3.15 F16 Selection context menus

- **Behaviour**: `populateMeshSelectionMenu(Menu&, policy)` in `MeshSelectionMenu.hpp` is the one entry builder for the
  selection context menu: Frame Selection, divider, Hide Selected, Hide Unselected, Show All, bound to
  `frame_selection`, `hide_selected`, `hide_unselected` and `show_all` as command-bound `RibbonAction`s in a generic
  `vn::appfw::gui::Menu`. The 3D viewport populates its render control's context menu through
  `RenderControl::setContextMenuProvider()`, so a right-click opens those entries followed by a divider and the
  framework's `Fit to window` action; the Structure panel populates the same generic menu on a row right-click
  (`showContextMenuAt()`), selecting an unselected row first and keeping a multi-row selection when the clicked row is
  already selected. A policy-withheld command gets no action (`hasMeshSelectionMenuCommands()` answers whether anything
  would be shown before the Structure panel changes selection), `Menu` trims dividers and empty submenus, and each
  item greys with its refusal reason exactly as the ribbon button does.
- **Constraints**: `C22`.
- **Requirements**: `R26`.
- **Acceptance**: `T29`.

### 3.16 F17 View-state command shortcuts

- **Behaviour**: `installMeshStudioShortcuts(window, policy)` in `MeshShortcuts.hpp` installs four product-owned
  `MeshShortcut` objects on the main window: `F` -> `frame_selection`, `H` -> `hide_selected`, `Shift+H` ->
  `hide_unselected` and `Alt+H` -> `show_all`; a command the product policy withholds (`isShown` false) gets no
  shortcut. The plugin owns the returned vector and clears it on unload. Each shortcut is a `RibbonAction` bound
  through `CommandBinding` and installed as a window-level `QAction`, so a command with no selection/visible
  view/visible hidden node or disabled by the user is inactive and the key reaches the focused control; a text editor
  keeps its typed letters; the view's tool handler does not interpret these four keys, so a disabled command cannot
  run through a viewport fallback. The helper is product-local, not appfw API: a shortcut is a window action, and
  the framework adds no command-shortcut type until a second consumer needs one.
- **Constraints**: `C23`.
- **Requirements**: `R27`.
- **Acceptance**: `T30`.

## 4. Public Interface

### 4.1 Document and commands

| Interface | Contract | Notes |
|---|---|---|
| `MeshDocument::revision()` | Monotonic content revision; advances on commit, undo, redo, replace, adoption | `MeshDocument.hpp` |
| `MeshDocument::beginEdit()` | Returns `EditRequest{model, revision, owner}` with a shallow structure copy | O(#nodes + #entries); `owner` is the issuing document |
| `MeshDocument::commitEdit(request, edited)` | Installs only for its owner while the revision matches and both models exist; pushes history, updates dirty, one `changed` | false = refused/stale, nothing changed |
| `MeshDocument::canUndo` / `canRedo` / `undoDepth` / `redoDepth` / `undo` / `redo` | Bounded history access and transitions | `kMaxHistoryDepth = 64u` |
| `MeshCommandSupport::targetMeshDocument(context)` | The execution's resolved target as a `MeshDocument`, or nullptr | document-side target cast; pulls no view into document-only commands (`MeshCommandSupport.hpp`) |
| `MeshCommandSupport::meshDocumentRequirements(needs_view)` | The requirements every MeshStudio command starts from: `mesh` document type, optional view requirement | one builder for the command family (`MeshCommandSupport.hpp`) |
| `MeshCommandSupport::meshDocumentAvailability(context, requirements, refusal)` | Evaluates requirements then the caller's document-state refusal, sharing its detail with the command body | `MeshCommandSupport.hpp`; `requireMeshFaces()` builds on it |
| `MeshCommandSupport::requireMeshFaces(context, requirements)` | Evaluates a command's requirements and refuses a model whose `triangleCount()` is zero with "The model has no faces" | shared O(1) availability check for face-scaling edits (`MeshCommandSupport.hpp`) |
| `MeshEditSupport::commitMeshEdit(document, request, result[, after])` | Maps `OperationResult` to command status and commits a changed working copy | one result mapping (`MeshEditSupport.hpp`) |
| `MeshEditSupport::runMeshWorkerEdit(context, work_label, install_label, work[, after])` | Captures the working copy, runs the kit call on a worker under one progress scale, resumes on the application thread, maps cancellation/refusal/stale and commits inside the install stage before `after` | the single progress/worker skeleton for scalable edits (`MeshEditSupport.hpp`); validates the document target once before any command work |
| `MeshEditSupport::staleMeshEditRefusal()` | The shared `Failed` result for a superseded edit | translated product sentence (`MeshEditSupport.hpp`) |
| `MeshViewSupport::targetMeshView(target)` / `targetMeshView(context)` | Reads the resolved target's view as a `MeshRenderView`, or nullptr | `MeshViewSupport.hpp`; included only by commands that read view state |
| `MeshViewSupport::meshViewAvailability(context, requirements, refusal)` | Evaluates requirements then the caller's view-state refusal, sharing its detail with the command body | `MeshViewSupport.hpp`; used by the view-reading commands |
| `kit::weldVertices` / `compactVertices` / `flipNormals` / `deleteTriangles` / `mergeNodes` `(…, ProgressRange)` | Progress/cancellation overloads staged atomically with batched progress; existing no-range overloads remain | `Operations.hpp`; the overloads were additive; current kit ABI is 8 (`meshstudio.md` 4.1) |
| `meshstudio::closeQuestion()` / `askToQuit()` | Product question wired to `vn::apps::CloseQuestion` and shared quit order | `MeshCloseQuestion.hpp` |
| `MeshUndoEditCommand` / `MeshRedoEditCommand` | Commands `undo_edit` / `redo_edit`, group `Document` | `NotApplicable` on empty stack |
| `HideSelectedCommand` / `HideUnselectedCommand` / `ShowAllCommand` | Commands `hide_selected` / `hide_unselected` / `show_all`, group `View`, `needs_view` | view state only; `hide_unselected` keeps selected subtrees and their ancestor paths |
| `SelectAllCommand` / `InvertSelectionCommand` / `ClearSelectionCommand` | Commands `select_all` / `invert_selection` / `clear_selection`, group `Selection`, `needs_view`; visible-population selection or clear-keeping-domain | view state only (`F12`) |
| `BoxSelectCommand` / `ClickSelectCommand` | Commands `box_select` / `click_select`, group `Selection`, `needs_view`; `box_select` toggles the view's Box selection tool (executing it while Box is active returns to Click), `click_select` selects the default Click tool | view state only; status-bar mirror `MeshSelectionToolStatusPresenter` (`meshstudio-box-selection.md` F6) |
| `WeldVerticesCommand` / `CompactVerticesCommand` / `FlipNormalsCommand` | Commands `weld_vertices` / `compact_vertices` / `flip_normals`, group `Mesh`, `LongRunning \| Undoable` | worker edits through `runMeshWorkerEdit()` with progress/cancellation (`meshstudio::Kit` operations in `Operations.hpp`) |
| `WeldVerticesOperation` / `CompactVerticesOperation` / `FlipNormalsOperation` | Kit `Operation` subclasses wrapping the three cleanup functions | `kit/sdk/meshstudio/kit/*Operation.hpp` |
| `RenameNodeCommand` | Command `rename_node`, group `Mesh`, `Undoable`; required `node` (int) and `name` (non-empty string); edits a working copy | `RenameNodeCommand.hpp`; dispatch also used by the Properties panel |
| `kit::renameNode` / `RenameNodeOperation` | Copy-and-replace the node array with the new name, keeping shared meshes/materials; refuses out-of-range node, no-op when unchanged | `Operations.hpp`, `RenameNodeOperation.hpp` |

### 4.2 View and ribbon

| Interface | Contract | Notes |
|---|---|---|
| `MeshRenderView::selectedNodes()` / `selectNode(index, mode)` / `selectNodes(indices, mode)` | Ordered model-node set; unknown scene indices are dropped; `Replace` with an empty list clears the node set in the Node domain | view state owned by `MeshSelection`; survives a rebuild, stale indices are removed |
| `MeshSelection::selectedNodes()` / `selectNode` / `selectNodes` / `clearNodeSelection` | Headless ordered `SelectionSet<std::uint32_t>` with `Replace`/`Add`/`Toggle`/`Remove`; Node/Triangle exclusive domains | `MeshSelection.hpp`; no Qt/graphics dependency |
| `MeshSelection::selectTriangles(triangles, mode)` / `selectedTriangles()` | Batch triangle replacement plus the same `Replace`/`Add`/`Toggle`/`Remove` modes; sorted `TriangleRef` set | mirrors `selectNodes()`; clears the node group for non-`Remove` modes |
| `MeshVisibility::setVisible` / `isVisible` / `showAll` / `visibleNodes` / `unselectedNodesToHide` | Hidden model-node set, effective visibility walk (hidden subtree excluded) and the static minimal hide plan that isolates selected subtrees plus their ancestor paths | `MeshVisibility.hpp`; headless, no scene/UI dependency; the plan does not read the current hidden set |
| `selectionFrameBox(model, scene, selection)` | World box of the selected node set (union of scene node boxes), or selected triangles' world box when no node is selected | `MeshFraming.hpp`; no camera or render control |
| `selectionpopulation::visibleNodePopulation` / `visibleEntryPopulation` / `visibleTrianglePopulation` / `hasVisiblePopulation` / `pruneHiddenSelection` | Derives effectively visible nodes, entries with faces, and triangles from model/scene/visibility; prunes hidden selection with `SelectionMode::Remove` keeping the active domain | `MeshSelectionPopulation.hpp`; headless of Qt (reads the built scene table), shared by selection commands, availability and hiding |
| `MeshRenderView::frameSelection()` | Frames the selected nodes' union world box or the selected triangles' world box; false when nothing valid to frame | `MeshRenderView.hpp` |
| `MeshRenderView::setNodeVisible(index, visible)` / `isNodeVisible` / `hasHiddenNodes` / `visibilityChanged` | Sets a node's own flag, hides/shows its scene subtree, prunes hidden selection through `SelectionMode::Remove` (active domain retained), fires `visibilityChanged` once after the final state | `MeshRenderView.hpp`; `showAll()` also fires the signal when it clears a non-empty hidden set |
| `MeshRenderView::showAll()` / `visibleNodes()` | Clears hidden set and shows every scene node; returns effectively visible model node indices (delegates to `MeshVisibility`) | view state only; hidden subtrees excluded |
| `MeshRenderView::hideSelectedNodes()` / `hideUnselectedNodes()` | Snapshot the selected node set and hide it (`hideSelectedNodes`) or hide every branch outside the selected subtrees and ancestor paths (`hideUnselectedNodes`); both apply the hidden set in one batch (one prune, one `visibilityChanged`, one frame); false when nothing is selected | shared by `hide_selected` / `hide_unselected`, their `H` / `Shift+H` window shortcuts and Structure visibility actions |
| `MeshRenderView::hasVisiblePopulation()` | Tests whether the active domain has any effectively visible node/triangle without building the triangle list | delegates to `MeshSelectionPopulation`; used by `select_all`/`invert_selection` availability |
| `MeshRenderView` box-selection facade | `hasBoxSelectablePlacement()`, `selectionTool()`, `setSelectionTool()`, `selectionToolChanged`, `cancelRegionGesture()`, `selectInRegion()`; view state only, applies through `MeshSelection`/`applySelectionChange()` | `MeshRenderView.hpp`; gesture, query, resolver and overlay are `meshstudio-box-selection.md` §2.5-§2.7 |
| `MeshRenderView::selectAll()` / `invertSelection()` | Replace the active domain's selection with every effectively visible element or its complement; false when the visible population is empty | view state only; delegates populations to `MeshSelectionPopulation` |
| Command `availability()` overrides | `undo_edit`, `redo_edit`, `reload_document`, `select_all`, `box_select`, `click_select`, `invert_selection`, `clear_selection`, `delete_triangles`, `frame_selection`, `hide_selected`, `hide_unselected`, `show_all` answer `NotApplicable` with detail when their live state is empty | `commands/*Command.{hpp,cpp}`; same reason/status as the body refusal |
| `MeshAvailabilityRefresh` | Binds the central document host's current mesh view and calls `CommandManager::notifyAvailabilityChanged()` on selection, active-domain, selection-tool or visibility changes and on `currentViewChanged` | `MeshAvailabilityRefresh.hpp`; owned by `MeshStudioPlugin` until unload |
| `MeshSelectionToolStatusPresenter` | Status-bar item `meshstudio.statusbar.selection_tool` (right side, role `Document`, provider `meshstudio`, title `Selection tool`, overflow `kOverflowPriorityAction`) with an icon-only menu listing Click and Box Select from `kSelectionToolOptions`; a pick calls `MeshRenderView::setSelectionTool()`, the check and icon follow `selectionToolChanged` | `MeshSelectionToolStatusPresenter.{hpp,cpp}`; product-owned, withdraw by `removeItems("meshstudio")` on unload |
| `ExportCommand` `scope` | `all` \| `visible` \| `selected`; `visible` derives a temporary subset from the current view; `selected` includes every selected node's subtree or the selected triangles | `ExportCommand.cpp` |
| `describeSelection(document, selectedNodes, selectedTriangles)` | Returns `MeshPropertiesView` (`kind` None/Nodes/Triangles, `nodes` with index/name/transform/entries, triangle count) | `MeshProperties.hpp`; headless, no view or Qt dependency |
| `MeshPropertiesPanel` | Right-docked scrollable Control rendering `MeshPropertiesView` with section labels, monospaced transform grid, divider-separated entry blocks, selection/document/current-view signals, scroll-to-top on selection change and a single-node name editor dispatching `rename_node` (Escape restores) | `MeshPropertiesPanel.hpp`; icon `kPropertiesPanelIcon`; no clear button, empty-document prompt |
| `MeshInfoPanel` / `MeshStructurePanel` | Document/geometry sections and node tree with self-visibility checkboxes, size footer and `visibilityChanged` mirror; double-click selects and frames a node, right-click opens the policy-filtered selection menu, and collapsed branches survive same-document content rebuilds; both follow the current document and rebind on `CentralDocumentHost::currentViewChanged` | `MeshInfoPanel.hpp`, `MeshStructurePanel.hpp`; `setCommandPolicy()` supplies the product policy |
| `hasMeshSelectionMenuCommands(policy)` / `populateMeshSelectionMenu(menu, policy)` | The selection context menu builder shared by the viewport provider and the Structure panel: Frame Selection, divider, Hide Selected, Hide Unselected, Show All; applies the product policy before creating command-bound `RibbonAction`s | `MeshSelectionMenu.hpp`; used with the generic `vn::appfw::gui::Menu` |
| `MeshPanelStyle.hpp` | Shared palette-driven panel margins, section labels, captions, wrapping value labels and dividers | used by the three panels |
| `MeshRenderView` keys | `Ctrl+A` selects all effectively visible elements of the active domain; `Ctrl+I` inverts it; `1`/`2` switch domain; `Escape` clears a non-empty selection | `MeshHighlight`/`MeshPickTool` keep these direct chords; the product shortcuts (`F`/`H`/`Shift+H`/`Alt+H`/`B`) are window actions, not view chords |
| `MeshShortcut` / `installMeshStudioShortcuts(window, policy)` | Product helper installing `F` (`frame_selection`), `H` (`hide_selected`), `Shift+H` (`hide_unselected`), `Alt+H` (`show_all`) and `B` (`box_select`) as window-level `QAction`s over command-bound `RibbonAction`s; a policy-withheld command gets no shortcut | `MeshShortcuts.hpp`; product-local, not appfw API; the plugin owns the returned vector and clears it on unload |
| `installMeshStudioRibbon(window, policy, panels)` | Adds Edit and View tabs; returns the View tab's `DockPanelToggles` owner or null | `MeshStudioRibbon.hpp`; View groups Select/Selection/Visibility/Navigate/Panels |
| `kInfoPanelIcon` / `kStructurePanelIcon` / `kPropertiesPanelIcon` | Panel picture resource paths | `MeshPanelIcons.hpp` |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

- `C1` An edit command runs its kit operation on the working copy from `MeshDocument::beginEdit()`, never directly on
  the document's model.
- `C2` A stale, foreign or model-less `EditRequest` is refused; the document's content, revision, history and dirty
  state do not change.
- `C3` A cancelled, refused or no-op operation commits nothing and consumes no history entry.
- `C4` Operations replace entries or create new mesh objects; they never mutate a mesh object a snapshot shares.
- `C5` Undo depth is bounded by `MeshDocument::kMaxHistoryDepth`; the oldest entries are dropped.
- `C6` `adoptSourceModel()` clears both history stacks and sets the adopted content as baseline; `markSaved()` only
  replaces the baseline and never announces.
- `C7` The product installs its close question and window close gate only in a widget host and clears both on unload.
- `C8` View commands and view state changes never call `commitChange()` and never enter history.
- `C9` `frame_selection` accepts a node set or triangle selection and refuses with `NotApplicable` when there is none.
- `C10` Ribbon tabs are added after `vine.tab.render` in Edit, View order; hidden commands yield no button and
  empty groups/tabs are omitted; the View tab orders Selection, Visibility, Navigate and Panels.
- `C11` Cleanup operations replace entries and never mutate a shared mesh; each is atomic on refusal/cancellation
  and preserves the concrete face layout.
- `C12` Weld never merges vertices with different texture coordinates or colours, and refuses a tolerance that would
  collapse every face; compact removes only unreferenced vertices; flip reverses winding and negates normals together.
- `C13` The visible export reads view visibility only and derives a temporary `ModelSubset`; hidden nodes and their
  subtrees are excluded; it never installs the subset or dirties the document.
- `C14` The properties snapshot is derived from the document model and view selection only; the panel renders
  translated labels and owns no state beyond its widget and signal connections. Its name editor is offered only for
  a single selected node and dispatches `rename_node`, restoring the field when the command refuses.
- `C15` Node rename replaces the node array through `beginEdit()`/`commitMeshEdit()` without mutating or copying mesh
  and material objects; `rename_node` and the panel editor are one write path, and an empty or unchanged name is not
  an edit.
- `C16` Selection commands operate on the active domain's effectively visible population (visible nodes, or triangles
  of entries drawn by visible nodes), replace only the active domain's selection, keep the active domain on clear, and
  never commit, dirty or spend history.
- `C17` A command's dynamic availability and its body give the same `NotApplicable` answer and detail for the same
  live state; availability reads state only and never mutates the document or view; bound ribbon items are refreshed
  through `notifyAvailabilityChanged()` without polling.
- `C18` Hiding prunes selection with `SelectionMode::Remove` (never switching the active domain), keeps triangles whose
  entry is still drawn by a visible node, and fires `visibilityChanged` after the state is final; a row's checkbox
  always states its own visibility flag (`N8` in `meshstudio.md`).
- `C19` Every scalable edit command runs its kit operation off the application thread under one progress scale and
  commits in the install stage; document undo/redo owns content snapshots only and never rebuilds a view or opens a
  progress scale; cancellation leaves the document and history untouched.
- `C20` Algorithm declarations expose only supported user decisions: a short `label` caption, a sentence
  `description` that states intent/units/choice meaning without duplicating numeric bounds, and a safe default shared
  with the kit options where one exists; no-parameter algorithms declare no set; face-scaling commands refuse a model
  with no faces before the click with one shared reason.
- `C21` View chords (`Ctrl+I`, `Ctrl+A`, `Escape`, `1`/`2`), the view-state command shortcuts (`F`, `H`, `Shift+H`,
  `Alt+H`, `B`) and Structure double-click change view state only and call the same view methods as the corresponding
  commands; collapsed branches are keyed by model node index, survive same-document content rebuilds, and reset when
  the panel shows a different document.
- `C22` Selection context menu entries are declared once in `MeshSelectionMenu.hpp` and added to a generic
  `vn::appfw::gui::Menu` as command-bound `RibbonAction`s after the product policy admits them; the viewport and
  Structure panel populate the same entries, the viewport appends only the framework action, and no surface creates
  its own `QMenu` for commands.
- `C23` The view-state shortcuts (`F`, `H`, `Shift+H`, `Alt+H`, `B`) are product-installed window-level `QAction`s
  over command-bound `RibbonAction`s, not a product key table or a framework shortcut type; the policy-withheld
  command gets no shortcut, they follow command availability and the user disable preference, stay out of text editors
  and are removed on unload; the view tool handler no longer handles those keys.

### 5.2 Requirements

- `R1` Every accepted edit advances the document revision once and triggers `changed` exactly once.
- `R2` A working copy captured before a later commit, undo, redo or adoption, issued by another document, or taken
  from an empty document / paired with a null edited model is refused on commit.
- `R3` `simplify` computes on the worker without touching the document and commits on the application thread inside
  the install stage; cancellation leaves the document unchanged.
- `R4` Undo restores the prior model including mesh objects shared by snapshots; redo restores the undone state.
- `R5` Undoing back to the saved baseline clears dirty; undoing past it or redoing away from it marks dirty; saving
  makes the current content the baseline.
- `R6` A reload clears undo/redo history and leaves the document clean with the adopted model as baseline.
- `R7` A dirty mesh document answers `canClose() == false`; clean, saved or undone-back-to-baseline documents answer
  true.
- `R8` The product close question resolves Save through the manager's save flow, Discard to allow, Cancel to refuse;
  quit checks busy commands first and dirty documents through the same question.
- `R9` `frame_selection` on a selected node set frames the union of their world boxes; with only triangles selected
  it frames the world box of their union and refuses when nothing valid is selected.
- `R10` `Escape` clears a non-empty selection and leaves the active selection domain unchanged; `hide_selected` and
  `show_all` change view visibility only.
- `R11` The View tab orders Select (Click/Box Select tools), Selection (Select All/Invert Selection/Clear Selection),
  Visibility (Hide Selected/Hide Unselected/Show All), Navigate (Frame Selection) and Panels toggles, and the Edit tab
  orders Document, Modify, Refine and Cleanup document-edit groups.
- `R12` Every mutating content command declares `CommandFlags::Undoable`.
- `R13` The smooth-normal operation replaces the entry's mesh object, leaving an older snapshot's normal channel
  unchanged.
- `R14` `weld_vertices` merges coincident vertices within tolerance when the selected UV/colour seam rules agree
  (both `preserve` by default), reports `changed == false` when nothing merges, and refuses an invalid tolerance or
  total face collapse without touching the model.
- `R15` `compact_vertices` drops unreferenced vertices, remaps indices and preserves channels and face layout; a
  model with no unused vertex answers `changed == false`.
- `R16` `flip_normals` reverses each face's winding and negates valid normals on triangle/quad/mixed entries; a model
  with no faces refuses.
- `R17` `export --scope visible` writes only the effectively visible nodes, refuses without a view or visible geometry,
  and leaves the document clean and its source unchanged.
- `R18` The Properties panel follows document and selection changes: a selected node shows its name, transform and
  entry mesh/material/count/channel facts, a multi-node selection shows the count and one summary per node, a triangle
  selection shows its count, and clearing selection shows the empty prompt.
- `R19` `rename_node` changes a node's name on a working copy, is undoable, refuses an out-of-range node and reports
  `changed == false` on an unchanged name; the Properties panel dispatches it for a single selected node and restores
  the field when the call is refused or the typed name is empty.
- `R20` `select_all` and `invert_selection` operate on the active domain's visible population (hidden nodes and their
  subtrees excluded); `clear_selection` clears both domains and keeps the active domain; `box_select` toggles the
  view's Box selection tool against the default Click tool and `click_select` selects Click, both refusing only
  without a view; `Ctrl+A`
  selects all visible; these view commands leave the document clean and history empty.
- `R21` `undo_edit`, `redo_edit`, `reload_document`, `select_all`, `box_select`, `click_select`, `invert_selection`,
  `clear_selection`, `delete_triangles`, `frame_selection`, `hide_selected`, `hide_unselected` and `show_all` answer
  unavailable with a reason when their live state is empty (`canUndo`/`canRedo`, no source, empty visible
  population, empty selection, no selected node or triangle, no hidden node);
  `MeshAvailabilityRefresh` announces view selection/domain/selection-tool/visibility and current-view changes to
  `CommandManager::notifyAvailabilityChanged()`.
- `R22` Hiding a node prunes it (and its selected descendants, and selected triangles on entries no visible node draws)
  from the selection without changing the active domain, fires `visibilityChanged`, and the Structure panel's
  checkboxes follow both Hide/Show All commands and direct view calls; `hide_selected` snapshots the selected node
  list before hiding mutates it and applies it in one batch (one prune, one announcement, one frame);
  `hide_unselected` keeps each selected node's subtree and its ancestor path visible,
  hides every other branch at its topmost unselected node, prunes once and announces once (a no-op re-run announces
  nothing).
- `R23` `simplify`, `generate_normals`, `delete_triangles`, `merge`, `weld_vertices`, `compact_vertices` and
  `flip_normals` run on a worker with one progress scale and atomic cancellation; the install stage covers the
  document commit and view rebuild; `undo_edit` / `redo_edit` restore document content only and stay synchronous.
- `R24` `simplify`, `generate_normals`, `weld_vertices`, `merge` and `export` declare the labels, intent
  descriptions, defaults, choices and constraints in `2.10`; every declared option is read by its command and kit
  operation; `compact_vertices`, `flip_normals` and `delete_triangles` declare no parameters; `simplify`,
  `generate_normals`, `weld_vertices`, `compact_vertices`, `flip_normals` and `merge` answer `NotApplicable` with
  "The model has no faces" on a face-less model.
- `R25` The `F` shortcut frames the current selection, `H` hides every selected node, `Shift+H` hides every unselected
  node, `Alt+H` shows all hidden nodes, and `Ctrl+I` inverts the active domain's visible selection; these actions and a
  Structure row double-click leave the document clean and spend no history, and a same-document Structure rebuild
  keeps collapsed branches collapsed.
- `R26` The viewport and Structure context menus list Frame Selection, Hide Selected, Hide Unselected and Show All
  through the product policy and command binding; the viewport appends `Fit to window`; right-clicking an unselected
  Structure row selects it first while an already-selected row keeps the multi-row selection.
- `R27` `F`, `H`, `Shift+H`, `Alt+H` and `B` are installed as window-level command shortcuts and removed when the
  plugin unloads; a disabled command leaves its key to the focused control and the Structure/Properties focus does not
  disable them.

### 5.3 Invariants

- `N1` Dirty is derived from structure equality with the baseline; no boolean is toggled independently of content.
- `N2` Every installed content change announces `changed` exactly once, after the content and dirty flag are
  consistent.
- `N3` Snapshots are shallow: nodes and entries are copied; meshes and materials are shared.
- `N4` View state (selection, visibility, camera, highlight) is owned only by the view and panels, never the document.
- `N5` A closed dock panel remains restorable through the View tab's toggle.
- `N6` Node selection is an ordered set of model indices; a single-node selection is a one-element set and the
  structure panel's extended selection is its multi-row mirror.
- `N7` A bound command item has no private enabled state: it greys and explains itself from `Command::availability()`
  and the framework's availability announcement; the command's own body still guards direct calls with the same
  refusal.
- `N8` A selection context menu entry is a view of its command: the viewport provider and the Structure panel call
  the same `populateMeshSelectionMenu()` builder on a generic `Menu`, and neither surface owns enable state.

## 6. Caveats and Traps

### 6.1 P1 Mutating a shared mesh in place corrupts history

- **How it fails**: an operation calls `mesh->setNormals()` or rewrites a buffer on a mesh that a snapshot or the
  baseline shares; undo restores the mutated bytes and dirty may read clean after an edit.
- **How to detect it**: keep a mesh handle before an edit, run the edit, compare the old handle's channels; the kit
  case `GeneratingSmoothNormalsReplacesTheMeshInsteadOfMutatingASnapshot` pins the smooth-normal path.
- **How to prevent it**: replace the entry's mesh object in every operation; keep the replace-only rule in the
  operation contract and review new algorithms for in-place writes.

### 6.2 P2 A direct commitChange() skips the working-copy rule

- **How it fails**: code mutates `document->model()` directly and calls `commitChange()`, bypassing the revision check
  and risking in-place mesh writes.
- **How to detect it**: command code calls `commitChange()` instead of `commitEdit()`; a stale-request test has no
  command to exercise.
- **How to prevent it**: commands use `beginEdit()`/`commitEdit()` through `commitMeshEdit()`; direct `commitChange()`
  is reserved for tests and replace-only callers.

### 6.3 P3 Unattended close/question

- **How it fails**: a script or server host closes a dirty document with no one to answer; silently discarding loses
  work, and blocking on a dialog hangs.
- **How to detect it**: `UserIO::isInteractive()` is false in a headless run; the shared question returns `Cancel`.
- **How to prevent it**: keep `canClose()` refusing dirty content and let the shared question answer cancel when no
  user is present; a headless caller that really wants to discard closes explicitly after saving or uses the console's
  own discard spelling.

### 6.4 P4 View commands must stay dirty-free

- **How it fails**: a view or selection action calls `commitChange()` to refresh panels, marking the document dirty
  and spending an undo entry.
- **How to detect it**: after framing, hiding, showing all, selecting all, inverting or clearing the selection,
  `isDirty()` becomes true or history depth grows.
- **How to prevent it**: view and selection actions refresh highlights and request a frame only; panels follow the
  view signal, not a content change; the workbench and ribbon cases assert the document stays clean.

### 6.5 P5 Reload still discards edits without a prompt

- **How it fails**: a dirty document reloads and its history clears; the only recovery is the source file itself.
- **How to detect it**: edit, reload, check `canUndo() == false`.
- **How to prevent it**: documented gap; a reload confirmation using the shared close question is deferred rather
  than inventing a second prompt; `export` or save before reload until then.

### 6.6 P6 A live command fact nobody announces leaves the ribbon stale

- **How it fails**: a command's `availability()` reads selection, visibility or history, but the mutation path changes
  that fact without `notifyAvailabilityChanged()`; the bound button keeps its last enabled/tooltip state until some
  unrelated command runs.
- **How to detect it**: change the fact through every path (view API, panel, command, document close/open) and inspect
  the button state or count `availability_changed` notifications.
- **How to prevent it**: the owner of the fact announces once per change; `MeshAvailabilityRefresh` binds every view
  signal a command reads and the host's `currentViewChanged`; new selection/visibility mutators fire their product
  signal after the state is final. `CommandBinding` already refreshes on document current changes and command
  execution.

## 7. Rejected Options

| # | Option | Reason | ADR |
|---|---|---|---|
| D1 | A framework-owned undo stack | `G2`: the document owns content and history; other products own their own snapshot model | `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` |
| D2 | Commands mutating the live document and snapshotting at the start of the body | `G10`, `G11`: a failed/cancelled run needs rollback discipline, and a worker would touch live document state; working copies make cancellation and staleness free | `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` |
| D3 | Deep-copying the whole model per snapshot | `G14`: snapshots would cost O(vertices) per click; structure snapshots plus replace-only operations cost O(#entries) | `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` |
| D4 | A product-specific quit dialog or framework quit question | `G2`, `G7`: the framework owns the close/quit order and the shared `ProductSession` owns the policy and save-as flow | `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | Accepted edits advance revision and announce once; stale, foreign and model-less requests are refused without touching document or history | `MeshStudioWorkbenchTest.UndoRedoRestoresTheModelAndDirtyFollowsTheSavedBaseline`, `MeshStudioWorkbenchTest.AStaleEditIsRefusedAndLeavesTheDocumentUntouched`, `MeshStudioWorkbenchTest.AnEditRequestIsBoundToItsDocumentAndRefusesMissingModels`, `MeshStudioTest.AModelEditAnswersAndAnnouncesFromOnePlace` |
| T2 | Smooth normals replace the mesh object and leave a shared snapshot unchanged | `MeshOperationsTest.GeneratingSmoothNormalsReplacesTheMeshInsteadOfMutatingASnapshot` |
| T3 | Bounded history keeps at most `kMaxHistoryDepth` snapshots | `MeshStudioWorkbenchTest.BoundedHistoryDropsTheOldestSnapshots` |
| T4 | Undo/redo restore model content and the original mesh pointer across several edits, new edits clear redo, and dirty follows the baseline across save | `MeshStudioWorkbenchTest.UndoRedoRestoresTheModelAndDirtyFollowsTheSavedBaseline`, `MeshStudioWorkbenchTest.UndoRedoRestoresMultipleEditsAndNewEditClearsRedo` |
| T5 | Reload/adoption clears both undo and redo history and makes the adopted content baseline | `MeshStudioWorkbenchTest.AdoptingTheSourceClearsHistoryAndTheBaseline`, `MeshStudioWorkbenchTest.AdoptingTheSourceClearsRedoHistoryToo`, `MeshStudioTest.AReloadedDocumentMatchesTheFileItWasOpenedFrom` |
| T6 | `undo_edit`/`redo_edit` map empty history to `NotApplicable` and restore/redo with `Success` | `MeshStudioWorkbenchTest.UndoRedoCommandsMapEmptyHistoryToNotApplicable` |
| T7 | `canClose()` follows dirty: false while dirty, true on clean/saved/undone baseline | `MeshStudioWorkbenchTest.DirtyDocumentsRefuseSilentClose` |
| T8 | The product close question and quit gate compile and wire through `ProductSession` | build of `vn_plugin_meshstudio`, `MeshStudioPlugin::installCloseQuestion` / `installQuitQuestion` |
| T9 | Failed reload leaves model, dirty flag and source unchanged | `MeshStudioTest.AFailedReloadLeavesTheDocumentAsItWas` |
| T10 | Frame selection frames a selected triangle in world space without dirtying the document | `MeshStudioWorkbenchTest.FrameSelectionFramesASelectedTriangleInWorldSpace` |
| T11 | Escape clears node and triangle selections and keeps the active domain | `MeshStudioWorkbenchTest.EscapeClearsTheSelectionWithoutTouchingTheDocument` |
| T12 | Hide selected, hide unselected and show all change visibility only; hiding prunes the hidden selection and refreshes the Structure checkboxes | `MeshStudioWorkbenchTest.HideSelectedAndShowAllAreViewCommandsThatLeaveTheDocumentClean`, `MeshStudioWorkbenchTest.HideUnselectedIsolatesTheSelectedSubtreeAndLeavesTheDocumentClean`, `MeshStudioStructureTest.HideUnselectedKeepsTheSelectedSubtreeAndMirrorsThePanel`, `MeshStudioStructureTest.HidingMirrorsIntoThePanelAndPrunesTheHiddenSelection` |
| T13 | Node framing still works, frames the union of several selected nodes and refuses without a selection | `MeshStudioStructureTest.TheFrameSelectionCommandRefusesWithoutASelectionAndFramesWithOne`, `MeshStudioStructureTest.FrameAndHideActOnEverySelectedNode`, `MeshStudioTest.FramingANodeAimsTheCameraAtItsBox` |
| T14 | Edit and View tabs, task-group order and labels, hidden-command/empty-group rules | `MeshStudioRibbonTest.AddsTheEditAndViewTabsAfterTheShellsRenderTab`, `MeshStudioRibbonTest.ACommandTheProductHidesGetsNoButtonAndAnEmptyGroupDropsTheTab` |
| T15 | View tab panel toggles follow panel collapse/restore, every panel picture resolves, and every ribbon button carries an icon | `MeshStudioRibbonTest.TheViewTabOffersBothPanelsAndFollowsAClose`, `MeshStudioRibbonTest.EveryPanelPictureResolves`, `MeshStudioRibbonTest.EveryRibbonButtonCarriesAPicture` |
| T16 | The worker-run `simplify` command computes on a working copy, commits once and undoes back to the pre-edit model | `MeshStudioWorkbenchTest.SimplifyRunsOnAWorkingCopyAndUndoesTheCommit` |
| T17 | Weld merges matching duplicates, keeps UV seams by default, can merge across them when asked, refuses total collapse and is a no-op on already welded input | `MeshOperationsTest.WeldVerticesMergesCoincidentPositionsButKeepsUvSeams`, `MeshOperationsTest.WeldVerticesCanMergeAcrossUvSeamsWhenAsked`, `MeshOperationsTest.WeldVerticesRefusesAToleranceThatRemovesEveryFace` |
| T18 | Compact drops unused vertices, remaps indices and is a no-op when none are unused | `MeshOperationsTest.CompactVerticesDropsUnusedVerticesAndRemapsIndices` |
| T19 | Flip reverses winding and negates normals; cleanup commands commit through the workbench and undo | `MeshOperationsTest.FlipNormalsReversesWindingAndNegatesNormals`, `MeshStudioWorkbenchTest.CleanupCommandsCommitThroughTheWorkbenchAndUndo` |
| T20 | Visible export writes only unhidden nodes and leaves the document clean | `MeshStudioWorkbenchTest.ExportVisibleScopeExportsOnlyUnhiddenNodes` |
| T21 | Properties extraction yields node/entry facts and the panel mirrors single-node, multi-node, triangle and empty selection states, explains an empty document, and offers no clear button on the name field | `MeshStudioWorkbenchTest.PropertiesPanelMirrorsSelectionAndShowsNodeEntries` |
| T22 | `rename_node` changes a node name on a working copy, is undoable, keeps mesh identity, refuses an out-of-range node and no-ops on the same name; the panel dispatches it and restores on refusal | `MeshOperationsTest.RenameNodeChangesTheNodeNameAndReportsNoOpAndRefusal`, `MeshStudioWorkbenchTest.PropertiesPanelRenamesTheSelectedNodeThroughTheUndoableCommand` |
| T23 | Node selection is an ordered set mirrored by the structure panel; frame, hide, merge and export act on every selected node; visibility and framing rules are headless-tested | `MeshSelectionTest.NodesFormADeterministicSetWithTheSharedModes`, `MeshStudioStructureTest.ThePanelAndViewCarryAMultiNodeSelectionSet`, `MeshStudioStructureTest.FrameAndHideActOnEverySelectedNode`, `MeshStudioStructureTest.MergeCommandFlattensSeveralSelectedNodesIntoOne`, `MeshStudioTest.ExportCommandExportsSelectedNodeAndTriangle`, `MeshVisibilityTest.*`, `MeshFramingTest.*` |
| T24 | Selection commands cover the visible active-domain population, exclude hidden subtrees, invert against that population, clear while keeping the domain, bind `Ctrl+A`, and never dirty or spend history | `MeshSelectionTest.TrianglesFormADeterministicSetWithTheSharedModes`, `MeshStudioWorkbenchTest.SelectAllInvertAndClearCommandsCoverTheVisibleActiveDomain` |
| T25 | Live command availability greys selection/visibility/history-dependent commands with reasons, enables on state changes, refreshes the ribbon on view selection/domain/visibility changes, and hiding prunes selection and mirrors the checkboxes | `MeshStudioWorkbenchTest.CommandsGreyOutWhenTheirSelectionVisibilityOrHistoryIsEmpty`, `MeshStudioWorkbenchTest.TheAvailabilityRefreshAnnouncesViewStateChanges`, `MeshStudioWorkbenchTest.FaceAlgorithmsGreyOutWhenTheModelHasNoFaces`, `MeshStudioStructureTest.HidingMirrorsIntoThePanelAndPrunesTheHiddenSelection` |
| T26 | scalable edit commands run on a working copy on a worker with progress and atomic cancellation; a cancelled operation leaves every mesh untouched and undo/redo remain content-only | `MeshOperationsContextTest.WeldVerticesReportsAMonotonicFractionThatReachesOne`, `MeshOperationsContextTest.ProgressAwareEditsReportMonotonicFractionsThatReachOne`, `MeshOperationsContextTest.ProgressAwareEditsCancelWithoutTouchingTheModel`, `MeshStudioWorkbenchTest.ScalableEditCommandsDeclareLongRunningAndUndoable`, `MeshStudioWorkbenchTest.SimplifyRunsOnAWorkingCopyAndUndoesTheCommit`, `MeshStudioWorkbenchTest.CleanupCommandsCommitThroughTheWorkbenchAndUndo`, `MeshStudioStructureTest.DeleteTrianglesConsumesTheViewSelectionAndPrunesTheEntry`, `MeshStudioStructureTest.MergeTheSelectedNodeAndSelectTheMergedNode` |
| T27 | algorithm declarations expose the supported parameters with labels, intent descriptions, choices, constraints and safe defaults; the kit honors smooth weighting, auto crease angle, boundary locking and weld seam modes; parameterless cleanup runs without parameters; a face-less model greys every face-scaling command with one reason | `MeshStudioWorkbenchTest.AlgorithmParametersCarryLabelsAndSafeDefaults`, `MeshStudioWorkbenchTest.FaceAlgorithmsGreyOutWhenTheModelHasNoFaces`, `CommandParameterDialogTest.EveryRowCarriesTheDescriptionAsTooltip`, `MeshOperationsVocabularyTest.OptionTokensRoundTripToTheirEnums`, `MeshOperationsTest.SmoothNormalWeightingChangesTheVertexNormal`, `MeshOperationsTest.SmoothNormalsJoinPerCornerVerticesAtTheSamePosition`, `MeshOperationsTest.AutoNormalsSplitAtTheCreaseAngleAndStayStable`, `MeshOperationsTest.SimplificationCanLockTheBoundary`, `MeshOperationsTest.WeldVerticesCanMergeAcrossUvSeamsWhenAsked` |
| T28 | the F/H/Shift+H/Alt+H window shortcuts frame, hide, isolate and show through the command binding and Ctrl+I inverts through the view chord; Structure double-click selects and frames a node; collapsed branches survive a same-document content rebuild | `MeshStudioWorkbenchTest.ViewChordsFrameHideShowAndInvertWithoutTouchingTheDocument`, `MeshStudioStructureTest.DoubleClickingANodeRowFramesItInTheView`, `MeshStudioStructureTest.CollapsedBranchesSurviveAContentRebuild` |
| T29 | The viewport and Structure panel populate the same generic menu with command-bound selection entries, the viewport appends `Fit to window`, a right click on an unselected row selects it, and the product policy withholds hidden commands | `MeshStudioWorkbenchTest.TheViewportRightClickOffersTheSelectionCommandsAndFitToWindow`, `MeshStudioStructureTest.RightClickSelectsAnUnselectedRowAndOpensTheSelectionMenu`, `MenuTest.*` |
| T30 | the product view-state shortcuts (including `B` for `box_select`) are product-installed window actions over command bindings, valid and removable, and a shortcut follows availability, dispatch and cleanup | `MeshShortcutTest.MeshStudioInstallsTheProductShortcutsOnTheWindow`, `MeshShortcutTest.ShortcutFollowsCommandAvailabilityAndDispatches`, `MeshShortcutTest.InvalidKeyInstallsNothingAndDestructionRemovesTheAction`, `MeshBoxSelectionTest.ShortcutsAndRibbonBindTheOneBoxSelectAction` |

## 9. Status and Evolution

### 9.1 Current Status

Landed: `MeshDocument` working-copy edit requests with revision-checked commit, bounded undo/redo with baseline dirty
tracking, copy-on-write smooth normals, command result mapping through `commitMeshEdit()`, `undo_edit`/`redo_edit`
commands, `MeshCloseQuestion` wired into the plugin (close and quit), multi-node selection (`MeshSelection` ordered
node set, structure-panel extended selection, headless `MeshVisibility`/`MeshFraming`), triangle-aware
`frame_selection` over the selected node set or triangles, Escape clear, `hide_selected`/`hide_unselected`/`show_all` with selection
pruning and a visibility signal mirrored into the Structure panel, `select_all`/`invert_selection`/`clear_selection`
and `Ctrl+A`/`Ctrl+I`, Structure double-click framing and collapse retention, the product Edit and View tabs with
their task groups and panel toggles, live command availability through `Command::availability()` and
`MeshAvailabilityRefresh`, the window-level `F`/`H`/`Shift+H`/`Alt+H` command shortcuts, the refreshed icon set, the
shared panel style with the scrollable Properties sheet, the undoable `rename_node` command, the View tab's
selection tools (`click_select`/`box_select`, the checkable ribbon buttons, the `B` shortcut toggle and the
`Selection tool` status-bar item; the box-selection pipeline is in `meshstudio-box-selection.md`).

### 9.2 Known Gaps and Backlog

- Further cleanup/repair operations (degenerate/duplicate faces, hole filling, boundary/non-manifold detection) and
  transforms are not part of this round.
- Reload is not confirmed and is not undoable; it clears history by design (P5). A reload prompt would reuse the one
  shared close question (`../backlog/meshstudio.md` — a trigger-gated item when the product needs it).
- Box selection is implemented (`meshstudio-box-selection.md`); selection grow/shrink remains backlog (`M20`);
  transform editing needs `M15`; material/attribute editing is `M23`; stable element ids are `M13`; derived adjacency
  is `M10`. Multi-node selection, selection commands, the Properties panel and node rename are implemented (`F10`,
  `F11`, `F12`).
- Save/Save As still writes through the shell's synchronous format write; export remains synchronous.

### 9.3 Compatibility and Migration

Product-internal APIs changed: `MeshDocument` gained `EditRequest`/`beginEdit()`/`commitEdit()`/`revision()` and
history methods, and `commitMeshEdit()` now takes an `EditRequest`. `MeshStudioRibbon`'s installer returns the panel
toggle owner and accepts the docked panels. `MeshDocument::canClose()` now recommends the base dirty rule instead of
always allowing; the product's close question answers the resulting refusal. `MeshRenderView` replaced `selectedNode()`
with `selectedNodes()` and `selectNodes()` (single-node callers pass `selectNode`), and `MeshPropertiesView` now holds
a node list (`nodes`, `singleNode()`, `node()`). `rename_node` is a new additive command and `kit::renameNode` /
`RenameNodeOperation` are additive kit symbols. Kit ABI is now **8**: revision 8 adds the shading/crease-angle/
weighting choices to `GenerateNormalsOptions`, the boundary choice to `SimplifyOptions` and the UV/colour seam choices
to `WeldOptions` (`meshstudio.md` 4.1); the smooth-normal behaviour change keeps the same signature but replaces the
mesh object. Selection additions: `MeshSelection::selectTriangles()`
and `MeshRenderView::selectAll()` / `invertSelection()` are additive, and `select_all`, `invert_selection`,
`clear_selection` are new additive commands. `MeshPanelStyle.hpp` is a product-internal header; the panel layout and
current-view subscriptions change no public API outside the plugin. `MeshRenderView` adds `hasVisiblePopulation()`,
`hasHiddenNodes()`, `hideSelectedNodes()`, `hideUnselectedNodes()` and the `visibilityChanged` signal; the view keeps
`Ctrl+A`/`Ctrl+I`/`Escape`/`1`/`2` chords, the window gains the product-installed `F`/`H`/`Shift+H`/`Alt+H`
command shortcuts, the Structure panel adds node double-click framing, collapse retention and its context menu, and
command descriptions name the matching shortcuts; `click_select`, `box_select` and the `B` shortcut are additive
(`meshstudio-box-selection.md` 9.3); hiding now prunes hidden selection; the listed commands override `availability()` with
the same refusals their bodies already answered; `MeshAvailabilityRefresh.hpp` is a product-internal helper owned by
the plugin; the Properties `Name` field drops its clear affordance and the sheet scrolls to the top on selection
change. `MeshDocument::EditRequest` adds the issuing `owner` field, and
`commitEdit()` refuses a foreign, empty-document or null-edit request without changing state. The kit ABI is 8 after
the option-struct additions.

## 10. References

### 10.1 Code

- `src/apps/meshstudio/plugins/meshstudio/src/MeshDocument.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/commands/MeshCommandSupport.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/commands/MeshEditSupport.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/commands/MeshViewSupport.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/commands/Mesh{Undo,Redo}EditCommand.{hpp,cpp}`
- `src/apps/meshstudio/plugins/meshstudio/src/commands/RenameNodeCommand.{hpp,cpp}`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshCloseQuestion.{hpp,cpp}`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshRenderView.hpp`, `MeshSelectionMenu.hpp`, `MeshShortcuts.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshSelection.hpp`, `MeshSelectionPopulation.hpp`, `MeshVisibility.hpp`,
  `MeshFraming.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshProperties.hpp`, `MeshPanelStyle.hpp`, `MeshPropertiesPanel.hpp`,
  `MeshInfoPanel.hpp`, `MeshStructurePanel.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/commands/{FrameSelectionCommand,HideSelectedCommand,HideUnselectedCommand,ShowAllCommand,SelectAllCommand,InvertSelectionCommand,ClearSelectionCommand,BoxSelectCommand}.{hpp,cpp}`
- `src/apps/meshstudio/plugins/meshstudio/res/icons/*.svg`, `res/res.qrc`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshStudioRibbon.{hpp,cpp}`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshAvailabilityRefresh.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshPanelIcons.hpp`
- `src/apps/meshstudio/kit/src/GenerateNormals.cpp`, `RenameNode.cpp`, `RenameNodeOperation.cpp`

### 10.2 Documents and ADRs

- `meshstudio.md` 2.3 / 2.5 / 2.10 / 2.12 / 2.14 / 2.15 / 2.22 / 9.2
- `meshstudio-box-selection.md` 2.5 / 2.8 / F6
- `meshstudio-editing.md` 2.1 / 2.4 / 2.5 / 9.2
- `meshstudio-reload.md` 2.2 / 2.5 / 2.6 / 9.2
- `appfw-close-and-quit.md` 2.2 / 2.14 / 2.15
- `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md`
- `ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`

### 10.3 External Sources

- Blender's operator/undo session model and MeshLab's filter-plus-layer workbench, as read in
  `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md`.
