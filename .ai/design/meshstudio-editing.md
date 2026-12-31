# Mesh Studio — editing a structured model: element selection, triangle deletion and part merging

> **Status**: current (the editing commands are implemented; the operation layer, the view selection and the
> delete/merge commands are in place)
> **Last verified**: 2026-12-31
> **Scope**: how the product addresses and changes the CURRENT model's parts and triangles: the element
> address, triangle selection and its highlight, triangle deletion, and flattening selected parts into one
> part. It also states the two lower-layer adaptations those need (a leaf-to-entry row in `SceneBuild`, and
> channel adoption on `models::Mesh`). Undo/redo, the working-copy edit protocol and close protection are stated in
> `meshstudio-workbench.md`; this page excludes neighbour-based algorithms (edge collapse, grow selection),
> vertex/edge editing and importing another document.
> **Sources**: `Model.hpp`, `Mesh.hpp`, `TriangleMesh.hpp`, `SceneBuild.hpp`, `RayIntersection.hpp`,
> `Primitive.hpp`, `StateNode.hpp`, `Geometry.hpp`, `MeshExporter.cpp`, `MeshLoader.cpp`,
> `MeshDocument.hpp`, `MeshSelection.hpp`, `MeshHighlight.hpp`, `MeshScene.hpp`, `MeshRenderView.hpp`,
> `kit/src/`, and `ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md`.
> **Backlog**: `../backlog/meshstudio.md` (`M8`, `M9`), `../backlog/graphics.md` (`T91`).

## 1. Overview

### 1.1 Problem and background

The document already holds a structured model: a node tree whose nodes carry names and transforms, and a
flat entry list where each entry pairs a mesh with the material it uses (`Model.hpp`). The view can point at
a part (a model node index) and hide it, and `frame_selection` can aim at it. Nothing edits geometry, and the
only selectable thing is a whole part.

A user of a mesh tool expects the next step: select a few triangles in the viewport and delete them, or
flatten several parts of a hierarchical file into one, and keep the result in the document. MeshLab's face
selection plus its filters and layer flattening is the reference behaviour, not a reference data structure.

The types the edit has to work with are the opposite of MeshLab's editing kernel:

- `models::Mesh` is a GPU-facing channel set - positions, optional normals/texcoords/colours, optional
  corner indices - and states no face topology beyond `triangleCount()` / `triangleAt()`. It has no
  adjacency, no half-edge, no per-element flags and no explicit element ids.
- `MeshLoader` deliberately does not weld vertices (`aiProcess_JoinIdenticalVertices` is left out, with the
  measured OOM reason recorded beside the flag list), so a source may be a per-corner soup.
- `graphics::Geometry` shares the mesh's `sptr<const Buffer<T>>` channels without copying
  (`geometryFromMesh`), so the picture and the document are the same bytes.
- `sceneFromModel` records the scene node of every model node (`SceneBuild::nodes`) but not which entry a
  `Geometry` leaf draws.
- `RayIntersectionResult` already reports the hit geometry plus a `triangleIndex` and a `primitiveIndex`.
- A `MeshExporter` refuses a model with an empty mesh entry, and a draw whose smooth program reads vertex
  normal location 1 cannot be created without that channel.

### 1.2 Goals

- One address vocabulary for an edit: node (structure), entry (a mesh plus its material), triangle ordinal
  (an element).
- Select a triangle in the viewport, see it highlighted, and delete selected triangles from the document.
- Flatten the selected part (or the whole model) into one part, keeping each triangle's material and the
  model's world geometry.
- Keep the loader and the GPU path as they are: an import must not rewrite vertex data, and a displayed
  mesh must remain the document's own bytes.
- Every edit fits the undo rule already decided for the product: an Undoable command replaces model arrays
  and never mutates a mesh an older snapshot shares.

### 1.3 Non-goals

- No adjacency, half-edge or per-element flags in `models::Mesh`, and none added by the loader. A future
  algorithm that needs neighbours derives a topology table; it does not change the imported data.
- No vertex or edge editing, no hole filling, no re-parameterisation, no automatic vertex welding.
- No stable element ids across edits: a triangle is its current ordinal, and an ordinal renumbers.
- No cross-document merge in this round. Flattening parts and appending another model are two different
  operations (`2.5`); only flattening is designed here.
- No multi-node selection in the view yet. The operation takes a set of roots; the view supplies one node.

### 1.4 Conclusion in one sentence

