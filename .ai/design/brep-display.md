# B-rep display: generic models, topology map and chunk placements

> **Status**: current (generic model/topology-map/chunk/picking foundations implemented; BrepStudio's product display is
> `BrepScene`/`BrepDisplayMap`/`BrepSelection`/`BrepHighlight`/`BrepPickTool`; MeshStudio's former
> B-rep read path and ordinal element-display modules are removed by `ADR-2026-12-27-meshstudio-is-mesh-only.md`)
> **Last verified**: 2026-12-30
> **Scope**: how a B-rep assembly/body becomes a generic `models::Model` and a rendered, selectable picture: `models::Model`
> stays topology-free, B-rep face/edge identity lives in a revision-local `brep::TopologyMap` sidecar, tessellation
> emits bounded chunk entries and ordinary `Geometry` placements, and the product B-rep display lives in
> BrepStudio over its source/projection addresses. It excludes STEP/IGES/BREP I/O
> (`meshio-brepio-design.md`), geometry channels and instances (`graphics-geometry.md`), the frame pipeline
> (`graphics-frame-pipeline.md`), and B-rep source/edits (`brep-source.md`).
> **Sources**: `src/base/models/sdk/vine/models/Model.hpp`, `Mesh.hpp`, `LineMesh.hpp`, `BrepShape.hpp`;
> `src/base/brep/sdk/vine/brep/Tessellation.hpp`, `TopologyMap.hpp`, `src/base/brep/src/Tessellation.cpp`,
> `TopologyMap.cpp`; `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`, `Primitive.hpp`, `SceneBuild.hpp`,
> `src/viz/graphics/src/SceneBuild.cpp`, `src/viz/graphics/src/RayIntersection.cpp`;
> `src/apps/brepstudio/plugins/brepstudio/src/BrepScene.hpp`, `BrepScenePartition.hpp`,
> `BrepScenePartition.cpp`, `BrepDisplayMap.hpp`, `BrepSelection.hpp`,
> `BrepHighlight.hpp`, `BrepRenderView.hpp`,
> `BrepStructurePanel.hpp`, `src/apps/brepstudio/kit/`; `src/apps/meshstudio/plugins/meshstudio/src/MeshScene.hpp`,
> `MeshHighlight.hpp`.
> **Backlog**: `../backlog/brep.md`, `../backlog/brepstudio.md`, `../backlog/graphics.md` (`T121`).

## 1. Overview

### 1.1 Problem and background

A B-rep assembly can become a `models::Model` without one node/mesh per face: tessellation emits the expanded
occurrence tree (a root assembly node plus one node per occurrence path) whose part-occurrence nodes refer to a
bounded number of ordinary `Model::Entry` chunks per body (triangle chunks for faces, `LineMesh` chunks for edges),
and `graphics::sceneFromModel()` turns each node/entry placement into one ordinary `Geometry` leaf sharing the
entry's buffers. A per-face node representation does not survive the 7,000-face / 200,000-triangle case observed at
about 8 FPS, and certainly not a 200,000-face + 200,000-edge model: it creates one `Model::Node`, one `Model::Entry`,
one `Mesh` (with five empty buffers) and one draw per face.

Two boundaries must stay intact while this is fixed:

- `models::Model` is the generic structured model shared by mesh loaders, exporters, operations, `SceneBuild` and
  mesh viewers. It knows nodes, entries, meshes and materials; it does not know what a B-rep face or edge is.
- `graphics::Geometry` is the generic draw unit: vertex channels plus `Primitive`s. A backend consumes
  `GeometryDescription`, and picking reports a geometry and a triangle ordinal. A face/edge-aware geometry subclass
  would not reduce draws or teach picking anything, and would move modelling identity into the graphics layer.

The mesh editing design (`meshstudio-editing.md` 2.1-2.2) already speaks in model addresses: `(entry, triangle)`
for a triangle and a model node index for a part. B-rep products add their own source/display address vocabulary over
the generic model: BrepStudio owns occurrence paths, placed-body and stable source element ids
(`brep-source.md` 2.4), and its display map resolves a geometry hit to that source address.

### 1.2 Goals

- Keep `models::Model` topology-free: `Node`, `Entry`, `Mesh` and `Material` only; no face/edge fields and no new
  model type.
- Give a large B-rep model a bounded model object count: an expanded part-occurrence node refers to ordinary model
  entries, each carrying a bounded face or edge chunk of that part's bodies.
- Keep B-rep face/edge identity in a `brep::TopologyMap` sidecar: ordered face and edge records with optional
  `ElementSpan`s into one paired model revision; never vertex bytes and never fields on `Model`.
- Display each placement of a chunk entry as an ordinary `Geometry` leaf sharing the entry's mesh buffers; no
  display re-merge and no `Geometry` subclass.
- Keep product selection/highlight/picking out of `models` and `graphics`: generic picking stays on the scene picker
  with lazy per-chunk BVHs and generic line picking; BrepStudio owns the B-rep selection/highlight/display-map policy
  over its source identities (`brepstudio.md` 2.4).
- State that a stale ordinal/element record never addresses another revision's geometry: `TopologyMap` is
  revision-local and checked against its paired model; BrepStudio's source edits return new body revisions and an
  explicit `ElementMap` (`brep-source.md` 2.6).

### 1.3 Non-goals

- No `brep::BrepModel`, `BrepGeometry : Geometry`, or any parallel model/geometry class.
- No face/edge fields in `models::Model`, `Model::Entry`, `models::Mesh` or `graphics::Geometry`.
- No `BufferSlice` as the default channel representation of `models::Mesh`: chunks own contiguous buffers; slices
  remain the `Geometry`/arena mechanism when several views need one buffer.
- No automatic geometry/draw merging in the render backend, and no GPU ID-buffer selection pass now.
- No selection state in the graphics SDK (`graphics-interaction.md` 2.7); shared domain-agnostic selection mechanics
  live in `appfw` (`appfw-selection.md`), and product content/identities stay in the product view.
- No B-rep read path, topology-map payload or face/edge element selection in MeshStudio; MeshStudio is mesh-only
  (`meshstudio.md` 2.21, `ADR-2026-12-27-meshstudio-is-mesh-only.md`).
- No per-element hide/filtered render stream in this design: visibility is the scene's existing node/scene visibility;
  an element-level hide command waits for a consumer.

### 1.4 One-paragraph conclusion

> `models::Model` stays generic and carries the expanded occurrence tree: the root and assembly nodes carry no
> entries, and each part-occurrence node refers to bounded chunk `Entry`s of that part's bodies. A revision-local
> `brep::TopologyMap` sidecar per body covers that body's face/edge ordinals and maps tessellated elements to an
> `ElementSpan` (entry and local element range); each placement of a chunk entry becomes one ordinary `Geometry`
> leaf; BrepStudio owns the product display map, selection domains, highlight and picking over its
> source/projection model; `graphics` supplies only generic scene geometry, lazy BVH triangle picking and a generic
> line query, never a per-face node or a `Geometry` subclass.

## 2. Design Points

### 2.1 Words have one owner

