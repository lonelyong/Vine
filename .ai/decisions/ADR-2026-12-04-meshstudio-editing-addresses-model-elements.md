# ADR-2026-12-04: Mesh Studio edits address the model's own elements and replace entries

- Status: accepted
- Date: 2026-12-04
- Related: `../design/meshstudio-editing.md`, `../design/meshstudio.md` (2.12, 9.2),
  `../backlog/meshstudio.md` (`M8`, `M9`), `../backlog/graphics.md` (`T91`),
  `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` (4)

## Background

The product can open, process, export and inspect a structured model, but it cannot edit one: the only
selectable thing is a whole part (a model node index in the view), and no command changes a triangle.

Three facts of the current tree decide the shape of an edit:

- `models::Mesh` is a channel set with optional corner indices. It states no adjacency, no per-element
  flags and no explicit element ids; `triangleCount()` / `triangleCorners()` define a triangle ordinal, and
  that ordinal is exactly the primitive id a ray query reports.
- The graphics path shares the mesh's `intrusive_ptr<const Buffer<T>>` channels without copying, so
  whatever an edit does to a vertex array is also what the next frame uploads.
- The product's undo decision is a bounded stack of shallow models: an Undoable command replaces entries,
  never mutates a mesh an older snapshot shares.

The question is what an editing representation should be. MeshLab's answer is a vcglib mesh with
per-vertex/per-face flags and updated adjacency; a naive translation of that would put selection flags and
adjacency into `models::Mesh`, which every loader, operation, renderer and exporter would then have to
maintain.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Per-element flags and adjacency in `models::Mesh` | MeshLab-like editing operations read the same object | Flags are uploaded or kept in parallel; every loader/operation must maintain them; the model stops being what the file said (`G13`, `G10`) |
| B. A half-edge mesh as the document representation | Neighbour queries are O(1) | A second geometry representation beside the channel mesh; today's operations (delete a face, merge parts) need ordinals, not neighbours (`G8`) |
| C. Selection flags on `Model` | An operation reads selection without the view | A click dirties the document; every loader/operation ignores the flags; the document is no longer content-only (`G13`) |
| D. **Element address `(entry, triangle ordinal)`; selection in the view; edits replace entries** | Uses the identities that already exist; the document stays content-only; a snapshot stays valid; the GPU keeps sharing channels | The view must map a hit leaf back to a model entry; the overlay highlight needs a layer and a depth offset; operations must build new meshes |
| E. One entry with a per-face material index | Merging mixed-material parts keeps one mesh | Extends the model vocabulary for one case; every exporter/importer/consumer learns a new field (`G1`, `G8`) |

## Decision

1. **An edit is addressed by the model's own three levels**: node index (structure), entry index (a mesh
   plus its material), triangle ordinal (the element). The ordinal is the one `Mesh::triangleCorners()`
   reports; it renumbers after a face edit, so no element id is promised across edits.
2. **Selection is view state.** `ModelRenderView` holds triangle addresses; a pick gives the geometry and
   `triangleIndex`, and the model entry comes from a new `SceneBuild::leaf_entries` row `(node, entry)`
   written where the leaf is created. The framework gains no selection type. The highlight is an overlay
   `Geometry` that shares the leaf's position/normal channels, indexes only the selected corners, sits
   under a `StateNode` with a dedicated layer and a polygon offset, and is excluded from the pick mask.
3. **Edits replace, they never mutate.** Deleting triangles builds the entry's surviving index stream and
   shares its published vertex channels; a merge builds one baked vertex set and one index buffer per
   material. This keeps every older shallow snapshot valid. The one `models` addition is a setter that
   ADOPTS a published vertex channel (mirroring `positionsBuffer()`), because otherwise an index-sized edit
   would copy a multi-million-vertex array.
4. **Merging parts is flattening to one node with one entry per material identity.** A `Model::Entry` is a
   mesh plus one material, so grouping triangles by `Material*` (null is its own group) preserves each
   triangle's shading without extending the model vocabulary. Positions are baked by the placement's world
   transform, normals by its inverse-transpose, and a negative determinant swaps the winding. Appending
   another document is a different operation (index rebasing), not this one.
5. **The import path is unchanged.** The loader adds no welding, adjacency or flags; topology is derived on
   demand and discarded when the mesh changes. Welding and vertex compaction are explicit operations.

## Consequences

- Good: every edit is one fact in one place - the address is the model's own index, the selection is the
  view's, the snapshot is the document's, and the mesh replacement rule keeps all three consistent.
- Good: index-only edits stay index-sized; the renderer keeps sharing the document's buffers, so an edit and
  a picture cannot disagree about the bytes.
- Good: merging preserves materials without a new per-face field, and the merge attribute rules are the ones
  `loadMerged` already states.
- Bad / cost: an overlay highlight needs a layer bit, a pick mask and a polygon offset - three render
  details the view must get right, each with its own failure mode.
- Bad / cost: a merge of mixed attribute sets drops UVs or re-authors normals (the `loadMerged` rule); that
  is a visible, documented trade rather than a hidden fill.