**An edit is a rewrite of the model's own arrays addressed by (entry index, triangle ordinal); selection is
view state drawn as an overlay that shares the mesh's buffers; deletion rebuilds the entry's index stream
from its survivors; and merging bakes the selected subtrees into one node with one entry per material
identity - the only lower-layer changes are a leaf-to-entry row in `SceneBuild` and the ability of a mesh to
adopt published vertex channels.**

## 2. Design Points

### 2.1 An edit addresses the model's own three levels

- **What**: the vocabulary an operation takes is the model's, not the scene's or the file's:
  a **node** (name, transform, children, entry references - the structure), an **entry** (a mesh plus the
  material it uses - the surface), and a **triangle ordinal** within that entry (the element). The ordinal
  is the one `Mesh::triangleAt()` reports, which is also the primitive id a ray query reports; it
  addresses a triangle for every face layout, because a quad or mixed mesh uses the same triangulation
  rule at the renderer, the exporter and the operation boundary.
- **Why**: `G1`, `G4`, `G12` - all three already exist in `Model` and `Mesh`; inventing a parallel element
  type would duplicate them. `G13` - the model keeps identity and the mesh keeps geometry; a scene node
  pointer is presentation and must not be an edit address (it is rebuilt on every change).
- **Boundary**: the ordinal is per entry and per revision. It is not a durable id: a face edit renumbers
  the triangles after the removed ones, and every operation must state that (`N1`).

### 2.2 Element selection is view state addressed by (entry, triangle)

- **What**: the headless `MeshSelection` owns a deterministic `appfw::SelectionSet<std::uint32_t>` node set and a
  deterministic `appfw::SelectionSet<TriangleRef { entry index, triangle ordinal }>` triangle set beside the active
  `SelectionDomain`; it composes the shared `appfw::SelectionDomainState`/`SelectionMode`/`SelectionChange` mechanics
  (`appfw-selection.md`). `MeshRenderView` exposes that state through typed APIs/signals
  (`selectedNodes()`, `selectNode(index, mode)`, `selectNodes(indices, mode)`,
  `selectedTriangles()`, `selectTriangle()`, `selectTriangles()`) and `MeshPickTool` routes clicks/keys to it. Both
  domains are ordered sets with the same `Replace`/`Add`/`Toggle`/`Remove` modes, so a batch triangle selection is a
  `selectTriangles()` call rather than a loop from outside. The structure panel's extended selection is the multi-row
  mirror of the node set, and a single-node selection is a one-element set. A plain click selects the node it hits
  (replacing the set); a modified click in Node mode is
  the explicit `selectTriangleChord()` shortcut (clears the node selection, edits the triangle set, keeps Node active).
  Ctrl rather than Alt for the chord: the common Linux desktops bind Alt+left to moving the window, so an Alt chord
  is not reliably delivered to the application. The pick tool receives the click's `ModifierKey` from the input event
  (the router interprets no modifier, `graphics-interaction.md` 2.8); the view maps it with the shared
  `appfw::selectionModeFor()` (none=Replace, Shift=Add, Ctrl=Toggle, Ctrl+Shift=Remove). Rectangular (box)
  selection feeds the same two domain sets: the headless `MeshRegionSelection.hpp` resolver maps
  `Picker::pickRegion()` geometry facts to `Node` or `Triangle` candidates over the visible triangle-bearing
  placement population and `MeshRenderView::selectInRegion()` applies them through `MeshSelection`'s batch methods
  and the same `selectionModeFor()` modes; its query, gesture and overlay are stated in
  `meshstudio-box-selection.md`. The domain layout makes `Node` and `Triangle` two exclusive groups, so selecting in
  one clears the other and `Remove` only deletes from its domain. The view has active domain `SelectionDomain` (`Node` or `Triangle`, keys `1`-`2`): in Triangle domain a
  plain click replaces the triangle set and modified clicks apply the mode; Node domain keeps the explicit triangle
  chord. The selection commands (`select_all`, `invert_selection`, `clear_selection`; `meshstudio-workbench.md` F12)
  work on the active domain's effectively visible population — visible nodes, or every triangle of the entries drawn
  by visible nodes — and `Ctrl+A` in the view selects all visible elements of the active domain while `Ctrl+I`
  inverts them. The same view-only path carries `F` frame, `H` hide selected, `Alt+H` show all, and the Structure
  panel's double-click node framing (`meshstudio-workbench.md` F4).