- **What**: the design uses the following words with one meaning each:

  | Word | Owner | Meaning here |
  | --- | --- | --- |
  | model | `models` | `models::Model`: a placement tree of `Node`s referring to `Entry`s of `Mesh` + `Material` |
  | entry | `models` | one `Mesh` + one `Material`; a bounded face or edge slice of a body is an ordinary `Entry` |
  | chunk | none (a role) | the role an `Entry` plays when a body's projection spans several entries; no `Chunk` class exists |
  | topology map | `brep` | `brep::TopologyMap`: ordered face/edge element records with optional `ElementSpan`s for one body/model revision; the face/edge display sidecar of `brep::Topology`, not the full B-rep handle (`BrepShape`) and not `graphics::Topology` |
  | element record | `brep` | one face or edge record in `TopologyMap`: table position is its display ordinal, plus an optional `ElementSpan`; never coordinates or buffers |
  | display element | product | one B-rep face or edge with an element record; BrepStudio addresses it by its source `ElementAddress` over occurrence/part/body/element ids |
  | element span | `brep` | optional `ElementSpan { entry, first_ordinal, count, bounds }` locating one element's contiguous triangle (face) or segment (edge) range inside one paired `Entry`; `bounds` is entry-local |
  | placement | `graphics` / product | one `Geometry` leaf drawing one model node's reference to one `Entry`; its `(node, entry)` row names that reference, while the leaf itself is the identity; it shares the entry's buffers with every other placement |
  | display map | product | BrepStudio's derived lookup from a draw hit to a source address and back to placements; never an index buffer and never stored in the model or geometry |
  | selection | product view | view state over product addresses; shared modes/domain/sets/change mechanics come from `appfw` |

### 2.2 The generic model stays topology-free

- **What**: `models::Model` remains a node tree over entries of `Mesh` + `Material`; a projected B-rep assembly
  expands to the root assembly node plus one node per occurrence path (names, local transforms, children), and
  each part-occurrence node refers to bounded chunk entries of that part's bodies. `SceneBuild::leaf_entries`
  records each leaf's `(node, entry)` reference.
- **Why**: `G13`, `G2`, `G5` - every loader, exporter, operation, viewer and `SceneBuild` would otherwise pay for
  B-rep vocabulary or need two model types.
- **Boundary**: no face/edge ids, adjacency, topology maps or backend handles enter `models::Model`, `Model::Entry`,
  `models::Mesh` or `graphics::Geometry`.

### 2.3 B-rep topology is a topology-map sidecar, not a Model field or subclass

- **What**: `brep::TopologyMap` owns ordered face and edge element-record tables for one body in one model revision.
  Only tessellated elements have an optional `ElementSpan`; a record stores no coordinates or buffers.
  `TopologyMap::matchesModel()` checks every span against the paired model's triangle/segment counts.
- **Why**: `G13` - topology identity belongs to the modelling/B-rep side and stays distinct from generic geometry;
  the model and the geometry remain reusable by mesh products.
- **Boundary**: the map is revision-local and paired with the model it describes (in `AssemblyBodyRecord` for each
  body of `brep::TessellatedAssembly`; the former single-shape `TessellatedModel` pair was removed by
  `ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`); it is never stored on `Model`, `Model::Entry`,
  `BrepShape` or `Geometry`. MeshStudio carries no topology map at all
  (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).

### 2.4 A chunk is a role of Entry, and the part-occurrence node owns the entries

- **What**: tessellation emits the expanded occurrence-node tree: the root assembly node and assembly nodes carry
  no entries, and each part-occurrence node refers to bounded face chunks (`TriangleMesh`) and, when requested, edge
  chunks (`LineMesh` independent segments) of that part's bodies; `brep::TessellationCache` reuses per-body
  projections. There is no node per body or per element: body identity lives in `AssemblyTopology` and the per-body
  `TopologyMap`s, and every element span names its body's chunk entry. Before greedy packing, faces and edges are
  ordered by the Morton code of their own bounds, so each chunk covers a local region of the body instead of an
  arbitrary topological slice.
- **Why**: `G10`, `G1` - draw, model-object and scene-row counts stay bounded by chunk count, not face/edge or body
  count; a part occurrence is one ordinary model node whose body chunks are ordinary entries. Spatial packing makes
  a chunk's AABB useful for frustum culling, per-draw BVH rejection and line-pick bounds rejection.
- **Boundary**: a chunk is not a user-level part; product structure (part/body/occurrence) lives in the B-rep source
  graph (`brep-source.md` 2.3), never in chunk entry ranges. Chunk budgets are policy values, not public ABI: face
  triangle and edge segment budgets are both 65,536 per chunk, kept from the 2026-12-29 200,000-face/400,000-edge
  sweep as the draw-count/warm-pick balance (`../memory/graphics.md`); Morton order is deterministic and never
  changes face/edge ordinals or `ElementSpan` identity.

### 2.5 A placement is the draw unit of a chunk entry

- **What**: each node reference to a chunk entry becomes one ordinary `Geometry` leaf sharing that entry's buffers
  (`SceneBuild::leaf_entries` records the `(node, entry)` row and `SceneBuild::leaves` holds the leaf handles).
  Face leaves use `Triangles`; edge leaves use `Lines` and a product-owned forward-only edge scene so they do not
  cast shadows. BrepStudio partitions the model's entry indices once and calls the generic
  `sceneFromModel(model, included_entries)` overload for each scene; the model is not copied and its node tree is
  converted directly. `BrepScene` retains the built node tree and placement leaves across revisions when the model's
  node structure is unchanged: each displayed kind is one `BrepScenePartition` owning its scene node table, retained
  leaf rows, final kind root and base material, with planning/conversion/validation/relinking/placement collection
  implemented in `BrepScenePartition.cpp`; `BrepScene` owns root state wrapping, structure matching, display mode and
  the display map, so adding a displayed kind touches one partition type rather than duplicate face/edge state. A
  placement is matched by its model node and source `(mesh, material)` identity, so an unchanged body's `Geometry`
  leaf keeps its local-bounds cache, lazy pick tree and base material binding; when an earlier body's chunk change
  shifts its absolute model entry index, the placement takes the changed path and refreshes its retained row's entry
  index while keeping the same `Geometry` leaf. A changed entry is converted once through `sceneFromModel()` and
  cloned for all of its placements, and only affected node groups are relinked. A changed node's old row is indexed
  by source `(mesh, material)` identity so reuse is O(old + new) rather than
  quadratic in a multi-chunk part; a changed entry reuses the converted binding and leaf opacity a retained leaf
  already holds for the same source material and scene partition, keeping one graphics material per source material
  and partition across the revision, while a source material no retained leaf holds is converted by the synthetic
  build instead of being discarded. A projection with only one element kind reconciles its present tree and keeps the
  absent partition's rows empty; the kind scene root is a dedicated state wrapper even when only one kind exists, so
  display-mode
  visibility never aliases a model node's own visibility flag (hiding the root occurrence must survive a mode
  switch). A structural change (open, reload or a different product tree) falls back to a full build.
- **Why**: `G10`, `G1`, `G11` - no display-side arena copy, model clone or per-element draw is needed at the target
  scale; shared entries still render once per placement and pick by placement identity, while an edit's display cost
  stays tied to changed chunks and placements instead of revalidating and discarding the whole scene and its derived
  caches or splitting converted material identity.
- **Boundary**: `SceneBuild`/`Geometry` stay generic (entry filtering and the leaf handle table are model-neutral);
  the product owns scene splitting, retained placement identity, base materials, depth/line state, overlays and the
  mapping from a hit to its product address.

### 2.6 Selection is product state addressed by product identities over shared framework mechanics