- Bad / cost: deletion cannot keep ordinals; a selection never survives an edit, and there is no stable
  element id until a consumer needs one.
- Trigger (when to reopen): a tool needs neighbours (grow selection, edge collapse) - then a derived
  topology side table enters `models` or the product; a user needs selection or undo to survive an edit -
  then stable element ids are a new decision; a user needs two files combined - then append is designed
  separately.

## Evidence

- `src/base/models/sdk/vine/models/Mesh.hpp` - channels are `intrusive_ptr<const Buffer<T>>`; setters
  replace; `triangleCount()` / `triangleCorners()` define the ordinal the renderer and exporter share.
- `src/viz/graphics/src/Geometry.cpp` - `geometryFromMesh` installs the mesh's own buffers and its whole
  index buffer as primitive 0; `src/viz/graphics/sdk/vine/graphics/RayIntersection.hpp` reports
  `triangleIndex`.
- `src/loaders/meshio/src/MeshLoader.cpp` - `aiProcess_JoinIdenticalVertices` is deliberately absent, with
  the measured OOM reason; the loader does not weld.
- `src/loaders/meshio/src/MeshExporter.cpp` - a model with an empty mesh entry is refused, which is why a
  destructive edit prunes empty entries.
- `src/apps/meshstudio/plugins/meshstudio/src/ModelRenderView.hpp` - selection is already view state by
  model index; `ModelPickManipulator` forwards clicks and returns normalized coordinates.
- `src/apps/meshstudio/core/src/MeshOperations.cpp` - `simplify` already replaces entries and re-authors
  normals when the vertices move; `generateNormals` shows the one in-place case the undo rule names.
- `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` 4 - the shallow-snapshot rule this design
  keeps valid by never mutating a shared mesh.

## Update (2026-12-04): review findings before the implementation

The draft design was reviewed against MeshLab's editing behaviour before coding. Decisions 1, 2 and 5 stand;
four points changed.

1. **Ctrl+click, not Alt+click.** The common Linux desktops bind Alt+left to the window-move gesture, so an
   Alt chord is not reliably delivered to the application. Ctrl+click toggles a triangle; a plain click
   keeps selecting a part.
2. **A merge compacts each material group's vertices.** Sharing one baked vertex array across the material
   entries would keep the in-memory merge cheap, but `MeshExporter` writes every stored vertex, so the
   exported file would carry the whole model once per material. The compaction cost moves to the merge (the
   vertices two groups share are duplicated - `P9`), which is a click, not an export.
3. **Deleting from a non-indexed mesh keeps its vertices.** The mesh becomes indexed and adopts the same
   vertex channels, carrying only the surviving corner indices. Rebuilding a soup would drop the vertex
   count while the indexed path keeps it, and the same edit would cost two different things. The vertex
   count therefore does not fall on a delete (`P7`); compaction is a separate operation (`M11`).
4. **A merge refuses a shared placement.** If a node inside the selected subtree is also drawn by a
   surviving parent outside it, removing the node would silently remove that outside placement. The
   operation answers `Failed` with a message instead (`N6`, `P8`); imported trees have one parent and never
   trigger it.

`SceneBuild::leaf_entries` adds a field to a value type exported by `vn::graphics`: source-compatible, but
every consumer rebuilds, which this tree does together (the in-tree SDK states no compatibility promise).
The channel-adopt setters remain the one `models` addition; the delete path is their consumer, not the
merge.

## As built (2026-12-04)

`M8` and `M9` landed with the decisions above and the review update: `ops::deleteTriangles()` and
`ops::mergeNodes()` in `vn::MeshStudioCore`; `SceneBuild::leaf_entries`; the four `Mesh::set*Buffer` adopt
setters; triangle selection with a Ctrl+click overlay on the view; and the `delete_triangles` / `merge`
commands with their ribbon entries. Two implementation notes belong to the decision:

- **The no-op rule.** A merge of one isolated part (no children, one entry, an identity placement) answers
  `changed == false` and leaves the model alone; a merge that only re-parents identical content is not an
  edit. This is what makes "merge the model" safe to invoke on an already-flat file.
- **The shared-node refusal is load-bearing.** `models::Model` allows a node to be referenced from two
  parents; the operation refuses a selection whose subtree contains a node a surviving outside parent also
  draws, and refuses a selected ROOT drawn from more than one outside parent (a root is lifted from the one
  parent it hangs under, so a second placement would be removed without being baked). The product's own task
  models are trees, so no case sees it except the two that pin it
  (`MeshOperationsEditTest.MergingRefusesASelectionThatSharesANodeWithAnOutsidePart` and
  `...ASelectedRootDrawnFromMoreThanOneParent`).
- **What is not done.** Undo/save (`M5`) still does not exist, so the two commands carry `CommandFlags::None`;
  the operations are replace-only, which is what the snapshot rule will need. Derived adjacency, welding and
  compaction, cross-document append and stable element ids are backlog `M10`-`M13`.