- **Why**: `G13`, `G11` - clicking is "how the model is looked at", not "what the model is"; keeping it in the
  view leaves the document clean and costs no undo entry. `G4` - an entry index plus an ordinal is the model's own
  address, so a command can act on it without a scene pointer; the shared framework mode/domain mechanics give
  every chord and command one answer; and the chord has to be one the window system delivers (the Alt+left gesture
  belongs to the window manager on Linux).
- **Boundary**: selection mechanics come from `appfw::Selection.hpp` (`appfw-selection.md`), no selection state
  enters `graphics`, `models` or the document. The one identity the view needs is the leaf-to-entry row `SceneBuild`
  reports: one `(node index, entry index)` row per geometry leaf, written where the leaf is created. Reconstructing
  it from child order at the call site would be a second answer to a question the conversion already knows
  (`G1`). B-rep element selection is not part of MeshStudio (`ADR-2026-12-27-meshstudio-is-mesh-only.md`); BrepStudio
  owns occurrence/body/element domains over stable source identities (`brepstudio.md` 2.4).

### 2.3 The highlight is an overlay that shares buffers, on its own layer and depth offset

- **What**: `MeshHighlight` owns the scene side of the highlight: for each selected entry it builds a small
  `Geometry` for every placement of that entry
  (each node that draws the entry, so the highlight appears wherever the data is drawn) that shares the
  leaf GEOMETRY's position and normal channels (by buffer handle - the mesh's own for a `TriangleMesh`, the
  triangulated copy for a quad or mixed source, so the overlay always matches what is drawn), carries an
  index buffer holding only the selected corners, uses the highlight material, and sits under a `StateNode`
  beside the leaf that sets both a dedicated layer bit and a polygon offset. A selected node highlights every own
  leaf across every scene-node occurrence of that model node (`MeshScene::nodeOccurrences()`), stopping at another
  model node's occurrence so a shared child's leaves are never folded into its parent's highlight. Removing or
  changing the selection rebuilds only those index buffers. A pick query is issued with a mask that excludes the
  overlay's layer.
- **Why**: `G10` - the overlay costs one index list and one command, never a vertex copy or a document
  edit; the existing `Geometry`/`Primitive`/`StateNode` vocabulary already supports shared channels, a
  per-primitive index span and a depth offset. `G7` - the complexity stays in the view that owns the
  picture, not in the model.
- **Boundary**: the overlay is scene content the view owns and drops on the next rebuild; it is never in
  the document and never saved. A mesh without a normal channel cannot be drawn by the built-in smooth
  stage, so the overlay (like the base draw) needs the channel the opener guarantees (`R8`); an internal
  producer of a document must follow the same rule.

### 2.4 Deleting triangles is an index-stream rewrite that shares the vertex channels

- **What**: a `TriangleRef` set is grouped by entry. For each affected entry the operation keeps every
  surviving triangle in source order and builds the entry's new face stream: an indexed mesh gets a new
  index buffer and adopts its existing position/normal/texcoord/colour channels unchanged; a non-indexed
  mesh becomes an indexed mesh that adopts the same vertex channels and carries the surviving corner
  indices, so its vertices are not rewritten either; a quad or mixed mesh is normalized to the
  `TriangleMesh` its own `toTriangleMesh()` produces. An entry with no surviving triangle is removed, and
  every node's `meshes` list is remapped. The operation reports `changed` when at least one triangle went.
- **Why**: `G10` - the edit costs what it changes (indices), not what it keeps (vertices); on a
  multi-million-vertex part that is the difference between an edit and a copy. `G4` - a deletion is defined
  by the triangles that remain, and the source order makes it deterministic. `G13` - the mesh owns its
  geometry; the operation replaces one mesh, it does not reach into a node or a scene.
- **Boundary**: no vertex or edge deletion, no boundary repair. The normal channel is carried as authored:
  deletion does not move a vertex, so it does not re-derive normals; a user who wants new normals runs
  `generate_normals` (this is the deliberate difference from simplification, which moves vertices - `N3`).

### 2.5 Merging parts is flattening, and materials become entries

- **What**: `mergeNodes(model, roots)` walks every selected subtree in @p roots (the view passes every selected node
  index), collecting each `(entry, world transform)` placement (a node referenced twice contributes twice). It drops
  a root whose ancestor is also selected, so a subtree is never baked twice. Each placement is baked: positions by the world transform,
  normals by its inverse-transpose, and the winding swaps when the linear part's determinant is negative.
  Triangles are grouped by material identity (`Material*`, with null as its own group). The result is one
  node, with an identity transform, added under the selected roots' nearest common ancestor, holding one
  entry per material: each entry's mesh gets its OWN compacted vertex arrays (only the vertices its
  triangles use) and its own index buffer. Entries no remaining node references are pruned; a single part
  with nothing to bake reports `changed == false`. A selection whose subtree contains a node that a
  surviving parent outside the selection also draws is refused with a message, because removing that node
  would silently remove the outside placement too.
