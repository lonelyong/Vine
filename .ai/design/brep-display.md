# B-rep display: generic models, topology map and chunk placements

> **Status**: current (implemented; the 200,000-face/edge benchmark thresholds remain to be recorded - see 9.1-9.2)
> **Last verified**: 2026-12-26
> **Scope**: how a B-rep solid becomes a generic `models::Model` and a rendered, selectable picture: the model stays
> topology-free, B-rep face/edge identity lives in a `brep::TopologyMap` sidecar paired with the model,
> tessellation emits bounded chunk entries, and MeshStudio owns element selection, highlight and picking over
> those entries. It excludes
> STEP/IGES I/O (`meshio-brepio-design.md`), the geometry channel and instance contracts
> (`graphics-geometry.md`), the rendering frame pipeline (`graphics-rendering.md`), and B-rep construction and
> booleans (`brep-operations.md`).
> **Sources**: `src/base/models/sdk/vine/models/Model.hpp`, `Mesh.hpp`, `LineMesh.hpp`, `BrepShape.hpp`;
> `src/base/brep/sdk/vine/brep/Tessellation.hpp`, `TopologyMap.hpp`, `src/base/brep/src/Tessellation.cpp`,
> `TopologyMap.cpp`;
> `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`, `Primitive.hpp`, `SceneBuild.hpp`,
> `src/viz/graphics/src/SceneBuild.cpp`, `src/viz/graphics/src/RayIntersection.cpp`;
> `src/apps/meshstudio/plugins/meshstudio/src/ModelDocument.hpp`, `ModelDocumentOpeners.hpp`, `ModelRead.hpp`,
> `ModelDisplay.hpp`, `ModelElements.hpp`, `ModelSelection.hpp`, `ModelScene.hpp`, `ModelHighlight.hpp`,
> `ModelPickTool.hpp`, `ModelRenderView.hpp`, `ModelStructurePanel.hpp`, `src/apps/meshstudio/kit/src/ModelIO.cpp`.
> **Backlog**: `../backlog/brep.md`, `../backlog/meshstudio.md`, `../backlog/graphics.md`

## 1. Overview

### 1.1 Problem and background

A B-rep solid currently becomes a `models::Model` with **one root node, one child node per triangulated face, and
one mesh entry per face** (`brep-operations.md` 2.12). `sceneFromModel()` turns every node into a container and
every entry into a `Geometry` leaf, so a reported 7,000-face STEP model with about 200,000 triangles becomes 7,001
model nodes, 7,000 Geometry leaves and, with the default shadow pass, about 14,000 draws in one frame. The observed
result was about 8 FPS: the bottleneck is per-face draw and model-object overhead, not the triangle count.

The same representation does not survive the larger target: a model with 200,000 faces and 200,000 edges would
create 200,000 `Model::Node` objects, 200,000 `Model::Entry` objects and 200,000 `Mesh` objects (each `Mesh`
constructs five empty buffers before any data is attached). It would also create one scene row per face, one
`QTreeWidgetItem` per node in the structure panel, and one `std::future` per face in `extractFaceBlocks()`. A
display-only merge of those per-face nodes solves the 7,000-face draw count but leaves the model object count,
memory, load time and UI unusable.

Two boundaries must stay intact while this is fixed:

- `models::Model` is the generic structured model shared by mesh loaders, exporters, operations, `SceneBuild` and
  mesh viewers. It knows nodes, entries, meshes and materials; it does not know what a B-rep face or edge is.
- `graphics::Geometry` is the generic draw unit: vertex channels plus `Primitive`s. A backend consumes
  `GeometryDescription`, and picking reports a geometry and a triangle ordinal. A face/edge-aware geometry subclass
  would not reduce draws or teach picking anything, and would move modelling identity into the graphics layer.

The mesh editing design (`meshstudio-editing.md` 2.1-2.2) already speaks in model addresses: `(entry, triangle)`
for a triangle and a model node index for a part. That vocabulary is sufficient while one face is one node; once a
face is not a node, a B-rep element needs its own address and its own displaying mapping.

### 1.2 Goals

- Keep `models::Model` topology-free: `Node`, `Entry`, `Mesh` and `Material` only; no face/edge fields and no new
  model type.
- Give a large B-rep model a bounded model object count: a solid node refers to a bounded number of ordinary model
  entries, each carrying a bounded face or edge chunk.
- Keep B-rep face/edge identity in a `brep::TopologyMap` sidecar paired with the model: all face and edge ordinals of
  the B-rep solid, and each tessellated element's `ElementSpan` in the paired model, never vertex bytes.
- Display each placement of a chunk entry as an ordinary `Geometry` leaf sharing that entry's mesh buffers; no
  display re-merge and no `Geometry` subclass.
- Support partial face/edge selection, `Ctrl+A` select-all of visible elements, and recolouring without per-element
  draws or index copies: an all-selected placement changes material, a partially selected placement gets one overlay.
- Keep picking on the generic scene picker and lazy: per-chunk draw BVHs on demand, no load-time BVH over every
  triangle, and one generic line-pick query for edges.
- Keep model and topology-map revisions paired by one owner (the document slot): an edit either updates the affected
  element records or removes the topology map; a stale face/edge record never addresses triangles it does not
  describe.

### 1.3 Non-goals

- No `brep::BrepModel`, `BrepGeometry : Geometry`, or any parallel model/geometry class.
- No face/edge fields in `models::Model`, `Model::Entry`, `models::Mesh` or `graphics::Geometry`.
- No `BufferSlice` as the default channel representation of `models::Mesh`: chunks own contiguous buffers; slices
  remain the `Geometry`/arena mechanism when several views need one buffer.
- No automatic geometry/draw merging in the render backend, and no GPU ID-buffer selection pass now; the trigger
  for each is in 9.2.
- No selection state in the graphics SDK (`graphics-interaction.md` 2.7); selection and highlight stay; shared
  domain-agnostic selection mechanics live in `appfw` (`appfw-selection.md`)
  in the product view.
- No stable element IDs across edits, no B-rep adjacency queries, no edge/vertex editing, no boolean union, and no
  STEP writer change (`../backlog/meshstudio.md` `M13`, `../backlog/brep.md`).
- No per-element hide/filtered render stream in this design: visibility is the scene's existing node/scene
  visibility; an element-level hide command is deferred until a consumer asks for it (9.2).

### 1.4 One-paragraph conclusion

> `models::Model` stays generic and carries a solid as a node over bounded chunk `Entry`s; a `brep::TopologyMap`
> sidecar owned by one document slot covers the solid's face/edge ordinals and maps tessellated elements to an
> `ElementSpan` (entry and local element range); each placement of a chunk entry becomes one ordinary `Geometry`
> leaf; MeshStudio owns a headless display/selection module with bitset element selection (one active selection domain),
> switches material for all-selected placements and draws overlays only for partially selected placements; picking
> stays on the generic scene picker with lazy chunk BVHs and generic line support, never a per-face node or a
> `Geometry` subclass.

## 2. Design Points

### 2.1 Words have one owner

- **What**: the design uses the following words with one meaning each:

  | Word | Owner | Meaning here |
  | --- | --- | --- |
  | model | `models` | `models::Model`: a placement tree of `Node`s referring to `Entry`s of `Mesh` + `Material` |
  | entry | `models` | one `Mesh` + one `Material`; a bounded face or edge slice of a solid is an ordinary `Entry` |
  | chunk | none (a role) | the role an `Entry` plays when a solid spans several entries; no `Chunk` class exists |
  | topology map | `brep` | `brep::TopologyMap`: ordered face/edge element-record tables of one B-rep solid; the face/edge display subset of source `brep::Topology` (`brep-source.md` 2.4), not the full B-rep handle (`BrepShape`) and not `graphics::Topology` (the primitive topology enum) |
  | display element | `brep` / product | one B-rep face or edge with a `TopologyMap` record; source `Topology` also indexes vertices and shells, but this design gives them no display record |
  | element record | `brep` | one face or edge record in `TopologyMap`: table position is its ordinal identity, plus
  an optional `ElementSpan`; never coordinates or buffers |
  | element span | `brep` | optional `ElementSpan { entry, first_ordinal, count, bounds }` locating one
  element's contiguous triangle (face) or segment (edge) range inside one paired `Entry`; `bounds` is entry-local |
  | element address | `brep` / product | `(kind, ordinal)` for one face or edge; revision-local; a triangle keeps
  `TriangleRef { entry, triangle }` from `meshstudio-editing.md` 2.1 |
  | placement | `graphics` / product | one `Geometry` leaf drawing one model node's reference to one `Entry`;
  its `(node, entry)` row names that reference, while the leaf itself is the identity; it shares the entry's
  buffers with every other placement |
  | display map | product | product-owned derived lookup in both directions: draw hit
  `(placement, primitive, ordinal)` to element address, and element address to its visible placements; not an index
  buffer and never stored in the model or geometry |
  | selection | product view | view state over element addresses and triangle references, with one active selection
  kind; never in the model or a geometry value |
  | highlight | product view | per-placement display state for selected elements: material switch when all of the
  placement's elements are selected, overlay when only some are |

- **Why**: `G1`, `G4`, `G12` - the design crosses four modules, and a shared word without an owner is how a
  `Chunk` type or a face field in `Model` gets invented by accident. Naming "chunk" as a role, `TopologyMap` as the
  B-rep sidecar, `ElementSpan` as the element's geometry span and "placement" as the drawn leaf keeps each concept
  out of the types that must stay generic, and keeps `brep::TopologyMap` distinct from `graphics::Topology`.
- **Boundary**: an element address names kind and ordinal, never a scene node, placement or `Geometry` pointer; a
  triangle address stays the editing design's `(entry, triangle)`; element ordinals are revision-local (`N1`). One
  shared entry can have several placements over the same element addresses; the element is data identity, the
  placement is draw state.