- **What**: BrepStudio's `BrepSelection` owns its domains (`Occurrence`, `Body`, `Vertex`, `Edge`, `Face`, `Shell`)
  over `OccurrencePath`, `PlacedBody` and stable source `ElementId`s; its display map resolves a picked leaf to that
  address. The shared mode algebra, domain layout/state machine, deterministic sets and change delta live in
  `appfw` (`appfw-selection.md`). BrepStudio's view maps `SelectionChange` to its selection/highlight signals.
  `BrepDisplayMap::build()` indexes placement rows, owners and per-node entry rows without scanning element records;
  the shared range tables are derived lazily per `(body, kind)` on the first query for that body/kind (an empty
  `optional` means not yet materialized, so no separate built flag can disagree) and reused by every placement of a
  shared definition. One `OwnerContext` holds the resolved body table, body index, node and source ids for all of a
  body's element visits, and `isDisplayedElementKind()` is the one Face/Edge validity predicate. Address lookup
  resolves the occurrence node and the body's `ElementSpan`
  and finds the node's placement by one binary search instead of scanning every chunk placement. One owner-context
  resolver (node, body record, topology map, source body, body table) serves body placement visits, element lookup
  and element counts; a bulk element visit resolves that context once per owner/kind and reuses it across the element
  span, which is what the highlight planner and hidden-selection pruning call. `BrepSelection` selects all visible
  elements by gathering and sorting once per owner (no per-element insertion into a growing sorted vector) and
  exposes per-owner counts and zero-copy id spans for the highlight planner. Hidden-selection pruning and highlight
  planning each cache placement visibility lazily, so untouched placements stay unqueried and each selected
  placement's parent-chain walk runs once. Occurrence visibility checks the node subtree: an occurrence is visible only
  while it has a visible placement at the node or in its visible descendant subtree under the current display-mode
  roots, so a mixed-kind projection, a hidden descendant, or an ancestor-hidden node prunes and refuses occurrence
  selection consistently with placement picking; `BrepScene::visibleBounds()` shares that one visible-path/visible-leaf
  traversal and excludes hidden ancestor/descendant boxes.
- **Why**: `G1`, `G4`, `G10`, `G12`, `G13` - selection is view state; source identities are stable across edits
  while display ordinals are revision-local; shared lazy range tables keep display-map build O(placements + entries)
  per revision and table memory O(elements of queried bodies) instead of O(occurrences x elements) or a full scan of
  every body's faces and edges on each content change; sharing mechanics avoids duplicated `Remove`/retention bugs
  without inventing a type-erased selection service.
- **Boundary**: no selection state enters `graphics`, `models`, `brep` source or a document. MeshStudio's remaining
  view state is `Node`/`Triangle` over its mesh model (`meshstudio-editing.md` 2.2); it has no B-rep element domains.

### 2.7 Highlight is a per-placement product decision

- **What**: BrepStudio's `BrepHighlight` applies its selection to the scene through view-owned `MaterialBinding`s
  and overlays; an all-selected placement switches material with no extra draw, and a partially selected placement
  gets one overlay sharing the leaf's vertex channels and opacity. One highlight binding is cached per complete base source
  material binding (asset/instance identity, revisions and override state) in that view and shared by every
  highlighted leaf of that base material; it clones the base shading, culling and alpha state before applying
  highlight values, and the view brackets rebinding on both the face and split edge scenes in one edit batch. A
  selected occurrence covers its descendant placements, so selecting an assembly branch highlights the parts under
  it; overlapping selected occurrences reuse the first binding for an already highlighted leaf instead of re-keying
  the cache from the highlight instance. The planner is driven by the selected bodies/owners/elements: it visits only affected placements, detects a
  complete body selection from the per-owner count (marking all its placements `All` without walking every element),
  otherwise visits each owner/kind's selected id span through the display map's bulk lookup, and coalesces sorted
  spans. Placement visibility is sampled once per affected placement (the view's walk up the node chain is not
  repeated for every element of that placement).
- **Why**: `G10`, `G11` - highlight cost is bounded by selected elements plus affected placements, not every
  placement's range table; the view owns every mutation and can restore the base binding.
- **Boundary**: overlays are view-owned scene content, never document/model state and never shared mesh bytes; a
  picking query excludes the overlay layer. MeshStudio keeps only node material binding and triangle overlays for its
  mesh model (`meshstudio-editing.md` 2.3).

### 2.8 Picking is lazy and shares the scene picker

- **What**: `graphics::Picker` resolves ordinary scene hits (with lazy per-draw triangle BVHs built on demand) and
  exposes a generic line/segment query (`pickLine` / `LineIntersectionResult`). The shared row walk reads the scene's
  live baked rows (folded visibility/opacity/layers, world matrices and subtree boxes already refreshed from the change
  feed and watched buffer revisions) and rejects each row's world box before touching its geometry; the triangle query
  rejects each placement by the geometry's cached local bounds before preparing a lazy draw tree, so one pick does not
  build the trees of distant chunks; the line query uses a tolerance-inflated transformed box reject at row and
  geometry level, queries conformal placements (rigid/uniform-scale) in local space without transforming both
  endpoints of every segment, uses the scene-owned lazy segment BVH for line primitives at or above the 512-segment
  threshold, and keeps the exact world-space walk for non-uniform/sheared placements with the same
  `LineIntersectionResult` contract.
  BrepStudio's pick tool maps the hit through its display map to a source element address; part and body picking
  resolve the nearest visible face or edge placement (so an Edge-mode view or an edge silhouette outside the faces
  still picks), and MeshStudio maps its hits through `MeshScene`'s placement table to `(node, entry)`/triangle.
- **Why**: `G2`, `G10`, `G1` - ray/line intersection stays in graphics; product picking policy stays in the product;
  opening a large model does not build a whole-model triangle BVH, and edge picks reject distant spatial chunks
  before walking their segments.
- **Boundary**: the picker returns geometry + ordinal facts, never a selection; no product address vocabulary enters
  `graphics`.

### 2.9 Model and topology map are one revision-paired value

- **What**: a `brep::TopologyMap` describes one body in one model revision; `brep::AssemblyTopology` /
  `TessellatedAssembly` pair per-body maps with the source snapshot and projection (`TessellatedAssembly::matches()`
  checks the pair). Source
  edits return a new
  `Body` revision, fresh topology/map and an explicit `ElementMap` (`brep-source.md` 2.6); the document installs the
  new source+projection pair atomically.
- **Why**: `G4`, `G11` - a stale element record must never resolve to unrelated triangles; pairing the revision and
  map makes "which model does this span describe" one value.
- **Boundary**: no paired topology-map slot exists in MeshStudio's `MeshDocument` or payloads
  (`ADR-2026-12-27-meshstudio-is-mesh-only.md`). Generic mesh edits carry only `changed`; B-rep source edits produce
  explicit new revisions/maps, never in-place mutation of a live shape or map.

### 2.10 The framework gains no Geometry subclass and no automatic merge

- **What**: rendering uses ordinary `Geometry`/`Primitive`; the backend may pool/pack streams internally but never
  owns element identity or automatically merges geometry/draws.
- **Why**: `G2`, `G13`, `G8` - the backend knows nothing of product identity, visibility or selection; merging
  buffers does not remove per-draw plan work and auto-merging draws breaks picking/highlighting.
- **Boundary**: a generic element-partition/batch builder stays deferred to backlog `T121` until a second product
  needs it; BrepStudio's product display map is the current consumer.

### 2.11 Product display structures are product-private code

- **What**: BrepStudio's `BrepScene`, `BrepDisplayMap` (`BrepDisplayMap.hpp`), `BrepSelection`
  (`BrepSelection.hpp`), `BrepHighlight` and
  `BrepPickTool` are plugin-private headers over `brep`/`graphics`/`appfw` contracts. MeshStudio's former
  `ModelDisplay`/`ModelElements` and face/edge selection modules were deleted with its B-rep path; its
  `MeshScene`/`MeshSelection`/`MeshHighlight` cover only its mesh model.
- **Why**: `G5`, `G8`, `G12` - the each product's address model (occurrence-qualified stable source ids versus mesh
  node/entry) stays with that product; generic layers keep only contracts both products can share.
- **Boundary**: these are plugin-private headers, not framework types. A second B-rep product viewer would be a new
  concrete consumer requiring a new design, not a hidden path in a mesh product.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Generic topology-free model | `models::Model`/`Node`/`Entry`/`Mesh` carry no face/edge vocabulary; the expanded occurrence tree has root plus one node per occurrence path, and part-occurrence nodes refer to bounded chunk entries of their bodies | in place |
