# B-rep source model: editable bodies, assembly structure and tessellation projection

> **Status**: draft (the stable-id definition/occurrence source graph, complete boundary-incidence `Topology`
> (element tables with stable ids plus edge endpoints, face wires/coedges, shell face uses and indexed adjacency),
> source-owned occurrence-qualified element addresses, the shared shape-to-topology builder with stable-id
> preservation, atomic `AssemblyEdit` transaction with shared source validation, source/edit/assembly projection,
> bounded per-body tessellation cache with progress/cancellation, planar face offset edit, XCAF assembly reader and
> STEP assembly writer are implemented in `brep` and `brepio`; BrepStudio's document/edit/save commands consume them
> (`brepstudio.md`); arbitrary surface/body replacement remains backlog `BS8`; MeshStudio is mesh-only and no longer
> consumes the single-shape B-rep path (`ADR-2026-12-27-meshstudio-is-mesh-only.md`), while the single-shape library
> contract remains in `brep-operations.md` + `brep-display.md`)
> **Last verified**: 2026-12-28
> **Scope**: the editable B-rep source model a future editing product (`brepstudio.md`) owns: assembly/part/body
> ownership, immutable body revisions, stable element identity, product structure read from STEP, edits that produce
> new revisions, and the derived tessellation projection into a generic `models::Model` plus sidecars. It excludes
> OpenCASCADE operation algorithms (`brep-operations.md`), the read-only display contract (`brep-display.md`), file
> format details (`meshio-brepio-design.md`) and the product UI (`brepstudio.md`).
> **Sources**: `src/base/models/sdk/vine/models/Model.hpp`, `src/base/models/sdk/vine/models/BrepShape.hpp`,
> `src/base/brep/sdk/vine/brep/TopologyMap.hpp`, `src/base/brep/sdk/vine/brep/Tessellation.hpp`,
> `src/loaders/brepio/sdk/vine/brepio/BrepLoader.hpp`,
> `src/loaders/brepio/sdk/vine/brepio/BrepExporter.hpp`,
> `.ai/decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`,
> `.ai/decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md`,
> `.ai/decisions/ADR-2026-12-26-brep-product-structure-is-a-definition-occurrence-dag.md`,
> `.ai/decisions/ADR-2026-12-27-brep-face-offset-is-a-normal-offset-edit.md`,
> `.ai/decisions/ADR-2026-12-27-brep-operations-observe-progress-on-a-worker.md`,
> `.ai/decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md`,
> `.ai/decisions/ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`.
> **Backlog**: `../backlog/brepstudio.md`

## 1. Overview

### 1.1 Problem and background

The single-shape library path is read-only: `brepio` reads a STEP, IGES or BREP file into one `models::BrepShape`,
and `brep::tessellateToMesh()` serializes that shape directly into one `models::TriangleMesh`
(`brep-operations.md` 2.12). Its element ordinals are revision-local (`brep-display.md` 2.9); the former paired
single-shape display result (`TessellatedModel`/`tessellateToModel()`) was removed once MeshStudio became mesh-only
(`ADR-2026-12-27-meshstudio-is-mesh-only.md`,
`ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`). The B-rep product display belongs to BrepStudio
over the source/projection addresses below, with per-body `TopologyMap`s in `AssemblyTopology`.

That works for inspecting a single solid, but it cannot answer the next product's facts:

- **A STEP file can contain an assembly of several parts and shared subassemblies.** `STEPControl_Reader::OneShape()`
  collapses them into one `TopoDS_Shape`; product names, instance boundaries, shared part/subassembly definitions and
  instance transforms are lost.
- **A part can contain several bodies, and a part definition can be instanced more than once.** A flat face table
  cannot say which body or instance a face belongs to, and a single `TopologyMap` assumes one solid-like shape.
- **BrepStudio must edit and delete `TopoDS_Face` elements.** Deleting or offsetting a face produces a new
  topological shape; the source shape must still exist, the edit must be able to fail without changing the document,
  and the new shape's face/edge order is not the old order.
- **Selection and edit history need an identity that survives an edit.** A face ordinal is a position in one
  revision's table, not a durable element identity; dense node/part/body indices shift when structure changes.
  Reusing either after an edit addresses the wrong face, occurrence or definition.
- **Merging is not an answer to these facts.** Flattening the assembly into one shape or one `TopologyMap` destroys
  the product structure and cannot express shared definitions or instances; merging all bodies into one node loses
  the element identity an editor needs.

The repository already fixes two boundaries that this design must preserve: `models::Model` is a generic node tree
over ordinary mesh entries and materials (`brep-display.md` 2.2), and B-rep face/edge identity is a `brep::TopologyMap`
sidecar paired with a model revision, never a field on `models::Model`, `Model::Entry`, `BrepShape` or
`graphics::Geometry` (`brep-display.md` 2.3, ADR-2026-12-25). This page adds the missing **source** side above that
display projection without weakening either boundary.

### 1.2 Goals

- Keep `models::Model` generic and topology-free; give the editable B-rep source an explicit owner in `brep`.
- Model a STEP/BREP product as a DAG of shared assembly/part definitions and occurrences with stable ids, preserving
  names where the file has them and sharing both part and subassembly definitions across placements.
- Keep source geometry as immutable B-rep body revisions: an edit returns a new body and never mutates a live
  `TopoDS_Shape` or invalidates an earlier document revision in place.
- Give every topology element (vertex, edge, face and shell) a stable source identity beside its revision-local
  ordinal, keep the element-domain vocabulary in `brep`, and return an explicit element map from every topological
  edit.
- Give `Topology` the complete boundary incidence a direct editor or modeler needs - edge endpoints, oriented face
  boundary wires of coedges, oriented shell face uses and indexed reverse adjacency - as revision-local structural
  data tied to the stable element ids, without leaking backend shape types into the SDK.
- Project a B-rep assembly into a generic `models::Model` plus an assembly topology sidecar: the projection expands
  occurrences into model nodes with unique occurrence paths while shared part definitions share tessellated entries,
  per-body `brep::TopologyMap`s describe element spans, and no face or edge becomes a model node.
- State the edit contract for deleting faces and offsetting one planar face along its normal without prescribing
  every OpenCASCADE algorithm in the design page; arbitrary replacement from a named surface/body is deferred
  (`BS8`).
- Expose progress and cancellation on long projection/edit operations through the shared base progress range rather
  than product-specific callbacks, while keeping source snapshots immutable and derived caches safe to share across
  the worker/application thread boundary.
- Serialize a validated `Assembly` source graph back to a STEP product structure so an edited assembly can be saved
  without flattening its shared definitions, occurrences, names or transforms.
- State why merging is a derivative/export or explicit edit, not the representation of an assembly.

### 1.3 Non-goals

- No parametric feature history (sketches, extrusions, fillets, patterns). This page owns direct B-rep source data and
  operations on it; a feature model would be a later layer that evaluates into `Assembly`.
- No arbitrary replace-face operation against a caller-supplied surface or donor body until a consumer can name that
  input (`BS8`); `offsetFace` is a one-planar-face signed normal offset, not a general surface-replacement tool.
- No boolean/sewing implementation in this round (`../backlog/brep.md` item 1); a face deletion is a topological edit,
  not a boolean union.
- No product-structure writer for IGES or BREP, and no persistence of in-memory stable ids/element ids in STEP. STEP
  product-structure writing is the one assembly save format (2.11); IGES/BREP keep their single-shape export only.
- No B-rep fields or B-rep editing in `models::Model` or `graphics::Geometry`; MeshStudio is mesh-only and links no
  `brep`/`brepio` module (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).
- No per-instance override/unique-copy UI rule in the first round: editing a shared part definition affects its
  instances, and making one instance independent is an explicit future operation (`BS3`).
- No assembly flattening or topology-encoded hierarchy: the hierarchy is the product tree, not `TopoDS_Compound`
  nesting or ranges in one face table.
- No second B-rep backend and no per-element filtered render stream.

### 1.4 One-paragraph conclusion

**The editable B-rep source is a `brep`-owned immutable snapshot graph of stable-id shared assembly/part definitions
and named occurrences, each part holding immutable bodies whose `Topology` has one ordered table per `ElementKind`
(vertices, edges, faces, shells) with stable element identities plus complete boundary incidence (edge endpoints, face
wires of oriented coedges, shell face uses and indexed adjacency); one shared topology builder extracts element tables,
incidence and identity transitions from a backend shape, an occurrence path names each expanded placement, and
tessellation is a derived projection of that graph into a generic `models::Model` plus per-body node/body topology
sidecars over the face/edge display subset; editing produces a new body revision keeping its stable ids, complete
all-kind element map and fresh incidence, while merging or flattening is only an explicit derivative and never the
source structure.**

```mermaid
flowchart LR
    F["STEP / IGES / BREP file"] -->|"brepio XCAF / reader"| A["brep::Assembly<br/>product tree + shared definitions"]
    A -->|"brep::Part / Body"| B["BrepShape + Topology<br/>one body revision"]
    B -->|"brep edit operation"| E["New Body revision<br/>+ ElementMap"]
    E --> A
    A -->|"brep::tessellateToAssembly"| T["brep::TessellatedAssembly<br/>models::Model + AssemblyTopology"]
    T -->|"product view / pick"| P["BrepStudio / view"]
    A -->|"source of truth"| D["BrepDocument<br/>undo snapshots + paired display revision"]
    T --> D
```

## 2. Design Points

### 2.1 Words have one owner (G1, G13)

- **What**: this page uses the following words with one meaning each:

  | Word | Owner | Meaning here |
  | --- | --- | --- |
  | model | `models` | `models::Model`: a placement tree of `Node`s referring to `Entry`s of `Mesh` + `Material`; topology-free |
  | source | `brep` / B-rep document | `brep::Assembly`: the editable snapshot graph of definitions, occurrences, parts, bodies and element identity |
  | assembly definition | `brep` source | a shared, named `brep::AssemblyDefinition` holding occurrences; placements reference it by `AssemblyId`, they do not copy it |
  | occurrence | `brep` source | one `brep::Occurrence` placing a part or shared assembly definition with a local transform; `OccurrenceId` is unique in its owning definition |
  | occurrence path | `brep` source | `brep::OccurrencePath`: occurrence ids from the root to one expanded placement; empty for the root |
  | part definition | `brep` source | a shared, named `brep::Part` holding bodies; occurrences reference it by `PartId`, they do not copy it |
  | body | `brep` source | one immutable `brep::Body` revision carrying a stable `BodyId`: a `models::BrepShape` handle plus one ordered `brep::Topology` element index |
  | element | `brep` | a B-rep topology element: vertex, edge, face or shell |
  | element kind | `brep` source | `ElementKind`: the domain/table an element belongs to (`Vertex`, `Edge`, `Face`, `Shell`); one vocabulary shared by source tables and product addresses |
  | element id | `brep` source | `ElementId`: stable identity of a vertex, edge, face or shell inside a body across revisions; unique across all element tables |
  | placed body | `brep` source | `PlacedBody`: occurrence path plus stable `PartId`/`BodyId` naming one body definition placed at that occurrence; it is both the body selection/export identity and the owner context of every element in that body |
  | element address | `brep` source | `ElementAddress`: `{PlacedBody, ElementKind, ElementId}`, one occurrence-qualified source element identity shared by any consumer that addresses an element in an expanded product |
  | ordinal | `brep` source/display | position in one `ElementKind` table in one revision; revision-local and never a source identity |
  | topology index | `brep` source | `brep::Topology`: ordered tables per `ElementKind` mapping each table ordinal to a stable `ElementId`, plus revision-local boundary incidence (edge endpoints, face wires/coedges, shell face uses) and indexed reverse adjacency |
  | edge endpoints | `brep` source | `brep::EdgeEndpoints`: one edge's start/end vertex ids relative to its canonical direction; a closed edge may name the same vertex twice |
  | coedge | `brep` source | `brep::Coedge`: one oriented edge use in a face boundary wire (`ElementId edge` + `Orientation` forward/reversed); revision-local incidence, not a stable element |
  | wire | `brep` source | `brep::Wire`: one closed boundary loop of a face, stored as a contiguous coedge range with an outer/hole flag; revision-local incidence, not a stable element |
  | shell face use | `brep` source | `brep::ShellFace`: one face occurrence in a shell plus its cumulative orientation relative to the body shape |
  | topology map | `brep` display | `brep::TopologyMap`: the derived face/edge display sidecar mapping a source ordinal to `ElementSpan`; not the whole source topology |
  | tessellated assembly | `brep` | `brep::TessellatedAssembly`: a derived generic `models::Model` paired with `brep::AssemblyTopology` |

- **Why**: `G1`, `G13` - the previous pages used "part", "node", "element" and "topology" at different layers. Naming
  the source, part definition, body, element kind, element id and ordinal separately is what lets the display remain
  topology-free while the editor still knows which `TopoDS_Face` it is changing. A single word per fact prevents a
  second identity from sneaking into a mesh table, and keeping one `ElementKind` type in `brep` prevents a product
  from inventing a parallel kind enum.
- **Boundary**: the table describes concepts, not a class layout; `Assembly`, `AssemblyDefinition`, `Occurrence`,
  `OccurrencePath`, `Part`, `Body`, `ElementKind` and `Topology` are `brep` types (4.2), not additions to `models`.

### 2.2 `models::Model` stays generic; the source lives beside it (G2, G5, G13)

- **What**: `models::Model` keeps its current contract: `Node { name, transform, children, meshes }` and
  `Entry { mesh, material }`. It does not gain a `BrepShape` entry, a `TopologyMap`, face/edge tables or assembly
  metadata. The editable source is a `brep` type owned by the B-rep document; a display projection produces the
  ordinary `models::Model` and pairs it with a `brep::AssemblyTopology` sidecar.