### 2.2 The generic model stays topology-free

- **What**: `models::Model` keeps its present shape: a root node index, `Node` values (name, transform, children,
  entry references) and `Entry` values (`mesh` + `material`). A BREP tessellation puts one solid node in the model
  and refers to several `Entry`s from `Node::meshes`; those entries are ordinary `TriangleMesh` chunks for faces
  and ordinary line/segment mesh chunks for edges. No face/edge vocabulary enters `models`.
- **Why**: `G1`, `G13`, `G5`, `G6` - the model is the shared contract of `MeshLoader`, `MeshExporter`,
  `SceneBuild`, `meshstudio::Kit` and `ModelDocument`. Adding face/edge records turns every ordinary mesh model and
  every consumer into a carrier of CAD topology, and puts a topology fact on the modelling type instead of on the
  B-rep sidecar that owns it. `G10` also matters: an ordinary `Entry` chunk already gives bounded object count and
  contiguous buffers, so topology fields buy no memory or draw benefit.
- **Boundary**: a chunk is not a new type; it is an ordinary `Entry` whose mesh holds a bounded face or edge block.
  A non-BREP model has no topology-map sidecar and behaves exactly as before (`R7`). `models::LineMesh` is a generic
  mesh-topology addition (not a face/edge concept) used by edge chunks (`N5`, `R8`).

### 2.3 B-rep topology is a topology-map sidecar, not a Model field or subclass

- **What**: `brep` defines `brep::TopologyMap`, the topology-map sidecar for one B-rep solid: an ordered face
  record table and an ordered edge record table. The tables cover all faces and edges of the solid, whether or not a face
  was triangulated or an edge was requested into the model, so ordinals do not change with tessellation success or
  `TessellationOptions`. A record's position in its table is its ordinal identity; a **tessellated** record carries
  an optional `ElementSpan { entry, first_ordinal, count, bounds }` where `entry` is the paired model's `Entry`,
  `first_ordinal` is the first triangle (face) or segment (edge) ordinal in that entry's stream, `count` is its
  length, and `bounds` is its entry-local AABB. An **untessellated** record has no span and is not addressable in the view. No record and no
  span stores an index range: the index span is derived from the element range through the mesh's triangle/segment
  rule (`models::Mesh::triangleAt()`, line pairs). The topology map is paired with the `models::Model` by the
  tessellation result and transported in `ModelDocumentPayload`; it is owned by the document's paired slot (`2.9`),
  never stored on `Model`, `Model::Entry`, `brep::BrepShape` or `graphics::Geometry`. `ModelDocumentPayload` is a
  transport value, not the owner.
- **Why**: `G1`, `G13`, `G2` - face/edge identity and its mapping into tessellated geometry are B-rep facts and
  belong to `brep`; coordinates and index bytes belong to the generic model's mesh entries. A sidecar named as a
  **map** (not as the full B-rep handle or the `graphics::Topology` primitive enum) makes the dependency directional
  (`brep -> models`; `models`, `graphics` and loaders do not depend on `brep` for this data), avoids a second model
  type, and lets non-BREP models omit the map entirely. Keeping ordinals independent of tessellation success means a
  missing triangle block never renumbers the faces after it, and an edge table exists before the edge display
  family does.
- **Boundary**: the map is not a second copy of geometry; it holds face/edge identity, optional `ElementSpan`s and
  derived bounds only. Source `brep::Topology` owns all source element tables (vertices, edges, faces, shells) and
  boundary incidence (wires/coedges, edge endpoints, shell face uses; `brep-source.md` 2.4); `TopologyMap`
  deliberately remains the face/edge display projection and stores no vertex/shell records, incidence or geometry. The model entry owns the vertices and indices (`models::Mesh`); deriving an index
  span uses the mesh's own rule, not a second range stored in the record. Loading, reloading and editing pair a model
  with its topology map through the document slot (`2.9`); a map without its matching revision is refused or
  discarded, never silently resolved (`2.9`, `R5`).

### 2.4 A chunk is a role of Entry, and the solid node owns the entries

- **What**: the B-rep tessellation entry point returns a paired tessellation result (model plus `brep::TopologyMap`)
  and puts one solid node named after the shape in the model. Its `meshes` vector references a bounded set of
  ordinary chunk entries: face chunks built from `TriangleMesh` with contiguous positions, optional normals and
  indices, and edge chunks built from `models::LineMesh` (`Topology::Lines` pairs). A chunk budget stops a chunk before its
  triangle or segment budget would be exceeded; one element larger than the budget occupies a chunk of its own and
  is never split across chunks. No face or edge gets a node, and no `std::future` per face is created: extraction
  tasks work over face ranges and fill chunk buffers directly.
- **Why**: `G10`, `G9`, `G14` - a chunk entry is the unit whose size is bounded (memory, upload, rebuild on edit
  or hide) and whose count is bounded by the budget, not by the face count. Keeping it an ordinary `Entry` means
  `sceneFromModel()` already knows how to turn it into geometry and the model readers and exporters can keep a
  single model shape (with the line-mesh handling and product counts migrated in the same change set, 9.3). The
  budget is a policy value, not a type or a fixed literal (`N3`).
- **Boundary**: a solid node references its chunks through existing `Node::meshes`; no empty root mesh entry is
  needed for hierarchy. The chunk budget is measured against draw count and rebuild cost; it is not the mesh
  format's vertex count and it does not split an element record. Vertices are not welded across face seams
  (`brep-operations.md` `C2`); each face's triangle count and winding are unchanged (`R6`). `options.edges`
  produces `LineMesh` chunks of independent `Lines` pairs; when faces are tessellated, each edge's polyline is the
  boundary polygon of an adjacent face triangulation, so the edge overlay lies exactly on the rendered face boundary
  instead of a second curve discretization (`brep-operations.md` `R10`). Without `options.edges`, the topology map's
  edge table still lists every edge with no `ElementSpan`.

### 2.5 A placement is the draw unit of a chunk entry