| F2 | B-rep topology-map sidecar | `brep::TopologyMap` owns ordered face/edge records with optional `ElementSpan`s and `matchesModel()` | in place |
| F3 | Chunked face/edge tessellation | `tessellateToAssembly()` emits bounded face chunks and optional `LineMesh` edge chunks with per-body `TopologyMap`s | in place |
| F4 | Display placements and element mapping | ordinary `Geometry` placements; BrepStudio's display map resolves hits to occurrence/part/body/element addresses; MeshStudio's `MeshScene` maps its mesh leaves to `(node, entry)` | in place (BrepStudio product mapping; MeshStudio mesh mapping) |
| F5 | Face/edge picking | generic lazy-BVH triangle picking and generic line picking; product pick tools map hits through their display maps | in place |
| F6 | Element selection and select-all | BrepStudio `BrepSelection` domains over source addresses and `appfw` mechanics; MeshStudio's mesh selection has only `Node`/`Triangle` | in place |
| F7 | Three-state highlight and recolour | BrepStudio per-placement highlight planner/apply pass; node placeholders switch material and partial placements get one overlay | in place |
| F8 | Edit/reload topology consistency | BrepStudio source edits return new revisions + `ElementMap` and install source/projection atomically; no MeshStudio topology sidecar | in place |

### 3.2 F1 Generic topology-free model

- **Behaviour**: `models::Model` holds nodes, entries, meshes and materials; a projected B-rep assembly has a root
  node plus one node per occurrence path, and each part-occurrence node's `meshes` list references bounded chunk
  entries of that part's bodies. No face/edge id, adjacency or backend handle is a model field.
- **Constraints**: `C1`, `C4`.
- **Requirements**: `R1`, `R7`.
- **Acceptance**: `T1`, `T3`.

### 3.3 F2 B-rep topology-map sidecar

- **Behaviour**: `brep::TopologyMap` has ordered face and edge record tables for one body in one model revision; a
  record's table position is its ordinal and its optional `ElementSpan` names one entry and local triangle/segment range.
  `matchesModel()` checks every span against the paired model.
- **Constraints**: `C2`, `C3`.
- **Requirements**: `R5`.
- **Acceptance**: `T2`.

### 3.4 F3 Chunked face/edge tessellation

- **Behaviour**: B-rep tessellation emits the expanded assembly occurrence nodes (root plus one per occurrence path)
  over bounded face chunks (`TriangleMesh`) and, when requested, edge chunks (`LineMesh` independent segments); only
  part-occurrence nodes refer to entries, and their entries belong to the part's bodies. Within a body, faces/edges
  are ordered by spatial
  bounds before greedy chunk packing, so chunks cover local regions while topology ordinals and spans stay unchanged.
  Chunking preserves the direct face-tessellation geometry (`tessellateToMesh` remains the merged-triangle path);
  edge chunks coincide with face-mesh boundaries when both are tessellated. `brep`'s tessellation cache reuses
  per-body projections.
- **Constraints**: `C4`, `C5`.
- **Requirements**: `R1`, `R6`, `R8`.
- **Acceptance**: `T3`, `T9`.

### 3.5 F4 Display placements and element mapping

- **Behaviour**: `graphics::sceneFromModel()` (with an entry-index filter overload for multi-scene partitions) turns
  each included node reference to a chunk entry into one ordinary `Geometry` leaf sharing the entry's buffers;
  `SceneBuild::leaf_entries` records the `(node, entry)` row and `SceneBuild::leaves` holds the leaf. BrepStudio
  builds its product display map from those placements plus `AssemblyTopology`/per-body `TopologyMap`, storing shared
  per-body-entry range tables, a per-node entry-to-placement index and bulk owner-resolved element visits, resolving a
  geometry hit to its occurrence-qualified source element address and an address back to its placements without a
  per-placement element index.
- **Constraints**: `C3`, `C4`, `C6`.
- **Requirements**: `R2`, `R3`.
- **Acceptance**: `T4`.

### 3.6 F5 Face/edge picking

- **Behaviour**: `graphics::Picker` resolves hits on ordinary geometries with lazy per-draw triangle BVHs prepared
  only when the ray reaches the draw's cached bounds; edge selection uses the generic line/segment query
  (`Picker::pickLine` / `LineIntersectionResult` with a segment ordinal), which prunes container subtrees by cached
  boxes, rejects geometries by tolerance-inflated transformed bounds and walks conformal placements in local space
  (falling back to the exact world-space walk for non-uniform/sheared placements). BrepStudio maps the hit through its
  display map, resolving occurrence and body clicks from the nearest visible face or edge hit (so Edge mode and edge
  silhouettes stay pickable); MeshStudio maps mesh hits through `MeshScene` to `(node, entry)`/triangle.
- **Constraints**: `C6`, `C7`.
- **Requirements**: `R4`.
- **Acceptance**: `T7`.

### 3.7 F6 Element selection and select-all

- **Behaviour**: BrepStudio's `BrepSelection` owns occurrence/body/vertex/edge/face/shell domains over stable source
  addresses and uses `appfw::SelectionMode`/`SelectionDomainState`/`SelectionChange`, with pure `Remove`, hidden
  pruning and edit retargeting. Selection over visible elements and select-all are product operations over the
  display map and placement visibility; select-all gathers and sorts each owner's elements once instead of inserting
  one by one into a sorted vector. MeshStudio's selection is `Node`/`Triangle` only.
- **Constraints**: `C6`, `C8`.
- **Requirements**: `R2`, `R3`, `R5`.
- **Acceptance**: `T5`.

### 3.8 F7 Three-state highlight and recolour

- **Behaviour**: BrepStudio's `BrepHighlight`/planner classifies each placement as `None`, `All` or `Partial`: an
  all-selected placement gets a view-owned material binding shared per complete base source material in that view
  (no extra draw), and a partially selected placement gets one overlay sharing the leaf's vertex channels and a
  dedicated overlay layer; selected runs coalesce. The view preserves the base binding's shading/culling/alpha state
  and brackets all face and split edge scene mutations in one edit batch. The planner visits selected
  owners/elements and affected placements only, with a complete-body count shortcut, a single owner-context
  resolution per owner/kind and one cached visibility sample per affected placement.
- **Constraints**: `C6`, `N2`, `N6`.
- **Requirements**: `R3`.
- **Acceptance**: `T6`.

### 3.9 F8 Edit/reload topology consistency

- **Behaviour**: B-rep source edits return a new immutable body revision and fresh topology/element map; the
  BrepStudio document installs the new source+projection pair atomically and rejects stale pairs.
  `AssemblyTopology`/`TessellatedAssembly::matches()` and `TopologyMap::matchesModel()` keep a map from describing
  another model revision. MeshStudio holds no topology map and keeps its mesh model/load/export/scene behavior
  unchanged.
- **Constraints**: `C8`, `C9`.
- **Requirements**: `R5`, `R7`.
- **Acceptance**: `T8`.

## 4. Public Interface