- **Why**: `G1` - a `Model::Entry` is a mesh plus ONE material, so grouping by material is the only way to
  keep each triangle's shading without extending the model vocabulary; `G10` - one compacted vertex set
  per entry keeps the EXPORT honest (the exporter writes every stored vertex, so sharing one full baked
  array across entries would write the whole model once per material), and merging is a click, not a
  per-frame path; `G6` - the attribute rules are the ones `loadMerged` already states (white for a missing
  colour, all-or-nothing texture coordinates), so one merge rule serves both; `G2` - the operation lives in
  the product library and knows nothing about documents or views.
- **Boundary**: no per-face material index and no new entry type (`D3`). Compaction duplicates the vertices
  two material groups share - the price of one entry per material (`P9`). Merging two DOCUMENTS is append,
  not flatten: it rebases node and entry indices and attaches the source root, and it is a separate
  operation (backlog `M12`).

### 2.6 Import keeps the file's data; topology and selection are derived

- **What**: the loader is unchanged. No adjacency, no per-element flags and no element ids enter
  `models::Mesh`; a triangle is addressed by its ordinal. Selection is view state. When an algorithm needs
  neighbours, it builds a topology side table on demand and discards it when the mesh changes. Welding
  coincident vertices and compacting unused ones are explicit operations, never import side effects.
- **Why**: `G13` - adjacency and edit flags are not what the file said; they are derived facts or session
  state, and mixing them into the vertex data would make every loader, every operation and the GPU upload
  care about them. `G10` - the channels are shared with the renderer, so a flag channel would either ride
  into the vertex ABI or need a parallel structure kept in sync. `G14` - an edit happens on a click, not
  per frame: allocating new buffers on edit is the right cost, and it must not be paid by every frame's
  data layout.
- **Boundary**: the one `models` addition is a setter that ADOPTS a published vertex channel (the getters
  already hand the buffer out; `2.4` and `2.5` need to install one without a copy). It validates the
  component count and clears the cached box and triangle tree. It does not take a mutable buffer, and it
  does not change what a channel means.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Triangle selection and highlight | Ctrl+click toggles the triangle under the cursor; the selection is drawn by an overlay that shares the mesh's vertex channels | in place |
| F2 | Delete selected triangles | A command rebuilds each affected entry from its surviving triangles, prunes empty entries and remaps references | in place |
| F3 | Merge parts | A command flattens the selected subtree (or the whole model) into one node with one entry per material | in place |

### 3.2 F1 Triangle selection and highlight

- **Behaviour**: a plain click selects the part under the cursor (as today). Ctrl+click picks the triangle
  under the cursor and toggles it in the view's triangle set; in explicit Triangle mode a plain click replaces the
  triangle set with the clicked triangle and Ctrl+click toggles it. A click on nothing clears both selections.
  The view keeps the set across frames (not across content changes), rebuilds the highlight overlay when it
  changes, and emits `triangleSelectionChanged`.
- **Constraints**: `C1`, `C3`, `C6`.
- **Requirements**: `R1`, `R2`, `R8`.
- **Acceptance**: `T1`, `T2`.
- **Caveats**: `P1`, `P2`.

### 3.3 F2 Delete selected triangles

- **Behaviour**: `delete_triangles` (group `Mesh`, `document_types = { "mesh" }`, `needs_view`) reads the
  resolved view's triangle selection and calls `kit::deleteTriangles(model, refs)`. On `changed` it calls
  `commitChange()` once; the view clears its triangle selection in the rebuild that follows. A command with
  no view or no triangle selection answers `NotApplicable`.
- **Constraints**: `C2`, `C5`.
- **Requirements**: `R3`, `R4`, `R5`.
- **Acceptance**: `T3`, `T4`, `T5`, `T8`.
- **Caveats**: `P3`, `P5`, `P7`.

### 3.4 F3 Merge parts

- **Behaviour**: `merge` (group `Mesh`, `document_types = { "mesh" }`) declares a `Choice` parameter
  `scope` (`selection` default, `model`). `model` flattens the root; `selection` flattens all selected nodes'
  subtrees and needs the view, answering `NotApplicable` without a selected node. After a successful merge the view
  selects the merged node when a view is present.