- **Why**: `G2`, `G13` - `brep` depends on `models`, not the reverse; adding B-rep fields to `Model` reverses that
  dependency and makes every mesh loader, exporter, `SceneBuild` and non-CAD consumer carry CAD topology. It also
  repeats the already rejected option of the 2026-12-25 ADR (`brep-display.md` 2.2, 2.3). A second `BrepModel` in
  `models` is not needed either: the generic node tree already expresses names, transforms and children, and the
  display mesh entries are already ordinary `Mesh` values.
- **Boundary**: assembly nodes use the generic model node tree only as a *placement projection*; the source tree and
  the display tree may have the same shape, but the display tree is derived and is never edited as the source. A
  topology-less model has no source and no sidecar and behaves exactly as today.

### 2.3 The source is an immutable definition/occurrence graph (G1, G4, G14)

- **What**: the source value is `brep::Assembly`:

  ```text
  Assembly
    root: AssemblyId
    definitions: vector<sptr<const AssemblyDefinition>>   // sorted by AssemblyId
    parts: vector<sptr<const Part>>                        // sorted by PartId
  AssemblyDefinition { AssemblyId id; name; vector<Occurrence> occurrences }
  Occurrence { OccurrenceId id; name; Mat4d transform;
               variant<PartId, AssemblyId> target } // exactly one target kind
  Part { PartId id; name; vector<sptr<const Body>> bodies } // sorted by BodyId
  Body { BodyId id; name; sptr<const models::BrepShape> shape; Topology topology }
  ```

  An **assembly definition** is a reusable subtree; an **occurrence** places either a shared `Part` or another shared
  `AssemblyDefinition` with a local transform; the target variant makes the "exactly one target" invariant structural
  instead of two optional fields that could name both or neither. One definition can be referenced by many occurrences
  without copying its contents, so both leaf parts and subassemblies are shared. `PartId`, `BodyId`, `AssemblyId` and `OccurrenceId`
  are stable source identities; vector positions, display node indices and ordinals are dense storage/projection
  details and never identities across snapshots. An `OccurrencePath` - the occurrence ids from the root - names one
  expanded placement; the empty path names the root assembly node. The root is an `AssemblyDefinition`: a single free
  assembly label can be the root directly, while several free products or a free part shape are placed under one
  synthetic root definition. Names come from the source file or are empty; a display fallback such as "Part 1" is
  never written back into the source name.
- **Why**: `G1`, `G4`, `G14` - definition structure and placement occurrences have different lifetimes, and a DAG of
  shared definitions keeps a large repeated assembly bounded instead of copying or expanding its subtrees in the
  source. Stable ids and occurrence paths let selection, visibility, edits and a future writer address the same fact
  after a snapshot change; sorting definitions/parts/bodies by id makes lookup and projection deterministic.
- **Boundary**: `TopoDS_Compound` is not the assembly graph. A compound can be a body's internal shape container, but
  it has no names, occurrences, shared definitions or product hierarchy; using it as the assembly would force all
  product queries to reconstruct that information from topology. File formats without product structure (IGES, BREP)
  produce one synthetic part under the synthetic root. Shared subassembly labels read from XCAF remain shared
  `AssemblyDefinition`s referenced by occurrences; validation/projection refuses cycles and only the display
  projection expands occurrences.

### 2.4 A body is an immutable revision with a complete stable-id topology (G1, G10, G13)