| Interface | Contract | Notes |
| --- | --- | --- |
| `models::Model` | root index, `Node` tree, `Entry` list; node references entries | expanded assembly root plus occurrence nodes; a part-occurrence node references multiple chunk entries of its part's bodies |
| `models::Model::Node` | name, local transform, child list, entry index list | root plus one node per occurrence path; body identity lives in `AssemblyTopology`; no face/edge/body node |
| `models::Model::Entry` | `sptr<Mesh> mesh` + `sptr<Material> material` | a chunk is an ordinary entry; no topology field |
| `models::Mesh` / `TriangleMesh` / `LineMesh` | vertex channels, optional indices, triangle/segment topology | face chunks are `TriangleMesh`; edge chunks are `LineMesh`; no face/edge vocabulary |
| `brep::BrepShape` | owned B-rep handle; validity query | topology map is a separate sidecar |
| `brep::tessellateToAssembly` / `brep::tessellateToMesh` / `brep::TessellationOptions` / `brep::TessellationCache` | B-rep tessellation entry points, options and derived cache | `tessellateToAssembly` returns `sptr<brep::TessellatedAssembly>` pairing the expanded model + `AssemblyTopology`/per-body `TopologyMap`s; `tessellateToMesh` is the flat merged-triangle path for one `BrepShape` |
| `brep::TopologyMap` | ordered face/edge element records with optional `ElementSpan`s; `matchesModel()` | per-body revision-local display sidecar; no coordinates or buffers |
| `graphics::Geometry` / `graphics::Primitive` | channel set + draw description | ordinary placement geometry; no B-rep subclass |
| `graphics::SceneBuild` / `sceneFromModel` | model -> scene node tree; `leaf_entries` + `leaves` parallel; filtered overload builds only included entry indices without a model copy | one `Geometry` leaf (placement) per included node reference to a chunk entry |
| `graphics::Picker` / `RayIntersectionResult` / `pickLine` | triangle hit or line/segment hit with primitive/ordinal facts | lazy per-draw BVH and generic line query with bounds reject/local-space conformal walk; no selection state |
| `brepstudio::BrepScene` / `BrepDisplayMap` / `BrepSelection` / `BrepHighlight` / `BrepPickTool` | BrepStudio product display, shared per-body range tables, source-address mapping, selection domains, highlight planner and picking | product-private headers; design in `brepstudio.md` 2.4 and `brep-source.md` 2.4-2.6 |
| `meshstudio::MeshScene` / `MeshSelection` / `MeshHighlight` | MeshStudio mesh scene placements, `Node`/`Triangle` selection and node/triangle highlight | MeshStudio is mesh-only; no topology map or B-rep element domain |
| `meshstudio::MeshDocument` / `MeshDocumentPayload` | mutable mesh model, counts, change broadcast; payload `display_name` + `Model` | no topology-map field or slot revision |

The complete signatures and contracts live in the headers; this page records ownership and boundaries only.

## 5. Constraints, Requirements and Invariants

- **C1**: `models::Model`, its nodes, entries and `models::Mesh` carry no face/edge vocabulary; B-rep topology-map
  data stays in the `brep` sidecar.
- **C2**: A `brep::TopologyMap` is revision-local to the model revision it describes; an element record carries its
  ordinal and, only when tessellated, an `ElementSpan { entry, first_ordinal, count, bounds }`; it stores no vertex
  bytes and no duplicate index range.
- **C3**: A product element address is product-owned (BrepStudio: occurrence path + part/body + kind + stable
  `ElementId`); a triangle address remains `(entry, triangle)`; no address is a scene-node, placement or `Geometry`
  pointer, and placements share one element record.
- **C4**: A chunk is an ordinary bounded `models::Model::Entry` owning contiguous mesh data; an element is never
  split across chunks; a chunk entry placed by several nodes yields one `Geometry` leaf per node reference;
  extraction creates no per-face node, mesh or future.
- **C5**: Rendering uses ordinary `Geometry`/`Primitive`; no `Geometry` subclass is introduced and the render
  backend does not automatically merge geometry or draws.
- **C6**: Selection and highlight are product/view state; they never mutate the model, topology map or shared mesh
  buffers; all-selected placements use a view-owned material binding and preserve culling/alpha.
- **C7**: Visibility is the scene's node/scene visibility gate; an element is visible when at least one placement of
  its chunk is visible, and a hidden placement is neither drawn nor picked nor selected; no view-owned filtered index
  stream exists in this design.
- **C8**: BrepStudio pairs source and projection atomically and rejects stale pairs; source edits produce new body
  revisions and explicit element maps; generic operations stay topology-free.
- **C9**: MeshStudio has no topology-map sidecar, B-rep format registration or B-rep dependency; its mesh behavior,
  payloads and kit ABI revision are defined in `meshstudio.md` 2.21 and `ADR-2026-12-27-meshstudio-is-mesh-only.md`.
- **R1**: A 200,000-face/200,000-edge model has geometry leaves and draws bounded by chunk placement policy, not by
  face/edge count.
- **R2**: Product element selection and select-all over visible elements work within selection memory proportional
  to the element table or address set, with product-defined active domains.
- **R3**: An all-selected placement costs no extra draw and no index copy; select-all does not create per-element
  overlays; partial selection adds at most one overlay per affected placement.
- **R4**: Picking does not prebuild a triangle BVH for the whole model at open; the generic scene picker uses lazy
  per-chunk draw BVHs built only for draws whose cached bounds the ray reaches, shared placement/visibility rules,
  and a pixel-tolerant generic line query for edges that rejects by transformed draw bounds and avoids per-segment
  world transforms on conformal placements.
- **R5**: Every tessellated element record resolves to the entry and element range its `ElementSpan` describes; an
  untessellated record is not addressable; a mismatched map is refused, and a replaced or invalidated map clears
  product selection instead of resolving stale ordinals.
- **R6**: Per-face tessellation output (triangle count, winding, seam duplication and normal policy) matches the
  direct mesh path; per-face blocks are preserved before chunking.
- **R7**: MeshStudio's mesh loaders, exporters, `SceneBuild`, document/view/selection operations and tests keep
  working for topology-less models and are not coupled to B-rep modules.
- **R8**: Edge display uses `models::LineMesh` chunks; edge picking uses the generic line/segment query; topology-map
  edge ordinals exist independently of whether `edges` requested geometry.
- **N1**: Display face/edge ordinals are revision-local; BrepStudio source `ElementId`s are stable across revisions
  and edits return an explicit `ElementMap` (`brep-source.md` 2.4 / 2.6).
- **N2**: Shared mesh buffers are immutable to views; an overlay is view-owned and shares channels; no view filter
  rewrites shared bytes.
- **N3**: Chunk sizes are policy values tuned by measurement; they are not fixed mesh-format constants or public ABI
  values.
- **N4**: A model with no/invalid topology map behaves as a generic mesh: product mesh selection still works, while
  a product element domain over that map is unavailable until reload/rebuild.
- **N5**: Without `options.edges`, edge element records exist without an `ElementSpan`; the same rule applies to a
  face the mesher could not triangulate or an edge that discretized to no segment.
- **N6**: View-owned material bindings are per view, shared by the leaves of one complete base source material
  binding in that view, and preserve the base draw's shading/culling/alpha; a shared highlight material edited by
  one view must not recolour another view's copy.

## 6. Caveats and Traps

### 6.1 P1 A stale element record selects the wrong face

- **How it fails**: an element record or an ordinal from an older model revision resolves against a newer model and
  highlights/picks unrelated triangles.
- **How to detect it**: a map fails `matchesModel()`; a pick yields an ordinal outside its span; a stale
  `BrepDocument` pair is requested.
- **How to prevent it**: keep maps revision-local and paired (`AssemblyTopology`/per-body `TopologyMap`); BrepStudio
  installs source+projection atomically and rejects stale pairs; source edits rebuild topology/element maps.

### 6.2 P2 One face per node breaks as a selection contract

- **How it fails**: one node/entry/mesh per face yields hundreds of thousands of model objects, UI rows and draws;
  the 7,000-face case already runs at about 8 FPS.
- **How to detect it**: node/entry/geometry counts scale with face count; structure rows multiply per face.
- **How to prevent it**: chunked face/edge entries and a product display map resolving element addresses; no per-face
  node or geometry.

### 6.3 P3 Select-all implemented as per-element overlays

- **How it fails**: `Ctrl+A` over 200,000 faces creates 200,000 overlay geometries or CPU index copies and
  reintroduces the per-face draw problem.
- **How to detect it**: overlay count grows with selected element count; a select-all frame allocates per element.
- **How to prevent it**: classify placements as `None`/`All`/`Partial`; `All` switches a view-owned material binding,
  `Partial` creates one overlay with coalesced spans; no per-element overlay for select-all (BrepStudio
  `BrepHighlight`; MeshStudio has no element select-all).

### 6.4 P4 Eager per-triangle BVH at load