- **Constraints**: `C4`, `C6`.
- **Requirements**: `R6`, `R7`, `R9`.
- **Acceptance**: `T6`, `T7`, `T9`.
- **Caveats**: `P4`, `P8`, `P9`.

## 4. Public Interface

The editing surface is in the product library and the view. The types the operations build on exist as before;
the names below are the surface this design fixed and the implementation landed.

| Interface | Contract | Notes |
| --- | --- | --- |
| `Model` | node tree plus entry list; setters replace the arrays | `Model.hpp` |
| `Model::Entry` | a mesh and its material | a material may be null |
| `Mesh` | channels plus optional indices; getters borrow, setters replace and announce the shape revision | `Mesh.hpp` |
| `Mesh::triangleAt` / `triangleCount` | the element ordinal and its corners for every face layout | the element id this design uses |
| `RayIntersectionResult` | hit geometry, `triangleIndex`, `primitiveIndex` | the pick input |
| `SceneBuild` | built scene tree plus `nodes` (model node to scene node) | grows `leaf_entries` |
| `MeshDocument` | `model()`, `commitChange()`, `changed` | the one content broadcaster |
| `MeshSelection` | node/triangle selection state and active `SelectionDomain` (`Node`/`Triangle`), with ordered node and triangle sets; `selectTriangles(triangles, mode)` mirrors `selectNodes()`; composes `appfw::SelectionDomainState`/`SelectionChange` | the headless owner of mesh selection and domain layout; no topology pairing or B-rep domains |
| `MeshRenderView` | `selectedNodes()`, `selectNode(index, mode)`, `selectNodes(indices, mode)`, `selectedTriangles()`, `selectTriangle()`, `clearTriangleSelection()`, `selectAll()`, `invertSelection()`, `selectionChanged` | view adapter for render control, picking signals and panel/command state |
| `MeshHighlight` | applies point/element selection to scene leaves through cached `MaterialInstance` bindings and overlays | owns highlight overlays and base-binding restore; never mutates model buffers |

New surface (landed), spelling fixed by the implementation:

```
// meshstudio::kit  (the algorithm library, header meshstudio/kit/Operations.hpp)
struct TriangleRef { std::uint32_t entry; std::uint32_t triangle; };
OperationResult deleteTriangles(vn::models::Model& model, std::span<const TriangleRef> triangles);

enum class MergeScope { Selection, Model };
struct MergeOptions { MergeScope scope{ MergeScope::Model }; };
struct MergeResult { OperationResult result; std::uint32_t node{ 0 }; };
MergeResult mergeNodes(vn::models::Model& model, std::span<const std::uint32_t> roots);

// vn::graphics  (SceneBuild.hpp)
struct LeafEntry { std::uint32_t node; std::uint32_t entry; };
// SceneBuild::leaf_entries: one row per geometry leaf, in creation order.

// vn::models  (Mesh.hpp)  - adopt a published channel, mirroring positionsBuffer() etc.
// A null or mis-sized buffer throws std::invalid_argument; adopting the same handle is a no-op.
void setPositionsBuffer(sptr<const Buffer<float>> values);
void setNormalsBuffer(sptr<const Buffer<float>> values);
void setTexcoordsBuffer(sptr<const Buffer<float>> values);
void setColorsBuffer(sptr<const Buffer<float>> values);

// meshstudio::MeshRenderView
using TriangleSelection = std::vector<TriangleRef>;
std::span<const TriangleRef> selectedTriangles() const;
void selectTriangle(std::uint32_t entry, std::uint32_t triangle, SelectionMode mode = SelectionMode::Replace);
bool selectAll();      // every effectively visible element of the active domain
bool invertSelection(); // complement within that visible population
void clearTriangleSelection();
vn::Signal<MeshRenderView&> triangleSelectionChanged;
```

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

- `C1` An element is `(entry index, triangle ordinal)`; the ordinal is the one `Mesh::triangleAt()`
  reports, and a pick reports the same number because the conversion hands the whole index buffer to the
  geometry's primitive 0.
- `C2` An edit rewrites the model's arrays (and the affected entries) and never writes through a published
  vertex channel; it announces success with exactly one `commitChange()`.
- `C3` Triangle selection is view state, is cleared on every content change, and a pick query excludes the
  highlight overlay's layer.
- `C4` A merge groups triangles by `models::Material` identity and writes one entry per distinct pointer;
  null is a group of its own; each triangle keeps the material it had.
- `C5` After an edit every entry is non-empty and referenced by at least one node - the exporter refuses an
  empty entry and an orphan would be written without being drawn.