- **What**: each placement of a face chunk entry becomes one ordinary `Geometry` leaf in its scene (one `Primitive`
  for the chunk's triangle stream); each placement of an edge chunk entry becomes one ordinary `Geometry` with
  `graphics::Topology::Lines` segment pairs. `Geometry` shares the entry mesh's `Buffer` channels through `AttributeChannel`
  exactly as `geometryFromShape()` does today. `SceneBuild::leaf_entries` continues to map each leaf's creation
  order to `(node, entry)`; the **placement** is the leaf itself (not the `(node, entry)` pair alone, which can
  repeat). One entry referenced by two nodes yields two placements sharing the same buffers. A product display
  builder partitions the model's face entries into the opaque face scene and its edge entries into the
  product-owned forward-only edge scene (the built-in recipe's `transparent` content path), keeping one
  `(node, entry)` leaf row per built placement; the two scenes share entry buffers, and neither rewrites the
  model. A product display map built from those placement rows and `brep::TopologyMap` resolves
  `(placement, primitive, triangleOrdinal)` to a face address and `(placement, primitive, segmentIndex)` to an
  edge address; triangles in the entry stream are already in face order, so the lookup is a binary search over
  face records (or one small per-entry table).
- **Why**: `G1`, `G10`, `G5` - at 200,000 faces the old 200,000 geometry leaves collapse to a bounded number of
  chunk placements without copying vertices into a second merged arena, so the display layer adds no memory
  duplicate and the backend, `Geometry`, `SceneBuild` and picking keep their present contracts. `G14` - the
  chunk's bytes and the entry's identity have the same owner and lifetime, and the placement owns only the leaf
  that places them, so there is no second geometry cache to keep in sync. Keying highlight/visibility state by the
  placement rather than the entry is what keeps a shared entry's two placements independently drawable, hideable
  and highlightable.
- **Boundary**: no display-side re-merge across chunk entries is required at the target scale; if a later product
  combines several chunk entries into one `Geometry`, the generic element mapping belongs at that display boundary
  (`2.10`), not in `models::Mesh`. `BufferSlice` remains the slice mechanism when several `Geometry` objects share
  one `Buffer`, not a new field on `models::Mesh`. The view never rewrites an entry's shared mesh bytes for
  visibility or selection (`N2`); per-element hide/filtering is not in this design (1.3), and node/scene visibility
  hides whole leaves without changing the shared stream (`C7`). Edge base colour/width and highlight material are
  view-owned render state (entries carry no material, as faces do not), not new `models` material vocabulary. When
  both scenes exist, the view wraps the face root in a `StateNode` with a small negative polygon offset (reverse-Z:
  moves faces away) and the edge root in a `StateNode` with `LessEqual` depth test and writes disabled, so a visible
  edge on a face boundary draws over the face instead of z-fighting while an edge behind a face stays occluded; a
  face highlight overlay in that split scene takes an intermediate offset so it stays in front of the base face yet
  behind the edge line.

### 2.6 Selection is product state addressed by element ordinals over shared framework mechanics

- **What**: the product's headless `ModelSelection` owns the complete selection state: one dense
  `appfw::OrdinalSelectionSet` for face ordinals, one for edge ordinals, the `Part` singleton node selection, a
  deterministic `appfw::SelectionSet<TriangleRef>` for triangles, the active `SelectionDomain` and the paired
  topology-map handle. A face or edge ordinal is dense within its table in the paired topology map, so a
  200,000-face model costs about 25 KiB per bitset. The domain-group layout keeps `Face` and `Edge` in one retention
  group and makes `Part` and `Triangle` each exclusive; the shared `appfw::SelectionDomainState` owns the transition
  rule and `appfw::SelectionChange` names exactly which domains and/or active domain changed; `ModelRenderView` maps
  those bits into its public signals, highlights and frame requests (`appfw-selection.md` 2.4-2.6). `Replace`/`Add`/
  `Toggle` on an element address clear the point groups and make its element domain active while retaining the other
  element bitset; `Remove` only removes the address from its kind's bitset and never switches the active domain.
  `Ctrl+A` fills the active element kind's visible bitset; multiple models/documents keep independent topology-map
  identities and selections. The existing node-versus-triangle exclusivity stays; `Ctrl+click` in Part mode keeps
  its explicit triangle chord (`selectTriangleChord`: clears Part/Face/Edge, edits the triangle set, leaves Part
  active), while Triangle mode replaces on a plain click and applies the shared mode mapping (`Shift` add, `Ctrl`
  toggle, `Ctrl+Shift` remove). Face/edge clicks use the same mode mapping. The structure panel carries the
  selection-domain combo (synced to `activeSelectionDomain()`) and the view consumes bare `1`/`2`/`3`/`4` (top row or
  numpad) to switch to Part, Face, Edge and Triangle; a topology-backed document opens with Face active (a solid is
  one model node, so a plain click must address one face), a topology-less model keeps Part, and losing the map
  returns an element mode to Part; selecting a node (including a structure-panel row) clears element selection and
  makes Part active; the panel's selection readout reports the active domain's name or selected/total count.
  `Ctrl+A` fills the active element kind's bitset for every visible element; it does not hide or clear elements
  outside that set (elements outside it simply remain unselected). An element with no visible placement left is
  removed from selection; an element with another visible placement remains selected there. The element span
  resolves to the model entry and element range; selection is view state, so the document, model and topology map
  are untouched by a click.
- **Why**: `G1`, `G8`, `G13`, `G10` - `graphics-interaction.md` 2.7 and `meshstudio-editing.md` 2.2 keep selection
  content and result types out of `graphics`; the shared `appfw` mechanics (`appfw-selection.md`) give every command
  and chord one mode/domain answer, while the dense `OrdinalSelectionSet` makes full selection cheap (`Ctrl+A` is
  not a 200,000-entry container insert). Pairing
  element selection with the topology-map instance rather than the slot revision keeps it alive across scene
  rebuilds and channel-only (`Preserve`) edits, while replacing, invalidating or rejecting the map clears it in
  exactly the way a new revision used to.
- **Boundary**: selection stores element addresses, never a scene-node pointer, placement pointer or `Geometry`
  pointer; the triangle address remains `TriangleRef` per `meshstudio-editing.md` 2.1. The framework `appfw` owns
  only modes/domains/sets/change deltas; `ModelSelection` owns the product domains, topology-map pairing and opening
  rule, and no type-erased selection service enters any layer. An element is visible when
  at least one placement of its chunk is visible under the scene's existing node/scene visibility; hidden
  placements are not drawn or picked and hidden elements do not enter `Ctrl+A` (`C7`). A direct `selectElement()`
  address must be tessellated and currently visible (`placementsOf()` non-empty and a visible placement) or it is
  ignored. Multiple models/documents keep independent topology-map identities and selections; no global selection
  registry enters the framework.

### 2.7 Highlight is a three-state per-placement decision

- **What**: for each visible placement (the `Geometry` leaf of one chunk entry), the view computes one of three
  states from the current selection and that placement's element set: `None` (no selected element), `All` (every
  element of the placement selected) or `Partial` (some selected). `ModelHighlight` owns the scene mutation pass:
  overlay nodes, per-leaf material binding cache, base-binding restore and the shared highlight material; `ModelScene`
  owns the split roots' depth/line state. `None` keeps the base material; `All` switches
  that leaf's material binding to the highlight material with no new geometry and no extra draw; `Partial` keeps
  the base material and adds one overlay `Geometry` under that leaf's parent that shares the leaf's vertex
  channels (positions, and normals when the leaf draws with them) and holds only the selected indices (adjacent
  selected ranges are coalesced into contiguous spans, so one hole in a near-full placement is two spans, not one
  per element). An edge placement uses the same three states with its line material and an edge overlay. Materials
  and overlays are view-owned; selection never edits the model, topology map or shared mesh bytes. The view caches
  one highlight binding per leaf, built as a `MaterialInstance` over the leaf's base material so its culling and
  alpha policy are preserved; node highlight uses the same binding path. `Ctrl+A` therefore makes every visible face
  (or edge) placement of the active domain `All`: it recolours the whole model by material switches, with zero
  overlay draws and no index copy. Selecting one face makes one placement `Partial`: one small overlay draw.
  Full-select minus one face leaves all other placements `All` and one placement `Partial`. A face or edge element
  selected through one placement highlights every visible placement of its chunk (the element is data identity,
  the placement is draw state).
- **Why**: `G10`, `G11`, `G6` - the cost of a highlight must follow placement count, not element count. The overlay
  pattern already exists in `meshstudio-editing.md` 2.3 and shares the mesh's buffers; the material switch is the
  same engine material-binding path the viewer uses today. Keying the state by the placement keeps two placements
  of one entry independently highlightable, while the element bitset keeps them semantically the same element. This
  scales `Ctrl+A` to 200,000 faces and edges without a second full-scene pass and without 200,000 overlay objects.
- **Boundary**: an overlay is view-owned scene content on its own layer with polygon offset (faces) or a depth
  policy (edges), excluded from pick masks; an all-selected placement changes a view-owned material binding, never
  a material shared with another view/placement (`N6`). Switching the material must keep the base draw's culling
  and alpha policy (the cached `MaterialInstance` inherits them), so a highlight does not make a single-sided face
  appear or disappear. The base geometry is not duplicated or re-uploaded. Visibility is the scene's node/scene
  gate; a hidden leaf is simply not collected/drawn/picked, and no view-owned index filter is created for it
  (`C7`).

### 2.8 Picking is lazy and shares the scene picker

- **What**: the authoritative ray query is the view's generic scene picker (`Picker` / `RayIntersection`) over
  the face scene and, separately, the product-owned edge scene. It returns the hit geometry leaf, primitive and
  triangle ordinal; the product display map maps that `(placement, primitive, triangleOrdinal)` to the face record.
  Each chunk geometry prepares or adopts its own draw-level triangle BVH lazily on demand
  (`Geometry::prepareBvh()` / `Geometry::adoptBvh()`), never an eager pass over every chunk at open; a face's
  triangles are a contiguous range inside its chunk stream, so the chunk tree is enough and no per-face BVH is
  built. Edge picking uses the generic line/segment query (`Picker::pickLine` / `RayIntersection::intersectSceneLine`,
  over `graphics::Topology::Lines`/`LineStrip` with viewport pixel tolerance); it reports
  `(geometry, primitiveIndex, segmentIndex)` through `LineIntersectionResult`, and the product maps it to the edge
  record. Edge picking currently walks the visible line chunks linearly - there is no lazy line BVH yet - which is
  included in the fixed-fixture benchmark below and is a measured candidate for a generic line acceleration if its
  pick latency needs it. Element-span `bounds` are entry-local
  derived boxes usable for box selection or a later measured candidate prefilter; if such a prefilter is added it
  only narrows candidates and every exact test remains on the shared picker/geometry code, with the same
  placement, visibility and winding rules. Most important at this scale: no load-time BVH over all triangles of
  the model.
- **Why**: `G1`, `G10`, `G11`, `G7` - existing picking already owns visibility, layers, world/instance transforms,
  singular matrices and winding; a second product-only intersection implementation would be a second answer to
  the same ray question. An 8M-triangle whole-model BVH is a seconds-long build and a large resident cost for a
  query that usually needs one chunk; a lazily prepared chunk tree pays only where the ray lands. A generic line
  query serves any product edge display instead of teaching `RayIntersection` B-rep vocabulary.
- **Boundary**: the triangle picker continues to return geometry + primitive + triangle ordinal; no face/edge
  type enters `RayIntersectionResult`. The generic line query has its own generic result carrying the segment
  ordinal through `LineIntersectionResult`, not a reused triangle field. Visibility is the scene's
  existing node/scene gate, so hidden placements cannot be picked and no filtered index stream exists (`C7`).
  GPU ID-buffer picking is a later generic capability, not part of this design (`D8`).

### 2.9 Model and topology map are one revision-paired value

- **What**: `ModelDocument` owns one paired slot: the model, an optional `brep::TopologyMap`, and the slot's
  monotonically increasing revision token. The token belongs to the slot, not to `models::Model` (which has no
  revision) or to `brep::TopologyMap`; every replacement or edit commit advances it. A topology map accepted into
  the slot must fit the paired model structurally (`brep::TopologyMap::matchesModel()`: every span names an entry
  whose mesh has that many triangles/segments and no span has zero count); a payload carrying a mismatched map has
  the map discarded before installation and logs the refusal, rather than letting a record resolve to the wrong
  element. The map instance is the identity element selection is paired with: a scene rebuild and a `Preserve` edit
  keep the same map and selection, while a replacement, invalidation or discarded mismatch clears it. An edit that
  keeps its element records valid (for example `generateNormals`, which changes only channels) keeps the same map,
  and an edit whose records can no longer be trusted removes the map. A generic mesh operation (`deleteTriangles`,
  `simplify`, `mergeNodes`) never sees `brep::TopologyMap`; the document, or a brep-aware product adapter that it
  calls, owns the update-or-invalidate decision after the operation reports its change. The kit currently reports
  only "changed", not a triangle/entry remap, so the conservative default is to invalidate the topology map after
  any range-changing operation; a per-entry update waits for a future generic edit-remap contract (9.2) and is
  never guessed from pre/post counts. Loading and reloading transport `{model, topology map}` through the read
  result and payloads (`ModelDocumentPayload`, `LoadedModelPayload`) and replace the slot atomically; the existing
  load path releases `BrepShape` after tessellation, so it returns the topology map alongside the model before that
  release. A stale map is answered as "no element mapping available", never resolved against another revision.
  Topology-less models keep the existing behaviour (`R7`).
- **Why**: `G10`, `G11`, `G4` - the sidecar is a second value describing the same revision; if `Model` and
  `TopologyMap` could drift silently, a click could highlight or delete the wrong face. Naming the document slot
  and its revision as the one owner makes the check implementable without teaching `models` about B-rep or letting
  generic kit operations depend on `brep`. Keeping generic operations topology-free preserves the product
  library's dependency boundary.
- **Boundary**: the operation layer's `(entry, triangle)` replacement rule (`meshstudio-editing.md` 2.4) stays the
  edit model; element records are derived metadata of the paired model, never a second geometry store. Stable
  element IDs across edits remain backlog `M13` (`N1`). A model whose topology map was invalidated still displays
  and edits as a generic mesh; face/edge selection is unavailable until reloaded or rebuilt. A direct mutation
  through a borrowed `Model` pointer is the existing document contract's caller error; it is not a way to create a
  second revision behind the slot's back.

### 2.10 The framework gains no Geometry subclass and no automatic merge

- **What**: `Geometry`, `Primitive`, `SceneBuild` and the Vulkan backend keep their present vocabulary. The
  topology-map sidecar belongs to `brep`; selection, highlight and display mapping belong to `MeshStudio` (or a
  product display module). The only generic graphics capability this design adds is line/segment picking
  (`Picker::pickLine` / `LineIntersectionResult`), now landed; a generic element-partition value such as
  `GeometryPartition` is not introduced until a second consumer needs element addressing over batched `Geometry`
  (backlog `T121`). The backend may later pool or pack
  streams as a resource optimization, but never merges `Geometry` nodes or draws: it does not own model identity,
  visibility, material/transform grouping or selection semantics.
- **Why**: `G2`, `G8`, `G9`, `G13` - a `Geometry` subclass would be invisible to the backend and picker, add a
  special case to bounds/introspection, and put B-rep identity into graphics; an automatic backend merge would hide
  which element a draw belongs to and still pay per-primitive draw work. Deferring the generic partition keeps the
  framework from inventing an extension point before there is a second consumer; `G8` is the price paid for one
  product module that can evolve its display policy without an SDK ABI commitment.
- **Boundary**: `models::Mesh` does not adopt `BufferSlice` as its default representation; `AttributeChannel::slice`
  and `Primitive::IndexSpan` remain the `Geometry` arena mechanism. The display map and candidate trees are
  derived from `TopologyMap` + `SceneBuild::leaf_entries`, never stored in the model or a geometry value. A generic
  batch builder and partition may be promoted to `graphics` when a second consumer appears (`T121`); this design
  fixes their contracts, not an extra framework layer today.

### 2.11 Product display structures are headless product code

- **What**: the display map (`ModelElements.hpp`: placement + primitive + ordinal to element address), the
  face/edge bitsets and active selection domain plus the shared `appfw` domain-group/state sharing
  (`ModelSelection.hpp`, `appfw-selection.md`), the
  per-placement highlight planner (`ModelElements.hpp`) and its scene application (`ModelHighlight.hpp`), the
  face/edge scene builder and depth/line state (`ModelScene.hpp`), the click/key tool (`ModelPickTool.hpp`), and
  the face/edge pick dispatch across the face and edge scenes live in headless or graphics-only MeshStudio product
  modules (plain values over `brep::TopologyMap`, `SceneBuild::leaf_entries` and graphics scene facts).
  `ModelRenderView` only owns the render control and scene lifetime, installs the tool, translates pick hits
  through the display map and emits panel/command signals; `ModelSelection` has no Qt or graphics dependency.
  These structures are built and tested without a Qt widget or a window.
- **Why**: `G11`, `G10`, `G5` - at 200,000 faces, selection and picking logic is too large and too important to
  live inside a header-only view class and be testable only by clicking. A headless product module gives the
  mapping and highlight rules one testable home, while the view stays a thin presentation adapter.
- **Boundary**: this is not a new framework element-partition type (`G8`; `T121` still gates a
  generic promotion). The module depends on `brep` and `graphics` only as a product consumer; `models` does not
  depend on it, and no selection state enters the document or scene values.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Generic topology-free model | `Model` keeps nodes, entries, meshes and materials; a solid is one node over bounded chunk entries; ordinary mesh loaders and exporters keep their contracts (with product counts and line-mesh handling migrated) | in place |
| F2 | B-rep topology-map sidecar | `brep::TopologyMap` owns all face/edge element records of the solid, each with an optional `ElementSpan`; no coordinates or buffers | in place |
| F3 | Chunked face/edge tessellation | one solid node refers to bounded face/edge entries; extraction fills chunks from bounded ranges; edges use `LineMesh` with `Lines` pairs | in place |
| F4 | Display placements and element mapping | each placement of a chunk entry is one ordinary `Geometry` sharing mesh buffers; display map maps placement + primitive + ordinal to element address | in place |
| F5 | Face/edge picking | generic scene picker with lazy per-chunk draw BVHs, generic line picking with pixel tolerance, visibility gates, optional candidate AABBs from element bounds | in place |
| F6 | Element selection and select-all | view bitsets over face/edge ordinals with one active selection domain; shared `SelectionMode`/domain-group/`SelectionChange` mechanics; mixed state, partial selection and `Ctrl+A` visible; `TriangleRef` unchanged | in place |
| F7 | Three-state highlight and recolour | per-placement `None`/`All`/`Partial`: material switch for `All`, one overlay for `Partial`, zero overlay for `Ctrl+A` | in place |
| F8 | Edit/reload topology-map consistency | document slot owns model+topology map revision; generic operations stay topology-free; adapter invalidates records; stale records refused | in place |

### 3.2 F1 Generic topology-free model

- **Behaviour**: `models::Model` keeps `Node`/`Entry`/`Mesh`/`Material`; a large B-rep solid is one solid node whose
  `meshes` list names face chunk entries and edge chunk entries. A chunk is an ordinary entry; no `Face`, `Edge` or
  `TopologyMap` type is added to `models` or `Model::Entry`, and no `BufferSlice` field is added to `models::Mesh`.
  Product code that today identifies a "part" with an entry (the document's part count and panels) migrates in the
  same change set to a solid/node definition, because one solid now owns many chunk entries.
- **Constraints** (C1, C4): `Model` carries no face/edge vocabulary; a chunk owns a contiguous mesh and is bounded
  by a policy budget.
- **Requirements** (R7): non-BREP models and ordinary mesh loaders/exporters keep their current behaviour and
  results; generic line-mesh handling and product count migrations are called out in 9.3.
- **Acceptance** (T1): existing model/loader/scene tests remain unchanged; a large B-rep model has fewer entries
  than faces, no face-shaped node, and its product "part" count does not equal its chunk-entry count.
- **Caveats** (N3, N5): chunk sizes are policy values, not API constants; edge chunks use `models::LineMesh` when `options.edges` is true.

### 3.3 F2 B-rep topology-map sidecar

- **Behaviour**: `brep::TopologyMap` has ordered face record and edge record tables for one B-rep solid, covering
  all faces and edges regardless of whether each was tessellated. A table position is the element ordinal; a
  tessellated record carries an optional `ElementSpan` (`entry`, `first_ordinal`, `count`, `bounds`, where
  `first_ordinal`/`count` are triangles for a face and segments for an edge and `bounds` is entry-local); an
  untessellated record has no span and is not drawable/selectable. No record carries an index range: the index span is derived from the
  element range through `Mesh::triangleAt()` or the line-pair rule. The map is returned with the model by
  tessellation and transported by the read result and `ModelDocumentPayload`; it is not stored on the model,
  `BrepShape` or a geometry node.
- **Constraints** (C2, C3): the topology map belongs to `brep` and is paired with one model revision in the
  document slot; element addresses are `(kind, ordinal)`, never scene pointers.
- **Requirements** (R5): an element record with an `ElementSpan` resolves to the entry and element range it
  describes; a mismatched revision is refused rather than resolved.
- **Acceptance** (T2): a box's topology map lists six face records and twelve edge records even when an option did
  not tessellate one kind; every tessellated record names the expected triangle/segment span; a map paired with
  another revision is rejected or invalidated.
- **Caveats** (N1, N4): ordinals are revision-local and renumber after edits; a model with an invalidated topology
  map still works as a generic mesh.

### 3.4 F3 Chunked face/edge tessellation

- **Behaviour**: B-rep tessellation produces one solid node with a bounded set of face chunk entries and edge
  chunk entries. Faces are appended in face order into chunks without splitting a face; per-face
  vertices/normals/indices are copied into the chunk's contiguous buffers by chunked extraction tasks, not by
  creating one mesh and one future per face. Each face's triangle count, winding, seam duplication and normal
  policy are the same as `tessellateToMesh()` produces today. Edge chunks use `models::LineMesh` with
  `graphics::Topology::Lines` segment pairs (indexed when one edge's nodes are shared by its segments); a chunk
  containing several edges never uses `LineStrip`, because it would connect across edges and the engine has no
  primitive restart. When faces are tessellated, each edge's polyline comes from the same face-mesh boundary polygon,
  so the line overlay cannot drift from the rendered faces.
- **Constraints** (C4, C8): chunks are entries with contiguous buffers; extraction does not create per-face nodes
  or per-face meshes; edge chunks use the generic line-mesh family.
- **Requirements** (R6, R8): the surface triangles per face match the direct tessellation; edge output is produced
  through the line-mesh family rather than face/edge nodes.
- **Acceptance** (T3, T9): a box becomes one solid node, one face chunk entry (or the bounded number the budget
  chooses) and the expected face/edge records; a model with more faces than a chunk budget splits at face
  boundaries; `edges` produces line chunks with `Lines` pairs and edge `ElementSpan`s, while without `edges` edge
  records remain without spans.
- **Caveats** (N3, N5): the chunk budget is a display-model tuning knob; edge tessellation produces no geometry
  when `edges` is false, while its element records remain present without a span.

### 3.5 F4 Display placements and element mapping

- **Behaviour**: the product display builder turns each placement of a chunk entry into an ordinary `Geometry`
  leaf with one `Primitive`; geometry channels share the entry's mesh buffers through `AttributeChannel`. It
  partitions face entries into the opaque face scene and edge entries into the product-owned forward-only edge
  scene (the built-in recipe's `transparent` content path), so face placements cast shadows and edge placements do
  not; both scenes share buffers. In the split scene the view pushes rendered faces back with a negative polygon
  offset and draws edges with a `LessEqual`, non-writing depth state (and a view-owned line width), so visible
  edges win coincident face depth while hidden edges stay behind the solid. Each built leaf records `(node, entry)` in the same shape as
  `SceneBuild::leaf_entries`. A product display map built from those rows and `brep::TopologyMap` maps
  `(placement, primitive, triangleOrdinal)` to a face record and
  `(placement, primitive, segmentIndex)` to an edge record; face records are ordered by triangle range, so the
  lookup is a binary search or a small per-entry table. The display map is derived and view-owned; vertices are
  not copied to a second arena. One entry referenced by two nodes yields two placements sharing the same buffers.
- **Constraints** (C5): no `Geometry` subclass and no display geometry merge in the backend; mapping is a
  product/display value.
- **Requirements** (R1): the number of scene geometry leaves and draws is bounded by chunk placement count, not
  face count.
- **Acceptance** (T4): a 7,000-face / 200,000-triangle fixture has geometry leaves proportional to chunk placements
  and a total draw count far below per-face draws; a ray hit on a known triangle resolves to the owning face record;
  a shared entry hit on either placement resolves to the same element address, with two placement highlight
  states.
- **Caveats** (N2): no view filter mutates the shared entry streams; future per-element filtering is deferred
  (1.3) and would require a view-owned stream with an explicit ordinal map.

### 3.6 F5 Face/edge picking

- **Behaviour**: face picking uses the view's generic scene picker on the face scene; each chunk geometry prepares
  or adopts its draw BVH lazily on demand, and the returned `(placement, primitive, triangleOrdinal)` resolves
  through the display map. Edge picking uses the same picker path on the product-owned edge scene through the
  generic line/segment query (`Picker::pickLine` over `graphics::Topology::Lines` with viewport pixel tolerance),
  returning geometry, primitive and `segmentIndex`. Visibility is the scene's node/scene gate; no per-element
  filtered stream exists. Element-span
  bounds may serve box selection or a later candidate prefilter, but exact tests stay on the shared
  picker/geometry code. Opening a model never builds a tree over every triangle.
- **Constraints** (C7): an element with no visible placement is neither drawn nor picked; no face/edge type enters
  `RayIntersectionResult`; untessellated records are not pickable.
- **Requirements** (R4): picking never prebuilds a BVH over the whole model's triangles; edge picking applies a
  configurable pixel tolerance through the picker's camera/viewport facts.
- **Acceptance** (T7): picking a known face/edge on a multi-chunk model returns its element address; a hidden
  placement or an untessellated edge record is not picked; a pick over a large model with no prepared triangle
  trees remains fast; a click on an edge within tolerance returns the edge when edge mode is active.
- **Caveats** (N4): after topology-map invalidation, face/edge picking falls back to generic mesh picking.

### 3.7 F6 Element selection and select-all

- **Behaviour**: the product view keeps face and edge bitsets plus the existing node/triangle selection, with one
  active selection domain at a time (Part, Face, Edge or Triangle); a topology-backed document starts in Face and a
  topology-less one in Part, and losing the topology map returns Face/Edge to Part. The structure panel's
  selection-domain combo and keys `1`-`4` switch the active domain; the panel's selection readout reports the active
  domain (part name, triangle count or face/edge selected/total). Selecting in the element domain clears the
  node/triangle selection and selecting in the point domain clears the element bitsets; switching between Face and
  Edge retains both element bitsets, so a mixed element selection stays displayed and highlighted, while switching
  between the point and element domains clears the domain being left. Face/edge clicks use `SelectionMode` from the
  shared modifier mapping (plain replace, Shift add, Ctrl toggle, Ctrl+Shift remove); Triangle mode uses the same
  modes; `Ctrl+click` in Part mode keeps its editing triangle chord (`selectTriangleChord`).
  `Ctrl+A` fills the active domain's bitset with every visible element and leaves other elements unselected (it hides
  nothing). Selected element addresses survive scene rebuilds and `Preserve` edits while the same topology-map
  instance stays paired; they clear when the map is replaced, invalidated or discarded as structurally mismatched
  (`N1`, `N4`). The bitsets are enumerated into view highlight state; they are never stored in the model, topology
  map or a `Geometry`.
- **Constraints** (C3, C6, C7): selection is view state addressed by elements; hidden placements are excluded; no
  scene-node or geometry pointer is stored; no command interprets a mixed face/edge set implicitly.
- **Requirements** (R2): partial face/edge selection and `Ctrl+A` visible works for a 200,000-face/200,000-edge
  model with selection memory proportional to element count.
- **Acceptance** (T5): `Ctrl+A` selects all visible elements of the active domain; hiding the last visible placement
  of an element removes it from selection and from `Ctrl+A` (hiding one of two shared placements leaves it visible
  through the other); partial face and edge selections can coexist in the state while one active domain is picked;
  picking an element clears a selected part and picking a part clears element selection; selection-domain chords and
  the panel combo change the active domain and the panel readout follows; selection survives a scene rebuild/Preserve
  edit while the map stays valid and clears when the map changes.
- **Caveats** (N1): face/edge ordinals are not durable identifiers across edits.

### 3.8 F7 Three-state highlight and recolour

- **Behaviour**: selection maps to per-placement `None`/`All`/`Partial` states, where a placement is one geometry
  leaf of a chunk entry. `None` uses the base material; `All` switches that leaf's view-owned material binding to
  the cached highlight instance (zero new geometry, zero extra draw); `Partial` adds one overlay sharing the leaf's
  vertex channels (positions, and normals when present) with selected indices, on the highlight layer and with the
  product's offset/depth policy. Adjacent selected element ranges are coalesced into contiguous spans for the
  overlay index copy. Face and edge placements use their own highlight materials, and the instance inherits the
  base draw's culling/alpha policy; the same binding path highlights a selected part. `Ctrl+A` makes every visible
  placement of the active domain `All`, so full selection recolours the model by material state with no overlay pass;
  selecting one face or edge adds one small overlay; full selection minus one element leaves all other placements
  `All` and one placement `Partial`. A selected element highlights every visible placement of its chunk.
- **Constraints** (C6): highlight mutates only view-owned material bindings and overlay nodes, never model,
  topology map or shared mesh buffers.
- **Requirements** (R3): an all-selected placement adds no draw and no index copy; partial selection adds at most
  one overlay per affected placement; `Ctrl+A` does not create per-element overlays.
- **Acceptance** (T6): `Ctrl+A` over 200,000 faces and edges leaves the scene draw count unchanged and recolours
  every visible placement of the active domain; selecting one face changes only its placement(s); unselecting one
  from a full selection leaves exactly one partial placement per placement; a near-full placement coalesces its
  selected ranges; selection highlight does not steal its own pick.
- **Caveats** (N2, N6): view-owned material bindings must be per view/placement and preserve culling/alpha; shared
  geometry/mesh bytes stay immutable.

### 3.9 F8 Edit/reload topology-map consistency

- **Behaviour**: loading and reloading deliver a model + optional topology-map pair and install it atomically into
  the document's paired slot with a new revision. Generic operations (`deleteTriangles`, `simplify`, `mergeNodes`,
  `generateNormals`) stay topology-free; the document/brep-aware adapter re-stamps the map unchanged for
  `generateNormals`, and invalidates the map after any range-changing generic operation because the kit exposes no
  generic triangle/entry remap today (9.2). A future remap contract may upgrade `deleteTriangles` to update
  affected records instead of invalidating; it is never inferred from pre/post counts. A view resolves element
  records only against the slot's current revision; after invalidation it clears face/edge selection and falls back
  to generic mesh selection. Non-BREP models carry no topology map and keep current behaviour.
- **Constraints** (C2, C8): topology map and model are one paired revision owned by the document slot; generic
  operations do not depend on `brep`; a stale map is refused, never silently resolved; non-BREP models are
  unaffected.
- **Requirements** (R5): edits that preserve the topology map keep records correct; edits that cannot preserve it
  make element mapping unavailable rather than wrong.
- **Acceptance** (T8): `deleteTriangles` invalidates the topology map without touching other chunks' model data
  (or updates records once a remap contract exists); reloading a changed source replaces model+topology map
  together; a revision mismatch refuses face/edge selection; `generate_normals` keeps face/edge selection working;
  the generic kit does not include `brep::TopologyMap`.
- **Caveats** (N1, N4): element ordinals renumber after edits; product commands must resolve the current paired
  model/topology map after a rebuild.

## 4. Public Interface

| Interface | Contract | Notes |
| --- | --- | --- |
| `models::Model` | root index, `Node` tree, `Entry` list; node references entries | unchanged; a solid node references multiple chunk entries |
| `models::Model::Node` | name, local transform, child list, entry index list | one node per solid/part, no face/edge node |
| `models::Model::Entry` | `sptr<Mesh> mesh` + `sptr<Material> material` | a chunk is an ordinary entry; no topology field |
| `models::Mesh` / `TriangleMesh` | vertex channels + optional indices + triangle topology | face chunk mesh; no face/edge vocabulary; no default slice change |
| `brep::BrepShape` | owned B-rep handle; validity query | unchanged; topology-map sidecar is separate |
| `brep::tessellateToModel` / `brep::tessellateToMesh` / `brep::TessellationOptions` | current B-rep tessellation entry points and options | `tessellateToModel` returns `sptr<brep::TessellatedModel>` (paired model + topology map over chunked output); `tessellateToMesh` unchanged; 9.3 |
| `graphics::Geometry` / `graphics::Primitive` | channel set + one draw description | unchanged; ordinary placement geometry |
| `graphics::SceneBuild` / `graphics::sceneFromModel` | model -> scene node tree; `leaf_entries` maps leaves to `(node, entry)` | unchanged; one Geometry leaf (placement) per node reference to a chunk entry |
| `graphics::RayIntersectionResult` | hit geometry, primitive, triangle ordinal, instance | unchanged triangular result; `Picker::pickLine` returns its own `LineIntersectionResult` carrying `segmentIndex` |
| `meshstudio::kit::TriangleRef` | `(entry, triangle)` model address | unchanged; face/edge element addresses are separate topology-map/product addresses |
| `ModelDocument` / payloads | paired model+optional topology-map slot, revision, payload transport | paired slot stores `{model, topology_map}` with one revision; `commitChange()` invalidates by default, `commitChange(Preserve)` keeps channel-only edits; payloads transport the pair |
| `ModelSelection` / `SelectionChange` | complete headless selection state (`SelectionDomain`, node, `SelectionSet<TriangleRef>`, face/edge `OrdinalSelectionSet`, topology pairing); composes `appfw::SelectionDomainState` / `SelectionChange` from `appfw-selection.md` | every mutator returns domain-exact changed facts; `ModelSelection.hpp` has no Qt or graphics dependency |
| `ModelElements` / `ModelDisplay` | placement rows, bidirectional display map, per-placement highlight planner and model->face/edge partition | headless product modules; `Ctrl+A` and partial overlays stay placement-bounded |
| `ModelScene` / `ModelHighlight` | scene roots/node tables/placements/base materials/depth-line state and the highlight apply pass (bindings, overlays, restore) | product rendering internals; view installs roots and forward-only edge scene |
| `ModelPickTool` | click/key tool routing one completed click or product chord back to `ModelRenderView` | `Claim::OnRelease`, overlay layer excluded from pick mask |
| `ModelRenderView` / `ModelStructurePanel` | thin view adapter over the product modules and model tree presentation | `ModelSelection` owns selection state (`SelectionDomain`, sets, `Ctrl+A`), `ModelHighlight` applies per-placement highlight, `ModelScene` builds the scene; selection-domain combo (`activeSelectionDomainChanged`) and keys `1`-`4` switch domains, selection readout shows the active domain; node tree remains the structure panel's view |

Implemented additions: `brep::TopologyMap` (ordered face/edge element records with optional `brep::ElementSpan`s),
`brep::TessellatedModel` (the materialised tessellation result pairing a `models::Model` with that topology map;
the existing failure rules of `brep-operations.md` 2.3 answer an empty/null result), `models::LineMesh` for edge
geometry, `ModelDisplay`/`ModelElements` for product placements and element state, and the generic line-pick
extension to the graphics picker (`Picker::pickLine` / `LineIntersectionResult`). The product owns its display
map, selection bitsets and highlight overlays; a generic `GeometryPartition` remains a backlog candidate (`T121`).

The complete signatures and contracts live in the headers; this page records ownership, argument and migration
only.

## 5. Constraints, Requirements and Invariants

- **C1**: `models::Model`, its nodes, entries and `models::Mesh` carry no face/edge vocabulary; B-rep topology-map
  data stays in the `brep` sidecar.
- **C2**: A `brep::TopologyMap` is paired with one `models::Model` owned by the document slot; an element record
  carries its ordinal identity and, only when tessellated, an `ElementSpan { entry, first_ordinal, count, bounds }`;
  it stores no vertex bytes and no duplicate index range.
- **C3**: An element address is `(kind, ordinal)` in the paired topology map; a triangle address remains
  `(entry, triangle)`; no address is a scene-node, placement or `Geometry` pointer, and placements share one
  element address.
- **C4**: A chunk is an ordinary bounded `models::Model::Entry` owning one contiguous mesh; an element is never
  split across chunks; a chunk entry may be placed by several nodes, yielding one Geometry leaf (placement) per
  node reference; extraction creates no per-face node, mesh or future.
- **C5**: Rendering uses ordinary `Geometry`/`Primitive`; no `Geometry` subclass is introduced and the render
  backend does not automatically merge geometry or draws.
- **C6**: Selection and highlight are product/view state; they never mutate the model, topology map or shared mesh
  buffers; all-selected placements use a view-owned material binding and preserve culling/alpha.
- **C7**: Visibility is the scene's node/scene visibility gate; an element is visible when at least one placement of
  its chunk is visible, and a hidden placement is neither drawn nor picked nor selected; no view-owned filtered
  index stream exists in this design.
- **C8**: Model and topology map occupy one document-owned paired slot with one revision token; a map that does not
  fit the paired model structurally is discarded at installation, generic operations stay topology-free, and an
  operation that cannot preserve records invalidates them instead of leaving stale ranges.
- **C9**: Non-BREP models have no topology-map sidecar and keep their existing model/load/export/scene/selection
  behaviour; product count and line-mesh migrations for topology-bearing models are explicit in 9.3.
- **R1**: A 200,000-face/200,000-edge model has geometry leaves and draws bounded by chunk placement policy, not by
  face/edge count.
- **R2**: Partial face/edge selection and `Ctrl+A` over all visible elements work within selection memory
  proportional to the element table (bitsets), with one active selection domain.
- **R3**: An all-selected placement costs no extra draw and no index copy; `Ctrl+A` does not create per-element
  overlays; partial selection adds at most one overlay per affected placement.
- **R4**: Picking does not prebuild a triangle BVH for the whole model at open; the generic scene picker uses lazy
  per-chunk draw BVHs, shared placement/visibility rules, and a pixel tolerant generic line query for edges.
- **R5**: Every tessellated element record resolves to the entry and element range its `ElementSpan` describes; an
  untessellated record is not addressable; a structurally mismatched map is discarded at the document door, and a
  replaced or invalidated map clears element selection instead of resolving stale ordinals.
- **R6**: Per-face tessellation output (triangle count, winding, seam duplication and normal policy) matches the
  existing direct mesh path; the per-face blocks are preserved before chunking.
- **R7**: Existing mesh loaders, exporters, `SceneBuild`, `ModelDocument` and MeshStudio operations keep working for
  topology-less models; consumers receiving new line entries or chunk entries are updated in the same change set
  (9.3).
- **R8**: Edge display uses `models::LineMesh` chunks; edge picking uses the generic line/segment query
  (`Picker::pickLine` / `LineIntersectionResult`); topology-map edge ordinals exist independently of whether
  `edges` requested geometry.
- **N1**: Face/edge ordinals are revision-local; no stable element id exists (`../backlog/meshstudio.md` `M13`).
- **N2**: Shared mesh buffers are immutable to views; a highlight overlay is view-owned and shares channels; no
  view filter rewrites shared bytes.
- **N3**: Chunk sizes are policy values tuned by measurement; they are not fixed mesh-format constants or public
  ABI values.
- **N4**: A model with an absent or invalidated topology map behaves as a generic mesh: part/triangle selection
  still works, face/edge selection is unavailable until reload/rebuild.
- **N5**: Without `options.edges`, edge element records exist without an `ElementSpan`; the same rule applies to a
  face the mesher could not triangulate or an edge that discretized to no segment.
- **N6**: View-owned material bindings must be per view/placement, and a highlight material must preserve the base
  draw's culling and alpha policy; a shared material edited by one view must not recolour another view's copy. The
  view caches one highlight `MaterialInstance` per leaf across selections and drops the cache with the scene.

## 6. Caveats and Traps

### 6.1 P1 A stale element record selects the wrong face

- **How it fails**: an edit renumbers or rewrites an entry's triangles, while a face/edge record still holds the
  old `ElementSpan`; a click or highlight then resolves to another face, or a delete removes the wrong triangles.
- **How to detect it**: a topology map failing `matchesModel()` at installation, an `ElementSpan` outside its
  entry's triangle/segment count, or a selection kept after the paired map was replaced/invalidated; a test comparing
  hit ordinals before/after an edit.
- **How to prevent it**: keep model, topology map and revision in one document slot (`2.9`), update affected
  records through the product adapter or invalidate the map, and refuse stale records (`R5`, `C8`).

### 6.2 P2 One face per node breaks as a selection contract

- **How it fails**: the view still keeps node indices or `SceneBuild::nodes` as the face selection; after the
  solid becomes one node over chunk entries, clicking a face selects the whole solid or nothing.
- **How to detect it**: face selection changes node index in tests, or `SceneBuild::nodes` has one entry per solid
  while face count is large.
- **How to prevent it**: migrate selection to element addresses before switching the BREP output; keep node
  indices for parts/assemblies only (`2.6`, `9.3`).

### 6.3 P3 Ctrl+A implemented as per-element highlight objects

- **How it fails**: selecting all 200,000 faces creates 200,000 overlays or one packed index buffer per face; the
  next frame is slower than the original 8 FPS and memory spikes.
- **How to detect it**: scene node count/draw count grows with selected element count; `FrameReport` reports
  thousands of draws after `Ctrl+A`.
- **How to prevent it**: compute per-placement `None`/`All`/`Partial`; `All` switches material, only `Partial`
  creates an overlay (`2.7`, `R3`, `T6`).

### 6.4 P4 Eager per-triangle BVH at load

- **How it fails**: opening a 200,000-face model builds a BVH over millions of triangles for every chunk; open
  stalls for seconds and retains hundreds of megabytes nobody asked to pick yet.
- **How to detect it**: open time and peer memory jump with triangle count before any click; `Geometry` tree
  preparation runs in the scene build.
- **How to prevent it**: keep per-chunk draw trees lazy (`Geometry::prepareBvh()` on demand, no per-face tree),
  and keep any coarse element-bounds candidate index lazy too; keep eager pick-tree policies off the open path
  (`2.8`, `R4`, `T7`).

### 6.5 P5 A view-owned filter rewrites shared mesh bytes

- **How it fails**: a future per-element hide implementation rebuilds the entry's shared index buffer, changing
  the document and every other view; or a mesh revision invalidates unrelated caches. The current design uses
  node/scene visibility and has no per-element filter stream, so this is the trap to avoid when that feature is
  added.
- **How to detect it**: `Buffer::revision()` advances after a visibility toggle; two views disagree; an export
  reads hidden indices removed.
- **How to prevent it**: never mutate the model entry's bytes for visibility; if element hide is added later, the
  view owns a filtered stream and an explicit ordinal-to-element map (`2.5`, `N2`, `C7`, 9.2).

### 6.6 P6 Edge display leaks into shadow or pick paths

- **How it fails**: edge line chunks placed in the same opaque content scene enter the shadow pass (the built-in
  recipe stamps one layer mask on every pass) or are never picked because `RayIntersection` only walks triangle
  primitives; edges cast artifacts or cannot be selected.
- **How to detect it**: shadow map content changes when edges are shown; clicking an edge returns no hit or
  picks a face behind it.
- **How to prevent it**: put edge chunks in a product-owned forward-only content scene/pass that draws with depth
  against the face scene and casts no shadow (`BuiltinPipelineDesc::transparent` is the existing path; a layer bit
  alone cannot split the shadow pass), push faces back with a negative polygon offset and draw edges with
  `LessEqual` non-writing depth so coincident boundaries appear over faces without exposing hidden edges, and pick
  edges through the generic line query with pixel tolerance (`Picker::pickLine`; `2.8`, `R8`, `T7`).

### 6.7 P7 A shared highlight material colours every view

- **How it fails**: `All` selection swaps a material shared by two views/documents/placements, so selecting in
  one view recolours another, or replacing the material drops the base draw's culling/alpha and makes the face
  appear or disappear.
- **How to detect it**: two views of the same model disagree after selecting one; material revision changes in
  both; a single-sided face changes silhouette when selected.
- **How to prevent it**: highlight material/binding is view-owned per placement and states the base culling and
  alpha policy (`2.7`, `N6`, `C6`).

### 6.8 P8 A per-face Mesh object costs five buffers before any data

- **How it fails**: 200,000 faces make 200,000 `Mesh` objects and an order of magnitude more empty `Buffer`
  objects; memory and construction time dominate before a single triangle is drawn.
- **How to detect it**: model entry/mesh/buffer counts scale with faces; open memory is dominated by small
  allocations rather than vertex bytes.
- **How to prevent it**: chunk entries own contiguous buffers; no per-face `Mesh`; chunked extraction fills them
  directly (`2.4`, `F3`, `T3`).

### 6.9 P9 Two models of truth for face order

- **How it fails**: the topology-map face table and the chunk triangle order are built from different walks or one
  is reordered while the other is not; a hit maps to another face with the same range length.
- **How to detect it**: face record spans no longer partition the chunk's triangle range in order; a face count
  and triangle sum mismatch; a box test sees wrong face ordinals.
- **How to prevent it**: build element records and chunks in one pass in face order; verify tessellated spans cover
  the chunk stream exactly once (untessellated records have no span) (`F3`, `T2`, `T4`).

### 6.10 P10 A chunk entry is mistaken for a product part

- **How it fails**: `ModelDocument` and the info panel count entries as "parts"; after chunking, one solid shows
  hundreds of parts, and `ModelStructurePanel`/count migrations drift from the new model shape. A generic mesh
  exporter also rejects a new line-mesh entry type.
- **How to detect it**: a 7,000-face solid reports thousands of parts; `partCount()` scales with chunks; export of
  a model with edge entries throws an unsupported-mesh-type error.
- **How to prevent it**: define a product part by the solid/node (not entry), migrate document counts, panels and
  generic exporter handling in the same change set as chunked output (9.3), and keep chunk entries invisible as
  user-level parts (`F1`, `R7`, `T1`).

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Keep one node and one mesh entry per face (previous) | object count, draw count and UI rows scale with face count; the 7,000-face case already hits 8 FPS and 200,000 faces cannot be loaded this way (`G10`, `G9`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D2 | A new `BrepModel` class beside `models::Model` | every loader, exporter, `SceneBuild` and kit operation would need two types or conversions; duplicates identity and operations (`G1`, `G5`, `G6`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D3 | `Face`/`Edge` tables or fields directly on `models::Model` / `Model::Entry` | pollutes the generic mesh model and every non-CAD consumer; modeling topology is not geometry data (`G13`, `G5`, `G6`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D4 | `BrepGeometry : Geometry` carrying face/edge identity | backend and picker still consume `GeometryDescription`/ordinals; adds subclass special cases and moves B-rep identity into graphics (`G13`, `G2`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D5 | `BufferSlice` as the default channel model in `models::Mesh` | couples model revision/lifetime to an arena and complicates edits/export; object count remains if every face is a Mesh (`G13`, `G10`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D6 | Render backend automatically merges geometry buffers/draws | backend does not know element identity, visibility, transforms or materials; merging buffers does not remove per-draw plan/record work and auto-merging draws breaks picking/selection (`G2`, `G13`, `G8`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D7 | Promote a generic `GeometryPartition`/batch builder into graphics now | no second consumer yet; the product display map is sufficient and the generic contract can be promoted when a second product needs it (`G8`) | `../backlog/graphics.md` `T121` |
| D8 | GPU ID-buffer selection pass now | requires integer colour attachments, shader/ABI and backend work before CPU element AABBs are measured insufficient; generic line picking is the immediate missing capability (`G8`, `G10`) | — |
| D9 | Per-element highlight overlays, including for `Ctrl+A` | cost and memory scale with selected elements; `Ctrl+A` would recreate the per-face draw problem (`G10`, `G11`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D10 | Flatten a solid with model-level `mergeNodes` to one entry | destroys face/edge identity and editing addresses; a display-only problem must not rewrite the document (`G13`, `G1`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |

## 8. Tests and Acceptance

The baseline suites stay green for topology-less models and the existing editing behaviour; the new structural cases
below are implemented. A benchmark on a fixed machine/fixture still records draw items per frame, open time, memory,
cold/warm pick latency and hide/rebuild cost on the 200,000-face + 200,000-edge target before its thresholds are set:
draw items per frame must be the chunk-placement/pass term plus overlays with no term proportional to face/edge
count; `Ctrl+A` cost must be bitset work plus at most one binding per placement; open time must not include a
triangle BVH build. Thresholds are recorded with that benchmark, not invented in this page.

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | Generic `Model` stays topology-free; existing topology-less loaders/exporters/`SceneBuild` tests unchanged; product part count does not count chunks | `tests/test_meshio`, `tests/test_graphics/SceneBuildTest.cpp`, `tests/test_gui/MeshStudioStepTest.cpp` (`AReadStepModelCarriesChunksAndATopologyMap`) |
| T2 | Topology map covers all face/edge ordinals and pairs with one document slot; tessellated records resolve to expected `ElementSpan`s; untessellated records have no span; a map that does not fit the paired model is discarded at the document door | `tests/test_brep/TessellationTest.cpp` (`TopologyMapTest.MatchesSpanRangesAgainstThePairedModel`), `tests/test_gui/BrepSelectionTest.cpp` (`AStructuralMismatchDiscardsTheTopologyMapAtTheDocumentDoor`) |
| T3 | B-rep tessellation emits one solid node and bounded chunk entries; no per-face node/mesh; per-face triangle counts match direct mesh; edge chunks use `Lines` pairs and coincide with face-mesh boundaries when both families are tessellated | `tests/test_brep/TessellationTest.cpp` (`Tessellation.edgesCoincideWithTessellatedFaceBoundaries`) |
| T4 | Large fixture has geometry leaves bounded by chunk placements and draw count bounded; a hit resolves to the owning face; shared entry placements map to one element and two placement highlight states; 200,000 faces + 200,000 edges select and plan by placement | `tests/test_gui/BrepSelectionTest.cpp`, `tests/test_gui/ModelElementsTest.cpp` (`TwoHundredThousandFacesAndEdgesSelectAndPlanByPlacement`); 200k draw-count benchmark remains open |
| T5 | Partial face/edge selection with one active selection domain and mixed retained bitsets; a topology-backed model opens in Face while losing the map returns to Part; selection-domain chords and the structure-panel combo switch domains and update the selection readout; selecting an element and a selected part are mutually exclusive; `Ctrl+A` selects active domain's visible elements; hiding an element's last visible placement removes it from selection; selection survives a `Preserve` edit/scene rebuild while the topology map is valid and clears when the map is replaced or invalidated | `tests/test_gui/BrepSelectionTest.cpp` (`ATopologyBackedModelOpensInFaceAndLosingTheMapReturnsToPart`, `SelectionDomainChordsSwitchTheActiveDomainAndKeepFaceAndEdgeSetsTogether`, `TheStructurePanelShowsAndSwitchesTheSelectionDomainAndReadout`, `SelectingAnElementAndASelectedPartAreMutuallyExclusive`, `ARevisionPreservingEditKeepsSelectionWhileInvalidationDropsIt`), `tests/test_gui/ModelSelectionTest.cpp`, `tests/test_gui/ModelElementsTest.cpp` |
| T6 | `Ctrl+A` over faces and edges adds no overlay and recolours all visible placements by material switch; one-face selection adds one partial overlay; near-full partial selection coalesces contiguous spans; culling/alpha are inherited from the base material; split face/edge scenes carry the face depth offset and edge `LessEqual` non-writing depth state | `tests/test_gui/BrepSelectionTest.cpp` (`VisibleEdgesDrawOverFacesWhileHiddenEdgesStayOccluded`), `tests/test_gui/ModelElementsTest.cpp` (`SelectionAndHighlightPlanKeepSharedPlacementsIndependent`, `TwoHundredThousandFacesAndEdgesSelectAndPlanByPlacement`) |
| T7 | Face/edge picking finds known elements; hidden placements and untessellated records are not picked; no whole-model triangle BVH at open; edge tolerance picks an edge via generic line query | `tests/test_graphics/PickerTest.cpp`, `tests/test_gui/MeshStudioTest.cpp` (`ALargeMeshBuildsItsPickTreeLazilyOnTheFirstPick`) |
| T8 | Generic kit stays topology-free; document/adapter invalidates the topology map for range-changing edits (or updates records once a remap contract exists); reload replaces model+topology map atomically; `generate_normals` keeps records | `tests/test_gui/BrepSelectionTest.cpp`, `tests/test_meshstudio/MeshOperationsTest.cpp` |
| T9 | Edge element records exist without an `ElementSpan` when `edges` is false; `edges` produces `LineMesh` chunks with `Lines` pairs and edge spans; line entries are omitted from triangle export | `tests/test_brep/TessellationTest.cpp`, `tests/test_graphics/MeshShapeTest.cpp`, `tests/test_meshio/MeshIoTest.cpp` |

## 9. Status and Evolution

### 9.1 Current status

Implemented. `brep::tessellateToModel()` returns a paired `TessellatedModel` (one solid node over bounded face/edge chunk
entries plus a `brep::TopologyMap`), using `models::LineMesh` for independent edge segments. Loading and reloading
carry the optional topology map through the kit result, payloads and `ModelDocument`'s paired slot with a monotonic
slot revision; installation refuses a map that does not fit the paired model (`TopologyMap::matchesModel()`),
`generate_normals` preserves the map and range-changing generic edits invalidate it. MeshStudio's headless
`ModelDisplay`/`ModelElements` module partitions face and edge placements, builds the bidirectional display map and
per-placement highlight plan (coalescing contiguous partial spans); `ModelSelection` owns the headless selection
state and domain rules, `ModelScene` builds the face/edge roots and depth/line state, `ModelHighlight` owns cached
per-leaf bindings and overlays, and `ModelRenderView` wires face/edge picking, one active selection domain (Face by
default for a topology-backed model) switchable by keys `1`-`4` or the structure panel's selection-domain combo, `Ctrl+A`
select-all, exclusive point/element selection domains, edge-scene picking over the generic line query and the
face/edge depth policy so visible edges draw over faces without exposing hidden edges. A headless 200,000-face + 200,000-edge structural case exercises selection and
highlight planning; the fixed-fixture rendering/open/pick benchmark remains to be measured and recorded.

### 9.2 Known gaps and backlog

- The fixed-fixture performance benchmark (draw item count, open time, memory, cold/warm pick latency, hide/rebuild
  cost at 200,000 faces + 200,000 edges) is not yet recorded; thresholds are set with that measurement. It also
  measures edge picking, whose generic line query currently walks visible line chunks linearly (no lazy line tree
  yet) and is the trigger for adding one if needed.
- Generic line/sub-element picking is implemented in `Picker`/`RayIntersection` (`pickLine` returns
  `LineIntersectionResult`); a generic `GeometryPartition`/batch builder stays deferred to `T121` until a second
  consumer exists.
- Per-element hide and a view-owned filtered index stream are deferred until a product command asks for them
  (`N2`, `P5`); visibility in this design is the existing node/scene gate.
- Generic kit operations expose only `changed`, not a triangle/entry remap; topology-map preservation across
  `deleteTriangles` waits for a generic edit-remap contract, so the default after a range-changing edit is
  invalidation (`2.9`, `F8`, `T8`).
- GPU ID-buffer picking, bindless/indirect submission, and backend stream-arena packing have no measured trigger
  yet; revisit only after the lazy draw-BVH design is measured (`2.8`, `2.10`, `D8`).
- Stable element IDs across edits and undo are `../backlog/meshstudio.md` `M13` and `M5`; face/edge ordinals here
  are revision-local.
- A structure-panel virtualized face/edge browser is product follow-up; the node tree remains the primary view.

### 9.3 Compatibility and migration

Landed. `tessellateToModel()` now returns the paired `TessellatedModel`; `brep-operations.md` 2.12 / 3.1, the BREP
tessellation tests, `SceneBuild` tests, the product read path (`readModelFile()` and all payload doors),
`ModelDocument` counts/panels, `MeshExporter` line-entry handling, `MESHSTUDIO_KIT_ABI_VERSION` 4 and the MeshStudio
selection tests were updated together. The decision is
`../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`.

Non-BREP loaders, `SceneBuild::sceneFromModel` and the existing `TriangleRef` editing path remain compatible; the
topology map is optional and absent for them. Topology-bearing models keep their node-based product part definition
even after the map is invalidated, so chunk entries never become user-level parts.

`meshstudio::Kit` stays topology-free in its generic operations: only the read result (`brep::TessellatedModel`) and payloads
carry the optional topology map through the product boundary into the document slot.

Because `models::Model`, `brep` and the product binaries are built from this tree, no persistent ABI promise is made
for the internal model representation; the changed installed headers (`brep::TopologyMap` including
`matchesModel()`, `brep::TessellatedModel`, `models::LineMesh`, `models::Mesh::triangleAt`/`segmentAt`, and the picker
line query) are part of the same rebuild set as the framework's existing public API change rule.

## 10. References

### 10.1 Code

- Generic model and meshes: `src/base/models/sdk/vine/models/Model.hpp`, `Mesh.hpp`, `LineMesh.hpp`,
  `TriangleMesh.hpp`, `BrepShape.hpp`.
- B-rep operations and current tessellation: `src/base/brep/sdk/vine/brep/Tessellation.hpp`,
  `TopologyMap.hpp`, `src/base/brep/src/Tessellation.cpp`, `TopologyMap.cpp`, `src/base/brep/sdk/vine/brep/Backend.hpp`.
- Graphics geometry, scene build and picking: `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`,
  `Primitive.hpp`, `SceneBuild.hpp`, `src/viz/graphics/src/SceneBuild.cpp`, `src/viz/graphics/src/RayIntersection.cpp`,
  `src/viz/graphics/sdk/vine/graphics/RayIntersection.hpp`.
- Product document, read path, view and panel: `src/apps/meshstudio/plugins/meshstudio/src/ModelDocument.hpp`,
  `ModelDocumentOpeners.hpp`, `ModelRead.hpp`, `ModelPayloads.hpp`, `ModelElements.hpp`, `ModelSelection.hpp`,
  `ModelDisplay.hpp`, `ModelScene.hpp`, `ModelHighlight.hpp`, `ModelPickTool.hpp`, `ModelRenderView.hpp`,
  `ModelStructurePanel.hpp`, `ModelInfoPanel.hpp`, `src/apps/meshstudio/kit/src/ModelIO.cpp`, `DeleteTriangles.cpp`,
  `Merge.cpp`, `src/loaders/meshio/src/MeshExporter.cpp`.
- Per-draw backend path evidence: `src/plugins/gfx_backend_vk/src/internal/ContentDraw.cpp`,
  `ContentPlanner.cpp`, `FrameDriver.cpp`.

### 10.2 Documents and ADRs

- Current B-rep operations and paired-chunk contract: `brep-operations.md` 2.12, 3.1, 9.1.
- Current editing addresses, selection and overlays: `meshstudio-editing.md` 2.1-2.6.
- Product design and structure panel: `meshstudio.md` 2.12, 2.13, 9.2.
- Geometry channels and buffers: `graphics-geometry.md` 2.1, 2.4, 2.10.
- Interaction, picking and selection ownership: `graphics-interaction.md` 2.5, 2.7.
- Scene collection and `SceneBuild`: `graphics-scene.md`; frame pipeline: `graphics-frame-pipeline.md`.
- Mesh/B-rep file I/O: `meshio-brepio-design.md`.
- Backend per-draw cost and caching: `vk-backend.md` 2.4, 9.1.
- Decision: `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`.
- Editing decisions: `../decisions/ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md`,
  `../decisions/ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md`.
- Open work: `../backlog/brep.md`, `../backlog/meshstudio.md`, `../backlog/graphics.md`.

### 10.3 External sources

- OpenCASCADE B-rep topology and triangulation practice: triangulation is attached to faces, and sub-element
  selection is addressed through topology maps rather than through one scene/draw object per face.
- FreeCAD/Coin3D-style CAD selection: selectable sub-elements (faces, edges, vertices) are view/domain elements
  mapped through topology, not scene nodes or geometry subclasses.
- Static-mesh rendering practice in Unreal/Unity/Filament/VTK: merge static geometry into bounded draw batches,
  keep selection/IDs outside geometry, and keep picking (CPU BVH or an ID buffer) separate from draw submission.
- OCCT `BRepMesh`/`Poly_Triangulation` and general CAD large-model display practice (topology + tessellation
  cache + sub-element selection).