- **How to detect it**: open time/memory grows with triangle count before any pick; a whole-model BVH is built
  during scene construction.
- **How to prevent it**: `Geometry` builds its lazy per-primitive triangle tree only for a placement whose ray reaches
  the cached local bounds; small draws use the linear walk over that same cached box; edge picking uses the generic
  line query with transformed-bounds rejection, spatial chunk packing and the lazy per-stream segment BVH shared
  across placements by `DerivedStreamCache`.

### 6.5 P5 A view-owned filter rewrites shared mesh bytes

- **How it fails**: a view mutates a shared chunk's channel/index buffers to show a selection or hide elements, so
  every placement of that entry changes and the document's bytes no longer match the source.
- **How to detect it**: shared buffer identity/contents differ between source and view; two placements show
  different geometry from one entry unexpectedly.
- **How to prevent it**: overlays allocate only view-owned index/geometry wrappers sharing channels; visibility uses
  the scene gate; product selection never edits the model/mesh.

### 6.6 P6 Edge display leaks into shadow or pick paths

- **How it fails**: edge line chunks enter the opaque/shadow pass (visual noise, extra shadow draws) or edge picking
  uses triangle BVHs/ordinals instead of line segments.
- **How to detect it**: edge geometry appears in shadow draws; line hit returns a triangle ordinal; hidden edges stay
  visible.
- **How to prevent it**: put edge chunks in a product-owned forward-only transparent scene/pass, draw faces with a
  small polygon offset and edges with depth-test/no-write `LessEqual`, and use `Picker::pickLine` for segments; a
  product may drop edge geometry entirely when its policy does not show edges.

### 6.7 P7 A shared highlight material colours every view

- **How it fails**: two views share one highlight material and one view's selection/opacity/parameter edit changes
  the other's picture; or replacing a source material loses culling/alpha.
- **How to detect it**: two views with different selections show the same highlight; a highlighted transparent or
  culled part changes draw state.
- **How to prevent it**: keep the highlight-binding cache in each view's `BrepHighlight`, keyed by the complete
  base source material binding (asset/instance identity, revisions, override state); clone the base shading,
  culling and alpha state before overriding highlight values; rebind both face and split edge scenes in one edit
  batch and drop the cache with the scene.

### 6.8 P8 A per-face Mesh object costs five buffers before any data

- **How it fails**: constructing one `Mesh`/`Entry` per face allocates five channel buffers per face, dominating
  memory/open time at 200,000 faces.
- **How to detect it**: per-face `Mesh` count scales with face count; baseline memory is dominated by empty buffers.
- **How to prevent it**: emit bounded chunks; never create per-face nodes/meshes; keep `Model` generic.

### 6.9 P9 Two models of truth for face order

- **How it fails**: `TopologyMap` face/edge order and tessellation chunk element order are built by different walks
  or one source shape is reindexed, so an `ElementSpan` highlights the wrong element.
- **How to detect it**: an element span's triangles do not share the expected face AABB; topology tests fail;
  `matchesModel()` accepts counts but geometry differs.
- **How to prevent it**: build map spans from the same face/edge traversal that emitted the chunks; keep records
  revision-local and validate structural fit; BrepStudio's source `Topology` and projection share the source body
  identity (`brep-source.md` 2.4-2.5).

### 6.10 P10 A chunk entry is mistaken for a product part

- **How it fails**: a structure panel or count treats each chunk entry/node as a user part, so one part occurrence
  shows dozens/hundreds of parts; or product structure is encoded in chunk order.
- **How to detect it**: part counts change when chunk budgets change; structure rows follow entries rather than
  source parts/bodies.