- **What**: a `brep::Body` is one immutable revision carrying a stable `BodyId` (kept by an edit revision). It owns a
  `models::BrepShape` handle (the backend shape is still opaque outside `brep`) and one `brep::Topology`, whose
  ordered tables are selected by `ElementKind`: vertices, edges, faces and shells. Each table owns ordinals and one
  `ElementId` per element; ids are allocated from one sequence and are unique across all tables of a body. `ElementId`
  is a stable source identity; a table position is the revision-local ordinal used by `TopologyMap` (face/edge
  subset) and display selection. `ElementKind` is a `brep` source vocabulary type; BrepStudio aliases that type for
  display addresses instead of defining a parallel enum (`SelectionDomain` stays product-only because a selected
  occurrence is a placement, not a source element; `SelectionMode` and generic selection mechanics live in `appfw`,
  `appfw-selection.md`).
  - **Boundary incidence**: `Topology` also owns the complete incidence structure of the same revision:
    - `EdgeEndpoints { start, end }` per edge, naming the start/end vertex ids relative to the edge's canonical
      direction. A closed edge has `start == end`; an edge without a vertex at one end has an invalid id there.
    - `Wire` per face boundary contour: a contiguous range of `Coedge { edge, orientation }` in traversal order,
      with `outer` marking the outer wire (inner/hole wires are false). A coedge orientation is relative to the
      face's canonical orientation: `Forward` traverses the edge start-to-end, `Reversed` end-to-start. Boundary
      order follows wire connectivity, not raw backend subshape storage order.
    - `ShellFace { face, orientation }` per shell face use, in shell order; `orientation` is the face's cumulative
      orientation relative to the body shape (so winding/outward-normal decisions need no second orientation table).
    - Subshape locations are composed when incidence traversal descends into a face's wires or a shell's faces, so a
      located subshape emitted by a backend edit (for example an offset face) resolves against the same located
      element table that the ordered shape index of `mapOrderedSubshapes()` indexed.
    - Reverse adjacency `vertexEdges()`, `edgeFaces()`, `faceShells()` (each row in ascending `ElementId` order,
      duplicates removed) plus indexed `ordinalOf()`; loop, coedge and shell-use order are revision-local incidence
      indices, not stable identities, and are rebuilt with every body revision. Missing incidence is represented as
      empty (free edge, face without shell, unused vertex).
  - **Construction and edit identity**: one internal shape-to-topology builder (`brep`'s `TopologyBuild`) extracts the
    element tables, boundary incidence and id maps from the backend shape using the shared ordered traversal
    (`mapOrderedSubshapes()` for the four source kinds, `mapFacesAndEdges()` for tessellation) so the element vectors
    and their shape-to-ordinal indexes come from one pass. `makeBody()` builds fresh ids
    from one and returns the complete topology. An edit binds the old shape/topology, applies the backend operation to
    a new shape, and rebuilds: each new subshape that is `IsSame` to a previous element of the same kind keeps its
    old `ElementId`, every new subshape gets a fresh id above the old maximum, and old ids absent from the result are
    deleted; the result carries the new complete topology plus the all-kind `ElementMap`. The builder is shared by
    `deleteFaces()`, `offsetFace()` and future boolean/modeling operations, so no operation re-implements identity or
    incidence extraction.
- **Why**: `G13` - the source body owns topology and identity; the display map only owns the projection. `G14` -
  `ElementKind`, `ElementId`, the ordered table and its incidence belong to the source because they describe
  topology across revisions, while ordinals, wire/coedge indices and projection records belong to one revision.
  `G10`, `G11` - a deletion can move every later ordinal and reshape a shell; keeping the old ordinal or reusing an
  unproven shell id would address the wrong element after a commit. Complete incidence lets direct editing and
  modeling ask which faces share an edge, which loops bound a face and how a face is oriented without traversing the
  backend or inventing a second adjacency table. A stable id plus an explicit all-kind map makes the view's
  selection remap checkable and makes a stale id refusable.
- **Boundary**: the raw OCCT `TopoDS_Shape`/`TopoDS_Face` binding is private to `brep`; the public header
  forward-declares only what the module already does, and no `TopoDS_Face` pointer or `TShape` pointer becomes an
  application identity. `ElementId`s are unique across all four tables of one body. An `ElementId` only names an
  element within one body definition; `PlacedBody { OccurrencePath, PartId, BodyId }` and
  `ElementAddress { PlacedBody, ElementKind, ElementId }` (`Address.hpp`) add the occurrence path and stable
  part/body ids, because the same body under two placements holds the same element ids at two places. `PlacedBody`
  is the one value for a body at a placement: the body-selection/export identity and the owner context of an
  `ElementAddress` are the same concept, not two parallel structs. The address is a source-owned `brep` value, not a
  product or display type; a consumer resolves it against the source snapshot and uses it only through stable ids. One traversal helper orders vertices,
  edges, faces and shells for both source tables and tessellation, so face/edge display ordinals and source ids cannot
  be produced in two different orders. Coedges, loops and wires are incidence structure, not independently indexed
  elements and not selection/edit addresses; a future operation that needs a loop addresses its face or its edges in
  the current revision. A consumer that needs a face boundary re-reads the new revision's `Topology` after an edit
  rather than carrying a wire/coedge index across revisions. Face surfaces and curves remain backend-aware geometry
  queries, not fields of `Topology`.

### 2.5 Tessellation is an assembly-preserving derived projection (G1, G10, G14)

- **What**: `brep::tessellateToAssembly(const Assembly&, options)` returns a `brep::TessellatedAssembly`:

  ```text
  TessellatedAssembly
    sptr<models::Model> model
    sptr<const brep::AssemblyTopology> topology
  ```

  `model` is the expanded product structure as generic nodes (names, local transforms, children; part-occurrence
  nodes refer to shared chunk `Entry`s). One model node exists per occurrence path plus the root assembly node;
  shared assembly definitions expand into one model subtree per occurrence path, while each part definition is
  tessellated once into face/edge chunk entries and every placement shares those entries. `AssemblyTopology` owns one
  `AssemblyNodeRecord { path, PartId }` per model node and one `AssemblyBodyRecord { PartId, BodyId, topology_map,
  entries }` per body definition, so a display node and entry resolve to stable source occurrence/part/body identity.
  `TessellatedAssembly::matches(assembly)` is the one pair check: `AssemblyTopology::matchesModel()` validates that
  node paths form the model tree and body entries partition and address the model entries; the sidecar's
  `matchesAssembly()` validates source bodies, table counts and expanded occurrence paths/part targets; `matches()`
  also checks every model node's name and local transform against its source occurrence. Pairing therefore rejects a
  renamed, moved or structurally different snapshot, not only mismatched table counts. Structured display projection
  has one entry (`tessellateToAssembly()`); a single body is a one-body/one-part assembly rather than a second paired
  model type.
- **Why**: `G1`, `G14` - the display model must remain a generic placement/mesh structure, while the sidecar carries
  `brep` identity; expansion belongs to the derived projection, not the source. `G10` - at 200,000 faces per solid,
  chunk entries keep draw and object count bounded; an assembly adds nodes per expanded occurrence, not per face, and
  repeated part definitions share their buffers. A single `TopologyMap` for a flattened assembly would either
  duplicate entries per placement or make two faces with ordinal 3 indistinguishable; per-body maps plus stable
  part/body ids and occurrence-path node records are the smallest identity that remains exact.
- **Boundary**: tessellation never mutates the source, never welds face vertices across seams (`brep-operations.md`
  2.12), and never creates a model node per face or edge. `AssemblyTopology` is derived metadata; it is not stored in
  the source body and is invalidated/replaced as one value with the model revision it describes (`brep-display.md`
  2.9). `brep::TessellationCache` is a derived cache owned by the document/product, not by the source snapshot: it is
  keyed by the immutable `Body` revision object (holding a shared reference to the keyed body so an address cannot be
  reused while cached) plus the exact `TessellationOptions`, and `tessellateToAssembly(assembly, options, cache)`
  reuses a body's chunk entries and local records on a hit while still building fresh per-projection node tables and
  `TopologyMap` spans. A miss cannot make old model/topology records resolve against a new revision; clearing/dropping
  the cache changes no answer. The cache is bounded by a maximum entry count (default `TessellationCache::kDefaultCapacity`
  = 64, a fixed conservative bound rather than a measured tuning value) and evicts the least recently used body
  revision on overflow; `setCapacity()` lowers the bound immediately and a capacity of zero disables storage. An
  eviction drops only a derived entry, so the next projection recomputes it with the same answer.
  Long projection/edit entry points accept a caller-owned `vn::progress::ProgressRange`: the callee opens its own
  scope, reports body/mesher/extraction progress and observes `isCancelled()`. Cancellation stops the operation and
  returns a null projection or a refusal, never a partial model or body. `TessellationCache` synchronizes its entry
  map/LRU internally, so a document may keep one cache borrowed by a worker while the application thread owns the
  document; lookups/stores copy derived data under the lock and never hold it during backend tessellation. OCCT's
  mesher writes and cleans triangulations attached to shared `TopoDS_TShape`s, so the OCCT mesh + extraction section
  is serialized across threads by a process-local `brep` lock; the cache lock sits outside that section and distinct
  source shapes still follow the same safe contract (`P13`). Each cache entry holds one shared immutable per-body
  projection (chunk entries plus a local-index `TopologyMap`); lookup/store move only that shared handle under the
  lock (no `ElementRecord` vector is copied under the mutex), replaced and evicted entries are destroyed only after
  the lock is released, and the lock is never held during backend tessellation. A projection shares that map
  directly when the body is at model entry base zero; a body placed after another copies and rebases the body-local
  records once after the lock (rebasing `ElementSpan::entry` to the projection's entry base), because `TopologyMap`
  stores absolute entry indices.
  `TessellationCache::retain(assembly, display, options)` is the additive bridge for a consumer that receives an
  already-built projection (for example a product document opened from a file): it validates each body record against
  the source body (source body existence, matching topology-map counts, model entries with the requested mesh kind and
  non-null meshes, and spans that use the record's own entries and fit their mesh ranges), then copies that body's
  chunk entries and local face/edge records once into the shared projection under the immutable `Body` and options.
  The document seeds its cache from the installed projection at open/reload, so the first later edit already hits
  every unchanged body instead of re-tessellating the whole assembly; malformed body records are skipped and never
  poison the cache. The shared source validator runs on every projection and edit; per-body element-id uniqueness
  uses one dense byte-marker table reused across bodies in O(elements) (no hash node per id), falling back to sorting
  for sparse/huge ids so a hostile value cannot force a large allocation. Progress and cancel live in the run-scoped
  range, not in `TessellationOptions` or the source (`G14`).

### 2.6 Editing produces a new body revision and an explicit element map (G4, G11, G12)

- **What**: a B-rep edit operation lives in `brep`, takes an immutable body (or part definition) plus the requested
  `ElementId`s, and returns a result carrying `ok`, `changed`, a refusal reason, the new immutable body on success,
  and a `ElementMap` covering all element kinds:

  ```text
  ElementMap
    kept      old ElementId -> new ElementId
    deleted   old ElementIds gone from the result
    created   new ElementIds with no old identity
  ```

  Assembly-level changes go through `brep::AssemblyEdit`, a staged transaction over an immutable `Assembly`
  snapshot:

  ```text
  AssemblyEdit(base)
    replaceBody(PartId, BodyId, revision)   // patch one existing body in its part definition
    setPart(part) / removePart(PartId)      // whole part definition by stable id
    setDefinition(definition) / removeDefinition(AssemblyId)
    setRoot(AssemblyId)
    commit() -> CommitResult { ok, changed, reason, assembly }
  ```

  Staging records intentions in order and never mutates the base snapshot. `commit()` replays them onto a draft
  graph, groups all body revisions of a changed part into one new `Part` definition, and validates the complete source
  graph before returning one new snapshot sharing every unchanged definition, part and body, or a refusal with no
  snapshot. A transaction with no operation is a no-op (`ok`, `changed == false`, null snapshot). The validator used by
  `commit()` is the same source invariant check `tessellateToAssembly()` uses, so an accepted source snapshot and an
  accepted projection cannot disagree about ids, bodies, occurrence targets or cycles.

  The first operation is `brep::deleteFaces(body, face_ids)`: it rebuilds the backend shape without those faces (for
  example through OCCT's reshape/modifier path), and rebuilds the complete `Topology` through the shared shape-to-
  topology builder: all element tables, boundary incidence and the all-kind `ElementMap` come from the one builder,
  which keeps a previous id only when the backend shape identity (`IsSame`) proves the element survived and assigns
  fresh ids above the old maximum otherwise. The new revision carries the same `BodyId`. An element id that is
  unknown, stale, or not a face refuses the operation without changing anything; a backend/validation failure refuses
  it; an edit that would leave no faces/geometry refuses rather than silently deleting a whole solid. Removing faces
  from a closed solid may leave an open shell - that is a legal B-rep body result, not a silent solid repair.
  The direct modification operation is `brep::offsetFace(body, face_id, distance)`: it requires one existing planar
  face and a finite signed distance, computes that face's outward normal from its surface and orientation, moves the
  face along the normal (positive grows the solid, negative recesses it), unifies coplanar faces the backend splits,
  and rebuilds a new immutable `Body` revision through the same builder and `ElementMap`; a zero distance is an
  accepted no-op, while unknown/non-planar faces, non-finite values and backend refusals return a refusal with no new
  body. The product command `modify_face` exposes this operation with one `distance` parameter and a one-planar-face
  selection rule. Arbitrary face replacement from a caller-named surface or donor body is not part of this contract;
  it returns through backlog `BS8` when a concrete replacement input exists.
  Every long edit entry accepts an optional `ProgressRange` overload (the existing shorter overloads forward an empty
  range) and observes cancellation before/after the backend step and during projection; a cancelled edit returns a
  refusal and leaves the input body/snapshot unchanged.
- **Why**: `G4`, `G11`, `G12` - the caller needs one answer shape for success/refusal and one mapping for selection;
  a command must not re-implement topological logic or guess which face survived. `G13` - the backend operation and
  its validity checks belong in `brep`, not in the product kit or a Qt panel. Returning a new revision rather than
  mutating the live `TopoDS_Shape` keeps undo, paired display revisions and concurrent readers sound (`G10`).
  `G1`, `G4`, `G11` - one transaction and one validator own snapshot changes, so every operation (single-body,
  multi-body, product-structure) gets the same all-or-nothing commit, sharing rule and refusal reason instead of
  copying vector surgery per operation.
- **Boundary**: preservation uses backend shape identity/history where it is reliable (unchanged subshapes keep their
  ids); an element the operation cannot prove preserved gets a fresh id and old selection for it is dropped. The code
  never reuses an ordinal as identity. Editing a shared `Part` definition replaces that definition by stable `PartId`
  for every occurrence that reaches it, while every other definition/part/body is shared; editing one placement
  requires an explicit unique-part copy first (`BS3`), never an implicit clone. `AssemblyEdit` owns stage/validate/
  commit only; it owns no backend operation, projection, undo, selection or document, and every operation addresses
  stable ids rather than dense indices. A future boolean/merge or modeling operation follows the same result/map
  contract, uses the same shape-to-topology builder for the result shape, and commits through the same transaction;
  `offsetFace` is the second such operation today, while arbitrary replace-face remains backlog `BS8`. Keeping
  incidence extraction (including loop ordering and orientation) in the builder is what lets those operations add only
  their backend geometry step without re-deriving source topology.

### 2.7 STEP product structure comes from XCAF, not `OneShape()` (G4, G5, G12)

- **What**: the assembly reader in `brepio` uses OpenCASCADE's XCAF product path
  (`STEPCAFControl_Reader` with an XCAF `TDocStd_Document` / `XCAFDoc_ShapeTool`) rather than
  `STEPControl_Reader::OneShape()`:

  | XCAF / STEP fact | Source mapping |
  | --- | --- |
  | free top-level shape/assembly labels | the single free assembly definition as root, or occurrences under one synthetic `AssemblyDefinition` root with an empty name |
  | assembly label with component labels | one shared `AssemblyDefinition` with stable `AssemblyId`, whose occurrences carry stable `OccurrenceId`s |
  | component label referencing a shape/assembly label | occurrence with local `TopLoc_Location` transform targeting a stable `PartId` or `AssemblyId` |
  | shape label with solids/shells | shared `Part` with stable `PartId` and one `Body` per top-level solid/shell carrying a stable `BodyId` |
  | `TDataStd_Name` / product instance name | occurrence/definition/part name when present; an unnamed component falls back to its referred definition's name; body name comes from its shape name; empty otherwise. `TDataStd_Name` is UTF-16 and reaches `vn::String` as UTF-8 through `String::fromUtf16` (surrogate pairs preserved); STEP reads use the UTF-8 code page and the writer converts UTF-8 back to UTF-16 |
  | repeated reference to one shape or assembly label | shared `Part` / shared `AssemblyDefinition` by stable id; the source graph is not expanded per occurrence |

  IGES and BREP have no product structure: they map to one synthetic part with bodies from their top-level shapes
  under a synthetic root definition. Names and colors/visibility that XCAF provides are optional source facts; names
  may be empty or duplicate, and a display label is never used as a source identity. The existing `BrepLoader::load()`
  single-shape entry stays a library compatibility path; `loadAssembly()` is the additive entry for a product graph
  and does not change the existing single-shape read semantics. MeshStudio no longer consumes either B-rep entry
  (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).
- **Why**: `G4`, `G5`, `G12` - `STEP` product structure is a separate entity graph (`PRODUCT`, `PRODUCT_DEFINITION`,
  `NEXT_ASSEMBLY_USAGE_OCCURRENCE`, shape representations), not the `TopoDS` shape hierarchy; `OneShape()` loses it.
  XCAF is the already-vendored OCCT facility that reads that graph, names, colors and locations in one pass, and
  FreeCAD's `ImportOCAF2` demonstrates the same product-label-to-document-tree mapping in a production CAD tool.
  Keeping shared subassembly labels as shared definitions avoids exponential expansion of repeated subassemblies.
- **Boundary**: `brepio` reads files and answers an immutable `Assembly`; it does not own a document, selection,
  undo or tessellation cache. `brepio` may cache source snapshots by content fingerprint like `BrepLoader` does for
  shapes, but a document edit creates a new snapshot and never mutates a cached one. Colors/materials/visibility are
  carried only when a consumer exists (`BS6`); the first source contract fixes structure, ids, names, transforms,
  bodies and element identity. STEP writing that saves an edited assembly graph is the separate product-structure
  capability in 2.11.

### 2.8 Merging and flattening are not representation operations (G1, G10, G13)

- **What**: the source never merges parts across an assembly boundary and never flattens the assembly into one shape
  or one topology table. Display performance is solved by chunk entries, shared part entries and node placements
  (2.5), not by merging nodes. `meshstudio::Kit`'s generic `mergeNodes()` remains a generic mesh edit on
  `models::Model`; BrepStudio does not use it as a source edit, and MeshStudio is mesh-only with no topology map to
  invalidate (`ADR-2026-12-27-meshstudio-is-mesh-only.md`). A whole-assembly flat mesh is only a derived export
  artifact and must not be written back as the source; a geometric merge of bodies is an explicit B-rep/boolean edit
  (`../backlog/brep.md` item 1, `BS4`), not an import normalization.
- **Why**: `G1`, `G10`, `G13` - merging across parts destroys product names, instance identity, shared definitions
  and per-part visibility/edit addresses; boolean/fuse additionally changes face identity and may split faces. A
  display-only performance problem must not rewrite the document, and a topology ordinal table cannot stand in for
  an instance tree. Keeping merge as a derivative/explicit edit leaves both the source and the display mapping exact.
- **Boundary**: the document may offer a flat export (STL/OBJ) as a temporary derived copy with no promise of
  element addresses in the output; BrepStudio's `export_mesh` does this through `models::ModelSubset`
  (`models-subset.md`), including selected occurrences/bodies/faces, and never writes the derived model back. A
  future "merge bodies within one part" operation belongs to `brep` source edits and follows the element-map
  contract of 2.6. No automatic backend merge is reintroduced (`brep-display.md` 2.10).

### 2.9 Module and product boundaries (G2, G5, G9, G12)

| Module | Owns | Does not own | OpenCASCADE |
| --- | --- | --- | --- |
| `models` | generic `Model`, `Node`, `Entry`, `Mesh`, `Material`; `BrepShape` handle with identity and revision | product hierarchy, face/edge identity, edit operations | none (only forward declaration) |
| `brep` | `Assembly`/`AssemblyDefinition`/`Occurrence`/`OccurrencePath`/`Part`/`Body`/`Topology`, stable ids (`PartId`, `BodyId`, `AssemblyId`, `OccurrenceId`, `ElementId`), edit operations, `TessellatedAssembly`/`AssemblyTopology` and per-body topology maps, tessellation, construction | files, product documents, Qt, selection/highlight, undo | optional, PRIVATE |
| `brepio` | STEP/IGES/BREP reading and writing, including the XCAF assembly reader | document, source ownership after load, editing | optional, PRIVATE |
| `brepstudio` | `BrepDocument` (source snapshot + derived display pair + undo), commands, panels, view, selection | OCCT algorithms, generic model/display contracts | through `brep`/`brepio` only |
| `meshstudio` | its mesh `MeshDocument`, view, selection/highlight and mesh commands | B-rep source editing, assembly product structure, B-rep formats/display | none (mesh-only) |
| `graphics` | generic scene, geometry, picking, material bindings | B-rep types, topology, assembly semantics | none |

- **What**: the table is the ownership rule for this design. `brepstudio` is a product root (`src/apps/brepstudio/`)
  with GUI and console (`brepstudio-cli`) front ends, a product kit (`brepstudio::Kit`) and a content plugin following
  `apps-product-template.md`; its `BrepDocument` is plugin-private and owns the source + display pair. `meshstudio`
  is mesh-only and links no `brep`/`brepio` (`ADR-2026-12-27-meshstudio-is-mesh-only.md`); BrepStudio owns B-rep
  formats/source/display. `brep` remains backend-private like `brep-operations.md` 2.1: no OCCT header or link is
  inherited by a consumer.
- **Why**: `G2`, `G5` - the source/edit facts live in `brep`; file parsing in `brepio`; product behavior in the
  product root; generic display in `models`/`graphics`. `G9` - a new format or edit operation extends its owner
  without touching `models` or `graphics`. `G12` - module names state the subject (`Assembly`, `AssemblyDefinition`, `ElementMap`,
  `TessellatedAssembly`) rather than hiding a generic type behind a product-specific field.
- **Boundary**: the source types are `brep` SDK types, not framework modules and not `models` types; no framework
  selection/element type is introduced. `brepio` depends on `brep` for the immutable source values it returns
  (`BrepLoader` exposes `Assembly` in its public header); `brep` does not depend on `brepio`. A future generic
  consumer of `Assembly` can use it without linking a product; a product view can build its own display layer
  over `TessellatedAssembly`. Inside `vn::brep` public names drop the redundant `Brep` prefix (`Assembly`,
  `AssemblyDefinition`, `Occurrence`, `OccurrencePath`, `Part`, `Body`, `Topology`, `ElementKind`, `ElementMap`,
  `PlacedBody`, `ElementAddress`, `EditResult`, `makeBody`), matching existing
  `TopologyMap`/`TessellationOptions`/`ElementId`; the BrepStudio plugin imports the source `ElementKind`,
  `PlacedBody` and `ElementAddress` names for display/selection and keeps its product-specific `SelectionDomain`
  while aliasing `appfw::SelectionMode`;
  `BrepShape` keeps its prefix because it lives in `vn::models` beside generic `Shape`. `Edit.hpp` and `deleteFaces()` are core immutable-body algorithm and data
  values, not product business: the assembly edit plus projection (`deleteFacesInAssembly`/`AssemblyEditResult`),
  document history/undo/dirty, selection remap and commands stay in `brepstudio::Kit` and the BrepStudio plugin; the
  kit's source entry points take stable `PartId`/`BodyId` ids, never dense indices.

### 2.10 Failure, stale identity and unchanged behavior (G4, G11)

- **What**: every source/read/edit failure is a value with a reason, never an exception across the API and never a
  partial install: a failed read does not replace the document source; a refused edit returns unchanged input; a
  stale `ElementId` or body revision refuses; a display projection is accepted only when `TessellatedAssembly::
  matches(assembly)` holds for the source snapshot, mirroring the revision-paired sidecar rule (`brep-display.md`
  2.9); BrepStudio's `BrepDocument` owns that source/projection pair. The document either holds both paired halves or is empty; a mismatched source/projection pair is refused at
  the opener and discarded by the document constructor. Source edits commit through `AssemblyEdit` against the one
  source validator shared with tessellation; a refused transaction or projection returns no new snapshot/pair. A
  cancelled projection/edit returns null/refusal with the input unchanged; the caller maps cancellation to its own
  status rather than receiving a half-built body. The existing single-shape `BrepLoader::load()` and
  `tessellateToMesh()` behavior remains unchanged as a library compatibility path; MeshStudio is mesh-only and no
  longer consumes B-rep I/O (`ADR-2026-12-27-meshstudio-is-mesh-only.md`), and the single-shape paired
  `TessellatedModel`/`tessellateToModel()` API was removed
  (`ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`). A build without OCCT still compiles and answers
  capability/failure deterministically (`brep-operations.md` 2.3, 2.4).
- **Why**: `G4`, `G11` - a user cannot act on "some shape changed"; a stream of partial edits and stale maps is
  undebuggable. Keeping the library single-shape I/O/direct-mesh entry points intact lets existing library users keep
  working while BrepStudio's source lands incrementally (`G9`).
- **Boundary**: this page does not promise ABI stability for planned types before they exist; it does promise that
  existing consumers continue to see the old read-only contracts. Backend failure detection uses the same capability
  query pattern as `brep` (`hasBackend`) and returns failure values rather than throwing.

### 2.11 STEP assembly writing serializes the source graph, not display or identity (G1, G4, G12)

- **What**: `brepio::BrepExporter` gains `exportAssembly(const Assembly&, BrepFormat, path|ostream)`. It accepts
  `BrepFormat::Step` only: `Iges`, `Brep` and `Unknown` answer `Unsupported` here (they keep the single-shape
  `exportAs(shape, ...)` writer), as does a build without the OpenCASCADE backend. The snapshot is validated through
  the public `brep::validateAssembly()` first (the same source validator used by `AssemblyEdit::commit()` and
  tessellation); a malformed snapshot, an empty assembly or an occurrence transform that is not a finite affine
  placement answers `InvalidData`. The file path entry builds the document in memory and creates parent directories /
  writes the file only after the transfer succeeded, so a refused or cancelled write leaves no partial file.
- **What it writes**: each reachable `AssemblyDefinition` becomes one XCAF assembly label (shared by every occurrence
  that references its `AssemblyId`), each reachable `Part` becomes one shared XCAF shape label holding its body shapes
  as a compound when the part has more than one body, and each occurrence becomes a component of its owner's label
  carrying its local transform (`Mat4d` -> `TopLoc_Location`) and occurrence name. Definition/part names and
  occurrence names are written when non-empty; the root definition is the one free product label. The graph is
  traversed from the root, so definitions/parts unreachable from the root are not written. Stable `PartId`/`BodyId`/
  `AssemblyId`/`OccurrenceId`/`ElementId` values, body names, derived display/selection state and element maps are
  in-memory source metadata and are not stored by STEP; a reload assigns fresh source ids. The writer does not
  mutate the snapshot or touch the display projection.
- **Why**: `G1`, `G4`, `G12` - the source snapshot is the truth to save, and STEP product structure already has one
  carrier in this module (XCAF, 2.7). Writing the same definition/occurrence graph as shared product labels preserves
  hierarchy, shared definitions, names and transforms instead of flattening the assembly; validating with the same
  source rule means a snapshot that projection or editing refused can never be written as if it were valid.
  Separating in-memory identities from the file representation keeps stable ids a source contract rather than an
  accident of STEP naming.
- **Boundary**: writing lives in `brepio`; `brep` owns validation and the source types, and OCCT/XCAF stays private to
  `brepio`/`brep`. The single-shape `BrepExporter::exportAs` path, `BrepLoader::load()` and `tessellateToMesh()` keep
  their existing contracts; the former paired `tessellateToModel()` API is gone. `brepstudio` registers only STEP as
  writable and maps the shell's save/save-as flow to
  this entry (`brepstudio.md` 2.9); `export_mesh` and `brepstudio-cli convert` remain derived mesh artifacts, never
  STEP saves. XCAF colors/materials/visibility, body-name persistence and IGES/BREP product writers are out of scope.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Editable B-rep source graph | `brep::Assembly` immutable definition/occurrence DAG with stable ids, shared assembly/part definitions and body handles | in place |
| F2 | Stable element identity, boundary incidence and edit map | `brep::Topology` orders vertices/edges/faces/shells by `ElementKind` with body-unique `ElementId` and records edge endpoints, face wires/coedges, shell face uses and adjacency; one builder preserves identity and returns all-kind `ElementMap` | in place |
| F3 | Assembly-preserving tessellation projection | `brep::tessellateToAssembly()` expands occurrence paths into `models::Model` plus `AssemblyTopology` with per-body maps and shared entries | in place |
| F4 | Delete and offset B-rep faces | `brep::deleteFaces()` / `brep::offsetFace()` produce a new `Body` revision or a refusal, with an element map; arbitrary replace-face is backlog `BS8` | in place (deleteFaces and planar offsetFace; replace-face deferred) |
| F5 | XCAF STEP/BREP assembly reader | `brepio` reads product definitions/occurrences, names, transforms, shared subassemblies and bodies into `Assembly` | in place |
| F6 | Derived tessellation cache and projection progress | document/product caches derived body projection by immutable body revision with bounded LRU capacity; cache hits share immutable body-local entries and local-index `TopologyMap`, sharing the map at entry base zero and rebasing a copy for a later body; long projection/edit entries observe progress/cancellation through a thread-safe derived cache | in place |
| F7 | Atomic assembly edit transaction | `brep::AssemblyEdit` stages body/part/definition/root changes in stable ids, commits one validated snapshot or a refusal, and shares unchanged definitions/parts/bodies | in place |
| F8 | Assembly STEP writer | `brepio::BrepExporter::exportAssembly()` validates an assembly snapshot and writes its reachable shared definition/occurrence graph, names, transforms and body shapes as a STEP product structure | in place |

### 3.2 F1 Editable B-rep source graph

- **Behaviour**: an assembly snapshot holds a root `AssemblyId`, shared `AssemblyDefinition`s (occurrences with stable
  `OccurrenceId`, name, local transform and either `PartId` or `AssemblyId` target), shared `Part`s (stable `PartId`
  with bodies carrying stable `BodyId`), and immutable `Body` revisions with `BrepShape` + `Topology`. A part with
  multiple solids has multiple bodies. Editing constructs a new assembly snapshot that replaces only the changed body
  and part definition by stable id while sharing every unchanged definition/body/occurrence.
- **Constraints** (C1, C2, C3, C9): source types stay in `brep`, not `models`; hierarchy is a definition/occurrence
  DAG, not `TopoDS_Compound`; bodies are immutable revisions.
- **Requirements** (R1, R8, R11): a read preserves product definitions/occurrences/names/transforms/shared subassembly
  and part bodies; one edit produces one new snapshot with no partial body replacement; stable ids survive an edit.
- **Acceptance** (T1): `AssemblyLoadTest.StepAssemblyPreservesSharedDefinitionsInstancesAndNames`,
  `AssemblyLoadTest.StepAssemblyKeepsSharedSubassemblyDefinitionInsteadOfExpandingIt`,
  `BrepSourceTest.AssemblyResolvesStableDefinitionIdsAndSortsById`; shared-part snapshot replacement is covered by
  `BrepStudioKitTest.DeleteFacesInAssemblyReplacesOneBodyAndReusesUnchangedProjection`.
- **Caveats** (N5, N9, N11): a compound is not an assembly; editing a shared definition affects all occurrences;
  dense indices are not source identity.

### 3.3 F2 Stable element identity, boundary incidence and edit map

- **Behaviour**: `Topology` owns four ordered tables selected by `ElementKind` (vertices, edges, faces, shells) and one
  body-unique `ElementId` per element, plus the complete boundary incidence of that revision: edge start/end vertex
  ids, face outer/inner wires of oriented coedges in traversal order, shell face uses with cumulative body
  orientation, and indexed reverse adjacency (`vertexEdges`, `edgeFaces`, `faceShells`). Face/edge order is consumed
  by tessellation to build `TopologyMap`. One shape-to-topology builder extracts tables, incidence and id maps from a
  backend shape in the shared traversal order; fresh bodies get ids from one, and edits reuse an old id only for an
  `IsSame` surviving subshape of the same kind while fresh ids continue above the old maximum. An edit returns
  `ElementMap` with kept/deleted/created ids across all kinds; an element whose preservation is not proven (for
  example a reshaped shell) gets a fresh id while surviving vertices/edges/faces keep theirs. Stale or unknown ids are
  refused.
- **Constraints** (C4, C5, C10): one source of element order per kind per body; ordinals and wire/coedge indices are
  revision-local and never identity; one `ElementKind` vocabulary; incidence comes from the same shape revision as
  the element tables.
- **Requirements** (R3, R4, R5, R13): every edit reports a complete all-kind map and a complete rebuilt incidence;
  source face/edge order matches display map order; incidence references resolve to ids of the same body; stale
  identity/backend refusal changes nothing.
- **Acceptance** (T2): `BrepSourceTest.MakeBodyIndexesShapeAndAssignsUniqueIds`,
  `BrepSourceTest.BoxTopologyExposesCompleteBoundaryIncidence`,
  `BrepSourceTest.CurvedPrimitiveTopologiesMaintainBoundaryLoopsAndAdjacency`,
  `BrepSourceTest.TopologyIncidenceQueriesRejectUnknownElements`,
  `BrepSourceTest.DeleteFaceKeepsSurvivingIdentityAndReportsMap`,
  `BrepSourceTest.DeleteFaceRebuildsBoundaryIncidenceAndPreservesIdentity`,
  `BrepSourceTest.ElementMapResolvesKeptDeletedAndCreated`,
  `BrepSourceTest.ValidateAssemblyAcceptsAValidSnapshotAndRefusesACycle`.
- **Caveats** (N1, N2, N8, N13, N14, N15): ordinals/wires/coedges renumber on every edit; shared shape handles include
  location/orientation; model and map revision must move together; `TopologyMap` is the face/edge display subset, not
  the whole source topology; wire/coedge indices are per-revision incidence, not stable identities.

### 3.4 F3 Assembly-preserving tessellation projection

- **Behaviour**: tessellating an assembly expands the definition/occurrence graph into a generic `models::Model`
  whose nodes carry occurrence names/transforms/children; part-occurrence nodes reference shared face/edge chunk
  entries, while each shared assembly definition contributes one model subtree per occurrence path. `AssemblyTopology`
  holds one `AssemblyNodeRecord { path, PartId }` per model node and one `AssemblyBodyRecord { PartId, BodyId,
  TopologyMap }` per body definition; `matchesModel()`/`matchesAssembly()` validate it against the model and source,
  and `TessellatedAssembly::matches()` is the complete pair check including node names/transforms. There is no second
  paired single-body projection type; a one-body assembly uses this same path.
- **Constraints** (C1, C2, C7): no face/edge nodes, no merge across parts, no topology fields on `Model` or
  `Geometry`.
- **Requirements** (R5, R6, R10): projection is pure and pairs model+sidecar revision; two occurrence paths of one
  part definition share entries but resolve independently by occurrence path; single-shape library I/O and direct
  mesh conversion are unchanged.
- **Acceptance** (T3): `BrepSourceTest.TessellateAssemblySharesPartEntriesAndPairsMaps`,
  `BrepSourceTest.TessellateAssemblyExpandsSharedSubassemblyDefinitionsWithUniquePaths`,
  `BrepSourceTest.TessellateAssemblyRejectsMalformedGraphs`.
- **Caveats** (N3, N8, N10): display tree is an expanded projection, not the source graph; topology sidecar is derived
  and paired.

### 3.5 F4 Delete and offset B-rep faces

- **Behaviour**: `brep::deleteFaces(const Body&, span<const ElementId>, ...)` validates all requested face ids,
  binds the input shape/topology, removes the faces with the backend topological edit, and rebuilds the complete
  `Topology` (all element tables, boundary wires/coedges/shell uses and indexed adjacency) plus the all-kind
  `ElementMap` through the shared shape-to-topology builder; it returns a new `Body` revision with the same
  `BodyId`, or a refusal with no changed body. Removing faces may yield an open shell whose adjacency loses the
  removed face's edge uses, and a reshaped shell receiving a fresh id when identity is unproven; an edit leaving no
  faces/geometry is refused. `brep::offsetFace(const Body&, ElementId face_id, double distance, ...)` uses the same
  immutable result/builder: one existing planar face moves along its outward normal by the signed distance (positive
  adds material, negative removes it), coplanar split faces are unified, and the all-kind map reports fresh ids for
  rebuilt elements; zero is an accepted no-op and non-planar/unknown/non-finite/backend-refused requests refuse.
  Both entry points have progress overloads and return a cancellation refusal without mutating input. Arbitrary
  replace-face from a supplied surface/body is not defined (`BS8`).
- **Constraints** (C3, C5, C8, C13): immutability, stable edits with explicit map, OCCT stays behind `brep`, and
  cancellation leaves input untouched.
- **Requirements** (R2, R3, R4, R8, R16, R17): valid non-empty result or refusal; no in-place mutation; no whole-solid
  deletion hidden as a face edit; planar offset produces a valid non-empty body or refuses; unchanged bodies shared
  in the new assembly; cancellation is a refusal.
- **Acceptance** (T4): `BrepSourceTest.DeleteFaceKeepsSurvivingIdentityAndReportsMap`,
  `BrepSourceTest.DeleteFaceRebuildsBoundaryIncidenceAndPreservesIdentity`,
  `BrepSourceTest.DeleteRefusesStaleUnknownAndAllFacesWithoutMutation`,
  `BrepSourceTest.OffsetFaceMovesAPlanarFaceAndReportsAnElementMap`,
  `BrepSourceTest.OffsetFaceRefusesUnknownNonPlanarAndInvalidRequests`,
  `BrepSourceTest.DeleteFaceStopsOnCancellationWithoutMutation`.
- **Caveats** (N6, N7, N18): a face delete is not a boolean or a solid repair; backend-less builds return failure
  values; offset is one planar face and flush-unifies coplanar splits, not a general surface replacement; backend
  feature operations can rebuild adjacent elements, so only `ElementMap` defines survivors.

### 3.6 F5 XCAF STEP/BREP assembly reader

- **Behaviour**: `brepio`'s assembly entry reads STEP with `STEPCAFControl_Reader`/XCAF and maps free labels,
  assembly labels, component references, names and local locations to the definition/occurrence graph with stable ids;
  repeated shape/assembly labels share `Part`/`AssemblyDefinition` objects, cycles refuse the read, and compounds
  split into bodies under one part. IGES/BREP map to one synthetic part under a synthetic root definition. The
  existing `BrepLoader::load()` stays source-compatible for a single shape.
- **Constraints** (C2, C6, C8): product structure from XCAF, not `OneShape()`; no invented source names; OCCT optional
  and private.
- **Requirements** (R1, R7, R10): names may be empty/duplicate; shared part and subassembly definitions preserved; no
  backend/no file returns failure value; old single-shape load unchanged.
- **Acceptance** (T5): `AssemblyLoadTest.StepAssemblyPreservesSharedDefinitionsInstancesAndNames`,
  `AssemblyLoadTest.StepAssemblyKeepsSharedSubassemblyDefinitionInsteadOfExpandingIt`,
  `AssemblyLoadTest.SingleShapeStepRoundTripsIntoOneBody`,
  `AssemblyLoadTest.LoadAssemblyRefusesMissingOrUnknownSources`.
- **Caveats** (N4, N9): names are optional metadata; definition edits versus occurrence placement follow 2.6.

### 3.7 F6 Derived tessellation cache by body revision

- **Behaviour**: `brep::TessellationCache` caches a body's tessellated chunk entries and local-index `TopologyMap` as
  one shared immutable projection, keyed by the immutable `Body` revision object and exact `TessellationOptions`;
  lookup/store move only the shared handle under the cache lock, and `tessellateToAssembly(assembly, options, cache)`
  reuses a cached body on a hit and recomputes on a miss, while building a fresh model node table and sharing the
  local map at entry base zero or copying/rebasing fresh `TopologyMap` records for a later body outside the cache
  lock. `retain(assembly, display, options)` seeds the
  same entries from an already-built projection, validating each body record (source body, topology-map counts,
  requested mesh kinds, normal-channel presence matching `compute_normals`, entry ownership and span range fit),
  rebasing its span entry indices to that body's local
  chunk slots and retaining only the newest valid records that can survive the cache's `capacity()`; a product document
  calls it on open/reload so its first edit is already a cache hit for unchanged bodies. An edit creates a new `Body`
  revision whose address is a miss; every unchanged body/part
  reuses its cached projection. The cache is owned outside `Body` (the product document owns one), holds at most
  `capacity()` body revisions with LRU eviction (default `kDefaultCapacity` = 64; `setCapacity()` adjusts it, lowering
  evicts immediately, zero disables storage), and can be cleared or dropped at any time.
- **Constraints** (C3, C7): cache never mutates source; cache hits match revision and options; `Body` lifetime is
  kept by the cache entry itself.
- **Requirements** (R5, R8, R9, R14): project pairing stays valid; edit cost scales with changed body; cache size
  never exceeds capacity; eviction and dropping the cache change no answer.
- **Progress/cancellation**: `tessellateToAssembly`/`tessellateToMesh` accept a
  caller-owned `vn::progress::ProgressRange`; the projection reports body and mesher progress, checks cancellation
  through the OCCT mesh progress adapter and extraction phases, and returns null when cancelled. `TessellationCache`
  is internally synchronized so a document can lend it to a worker projection while remaining its owner; cache hits
  still consume the body's progress step without recomputing. The OCCT mesh + extraction section is serialized across
  threads because `BRepMesh_IncrementalMesh` mutates triangulations attached to shared `TopoDS_TShape`s (`P13`).
- **Acceptance** (T6): `BrepStudioKitTest.RetainSeedsACacheFromAnAlreadyBuiltProjection` (a prebuilt projection
  seeds the cache, pairs with the source and the next projection reuses its mesh buffers),
  `BrepStudioKitTest.RetainRejectsInconsistentRecordsMismatchedOptionsAndOverflow` (mismatched counts, foreign spans,
  unrequested mesh kinds and normal-channel mismatches are skipped without poisoning sibling bodies; bounded capacity
  is respected),
  `BrepStudioKitTest.DeleteFacesInAssemblyReplacesOneBodyAndReusesUnchangedProjection`
  (one body edited, the other body's mesh pointers shared across old/new display models; cache hit on reprojection of
  the new snapshot), `BrepSourceTest.TessellationReportsProgressAndStopsOnCancellation`,
  `BrepSourceTest.TessellationCacheIsSafeAcrossConcurrentProjections`, plus
  `BrepStudioTest.EditingASharedDefinitionUpdatesBothInstancesAndRemapsSelection`.
- **Caveats** (N8, N16): a stale cached map must never resolve against a new model; document slot owns the live pair.
  Capacity bounds entries, not bytes; progress inside parallel extraction is phase-coarse while the OCCT mesher
  reports its own progress; cancellation returns null and the caller checks the range's source for the status.

### 3.8 F7 Atomic assembly edit transaction

- **Behaviour**: `brep::AssemblyEdit` stages ordered operations against a base `Assembly` snapshot: one or more
  `replaceBody(PartId, BodyId, revision)` patches, whole-part `setPart`/`removePart`, whole-definition
  `setDefinition`/`removeDefinition`, and `setRoot`. `commit()` applies operations in order to a draft graph, groups
  body revisions per part into one new `Part` definition, validates shape/element/presence/target/cycle invariants
  through the shared source validator, and returns one new snapshot or a refusal. Every unchanged part, definition and
  body remains the same shared object; the base snapshot is never mutated. A no-op transaction returns `ok`,
  `changed == false` and no snapshot.
- **Constraints** (C2, C3, C9): stable ids are the only operation addresses; snapshots are immutable; definitions stay
  a shared DAG, not a copied tree.
- **Requirements** (R4, R8, R11, R12): a refused operation/validation produces no snapshot; multiple body edits in one
  part produce one new part definition; structural edits keep sharing; commit is repeatable without consuming state.
- **Acceptance** (T9): `BrepSourceTest.AssemblyEditReplacesMultipleBodiesInOneSnapshot`,
  `BrepSourceTest.AssemblyEditStagesPartAndDefinitionStructureChanges`,
  `BrepSourceTest.AssemblyEditRefusesInvalidStagedSnapshotsWithoutMutation`.
- **Caveats** (N12): operations apply in staging order; a later operation for an identity replaces the earlier staged
  state for that identity, and a whole-part set discards pending body patches for that part. The transaction is a
  source-graph change set, not a document history or projection owner.

### 3.9 F8 Assembly STEP writer

- **Behaviour**: `BrepExporter::exportAssembly()` validates the source snapshot through `brep::validateAssembly()`,
  builds one XCAF document with shared assembly/part labels, occurrence components (names and transforms) and part
  body shapes, then transfers it through `STEPCAFControl_Writer` to a stream or to a file path. Path exports build
  the bytes in memory and write the file only on success. Only `BrepFormat::Step` is accepted; `Iges`/`Brep`/`Unknown`
  and backend-less builds answer `Unsupported`; an invalid snapshot, non-affine occurrence transform or refused
  transfer answers `InvalidData`; an XCAF/stream/file failure answers `IoFailure`.
- **Constraints** (C1, C2, C3, C8, C12): write source truth, not display state; validate through the shared source
  validator; keep XCAF private to `brepio`; do not mutate source or flatten the graph.
- **Requirements** (R1, R8, R10, R15): shared definitions stay shared, names/transforms/bodies round-trip, refusal
  leaves no partial object/file, single-shape writer unchanged.
- **Acceptance** (T10): `AssemblyLoadTest.StepAssemblyExportPreservesSharedPartDefinitionsNamesAndTransforms`,
  `AssemblyLoadTest.StepAssemblyExportPreservesSharedSubassembliesAndMultipleBodies`,
  `AssemblyLoadTest.StepAssemblyExportPreservesUtf8Names`,
  `AssemblyLoadTest.StepAssemblyReadDecodesUnicodeControlDirectives`,
  `AssemblyLoadTest.ExportedEditedAssemblyReloadsTheEditedBody`,
  `AssemblyLoadTest.AssemblyExportRefusesInvalidInputsAndNonProductFormats`.
- **Caveats** (N4, N9, N17): stable ids/body names are not STEP facts and reload assigns fresh ids; unreachable
  definitions/parts are not written; STEP is the only product-structure save format.

## 4. Public Interface

### 4.1 Existing contracts this design builds on

| Interface | Contract | Notes |
| --- | --- | --- |
| `models::Model` | generic node/entry/mesh/material tree | stays topology-free (`brep-display.md` 2.2) |
| `models::BrepShape` | name/revision + owned opaque `TopoDS_Shape` handle | existing handle, no topology API |
| `brep::TopologyMap` | ordered face/edge records with optional `ElementSpan` for one body revision | display sidecar over the face/edge subset (`brep-display.md` 2.3) |
| `brep::TessellationOptions` / `tessellateToMesh` | flat one-shape mesh conversion and options | unchanged; shares the face/edge order rule with assembly projection |
| `brep::TessellatedAssembly` / `AssemblyTopology` | structured assembly projection and per-body `TopologyMap`s | current display projection (`brep-operations.md` 2.12, `brep-display.md` 2.3) |
| `brepio::BrepLoader` | single-shape file load with optional OCCT backend | existing compatibility path (`meshio-brepio-design.md` 2.5) |

### 4.2 Planned source and editing interfaces

The implemented entries below are the current contract; rows marked planned are design targets whose header
signatures and documentation become the contract when they land.

| Interface | Contract | Notes |
| --- | --- | --- |
| `Assembly` | immutable snapshot graph: root `AssemblyId`, shared `AssemblyDefinition`s and `Part`s, stable ids | implemented in `brep` SDK |
| `AssemblyDefinition` / `Occurrence` | shared reusable assembly subtree and one occurrence placing a `PartId` or `AssemblyId` | implemented; DAG, cycles refused by projection/read |
| `OccurrencePath` / ID types | source placement path plus stable `PartId`/`BodyId`/`AssemblyId`/`OccurrenceId` identities | implemented; dense indices are storage only |
| `Part` | named definition holding `Body`s; referenced by `PartId` | implemented in `brep` SDK |
| `Body` | immutable body revision carrying stable `BodyId`: `BrepShape` + `Topology` | implemented; no in-place mutation |
| `makeBody` | builds a fresh-id `Body` revision from a shape handle | implemented in `brep` SDK; replaces the redundant `makeBrepBody` spelling |
| `Topology` / `ElementKind` / `ElementId` | ordered tables per element kind (vertex, edge, face, shell), shared kind vocabulary and body-unique stable ids | implemented; face/edge order shared with tessellation |
| `Orientation` / `EdgeEndpoints` / `Coedge` / `Wire` / `ShellFace` | boundary-incidence vocabulary: edge endpoint ids, oriented edge uses in face wires, outer/inner loop records, oriented shell face uses | implemented in `brep` SDK; wires/coedges are revision-local, not stable element ids |
| `Topology` incidence queries | `edgeEndpoints`, `wiresOfFace`, `coedgesOfWire`, `facesOfShell`, `vertexEdges`, `edgeFaces`, `faceShells` | implemented; indexed by stable id, reverse adjacency rows in ascending `ElementId` order |
| `PlacedBody` / `ElementAddress` | placed body identity (`occurrence`, `PartId`, `BodyId`) used for body selection/export and as element owner context; full occurrence-qualified element identity | implemented in `brep` SDK (`Address.hpp`); BrepStudio imports these names directly and never stores a display ordinal in an address |
| `ElementMap` | kept/deleted/created ids across all element kinds for one revision transition | implemented; explicit, never ordinal-guessed |
| `EditResult` | ok/changed/reason + new body + element map | implemented in `brep` SDK |
| `deleteFaces` | immutable body edit over selected face ids; optional trailing `ProgressRange` overload | implemented; open shells legal, stale/all-face requests refused, all-kind element map, cancellation refusal |
| `offsetFace` | immutable body edit moving one planar face along its outward normal by a signed finite distance; optional trailing `ProgressRange` overload | implemented in `brep` SDK (`Edit.hpp`); zero no-op, non-planar/unknown/invalid refused, coplanar split faces unified; arbitrary replace-face is backlog `BS8` |
| `validateAssembly` | validates one `Assembly` snapshot against the shared source invariants (root, ids, bodies/topology, occurrence targets, acyclicity) | implemented in `brep` SDK (`Assembly.hpp`); shared by edits, tessellation and the STEP writer |
| `AssemblyEdit` / `CommitResult` | staged atomic assembly transaction: body replacements, whole part/definition changes, root change, validated commit | implemented in `brep` SDK; operations in staging order, unchanged objects shared, refusal carries no snapshot |
| `BrepExporter::exportAssembly` | writes a validated `Assembly` source graph to a STEP product structure (stream or file); shared definitions, names, occurrence transforms and body shapes; stable ids/display state not written | implemented in `brepio` SDK (`BrepExporter.hpp`); STEP only, no partial file on refusal |
| `TessellatedAssembly` / `AssemblyTopology` | generic expanded `models::Model` + per-body topology maps and per-node occurrence/part records; `matchesModel()`, `matchesAssembly()` and `TessellatedAssembly::matches()` validate the source/model pair | implemented; derived projection |
| `tessellateToAssembly` | projection of `Assembly` into `TessellatedAssembly`, optional `TessellationCache*` and trailing `ProgressRange` overload | implemented; one-body path remains special case; cancellation returns null |
| `TessellationCache` | derived per-body projection cache keyed by immutable `Body` revision and options, bounded by capacity with LRU eviction and internally synchronized; `retain()` seeds it from an already-built projection | implemented in `brep` SDK; default capacity 64, `setCapacity()` may lower/raise it, zero disables storage; clear/drop anytime |
| `loadAssembly` | assembly-preserving file read into `Assembly` | implemented as `BrepLoader::loadAssembly`; additive to `BrepLoader` |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- `C1` `models::Model`, `Model::Node`, `Model::Entry` and `models::Mesh` remain topology-free: no B-rep source,
  assembly, element-kind or topology-map fields enter them.
- `C2` Assembly hierarchy is a definition/occurrence graph in `Assembly` (shared `AssemblyDefinition`s and `Part`s
  referenced by stable ids) projected into generic model nodes; it is never inferred from `TopoDS_Compound` nesting,
  copied per instance in the source, or encoded in ranges in one topology table.
- `C3` A `Body` is an immutable revision; no edit mutates a live `Body`, `TopoDS_Shape` or earlier
  document revision in place.
- `C4` One body has one `Topology` with one ordered table per `ElementKind` and one `ElementId` per element, plus
  complete boundary incidence (edge endpoints, face wires/coedges, shell face uses, reverse adjacency) tied to the
  same revision; tessellation derives its face/edge ordinals from those same tables.
- `C5` An ordinal is a revision-local position inside one kind table; an `ElementId` is stable source identity,
  unique across all element tables of one body, and is never derived from or compared with an ordinal after an edit.
- `C6` A shared `Part` or `AssemblyDefinition` is one object referenced by stable id; editing a definition changes
  every occurrence path that reaches it; changing one occurrence requires an explicit unique copy.
- `C7` No whole-assembly flatten or cross-part merge is a source operation; flattening is a derived export and a
  geometric merge is an explicit `brep` edit.
- `C8` OpenCASCADE headers and linkage stay private to `brep` and `brepio`; public `brep` types forward-declare only
  opaque backend handles.
- `C9` Stable source identities (`PartId`, `BodyId`, `AssemblyId`, `OccurrenceId`, `ElementId`) are values, not dense
  vector positions; an occurrence path is the identity of one placement in an expanded product structure, and a
  definition graph cycle is invalid.
- `C10` Boundary incidence belongs to `Topology` and is extracted from the same immutable body shape revision as its
  element tables by the one `brep` shape-to-topology builder; wire/coedge/loop indices are revision-local incidence,
  not stable identities, and no backend/C++ type leaks into public headers.
- `C11` An occurrence-qualified placed body is the `brep`-owned `PlacedBody` value and an element address is the
  `brep`-owned `ElementAddress { PlacedBody, ElementKind, ElementId }` value; products import or reuse them instead
  of defining parallel body/address structs, and no display ordinal, model-node index or table position enters an
  address.
- `C12` STEP assembly save validates the source snapshot through the shared `brep::validateAssembly()` and writes the
  reachable definition/occurrence graph as shared XCAF product labels; it is not a display projection export, never
  flattens the graph, and never treats in-memory stable ids or display state as file facts.
- `C13` Run-scoped progress/cancellation travels as a consumed `vn::progress::ProgressRange` beside options, never
  inside source values, `TessellationOptions` or a product-specific callback; long `brep` operations open their own
  scope, observe cancellation, and leave input snapshots untouched on cancellation. `TessellationCache` is a
  derived, bounded store safe to borrow from one worker while its owner keeps the document.

### 5.2 Requirements (R#)

- `R1` An assembly read preserves the product definition/occurrence graph, transforms, shared part and subassembly
  definitions, bodies and names present in the file; names absent from the file remain empty.
- `R2` A face deletion returns a new body whose shape is non-null and contains at least one face, or a refusal;
  removing all geometry is refused; an open shell is a legal result (backend `BRepCheck_Analyzer` validity is not
  required for an open shell) and is reported as such.
- `R3` Every topological edit returns a complete `ElementMap` across vertices, edges, faces and shells; preserved
  elements keep their ids, removed elements are deleted, new elements get fresh ids, and unproven identity is never
  guessed by position.
- `R4` An unknown/stale `ElementId`, a stale body revision or a missing backend refuses with a reason and leaves the
  input/document unchanged.
- `R5` Tessellation is a pure projection: the source is not mutated, shared definitions share entry buffers, and the
  produced model + sidecar pair is structurally valid for one projection revision.
- `R6` A pick/selection address can distinguish the same part definition's element under two different occurrence
  paths; resolving it uses the occurrence path plus stable part/body ids and `ElementId`, not a dense node index or
  global flat ordinal.
- `R7` The XCAF assembly reader maps free shapes, assembly labels, components/references, names and transforms
  deterministically; a file without product structure maps to one synthetic part under the synthetic root.
- `R8` An edit installs one new assembly snapshot and shares every unchanged part/body; no partial body update is
  observable.
- `R9` A derived tessellation cache is keyed by immutable body revision, never changes the source, and may be
  dropped at any time without changing an answer.
- `R10` Existing single-shape `BrepLoader::load()` and `tessellateToMesh()` contracts remain unchanged library APIs
  (MeshStudio is mesh-only and does not consume B-rep I/O, `ADR-2026-12-27-meshstudio-is-mesh-only.md`); the paired
  `TessellatedModel`/`tessellateToModel()` API is removed
  (`ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`); no-backend behavior stays compile-time/run-time
  deterministic.
- `R11` Every source edit preserves stable definition identities for unchanged and edited definitions, shares
  unchanged definitions/bodies, and never treats a dense storage index or expanded display node index as identity.
- `R12` An `AssemblyEdit` either commits all staged operations as one valid snapshot or refuses the whole commit with
  no snapshot; unchanged definitions/parts/bodies remain shared with the base snapshot and the base is not mutated.
- `R13` Every non-empty `Topology` exposes complete edge endpoints, face wires/coedges, shell face uses and reverse
  adjacency whose references resolve to element ids of the same body; reverse adjacency rows are sorted ascending by
  `ElementId` and list each neighbor once; after an edit, surviving element ids keep their identity and the new
  revision's incidence reflects the edited shape (removed/changed elements absent or freshly identified).
- `R14` A `TessellationCache` never holds more entries than its capacity, evicts least-recently-used body revisions on
  overflow, and never changes a projection answer; lowering capacity evicts immediately and zero capacity stores
  nothing.
- `R15` A STEP assembly write preserves reachable shared assembly/part definitions, part bodies, definition/part
  names, occurrence names and affine occurrence transforms through a read round-trip; an invalid snapshot/transform,
  non-STEP format or backend-less build refuses without writing a partial stream/file; existing single-shape
  `BrepExporter::exportAs` behavior stays unchanged.
- `R16` A long `brep` projection/edit observes the supplied `ProgressRange` (body/mesher/extraction phases) and
  returns null/refusal on cancellation without mutating input; a shared `TessellationCache` answers correctly and
  stays bounded across concurrent projections.
- `R17` A planar face offset produces a new valid non-empty `Body` revision with the same `BodyId` and complete
  all-kind `ElementMap`, or refuses with a reason; input body/ids are not mutated, and a zero distance is a no-op
  (`ok && !changed`).

### 5.3 Invariants (N#)

- `N1` Ordinals inside a kind table renumber after a deletion or any topology edit; a stale ordinal is not an element
  identity.
- `N2` `TopoDS_Shape` identity includes shape handle, location and orientation; two occurrence paths may share a
  definition at different locations, so a raw backend pointer alone is never a product identity.
- `N3` Deleting a face from a closed solid may yield an open shell; the editor must not silently restore/close it or
  pretend the result is still a closed volume.
- `N4` STEP/XCAF names are optional and may be empty or duplicated; display fallback names are not source names.
- `N5` A `TopoDS_Compound` is a shape container, not an assembly tree; product hierarchy is not encoded by compound
  nesting.
- `N6` A boolean/fuse/merge may split or add faces and destroys old face identity; it is an explicit edit, never an
  import normalization.
- `N7` Without OCCT, source/read/edit/tessellation entry points still compile and answer failure values; capability
  is queried from `brep::hasBackend()`.
- `N8` A `models::Model` and its `AssemblyTopology`/`TopologyMap` sidecar describe one revision and move together; a
  sidecar from another revision is refused, never resolved.
- `N9` Editing a shared part definition changes all occurrence paths reaching it; a user changing one occurrence must
  make it unique explicitly.
- `N10` The display `models::Model` is an expanded derived projection, not an editing source; editing it directly
  creates a second truth and is outside this contract.
- `N11` A shared subassembly definition is never copied per occurrence in the source; the source graph stays a DAG
  while the display projection expands occurrence paths.
- `N12` `AssemblyEdit` operations apply in staging order; a later operation for the same identity replaces earlier
  staged state (a whole-part set discards pending body patches for that part), and `commit()` does not consume
  staged operations.
- `N13` `TopologyMap` is the derived face/edge display projection of source `Topology`, not the whole source index:
  vertices and shells are indexed in source but have no display records yet; a future vertex/shell display adds a
  display path rather than new source ids.
- `N14` `vn::brep::ElementKind` is the one element-domain vocabulary; products alias or reference that type instead of
  defining a parallel source-element enum. `SelectionDomain` stays product-only because a selected occurrence is a
  placement, not a source element; `SelectionMode` and the domain-group/state mechanics are framework `appfw`
  vocabulary (`appfw-selection.md`).
- `N15` `Topology` incidence is structural, not geometric: wires/coedges carry no points, curves or surfaces, and a
  wire/coedge index is valid only for the body revision it was read from. Editing a body rebuilds incidence; carrying
  a wire index or ordinal across revisions is invalid.
- `N16` `TessellationCache` capacity bounds entry count, not bytes; `kDefaultCapacity` (64) is a conservative fixed
  default, not a measurement-derived value, and an owner may tune it with `setCapacity()`.
- `N17` STEP stores product structure, names and shapes, not in-memory identities: stable definition/occurrence/body/
  element ids, body names, element maps and derived display/selection state are not written, so a reload assigns fresh
  ids; definitions/parts unreachable from the root are not written. IGES and BREP remain single-shape export formats.
- `N18` A face offset is a planar-face normal translation with backend coplanar-face unification, not a general
  surface replacement, curved-face offset or boolean/sewing operation; the feature operation may rebuild adjacent
  elements, so only the returned `ElementMap` defines surviving ids and callers never infer preservation from face
  counts.

## 6. Caveats and Traps

### 6.1 P1 The generic model becomes the editing source

- **How it fails**: a product edits `models::Model` or its mesh entries to implement a face edit; the next rendering
  or undo step has no source `TopoDS_Shape`, element ids disappear with the entry rewrite, and `TopologyMap`
  addresses stale triangles.
- **How to detect it**: inspect the edit path for a `BrepShape`/`Body` new revision and a paired display rebuild;
  a path from a UI command straight into `Model::Entry` mutation is the signal.
- **How to prevent it**: keep the source in `Assembly`/`Body` and treat `models::Model` as derived; route all
  edits through `brep` operations (2.2, 2.6).

### 6.2 P2 An ordinal is reused as identity after an edit

- **How it fails**: the view keeps face ordinal 3 across a delete; the new body's face 3 is a different face, so a
  command deletes or highlights the wrong face.
- **How to detect it**: an edit result without a `ElementMap` or selection remap, or code looking up a "new
  ordinal" by old table position.
- **How to prevent it**: resolve selection through `ElementId` and the returned map; refuse stale ids; never infer a
  mapping from counts or ordinals (2.4, 2.6; `N1`).

### 6.3 P3 Flattening the assembly into one shape or one topology table

- **How it fails**: `OneShape()`/compound flattening keeps all geometry but loses part names, instance boundaries and
  shared definitions; selection cannot tell two instances apart and per-instance hiding/editing is impossible.
- **How to detect it**: one `TopologyMap` with no occurrence-path/part/body owner mapping, or an assembly source graph
  whose shared definitions were flattened into one node.
- **How to prevent it**: read XCAF product structure into `Assembly`, project shared part entries through the
  model node tree and per-body sidecar; reject the flatten-and-encode-hierarchy option (`D4`, 2.8).

### 6.4 P4 Editing a shared definition looks like an instance edit

- **How it fails**: deleting a face on one placement of an instanced part changes the definition and therefore every
  other placement; a selection or undo expectation built around one node breaks elsewhere.
- **How to detect it**: the same face id disappears under all occurrence paths reaching the part after a commit.
- **How to prevent it**: state definition-edit semantics in the command/document; use explicit unique-part copy
  (`BS3`) when per-occurrence editing is wanted; selection addresses carry the occurrence path (2.6, `N9`).

### 6.5 P5 XCAF/STEP names are assumed present and unique

- **How it fails**: code uses `TDataStd_Name` as a dictionary key; two components share an empty or duplicated name
  and tree lookup/picking returns the wrong part.
- **How to detect it**: tree rows resolve by name string, or a unit fixture with unnamed products collides.
- **How to prevent it**: names are optional display metadata; identity is occurrence path + stable definition ids +
  `ElementId`. Fallback text is generated in the UI only (2.3, 2.7, `N4`).

### 6.6 P6 A stale tessellation or map survives an edit

- **How it fails**: after editing one body, the document mixes old entries/topology map with a new model node table,
  or an undo restores an old body while the view still holds new ids.
- **How to detect it**: element span bounds/entry counts fail the structural pair check, or selection maps an old id
  into a deleted face.
- **How to prevent it**: install source snapshot and paired projection under one revision; key derived caches by
  immutable body revision; clear/remap selection from `ElementMap` (2.5, 2.6, `N8`).

### 6.7 P7 "Delete face" is assumed to be a solid-preserving boolean

- **How it fails**: a user expects a closed solid after deleting a wall face; the backend result is an open shell,
  and downstream volume checks or shaders treat it as broken.
- **How to detect it**: the result has fewer faces and no closed shell/solid; `BRepCheck`/shell checks report an open
  shell.
- **How to prevent it**: define delete-face as a topological deletion returning an open shell when that is the true
  result; repair/patch/boolean are separate future operations (`N3`, 2.6).

### 6.8 P8 `TopologyMap` is mistaken for the whole source topology

- **How it fails**: a new consumer treats `TopologyMap` as the complete B-rep topology, so vertex/shell queries have
  nowhere to go and a second vertex table is added beside source `Topology` with fresh ids; coordinate/index data or
  the display map begins to stand in for source identity.
- **How to detect it**: code looks for vertices/shells on `TopologyMap`, creates a second `ElementKind` enum in a
  product, or derives an `ElementId` from a display ordinal/range.
- **How to prevent it**: query source `Topology` with `ElementKind` and existing incidence queries, and keep
  `TopologyMap` as the face/edge display projection; add display paths for vertex/shell geometry when their consumer
  exists without minting new source element ids (`N13`, `N14`, 2.4).

### 6.9 P9 A face loop follows raw subshape storage order instead of wire connectivity

- **How it fails**: a face wire is read with a raw shape iterator, so coedges are not in boundary order and consecutive
  edges do not meet at shared vertices; a face-replacement or offset operation walking the wire builds a twisted or
  invalid boundary even though the set of edges is right.
- **How to detect it**: for every wire, consecutive directed coedges must connect end-to-start and the loop must
  close (or its edges/vertices must be checked against the new revision); a wire that lists the right edges in an
  unconnected order is the signal.
- **How to prevent it**: the topology builder walks face wires with OpenCASCADE's `BRepTools_WireExplorer` against a
  canonical forward face and stores coedges in traversal order; the source tests assert closed connected loops on
  box and curved primitives (2.4, 3.3, `T2`).

### 6.10 P10 A coedge, wire or loop index is carried across an edit

- **How it fails**: a command keeps `Wire::first_coedge` or a wire ordinal from the old revision after replacing or
  deleting faces; the new revision renumbers wires/coedges and the stale range addresses another loop or overruns the
  stream.
- **How to detect it**: edit code reads a wire/coedge index from an old `Topology` while building the new revision's
  decision; a selection or edit a command stores a wire/coedge ordinal instead of a stable `ElementId`.
- **How to prevent it**: wire/coedge records are revision-local incidence (`N15`); an edit decision uses stable
  `ElementId`s (`Face`/`Edge`/`Vertex`/`Shell`) and the shared builder extracts fresh incidence from the edited shape.
  Only the new revision's `Topology` owns its wire/coedge indices (`C4`, `C5`, `C10`).

### 6.11 P11 A face offset is mistaken for a general surface replacement or boolean

- **How it fails**: a user selects a curved face or expects an arbitrary donor surface to replace a face; the
  feature operation only translates a planar face along its normal (positive adds material, negative cuts it), and
  may split/merge adjacent coplanar faces through backend unification.
- **How to detect it**: the request face's adaptor surface is not planar, a caller assumes arbitrary surface input,
  or a caller reads old ordinal/face count instead of `ElementMap` after the edit.
- **How to prevent it**: validate planarity and finite non-zero distance in `brep::offsetFace`, document the signed
  normal and one-face rule in the header/command parameter, keep `replace_face` in backlog `BS8`, and test map
  behavior over split/unified faces (`N18`, 2.6, 3.5).

### 6.12 P12 A located subshape loses its placement in incidence extraction

- **How it fails**: a backend edit or a located source shape leaves a non-identity `TopLoc_Location` on a face, wire or
  edge; a wire/shell iterator that does not compose the parent's location yields a subshape whose location differs
  from the `TopExp::MapShapes` element table, so `buildRelations` cannot resolve its id and the edit refuses with
  "no indexable topology" even though the shape is valid.
- **How to detect it**: a backend face-offset result has located faces/edges and `rebuildTopology()` returns no
  value; inspecting the shape shows non-identity locations on some subshapes while `Topology` element lookup fails.
- **How to prevent it**: `TopologyBuild` descends wires and shell faces with location composition (`cumLoc = true`) so
  traversal and element maps share one located identity; the offset-face test exercises a located backend result (2.4,
  3.5, `T4`).

### 6.13 P13 Concurrent projections race on OCCT's triangulation attachment

- **How it fails**: two workers project the same immutable `Body` (or shapes sharing subshapes) at once; each runs
  `BRepMesh_IncrementalMesh`, which writes and cleans triangulations stored inside the shared `TopoDS_TShape`s, so a
  worker can read/free another worker's triangulation and crash or produce corrupt mesh data. The `TessellationCache`
  mutex only protects the derived entry table and does not prevent this.
- **How to detect it**: intermittent segfault/heap-corruption in `TessellationCacheIsSafeAcrossConcurrentProjections`;
  multiple `tessellateToAssembly` projections on one source shape running concurrently.
- **How to prevent it**: keep OCCT mesh + extraction serialized through `occtTessellationMutex()` in
  `Tessellation.cpp`, while cache lookups/stores stay under the cache's own mutex and outside that backend lock; test
  concurrent projections repeatedly (2.5, F6, `T6`).

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Add B-rep, assembly or topology fields directly to `models::Model` / `Model::Entry` | Pollutes every generic loader/exporter/scene consumer and reverses the `brep -> models` dependency; already rejected by the topology-sidecar ADR (`G2`, `G5`, `G13`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D2 | Introduce a new `BrepModel` class replacing generic `models::Model` | Every loader, exporter, `SceneBuild`, kit operation and document would need two model types or conversions; two identities drift (`G1`, `G5`, `G6`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D3 | Keep editable source only in `brepio`'s loader cache or `BrepShape` | The file layer would own product structure, edit lifetime and undo; loader cache eviction could invalidate live edits; names/instances cannot be expressed by one shape (`G1`, `G12`) | `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md` |
| D4 | Flatten all parts into one `TopoDS_Compound`/one `TopologyMap` and encode assembly by face ranges | Loses shared definitions, instance identity, transforms, names and per-instance selection; part ordinal ranges duplicate product structure and drift (`G1`, `G13`, `G14`) | `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md` |
| D5 | Mutate a live `TopoDS_Shape`/`Body` in place for edits | Breaks paired display/map revisions, undo and concurrent readers; a failed edit can leave a half-modified shape (`G10`, `G11`) | `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md` |
| D6 | Use generic `mergeNodes()` or cross-part merge to simplify an assembly | Destroys part boundaries, names, visibility, shared definitions and element addresses; display batching already uses chunks/instances (`G1`, `G10`, `G13`) | `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md` |
| D7 | Put stable element ids and edit history on `models::Model` or `graphics::Geometry` | Modelling identity belongs to the B-rep source, not the display model or backend geometry (`G2`, `G13`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D8 | Keep a dense node-tree with index identities and expand shared subassemblies per occurrence in the source | Dense indices shift on structural edits and cannot distinguish placements of a shared definition; source expansion loses bounded DAG scale and copies repeats (`G1`, `G4`, `G14`) | `../decisions/ADR-2026-12-26-brep-product-structure-is-a-definition-occurrence-dag.md` |
| D9 | Let each edit operation copy/replace `Assembly` vectors itself or mutate a shared draft snapshot | Duplicates replacement and validation rules per operation, risks partial/invalid snapshots and lets projection and edit disagree about valid graphs; one staged transaction owns the commit (`G1`, `G4`, `G11`) | `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md` |
| D10 | Keep `Topology` face/edge-only and define separate vertex/shell ids or per-product `ElementKind` enums | A physical element gets a second identity/vocabulary in every consumer; adding vertices/shells or another element domain means editing every class and enum (`G1`, `G6`, `G9`) | `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md` |
| D11 | Expose backend `TopoDS` maps or make coedges/wires independent `ElementKind` identities with stable ids | Leaks backend shape types into the source API, gives derived incidence a second durable identity that the next edit must map and validate, and turns every modeling operation into a coedge-identity migration; incidence is derived from the edited shape and addressed through stable element ids (`G2`, `G8`, `G13`, `G14`) | `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md` |
| D12 | Add an arbitrary `replaceFaces`/`modifyFaces` surface or donor-body operation now | No consumer can name a replacement surface/body and no UI selection contract exists; inventing one would put an unused general geometry/stitching API in the SDK (`G8`) while an offset is a complete direct edit over one face and one number | `../decisions/ADR-2026-12-27-brep-face-offset-is-a-normal-offset-edit.md` |
| D13 | Put progress/cancellation in `TessellationOptions` or pass a product callback into `brep` | Mixes run state with configuration (`G14`) and gives the base module a product/UI dependency; the shared `ProgressRange` is the dependency-free run-scoped seam (`G1`, `G2`) | `../decisions/ADR-2026-12-27-brep-operations-observe-progress-on-a-worker.md` |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | A multi-part STEP reads into a stable-id definition/occurrence graph with shared subassembly/part definitions, occurrence names/transforms and body counts | `AssemblyLoadTest.StepAssemblyPreservesSharedDefinitionsInstancesAndNames`, `AssemblyLoadTest.StepAssemblyKeepsSharedSubassemblyDefinitionInsteadOfExpandingIt`, `AssemblyLoadTest.SingleShapeStepRoundTripsIntoOneBody`, `BrepSourceTest.AssemblyResolvesStableDefinitionIdsAndSortsById` |
| T2 | `Topology` indexes vertices/edges/faces/shells by `ElementKind` with body-unique ids and complete boundary incidence (edge endpoints, ordered closed face wires of oriented coedges, oriented shell face uses, indexed reverse adjacency sorted ascending by `ElementId`); source element addresses carry a `PlacedBody` context plus kind and id; `ElementMap` preserves surviving ids and reports deleted/created elements across all kinds without ordinal guessing | `BrepSourceTest.MakeBodyIndexesShapeAndAssignsUniqueIds`, `BrepSourceTest.BoxTopologyExposesCompleteBoundaryIncidence`, `BrepSourceTest.CurvedPrimitiveTopologiesMaintainBoundaryLoopsAndAdjacency`, `BrepSourceTest.TopologyIncidenceQueriesRejectUnknownElements`, `BrepSourceTest.ElementAddressCarriesOccurrencePartBodyAndElementIdentity`, `BrepSourceTest.DeleteFaceKeepsSurvivingIdentityAndReportsMap`, `BrepSourceTest.ElementMapResolvesKeptDeletedAndCreated`, `BrepSourceTest.ValidateAssemblyAcceptsAValidSnapshotAndRefusesACycle`, `BrepSourceTest.ValidateAssemblyRefusesInvalidAndDuplicateElementIds` |
| T3 | Assembly tessellation expands shared subassembly occurrences into unique paths, shares part entries across occurrences, pairs node/body records and creates no per-face nodes; pair validation rejects a projection of a structurally different, renamed or moved source snapshot | `BrepSourceTest.TessellateAssemblySharesPartEntriesAndPairsMaps`, `BrepSourceTest.TessellateAssemblyExpandsSharedSubassemblyDefinitionsWithUniquePaths`, `BrepSourceTest.TessellateAssemblyRejectsMalformedGraphs`, `BrepSourceTest.TessellatedAssemblyMatchesOnlyItsSourceAndNodePathsAreUnique`, `BrepStudioTest.SharedSubassemblyOccurrencesKeepDistinctSelectionAndVisibilityPaths` |
| T4 | Deleting a face on a box yields a five-face open body with an all-kind element map (surviving vertices/edges/faces keep ids, reshaped shell gets a fresh id) and rebuilt boundary incidence/adjacency (boundary edges lose the removed face, open-shell edge uses update); offsetting one planar face moves it along its outward normal and reports an element map; stale/unknown/non-planar/non-finite requests leave input unchanged; cancellation refuses without mutation | `BrepSourceTest.DeleteFaceKeepsSurvivingIdentityAndReportsMap`, `BrepSourceTest.DeleteFaceRebuildsBoundaryIncidenceAndPreservesIdentity`, `BrepSourceTest.DeleteRefusesStaleUnknownAndAllFacesWithoutMutation`, `BrepSourceTest.OffsetFaceMovesAPlanarFaceAndReportsAnElementMap`, `BrepSourceTest.OffsetFaceRefusesUnknownNonPlanarAndInvalidRequests`, `BrepSourceTest.DeleteFaceStopsOnCancellationWithoutMutation` |
| T5 | XCAF reader maps free shapes, assembly/part definitions, occurrences, names and transforms without expanding shared subassemblies; absent backend returns a failure value; file cache returns one immutable snapshot per content | `AssemblyLoadTest.StepAssemblyPreservesSharedDefinitionsInstancesAndNames`, `AssemblyLoadTest.StepAssemblyKeepsSharedSubassemblyDefinitionInsteadOfExpandingIt`, `AssemblyLoadTest.SingleShapeStepRoundTripsIntoOneBody`, `AssemblyLoadTest.FileEntryReadsAndCachesImmutableAssembly`, `AssemblyLoadTest.LoadAssemblyRefusesMissingOrUnknownSources` |
| T6 | Editing one body reuses unchanged bodies' derived projection; an already-built projection seeds the cache through `retain()` so the first edit after open/reload hits unchanged bodies while inconsistent/option-mismatched records are skipped and capacity is respected; bounded cache evicts least-recently-used revisions, respects capacity changes, stays safe across concurrent projections and changes no projection answer; projection reports progress and stops on cancellation; model/revision sidecar pair remains valid | `BrepStudioKitTest.RetainSeedsACacheFromAnAlreadyBuiltProjection`, `BrepStudioKitTest.RetainRejectsInconsistentRecordsMismatchedOptionsAndOverflow`, `BrepStudioKitTest.DeleteFacesInAssemblyReplacesOneBodyAndReusesUnchangedProjection`, `BrepSourceTest.TessellationCacheTracksCapacityWithoutRequiringABackend`, `BrepSourceTest.TessellationCacheIsBoundedAndEvictsLeastRecentlyUsed`, `BrepSourceTest.TessellationCacheIsSafeAcrossConcurrentProjections`, `BrepSourceTest.TessellationReportsProgressAndStopsOnCancellation`, `BrepStudioTest.EditingASharedDefinitionUpdatesBothInstancesAndRemapsSelection` |
| T7 | Merely displaying or tessellating an assembly leaves source bodies and ids unchanged | `BrepStudioKitTest.DeleteFacesInAssemblyReplacesOneBodyAndReusesUnchangedProjection` (input body revision/ids unchanged) and existing `BrepSourceTest` projection cases |
| T8 | Existing single-shape `BrepLoader`/tessellation library tests remain unchanged; MeshStudio is mesh-only and links no B-rep module | existing `test_brep`, `test_brepio` suites continue to pass; `MeshOperationsTest.DoesNotClaimBrepFileExtensions`, `test_gui/MeshSceneTest.cpp` |
| T9 | Staged assembly transactions commit multi-body/structural changes atomically, share unchanged definitions/parts/bodies and refuse invalid graphs without mutation | `BrepSourceTest.AssemblyEditReplacesMultipleBodiesInOneSnapshot`, `BrepSourceTest.AssemblyEditStagesPartAndDefinitionStructureChanges`, `BrepSourceTest.AssemblyEditRefusesInvalidStagedSnapshotsWithoutMutation` |
| T10 | STEP assembly writing preserves reachable shared part/subassembly definitions, UTF-8 names (including non-BMP text), occurrence transforms and bodies; reading decodes `\X2\` Unicode control directives; an edited body saves its edited faces; non-STEP/invalid/non-affine inputs refuse without bytes | `AssemblyLoadTest.StepAssemblyExportPreservesSharedPartDefinitionsNamesAndTransforms`, `AssemblyLoadTest.StepAssemblyExportPreservesSharedSubassembliesAndMultipleBodies`, `AssemblyLoadTest.StepAssemblyExportPreservesUtf8Names`, `AssemblyLoadTest.StepAssemblyReadDecodesUnicodeControlDirectives`, `AssemblyLoadTest.ExportedEditedAssemblyReloadsTheEditedBody`, `AssemblyLoadTest.AssemblyExportRefusesInvalidInputsAndNonProductFormats` |
| T11 | A cancelled projection/edit returns null/refusal with unchanged input; kit read/edit forwards its progress range into `brep` and reports cancellation; a shared cache is safe across concurrent projections | `BrepSourceTest.TessellationReportsProgressAndStopsOnCancellation`, `BrepSourceTest.DeleteFaceStopsOnCancellationWithoutMutation`, `BrepSourceTest.TessellationCacheIsSafeAcrossConcurrentProjections`, `BrepStudioKitTest.ReadBrepFileRefusesAStoppedRun`, `BrepStudioKitTest.DeleteFacesInAssemblyReportsProgressAndStopsOnCancellation` |

## 9. Status and Evolution

### 9.1 Current Status

Implemented: stable-id `brep::Assembly`/`AssemblyDefinition`/`Occurrence`/`OccurrencePath`/`Part`/`Body`/`Topology`
with `ElementKind` tables for vertices, edges, faces and shells and body-unique `ElementId`s, complete boundary
incidence (edge endpoints, face wires/coedges with outer flag, shell face uses, indexed reverse adjacency) built by
the shared shape-to-topology builder, all-kind `ElementMap`, `EditResult`, `deleteFaces`, planar `offsetFace`,
`AssemblyEdit` atomic source transactions with the shared source validator (`SourceValidation`),
`AssemblyTopology`/`TessellatedAssembly` with expanded occurrence-path node records, `tessellateToAssembly` with the
optional `TessellationCache` and progress/cancellation overloads, and `BrepLoader::loadAssembly` over XCAF for
STEP/IGES preserving shared subassembly/part definitions plus synthetic shape wrapping for BREP (`tests/test_brep`,
`tests/test_brepio`). BrepStudio now consumes the source/cache through its `BrepDocument` and kit edit operations
(`brepstudio.md` 9.1), and its tests cover cache reuse, edit refusals, cancellation and shared-definition projection.
The `TessellationCache` is bounded with configurable LRU capacity and internally synchronized, `PlacedBody` and
`ElementAddress` live in `brep` (imported by BrepStudio), `TessellatedAssembly::matches()` is the one source/display
pair check, and `Topology` reverse adjacency rows are sorted by `ElementId`. The design's remaining gaps are
arbitrary replace-face (`BS8`, backlog) and per-instance unique copy (`BS3`); projection progress/cancellation
(`BS5`) is landed. The STEP assembly writer and BrepStudio's save/close flow are landed (`brepstudio.md` 2.9).
MeshStudio no longer consumes the single-shape read path: it is mesh-only since 2026-12-27
(`ADR-2026-12-27-meshstudio-is-mesh-only.md`); the source/topology types are new pre-release APIs, while the existing
single-shape `BrepLoader`/tessellation contracts remain unchanged library APIs (`brep-source.md` 9.3).

### 9.2 Known Gaps and Backlog

- Remaining implementation: arbitrary surface/body face replacement (`BS8`, backlog), tests for unknown-backend
  paths optimized for assembly reads, and `BS3`. BrepStudio's document/edit pipeline is in `brepstudio.md` (F5/F6/F7
  landed; arbitrary replace-face is backlog `BS8`).
- Trigger-gated follow-ups: per-instance unique copy (`BS3`), boolean/body merge (`BS4`), XCAF colors/materials
  (`BS6`), replace face (`BS8`) - see `../backlog/brepstudio.md`.
- Booleans/sewing and vertex display records remain in `../backlog/brep.md` item 1 and item 2 until their consumers
  ask; source `Topology` already indexes vertices, edges, faces, shells and their boundary incidence (wires, coedges,
  shell uses, reverse adjacency), while display records for vertex/shell geometry remain future layers.
- The STEP writer preserves the definition/occurrence graph, names, transforms and bodies but not in-memory stable
  ids or body names; an editor must not promise that ids survive a save/reload cycle (2.11, `N17`).

### 9.3 Compatibility and Migration

Additions are additive: `BrepShape`, `TopologyMap`, `BrepLoader::load()` and `tessellateToMesh()` keep their current
contracts and tests. `TessellatedModel` and `tessellateToModel()` were a temporary paired single-shape display result
and are removed by `ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`; structured projection is
`tessellateToAssembly()`/`TessellatedAssembly`. `BrepLoader::loadAssembly()`, `AssemblyEdit` and the
source/edit/projection types are new pre-release APIs; `brepio` now links `vn::Brep` publicly
because its public header returns the immutable `brep::Assembly` value, while OCCT remains private. Because these
source types are pre-release, `Topology` exposes `ElementKind`-keyed tables (`elementCount`/`elements`/`element`/
`ordinalOf`) plus complete boundary-incidence queries (`edgeEndpoints`, `wiresOfFace`, `coedgesOfWire`,
`facesOfShell`, `vertexEdges`, `edgeFaces`, `faceShells`, the last three sorted ascending by `ElementId`) rather
than retained face/edge-only accessors; its non-empty construction is owned by the internal shape-to-topology
builder shared by `makeBody()` and edits. `ElementMap` covers all kinds, and `AssemblyEdit` names its
whole-definition operations `setPart`/`setDefinition`. The source address types live in `brep` (`Address.hpp`):
`PlacedBody { occurrence, PartId, BodyId }` is the placed-body identity, and
`ElementAddress { PlacedBody, ElementKind, ElementId }` is the element address; the BrepStudio plugin imports
`vn::brep::ElementKind`, `PlacedBody` and `ElementAddress` instead of carrying duplicates. `makeBody()` replaces the
redundant `makeBrepBody` spelling.
`TessellationCache` now has a bounded LRU capacity (default `kDefaultCapacity` = 64, configurable via
`setCapacity()`), closing the unbounded-retention gap without changing projection answers; `retain()` is an additive
method that seeds it from a prebuilt projection without changing its layout; it is internally synchronized, and the
progress/offset additions are overloads/functions on the pre-release source API.
`deleteFaces`/`offsetFace`/tessellation retain their existing shorter overloads and add trailing `ProgressRange`
forms; `brep` links `vn::Progress` PUBLIC and links OCCT's feature/healing modules PRIVATE through the helper's
`FACE_EDIT` option. The kit ABI stays 2u because the new kit functions/overloads add symbols without changing an
existing signature/layout; `BrepDocument`'s request/commit split is plugin-private. The source types are
grouped into concept headers: `Topology.hpp` carries `ElementKind`, `ElementId`, `Orientation`, `EdgeEndpoints`,
`Coedge`, `Wire`, `ShellFace` and `Topology`; `Body.hpp` carries `BodyId`, `Body` and `makeBody()`; `Part.hpp`
carries `PartId` and `Part`; `Assembly.hpp` carries `AssemblyId`, `OccurrenceId`, `OccurrencePath`,
`OccurrencePathHash`, `Occurrence`, `AssemblyDefinition` and `Assembly`; `Address.hpp` and `Edit.hpp` stay separate
topics. `Occurrence` stores its target as `std::variant<PartId, AssemblyId>` (`OccurrenceTarget`), so an occurrence
cannot name both a part and an assembly; validation refuses an invalid target id. The former aggregate `Source.hpp` is <!-- drift-ok -->
removed and consumers include the topic header they use.
MeshStudio's B-rep read path and topology-map display were removed on 2026-12-27
(`ADR-2026-12-27-meshstudio-is-mesh-only.md`, `MESHSTUDIO_KIT_ABI_VERSION` 5u): MeshStudio is mesh-only and B-rep
formats/source/display live in BrepStudio and the `brep`/`brepio` libraries. The new source types live in `brep` and
the product document in `brepstudio`; no existing `models`/`graphics` layout or contract is changed by them. The
2026-12-25 topology-sidecar decision remains in force for the generic model/B-rep display foundation (its MeshStudio
paired-slot clauses are superseded by the mesh-only ADR); this page extends it to the editable source and assembly
layer rather than replacing it.

## 10. References

### 10.1 Code

- Existing model and shape types: `src/base/models/sdk/vine/models/Model.hpp`,
  `src/base/models/sdk/vine/models/BrepShape.hpp`.
- Current B-rep operations and topology map: `src/base/brep/sdk/vine/brep/TopologyMap.hpp`,
  `src/base/brep/sdk/vine/brep/Tessellation.hpp`, `src/base/brep/src/Tessellation.cpp` (`TessellationCache` and the
  progress-aware `tessellateToAssembly` overload), `src/base/brep/sdk/vine/brep/Edit.hpp`, `src/base/brep/src/Edit.cpp`.
- Additional decisions: `../decisions/ADR-2026-12-27-brep-face-offset-is-a-normal-offset-edit.md`,
  `../decisions/ADR-2026-12-27-brep-operations-observe-progress-on-a-worker.md`,
  `../decisions/ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`.
- Current file loader and its XCAF assembly read/write: `src/loaders/brepio/sdk/vine/brepio/BrepLoader.hpp`,
  `src/loaders/brepio/sdk/vine/brepio/BrepExporter.hpp`, `src/loaders/brepio/src/BrepLoader.cpp`,
  `src/loaders/brepio/src/BrepExporter.cpp`.
- New source and edit units: concept headers under `src/base/brep/sdk/vine/brep/` - `Topology.hpp`
  (`ElementKind`, `ElementId`, `Orientation`, `EdgeEndpoints`, `Coedge`, `Wire`, `ShellFace`, `Topology`), <!-- drift-ok -->
  `Body.hpp` (`BodyId`, `Body`, `makeBody()`), `Part.hpp` (`PartId`, `Part`), `Assembly.hpp` (`AssemblyId`,
  `OccurrenceId`, `OccurrencePath`, `OccurrencePathHash`, `Occurrence`, `AssemblyDefinition`, `Assembly`),
  `Address.hpp` and `Edit.hpp` - with matching implementation units (`Topology.cpp`, `Body.cpp`, `Part.cpp`,
  `Assembly.cpp`, `Edit.cpp`), `SourceValidation.cpp` (`validateAssembly` declared in `Assembly.hpp`), `TopologyOrder.hpp`,
  `TopologyOrder.cpp`, `TopologyBuild.hpp`, `TopologyBuild.cpp`, and tests `tests/test_brep/BrepSourceTest.cpp`,
  `tests/test_brepio/AssemblyLoadTest.cpp`.
- B-rep display/selection consumer: `src/apps/brepstudio/plugins/brepstudio/src/BrepDisplayMap.hpp`,
  `BrepSelection.hpp`, `BrepScene.hpp`,
  `BrepSelection`/`BrepHighlight` modules; MeshStudio is mesh-only (`src/apps/meshstudio/plugins/meshstudio/src/MeshScene.hpp`,
  `MeshSelection.hpp`).

### 10.2 Documents and ADRs

- `brep-operations.md` (runtime B-rep operations and current tessellation contract).
- `brep-display.md` (topology-map sidecar, generic model, chunk placements and display selection).
- `meshio-brepio-design.md` (file format and loader surface).
- `meshstudio-editing.md` (generic model editing and merge contract).
- `brepstudio.md` (the product that owns the editable B-rep document).
- `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`.
- `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md`.
- `../decisions/ADR-2026-12-26-brep-product-structure-is-a-definition-occurrence-dag.md`.

### 10.3 External Sources

- ISO 10303-21 exchange syntax and AP203/AP214/AP242 product structure (PRODUCT, PRODUCT_DEFINITION,
  NEXT_ASSEMBLY_USAGE_OCCURRENCE, shape representation).
- OpenCASCADE XCAF (`STEPCAFControl_Reader`, `XCAFDoc_ShapeTool`, `TDataStd_Name`) and FreeCAD's `ImportOCAF2`
  product-label-to-document-object mapping as a reference for reading names, instances and transforms.
- OpenCASCADE topological editing facilities (`BRepTools_ReShape`/`BRepTools_Modifier`-style reshape and builder
  history) as implementation choices for body edits, and `BRepTools_WireExplorer`/`TopExp` for boundary loop order and
  orientation extraction inside `TopologyBuild`; the backend choice stays in `brep`, not in this document.
- OpenCASCADE `TDocStd_Document` command transactions and FreeCAD document transactions for the stage/commit
  separation; here the transaction commits to an immutable source snapshot value, while document history/undo stays
  with the product document.