- `C6` A face-changing edit normalizes a quad or mixed entry to an indexed `TriangleMesh`; the file's
  polygon face layout is not preserved across a destructive face edit.

### 5.2 Requirements

- `R1` Ctrl+click toggles the triangle under the cursor; a plain click in Node mode selects its node and clears the
  triangle selection (a plain click in Triangle mode replaces the triangle selection with the hit); a click on
  nothing clears both.
- `R2` The selected triangles are highlighted even when the base surface is behind other geometry at the
  same depth (polygon offset) and can be re-picked without the overlay stealing the hit.
- `R3` `delete_triangles` removes exactly the selected triangles, renumbers the survivors in source order,
  and leaves every other entry untouched.
- `R4` Deleting every triangle of an entry removes the entry and every reference to it; the document's
  counts drop accordingly.
- `R5` A triangle selection never survives the edit that changes ordinals; the view clears it in the
  rebuild the change causes.
- `R6` `merge --scope model` preserves the model's world-space box and total triangle count (within float
  error) and keeps each triangle under its material's entry.
- `R7` `merge --scope selection` bakes all selected subtrees and answers `NotApplicable` when the target
  view is not a model view or nothing is selected.
- `R8` A document produced or edited by the product carries a normal channel on every drawable mesh; the
  opener's rule is the model: no smooth draw without location 1.
- `R9` `delete_triangles` answers `NotApplicable` without a model view or a triangle selection; `merge`
  answers it for `selection` without one.

### 5.3 Invariants

- `N1` Ordinals are per entry and renumber after a face edit; no element id is stable across edits.
- `N2` A shared entry is one mesh: deleting triangles through one placement changes every node that draws
  it; a merge copies a placement, so an unselected placement keeps its own entry.
- `N3` Deletion keeps the authored normal channel - vertices do not move - and re-authoring normals stays
  `generate_normals`'s job.
- `N4` A merge never invents a material: a group whose triangles had none keeps none.
- `N5` Published vertex channels are immutable; an edit either adopts the published buffer or builds a new
  one.
- `N6` A merge refuses a selection whose subtree contains a node that a surviving parent outside the
  selection also draws; a selected ROOT may be lifted from ONE outside parent, and is refused when it is
  drawn from more than one (baking one placement and removing the node would lose the others). It never
  removes a placement the user did not select.

## 6. Caveats and Traps

### 6.1 P1 The highlight overlay is pickable

- **How it fails**: the overlay is a triangle geometry at the same depth as the base leaf, so a ray test
  returns the overlay; the leaf-to-entry lookup then finds nothing and the click reads as "empty space",
  deselecting the triangle the user meant to toggle.
- **How to detect it**: clicking a selected triangle twice deselects it; a click that visibly lands on a
  selected face selects nothing.
- **How to prevent it**: give the overlay's `StateNode` a dedicated layer bit and issue the pick with
  `kAllLayers & ~kSelectionLayer`; pin it with a test that clicks the same triangle twice.

### 6.2 P2 The overlay z-fights the base surface

- **How it fails**: selected triangles and their base draw occupy the same depth; depending on the zoom the
  highlight flickers or hatches.
- **How to detect it**: the selected face shows stripes or disappears at some distances.
- **How to prevent it**: set a `PolygonOffset` on the overlay's `StateNode` (the depth convention decides
  the sign); tune it once against the renderer's convention and record the values beside the constant.

### 6.3 P3 Stale ordinals after an edit

- **How it fails**: the view keeps ordinals from the pre-edit mesh; after the rebuild the same numbers name
  different triangles, so a second delete removes the wrong faces.
- **How to detect it**: the deleted region does not match the highlighted region.
- **How to prevent it**: clear the triangle selection on every content change (`C3`), and have the operation
  ignore an out-of-range ordinal rather than trusting the caller.

### 6.4 P4 A merge silently drops an attribute

- **How it fails**: a merge of parts where one lacks texture coordinates drops the UV channel whole (the
  `loadMerged` rule), so a textured node loses its mapping; a merge where one lacks normals has to author
  fresh normals, so authored hard edges become smooth.
- **How to detect it**: a textured part is drawn with a stretched or default mapping after the merge.
- **How to prevent it**: state the rule where the merge is invoked (all-or-nothing UVs, smooth re-authoring
  for missing normals); a user who needs the mapping keeps the nodes unmerged, and per-node filling is a
  backlog decision, not a hidden default.