- **How to prevent it**: product structure comes from the B-rep source graph (BrepStudio); MeshStudio counts entries and nodes of its generic mesh model
  without a part alias and has no B-rep chunks (`meshstudio.md` 2.21, `brep-source.md` 2.3).

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Keep one node and one mesh entry per face | object/draw/UI counts scale with face count; 7,000 faces hit 8 FPS and 200,000 cannot load this way (`G10`, `G9`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D2 | A new `BrepModel` class beside `models::Model` | every loader/exporter/`SceneBuild`/operation needs two types or conversions; duplicates identity and operations (`G1`, `G5`, `G6`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D3 | `Face`/`Edge` tables or fields on `models::Model` / `Model::Entry` | pollutes the generic mesh model and every non-CAD consumer; topology is not geometry data (`G13`, `G5`, `G6`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D4 | `BrepGeometry : Geometry` carrying face/edge identity | backend/picker still consume `GeometryDescription`/ordinals; adds subclass special cases and moves B-rep identity into graphics (`G13`, `G2`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D5 | `BufferSlice` as the default channel model in `models::Mesh` | couples model revision/lifetime to an arena and complicates edits/export; object count remains if every face is a `Mesh` (`G13`, `G10`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D6 | Render backend automatically merges geometry buffers/draws | backend does not know element identity, visibility, transforms or materials; auto-merging breaks picking/selection (`G2`, `G13`, `G8`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D7 | Promote a generic `GeometryPartition`/batch builder into graphics now | no second consumer yet; the product display map is sufficient and the generic contract waits for a second concrete consumer (`G8`) | `../backlog/graphics.md` `T121` |
| D8 | GPU ID-buffer selection pass now | requires integer colour attachments, shader/ABI and backend work before CPU element AABBs are measured insufficient; generic line picking is the immediate missing capability (`G8`, `G10`) | - |
| D9 | Per-element highlight overlays, including for select-all | cost/memory scale with selected elements; select-all would recreate the per-face draw problem (`G10`, `G11`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D10 | Flatten a solid with model-level `mergeNodes` to one entry | destroys face/edge identity and editing addresses; a display-only problem must not rewrite the document (`G13`, `G1`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D11 | Keep MeshStudio's B-rep read path and ordinal display/selection modules beside BrepStudio | two owners of B-rep formats/views with incompatible address models; dead capability and B-rep backend dependency in a mesh product (`G1`, `G5`, `G8`, `G13`) | `../decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md` |

## 8. Tests and Acceptance

The generic model, tessellation, `SceneBuild` and picking suites stay green; B-rep product display/selection is
covered by BrepStudio's suites and MeshStudio's mesh scene/selection suites. The 2026-12-29 fixed-machine benchmark
(33,334 boxes = 200,004 faces / 400,008 edges; numbers in `../memory/graphics.md`) records 14 chunk placements
(7 face + 7 edge), sub-millisecond scene build/reconcile/hide/display-mode changes, microsecond-scale warm triangle
and line picks through the lazy per-chunk BVHs, a ~0.5 ms warm cache projection and a cold projection dominated by
OCCT meshing; draw items are chunk-placement/pass terms with no face/edge-count term. Thresholds stay: draw items
bounded by chunk placement, select-all cost as bitset/address work plus at most one binding per placement, and open
time with no triangle/segment BVH build.

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | Generic `Model` stays topology-free; mesh loaders/exporters/`SceneBuild` tests unchanged; MeshStudio is mesh-only with no B-rep dependency | `tests/test_meshio`, `tests/test_graphics/SceneBuildTest.cpp`, `tests/test_meshstudio` (`MeshOperationsTest.DoesNotClaimBrepFileExtensions`), `tests/test_gui/MeshSceneTest.cpp` |
| T2 | Topology map covers all face/edge ordinals, `matchesModel()` checks span ranges against the paired model, and untessellated records carry no span | `tests/test_brep/TessellationTest.cpp` (`TopologyMapTest.MatchesSpanRangesAgainstThePairedModel`) |
| T3 | B-rep tessellation emits the expanded assembly node tree (root plus one node per occurrence path) and bounded chunk entries; only part-occurrence nodes carry entries; no per-face or per-body node/mesh; per-face triangle counts match the direct mesh; spatial packing groups far-apart clusters into localized chunks; edge chunks use `Lines` pairs and coincide with face boundaries when both families are tessellated | `tests/test_brep/TessellationTest.cpp` (`Tessellation.aBoxProjectsIntoBoundedFaceChunksAndATopologyMap`, `Tessellation.edgesCoincideWithTessellatedFaceBoundaries`), `tests/test_brepstudio/BrepStudioKitTest.cpp` (`BrepStudioKitTest.TessellationPacksFaceChunksBySpatialLocality`) |
| T4 | Filtered `SceneBuild` reuses the model tree without copying and converts a shared entry once before cloning its placements; chunk placements map leaves to model entries and element records; BrepStudio's per-kind `BrepScenePartition` retains unchanged placement leaves and node groups across a revision (including one-kind projections, shifted entry indices, per-partition converted material identity with leaf opacity, and converts a new source material instead of dropping it) and `BrepDisplayMap` builds placement/owner indexes eagerly while materializing shared per-body/kind range tables lazily on first query, resolves hits to occurrence/part/body/element addresses and back to placements through the node-entry index and bulk owner-resolved lookups; per-body topology maps come from the assembly projection | `tests/test_graphics/SceneBuildTest.cpp` (`SceneBuildTest.FilteredBuildKeepsTheTreeAndAllocatesOnlyIncludedEntries`, `SceneBuildTest.ASharedEntryIsConvertedOnceAndClonedForEachPlacement`), `tests/test_gui/BrepSelectionModelTest.cpp`, `tests/test_gui/BrepStudioTest.cpp` (`BrepStudioTest.SceneReusesUnchangedPlacementsAcrossARevisionAndDisplayMapBuildsRangesLazily`, `BrepStudioTest.SceneReconcileRefreshesEntryIndicesWhenAnEarlierEntryShifts`, `BrepStudioTest.SceneReusesUnchangedPlacementsWhenTheProjectionHasOneKind`, `BrepStudioTest.SceneReconcileKeepsConvertedMaterialIdentityPerPartition`, `BrepStudioTest.SceneReconcilePreservesPbrOpacityWhenReusingARetainedMaterial`, `BrepStudioTest.SceneReconcileConvertsANewSourceMaterialForChangedEntries`, `BrepStudioTest.DisplayMapSharesOneRangeTablePerBodyEntryAcrossOccurrences`, `BrepStudioTest.HighlightPlanMarksACompleteOwnerAllWithoutTouchingOtherOccurrences`, `BrepStudioTest.PartialHighlightPlanVisitsSharedOccurrencePlacementsThroughTheBulkLookup`, `BrepStudioTest.PruneHiddenKeepsElementsWithAVisiblePlacementThroughTheBulkLookup`), `tests/test_brepstudio/BrepStudioKitTest.cpp` |
| T5 | BrepStudio selection uses stable owner/address identity, placement/body/element groups, pure Remove, visibility pruning (including hidden descendant subtrees and hidden display-mode kinds) and edit retargeting; shared framework mechanics drive the state machine | `tests/test_gui/BrepSelectionModelTest.cpp`, `tests/test_gui/BrepStudioTest.cpp` (`BrepStudioTest.OccurrenceVisibilityRequiresAVisiblePlacementInItsSubtree`, `BrepStudioTest.FaceOnlyDisplayModeDoesNotUnhideAHiddenRootNode`, `BrepStudioTest.DisplayModePrunesOccurrenceWhenNoShownGeometryRemains`, `BrepStudioTest.FrameSelectionUsesOnlyVisibleGeometry`), `tests/test_appfw/SelectionTest.cpp` |
| T6 | Product highlight switches material for all-selected placements, creates at most one overlay for partial placements with coalesced spans, samples placement visibility once per placement, lets a selected assembly occurrence highlight its descendant placements, keeps one binding per base material even with overlapping selected occurrences, preserves base culling/alpha and leaf opacity, and hides/restores without touching shared mesh bytes | `tests/test_gui/BrepStudioTest.cpp` (`BrepStudioTest.AssemblyOccurrenceHighlightCoversDescendantPlacements`, `BrepStudioTest.PartialHighlightPlanVisitsSharedOccurrencePlacementsThroughTheBulkLookup`, `BrepStudioTest.HighlightPlanSamplesPlacementVisibilityOncePerPlacement`), `tests/test_brepstudio/BrepHighlightTest.cpp` (`BrepHighlightTest.OverlappingSelectedOccurrencesKeepOneHighlightBindingPerBaseMaterial`, `BrepHighlightTest.BaseInstancePropertiesArePreservedByTheHighlightBinding`, `BrepHighlightTest.PartialOverlayPreservesLeafOpacity`), `tests/test_gui/MeshStudioTest.cpp` |
| T7 | Picking uses lazy per-draw triangle BVHs only for draws whose bounds the ray reaches, prunes container subtrees by cached bounds with top-down transforms, finds known elements and occurrence/body owners through the product display map (including visible edge hits in Edge mode and edge silhouettes), excludes hidden placements and overlay layers, and edge picking uses the generic line query through conformal, non-uniform and singular placements | `tests/test_graphics/PickerTest.cpp` (`PickerTest.ALinePickHonorsConformalAndNonUniformPlacements`, `PickerTest.APickBoundsRejectsALargeDrawBeforeBuildingItsTree`, `PickerTest.APickPrunesASubtreeWhoseCachedBoxMissesTheRay`, `PickerTest.ALinePickPrunesASubtreeWhoseCachedBoxMissesTheTolerance`, `PickerTest.APickAccumulatesNestedTransforms`), `tests/test_gui/BrepStudioTest.cpp` (`BrepStudioTest.OccurrenceAndBodyPickingUseTheVisibleEdgeSceneInEdgeMode`), `tests/test_gui/MeshStudioTest.cpp` (`ALargeMeshBuildsItsPickTreeLazilyOnTheFirstPick`) |
| T8 | Source edits return new immutable body revisions/topology/element maps; BrepStudio rejects stale source/projection pairs and installs coherent revisions; MeshStudio has no topology-map pair | `tests/test_brepstudio/BrepStudioKitTest.cpp`, `tests/test_gui/BrepStudioTest.cpp`, `tests/test_brep/BrepSourceTest.cpp`, `tests/test_gui/MeshStudioTest.*` |
| T9 | Edge element records exist without an `ElementSpan` when `edges` is false; `edges` produces `LineMesh` chunks with `Lines` pairs and edge spans; line entries are omitted from triangle export | `tests/test_brep/TessellationTest.cpp`, `tests/test_graphics/MeshShapeTest.cpp`, `tests/test_meshio/MeshIoTest.cpp` |

## 9. Status and Evolution

### 9.1 Current status

Implemented: `models::Model` stays topology-free; `brep::TopologyMap` is the revision-local face/edge display
sidecar and `brep::TessellatedAssembly` pairs the expanded model with `AssemblyTopology`/per-body maps; the single-
shape `brep::TessellatedModel`/`tessellateToModel()` pair was removed once MeshStudio became mesh-only
(`ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`); `brep::tessellateToAssembly()` emits bounded
face/edge chunks with `models::LineMesh` for edges; `graphics` provides ordinary `Geometry` placements, lazy per-draw
BVH triangle picking and generic line picking. BrepStudio owns the product display: `BrepScene` builds generic model
scenes with a forward-only edge scene and reconciles unchanged placements across revisions, `BrepDisplayMap` maps hits
to occurrence/part/body/element addresses over `AssemblyTopology` and per-body `TopologyMap`s with lazy per-body range
tables, and `BrepSelection`/`BrepHighlight`/`BrepPickTool` implement selection, highlight and picking over the shared
`appfw` selection mechanics and the generic picker. MeshStudio's former B-rep
read path and ordinal element-display modules were removed on 2026-12-27
(`ADR-2026-12-27-meshstudio-is-mesh-only.md`); its `MeshScene`/`MeshSelection`/`MeshHighlight` now cover only its
mesh model.

### 9.2 Known gaps and backlog

- The 2026-12-29 fixed-machine benchmark is recorded in `../memory/graphics.md`: chunk budgets remain 65,536, line
  picking uses the lazy per-stream segment BVH (no further tree triggered), and the tessellation cache shares
  immutable per-body projections. A body at model entry base zero shares its cached local-index `TopologyMap`
  directly, so the single-body 200,004-face + 400,008-edge warm projection copies no records (~0.5 ms, validation
  ~0.5 ms); a body placed after another still copies and rebases its `TopologyMap` records once outside the lock
  (~2.4 ms for the 600k records before base-zero sharing), and removing that copy waits for a relative-span
  `TopologyMap` contract change (`../backlog/brep.md` item 3).
- A generic `GeometryPartition`/batch builder stays deferred to backlog `graphics.md` `T121` until a second product
  consumer exists (`../backlog/graphics.md` `T121`).
- Per-element hide and a view-owned filtered index stream wait for a product command (`N2`, `P5`); visibility in this
  design is the node/scene gate.
- The per-placement derived caches (local bounds and lazy triangle/segment trees) of cloned `Geometry` leaves share
  per stream identity through `DerivedStreamCache` (`../design/graphics-scene.md`); the one-time `retain()` copy when
  a document adopts a prebuilt projection stays as an open-time cost. `BrepDocument` sizes its `TessellationCache` to
  the installed assembly's distinct body count within its internal record budget, and cache stores replace a body's
  superseded revision and purge obsolete-options entries, so edits and options changes do not evict unchanged bodies.
  `BrepScene` now reconciles unchanged node structure and reuses unchanged placement leaves across revisions, and
  `BrepDisplayMap` derives each body/kind range table lazily on the first query, so a content change no longer scans
  or converts the whole display; `SceneBuild` converts a shared entry once and clones its placements' streams, so it
  no longer re-validates a shared mesh per placement.
- B-rep vertex/shell display records remain future work (`../backlog/brep.md` item 2); source `Topology` already
  indexes them with stable ids.
- GPU ID-buffer picking, bindless/indirect submission and backend stream-arena packing have no measured trigger yet;
  revisit after lazy draw-BVH measurements (`2.8`, `2.10`, `D8`).

### 9.3 Compatibility and migration

The generic foundation landed with `ADR-2026-12-25-brep-topology-is-a-model-sidecar`: `models::Model` stayed generic,
`brep::TopologyMap` added the revision-local sidecar, `models::LineMesh` was used for edge chunks, `SceneBuild`/`Scene`
tests and the line-pick query were updated, and `brep-operations.md` 2.12 was updated with the chunked projection.
The temporary single-shape `TessellatedModel`/`tessellateToModel()` pair was removed on 2026-12-27
(`ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`); `tessellateToMesh()` stays as the direct flat mesh
conversion and `TopologyMap` stays as the per-body sidecar.

On 2026-12-27 MeshStudio became mesh-only (`ADR-2026-12-27-meshstudio-is-mesh-only.md`,
`MESHSTUDIO_KIT_ABI_VERSION` 5u): its `MeshDocument`/payloads no longer carry a topology-map sidecar or slot
revision; `kit::loadModel()` returns `Result<sptr<Model>>`; its B-rep read path, display map/partition and
face/edge display/selection modules were deleted with their suites, replaced by MeshStudio's mesh-only
`MeshSceneTest`/`MeshSelectionTest` and BrepStudio's B-rep suites. B-rep formats and product display belong to
BrepStudio (`brepstudio.md`, `brep-source.md`). The changed installed headers (`brep::TopologyMap`,
`models::LineMesh`, `models::Mesh::triangleAt`/`segmentAt`, picker line query) are part of the same rebuild set as the
framework's existing public API change rule; `meshstudio::Kit` consumers rebuild for its own ABI revision.

## 10. References

### 10.1 Code

- Generic model and meshes: `src/base/models/sdk/vine/models/Model.hpp`, `Mesh.hpp`, `LineMesh.hpp`,
  `TriangleMesh.hpp`, `BrepShape.hpp`.
- B-rep tessellation and topology map: `src/base/brep/sdk/vine/brep/Tessellation.hpp`, `TopologyMap.hpp`,
  `src/base/brep/src/Tessellation.cpp`, `TopologyMap.cpp`, `src/base/brep/sdk/vine/brep/Backend.hpp`.
- Graphics geometry, scene build and picking: `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`,
  `Primitive.hpp`, `SceneBuild.hpp`, `RayIntersection.hpp`, `src/viz/graphics/src/SceneBuild.cpp`,
  `src/viz/graphics/src/RayIntersection.cpp`.
- BrepStudio product display: `src/apps/brepstudio/plugins/brepstudio/src/BrepDisplayMap.hpp`,
  `BrepSelection.hpp`, `BrepScene.hpp`, `BrepScenePartition.hpp`, `BrepScenePartition.cpp`,
  `BrepHighlight.hpp`, `BrepPickTool.hpp`, `BrepRenderView.hpp`, `BrepStructurePanel.hpp`,
  `src/apps/brepstudio/kit/src/`.
- MeshStudio mesh-only display/selection: `src/apps/meshstudio/plugins/meshstudio/src/MeshScene.hpp`,
  `MeshSelection.hpp`, `MeshHighlight.hpp`, `MeshPickTool.hpp`, `MeshRenderView.hpp`, `MeshDocument.hpp`,
  `MeshRead.hpp`; `src/apps/meshstudio/kit/src/ModelIO.cpp`.
- Mesh export and line-entry handling: `src/loaders/meshio/src/MeshExporter.cpp`,
  `src/apps/brepstudio/kit/src/Export.cpp`.
- Per-draw backend path evidence: `src/plugins/gfx_backend_vk/src/internal/ContentDraw.cpp`,
  `ContentPlanner.cpp`, `FrameDriver.cpp`.

### 10.2 Documents and ADRs

- B-rep operations and paired-chunk contract: `brep-operations.md` 2.12, 3.1, 9.1.
- B-rep source and product display/selection: `brep-source.md` 2.4-2.8, `brepstudio.md` 2.4-2.5.
- MeshStudio mesh-only design: `meshstudio.md` 2.12-2.13, 2.21-2.22; `meshstudio-editing.md` 2.1-2.6.
- Selection mechanics: `appfw-selection.md`.
- Geometry channels and buffers: `graphics-geometry.md` 2.1, 2.4, 2.10.
- Interaction, picking and selection ownership: `graphics-interaction.md` 2.5, 2.7.
- Scene collection and `SceneBuild`: `graphics-scene.md`; frame pipeline: `graphics-frame-pipeline.md`.
- Mesh/B-rep file I/O: `meshio-brepio-design.md`.
- Backend per-draw cost and caching: `vk-backend.md` 2.4, 9.1.
- Decisions: `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`,
  `../decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md`,
  `../decisions/ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`,
  `../decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md`.
- Open work: `../backlog/brep.md`, `../backlog/brepstudio.md`, `../backlog/graphics.md`.

### 10.3 External sources

- OpenCASCADE B-rep topology and triangulation practice: triangulation is attached to faces, and sub-element
  selection is addressed through topology maps rather than through one scene/draw object per face.
- FreeCAD/Coin3D-style CAD selection: selectable sub-elements (faces, edges, vertices) are view/domain elements
  mapped through topology, not scene nodes or geometry subclasses.
- Static-mesh rendering practice in Unreal/Unity/Filament/VTK: merge static geometry into bounded draw batches, keep
  selection/IDs outside geometry, and keep picking (CPU BVH or an ID buffer) separate from draw submission.
- OCCT `BRepMesh`/`Poly_Triangulation` and general CAD large-model display practice (topology + tessellation cache +
  sub-element selection).