### 6.5 P5 An empty entry breaks export

- **How it fails**: if deletion keeps an entry whose triangles all went, `export` refuses the whole model
  with "the model holds an empty mesh entry".
- **How to detect it**: the export fails immediately after a delete that emptied one part.
- **How to prevent it**: prune empty entries and remap node references in the same operation (`C5`); a test
  deletes every triangle of one part and exports the result.

### 6.6 P6 Editing a shared entry changes another part

- **How it fails**: two nodes can reference the same entry; deleting triangles through one of them changes
  the mesh both draw, which looks like an edit leaked to an unselected part.
- **How to detect it**: the other part loses the same triangles.
- **How to prevent it**: it is the data-identity rule (`N2`), not a defect; a merge does not have it because
  it copies. "Make this placement single-user" would be a separate operation and is in the backlog.

### 6.7 P7 The vertex count does not drop after a delete

- **How it fails**: the info panel's triangle count falls but its vertex count stays, because the deleted
  triangles' vertices are still stored (the edit shares the channel instead of repacking it). A user reads
  it as a bug.
- **How to detect it**: delete every triangle of a mesh and see the vertex count unchanged while the
  triangle count is zero.
- **How to prevent it**: state that vertices stay until an explicit vertex compaction (`compact_vertices`, whose
  `meshstudio-workbench.md` F7 removes unreferenced vertices), and keep the triangle count as the readout of what
  changed; `delete_triangles` removes the entry when its last triangle goes, so an emptied part disappears instead of
  leaving a vertex-only entry.

### 6.8 P8 A merge refuses a subtree that shares a node with an outside part

- **How it fails**: a model may reference one node from two parents. Flattening a subtree that contains
  such a node would remove the node, and the placement under the outside parent would vanish silently. The
  same loss follows from selecting a root drawn under two parents: it is baked once and removed from both.
- **How to detect it**: the merge answers `Failed` with a message naming the shared node; the outside part
  still draws its geometry.
- **How to prevent it**: the operation computes every parent; a selected root is allowed the ONE parent it
  is lifted from and refused for a second, and a descendant with any surviving outside parent is refused
  (`N6`). Normal imported trees have one parent and never see the check.

### 6.9 P9 A merge duplicates the vertices two material groups share

- **How it fails**: each material group's mesh is compacted on its own, so a vertex on the boundary of two
  materials is copied into both groups; the merged vertex count is higher than the source's.
- **How to detect it**: compare the source vertex total with the sum of the merged entries' `vertexCount()`.
- **How to prevent it**: this is the price of one entry per material (the alternative is a per-face
  material field, `D3`); it is bounded by the boundary and only paid once, and it keeps the exported file
  free of vertices no triangle of that entry uses.

## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | Per-element flags and adjacency in `models::Mesh` (the MeshLab/vcglib shape) | `G13`/`G10`: selection is not a file fact, and flags would ride into the vertex stream shared with the GPU or need a parallel structure kept in sync | `ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md` |
| D2 | A half-edge mesh as the document representation | `G10`/`G8`: today's operations need ordinals, not neighbours; an adjacency side table is the first step when an algorithm needs them | `ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md` |
| D3 | One entry carrying a per-face material index | `G1`/`G8`: extends the model vocabulary for one merge case; one entry per material identity keeps the shading with no new field | `ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md` |
| D4 | Mutating the picked mesh in place | Breaks the shallow-snapshot undo rule: an older snapshot shares that mesh, so the edit would rewrite history (`ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` 4) | `ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md` |
| D5 | Selection flags on `Model` | `G13`: a click would dirty the document, every loader and operation would have to ignore the flags, and the model would stop being what the file said | `ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | Ctrl+click selects the triangle under the cursor; a plain click selects the part and clears it | view test |
| T2 | A clicked triangle is highlighted and is not stolen by its own overlay (click twice keeps it selected) | view test |
| T3 | Deleting two of five triangles keeps the other three in source order and leaves other entries untouched | operation test |
| T4 | Deleting every triangle of an entry removes the entry and remaps the node's references, and export succeeds | operation test |
| T5 | A face edit on a quad mesh yields a triangle mesh with the surviving triangles | operation test |
| T6 | Merging two transformed parts preserves the world box and triangle count and groups triangles by material | operation test |
| T7 | Merging does not change a node that shares an entry with the merged but unselected subtree | operation test |
| T8 | `delete_triangles` consumes the view's selection, announces one change, and the view's selection is empty after the rebuild | GUI test |
| T9 | `merge --scope model` keeps every triangle; `--scope selection` refuses without a selected part | operation and command test |
| T10 | Batch triangle selection has the shared modes; select-all/invert operate on the visible active-domain population, exclude hidden nodes' triangles, clear keeps the active domain, and `Ctrl+A` / `Ctrl+I` select all and invert | `MeshSelectionTest.TrianglesFormADeterministicSetWithTheSharedModes`, `MeshStudioWorkbenchTest.SelectAllInvertAndClearCommandsCoverTheVisibleActiveDomain`, `MeshStudioWorkbenchTest.ViewChordsFrameHideShowAndInvertWithoutTouchingTheDocument` |

## 9. Status and Evolution

### 9.1 Current status

Implemented. `MeshSelection` owns the `(entry, triangle)` selection state and `MeshHighlight` draws it as an
overlay that shares the leaf geometry's channels; `MeshRenderView` exposes it to the panel and commands.
`delete_triangles` and `merge` are product commands on the Edit tab; the operations are `kit::deleteTriangles()`
and `kit::mergeNodes()` in `meshstudio::Kit`. The lower-layer additions are `SceneBuild::leaf_entries` and the four
channel-adopt setters on `Mesh`.

### 9.2 Known gaps and backlog

- Undo/redo, dirty close questioning and the working-copy commit protocol are in place (`meshstudio-workbench.md`);
  `delete_triangles` and `merge` commit through `commitMeshEdit()` and declare `CommandFlags::Undoable`.
- Multi-node selection is implemented (`MeshSelection` holds an ordered node set, the structure panel mirrors it with
  extended selection, and merge/hide/frame/selected-export act on every selected node), and the select-all, invert
  and clear selection commands operate on the visible active-domain population (`meshstudio-workbench.md` F12).
  Box selection is implemented over the same selection state and modes (`meshstudio-box-selection.md`); still open:
  grow/shrink selection (`M20`, which needs derived adjacency `M10`), vertex/edge editing, hole filling, transforms
  (`M15`), material editing (`M23`), stable element ids (`M13`), and importing another document (`M12`) — all remain
  trigger-gated in `../backlog/meshstudio.md`.

### 9.3 Compatibility and migration

Everything here is in-tree product code, and `meshstudio::Kit` states no compatibility promise. The two
lower-layer additions - `SceneBuild::leaf_entries` and the channel-adopt setters - are framework API; they landed
with the batch that had a consumer, and every consumer rebuilds with the tree. Selection API migration:
`MeshSelection`/`MeshRenderView` replaced the single selected node with `selectedNodes()`/`selectNodes()` (single-node
callers use `selectNode(index, mode)`); `MeshVisibility` and `MeshFraming` are headless additions. `MeshSelection::selectTriangles()`
and `MeshRenderView::selectAll()` / `invertSelection()` are additive selection APIs; `select_all`,
`invert_selection` and `clear_selection` are new commands.

## 10. References

- Model and mesh types: `src/base/models/sdk/vine/models/Model.hpp`, `Mesh.hpp`, `TriangleMesh.hpp`.
- Scene conversion and picking: `src/viz/graphics/sdk/vine/graphics/SceneBuild.hpp`,
  `RayIntersection.hpp`, `Primitive.hpp`, `StateNode.hpp`, `Geometry.hpp`.
- Shared channels and the GPU path: `src/base/core/sdk/vine/Buffer.hpp`,
  `src/viz/graphics/src/Geometry.cpp`.
- Loader and exporter: `src/loaders/meshio/src/MeshLoader.cpp`, `MeshExporter.cpp`.
- Product: `src/apps/meshstudio/plugins/meshstudio/src/MeshDocument.hpp`, `MeshSelection.hpp`,
  `MeshHighlight.hpp`, `MeshScene.hpp`, `MeshRenderView.hpp`,
  `src/apps/meshstudio/kit/src/`.
- Product design: `meshstudio.md` (2.12, 2.14, 9.2); workbench mechanisms: `meshstudio-workbench.md`; workbench and
  undo direction: `../decisions/ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` (4).
- Decision: `../decisions/ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md`.
- Box selection: `meshstudio-box-selection.md` (implemented over the same selection state and modes).
- Open work: `../backlog/meshstudio.md` (derived adjacency/grow-shrink `M20`, importing another document,
  stable element ids and reload confirmation).
- External practice: MeshLab's face selection plus filter plugins and layer flattening; Blender's operators
  with `poll()` and a session undo stack; vcglib's half-edge mesh (read as an architecture, rejected as a
  document representation here).
