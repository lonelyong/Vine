# B-rep source model: editable bodies, assembly structure and tessellation projection

> **Status**: draft (the source/edit/assembly projection, per-body tessellation cache and XCAF assembly reader are
> implemented in `brep` and `brepio`; BrepStudio's document/edit commands consume them (`brepstudio.md`); `replaceFaces`
> and an assembly writer remain future work; the existing MeshStudio read-only path remains `brep-operations.md` +
> `brep-display.md`)
> **Last verified**: 2026-12-26
> **Scope**: the editable B-rep source model a future editing product (`brepstudio.md`) owns: assembly/part/body
> ownership, immutable body revisions, stable element identity, product structure read from STEP, edits that produce
> new revisions, and the derived tessellation projection into a generic `models::Model` plus sidecars. It excludes
> OpenCASCADE operation algorithms (`brep-operations.md`), the read-only display contract (`brep-display.md`), file
> format details (`meshio-brepio-design.md`) and the product UI (`brepstudio.md`).
> **Sources**: `src/base/models/sdk/vine/models/Model.hpp`, `src/base/models/sdk/vine/models/BrepShape.hpp`,
> `src/base/brep/sdk/vine/brep/TopologyMap.hpp`, `src/base/brep/sdk/vine/brep/Tessellation.hpp`,
> `src/loaders/brepio/sdk/vine/brepio/BrepLoader.hpp`,
> `.ai/decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`,
> `.ai/decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md`.
> **Backlog**: `../backlog/brepstudio.md`

## 1. Overview

### 1.1 Problem and background

The current B-rep path is deliberately read-only and single-shape: `brepio` reads a STEP, IGES or BREP file into one
`models::BrepShape`; `brep::tessellateToModel()` turns that shape into one solid node over bounded chunk entries plus
one `brep::TopologyMap`; MeshStudio displays and selects face/edge ordinals over that pair (`brep-operations.md` 2.12,
`brep-display.md` 2.2, `brep-display.md` 2.3). The read path releases `BrepShape` after tessellation, and the
element ordinals are revision-local (`brep-display.md` 2.9).

That works for inspecting a single solid, but it cannot answer the next product's facts:

- **A STEP file can contain an assembly of several parts.** `STEPControl_Reader::OneShape()` collapses them into one
  `TopoDS_Shape`; product names, instance boundaries, shared part definitions and instance transforms are lost.
- **A part can contain several bodies, and a part definition can be instanced more than once.** A flat face table
  cannot say which body or instance a face belongs to, and a single `TopologyMap` assumes one solid-like shape.
- **BrepStudio must edit and delete `TopoDS_Face` elements.** Deleting a face produces a new topological shape; the
  source shape must still exist, the edit must be able to fail without changing the document, and the new shape's
  face/edge order is not the old order.
- **Selection and edit history need an identity that survives an edit.** A face ordinal is a position in one
  revision's table, not a durable element identity. Reusing it after a delete addresses the wrong face.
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
- Model a STEP/BREP product as a tree of assembly nodes, part definitions and bodies, preserving names where the
  file has them and sharing part definitions across instances.
- Keep source geometry as immutable B-rep body revisions: an edit returns a new body and never mutates a live
  `TopoDS_Shape` or invalidates an earlier document revision in place.
- Give every face and edge a stable source identity beside its revision-local ordinal, and return an explicit element
  map from every topological edit.
- Project a B-rep assembly into a generic `models::Model` plus an assembly topology sidecar: assembly nodes share
  tessellated part entries, per-body `brep::TopologyMap`s describe element spans, and no face or edge becomes a model
  node.
- State the edit contract for deleting (and later modifying/replacing) B-rep faces without prescribing every
  OpenCASCADE algorithm in the design page.
- State why merging is a derivative/export or explicit edit, not the representation of an assembly.

### 1.3 Non-goals

- No parametric feature history (sketches, extrusions, fillets, patterns). This page owns direct B-rep source data and
  operations on it; a feature model would be a later layer that evaluates into `Assembly`.
- No boolean/sewing implementation in this round (`../backlog/brep.md` item 1); a face deletion is a topological edit,
  not a boolean union.
- No STEP/IGES/BREP writer for assemblies in this round. The source model can be saved/exported only when a writer
  owns the format contract (`../backlog/brepstudio.md` `BS1`).
- No B-rep fields or B-rep editing in `models::Model`, `graphics::Geometry` or MeshStudio.
- No per-instance override/unique-copy UI rule in the first round: editing a shared part definition affects its
  instances, and making one instance independent is an explicit future operation (`BS3`).
- No assembly flattening or topology-encoded hierarchy: the hierarchy is the product tree, not `TopoDS_Compound`
  nesting or ranges in one face table.
- No second B-rep backend and no per-element filtered render stream.

### 1.4 One-paragraph conclusion

**The editable B-rep source is a `brep`-owned, immutable snapshot tree - an assembly of named nodes referencing shared
part definitions, each part holding immutable bodies with one ordered face/edge topology table and stable element
identities - and tessellation is a derived projection of that tree into a generic `models::Model` plus per-body
`TopologyMap`s; editing produces a new body revision and an element map, while merging or flattening is only an
explicit derivative and never the source structure.**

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
  | source | `brep` / B-rep document | `brep::Assembly`: the editable product tree of parts, bodies and element identity |
  | assembly | `brep` source | the product-structure tree: named nodes, local transforms, children and part references |
  | part definition | `brep` source | a shared, named `brep::Part` holding bodies; instances reference it, they do not copy it |
  | body | `brep` source | one immutable `brep::Body` revision: a `models::BrepShape` handle plus one ordered `brep::Topology` |
  | element | `brep` | a B-rep face or edge; vertices are not elements in this round |
  | element id | `brep` source | `ElementId`: stable identity of a face or edge inside a body across revisions |
  | ordinal | `brep` display | position in a body's face/edge table in one revision; revision-local and never a source identity |
  | topology index | `brep` source | `brep::Topology`: the ordered face/edge table and `ElementId`s of one body revision |
  | topology map | `brep` display | `brep::TopologyMap`: the derived display sidecar mapping one body's ordinal to `ElementSpan` |
  | tessellated assembly | `brep` | `brep::TessellatedAssembly`: a derived generic `models::Model` paired with `brep::AssemblyTopology` |

- **Why**: `G1`, `G13` - the previous pages used "part", "node", "element" and "topology" at different layers. Naming
  the source, part definition, body, element id and ordinal separately is what lets the display remain topology-free
  while the editor still knows which `TopoDS_Face` it is changing. A single word per fact prevents a second identity
  from sneaking into a mesh table.
- **Boundary**: the table describes concepts, not a class layout; `Assembly`, `Part`, `Body` and
  `Topology` are planned `brep` types (4.2), not additions to `models`.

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

### 2.3 The source is an immutable assembly snapshot tree (G1, G4, G14)

- **What**: the source value is `brep::Assembly`:

  ```text
  Assembly
    root node index
    nodes: Node { name, transform, children, optional part index }
    parts: vector<sptr<const Part>>
  Part { name, vector<sptr<const Body>> bodies }
  Body { optional name, sptr<const models::BrepShape> shape, Topology topology }
  ```

  An **assembly node** has children and no part reference; a **part instance node** references one `Part` and has
  a local transform. One part definition can be referenced by several nodes. The top-level root is either the single
  product node or a synthetic root with an empty name when the file has several free top-level nodes. Names come from
  the source file or are empty; a display fallback such as "Part 1" is never written back into the source name.
- **Why**: `G1`, `G4`, `G14` - product structure (who is placed where, which instances share a definition) and
  geometric bodies (what a part contains) are two different subjects with different lifetimes. A shared
  `sptr<const Part>` gives instances a cheap reference and makes "edit the definition" versus "place an
  instance" explicit. An immutable snapshot makes undo and revision pairing trivial: an edit shares every unchanged
  part, body and node and replaces only the changed branch.
- **Boundary**: `TopoDS_Compound` is not the assembly tree. A compound can be a body's internal shape container, but
  it has no part names, instance nodes, shared definitions or product hierarchy; using it as the assembly would
  force all product queries to reconstruct that information from topology. File formats that carry no product
  structure (IGES, BREP) produce one synthetic part with bodies under the synthetic root rather than inventing names.
  A shared subassembly definition read from XCAF is expanded into assembly nodes per instance while leaf `Part`
  definitions stay shared; a shared-subassembly graph is a later extension if editing needs one.

### 2.4 A body is an immutable revision with a stable element index (G1, G10, G13)

- **What**: a `brep::Body` is one immutable revision. It owns a `models::BrepShape` handle (the backend shape is
  still opaque outside `brep`) and one `brep::Topology`, whose ordered face and edge tables own the element order
  and one `ElementId` per face/edge. `ElementId` is a monotonically allocated source identity; the table position is
  the revision-local ordinal used by a `TopologyMap` and display selection. An edit takes a body revision and
  `ElementId`s and returns a new body revision plus a `ElementMap`.
- **Why**: `G13` - the source body owns topology and identity; the display map only owns the projection. `G14` -
  `ElementId` belongs to the source because it describes an element across revisions, while an ordinal belongs to one
  revision because it describes a position in that revision's table. `G10`, `G11` - a deletion can move every later
  ordinal; keeping the old ordinal would select the wrong face after a commit. A stable id plus an explicit map makes
  the view's selection remap checkable and makes a stale id refusable.
- **Boundary**: the raw OCCT `TopoDS_Shape`/`TopoDS_Face` binding is private to `brep`; the public header
  forward-declares only what the module already does, and no `TopoDS_Face` pointer or `TShape` pointer becomes an
  application identity. `ElementId`s are unique across both face and edge tables of one body. An `ElementId` only
  names an element within one body definition; a product address adds the part instance/node and body identity,
  because the same body under two instances holds the same element ids at two places. `Topology` is built by one
  traversal helper that tessellation also consumes, so display ordinals and source ids cannot be produced in two
  different orders.

### 2.5 Tessellation is an assembly-preserving derived projection (G1, G10, G14)

- **What**: `brep::tessellateToAssembly(const Assembly&, options)` returns a `brep::TessellatedAssembly`:

  ```text
  TessellatedAssembly
    sptr<models::Model> model
    sptr<const brep::AssemblyTopology> topology
  ```

  `model` mirrors the product tree as generic nodes (names, local transforms, children; part-instance nodes refer to
  shared chunk `Entry`s). Each part definition is tessellated once into face/edge chunk entries; repeated instances
  share those entries through their nodes and add only their transform. `AssemblyTopology` owns one
  `brep::TopologyMap` per body definition and the mapping from a display node / entry to its part and body. The
  single-shape `brep::tessellateToModel()` path is the one-body special case: it keeps its existing contract and uses
  the same face/edge order helper, so there is no second face-order rule.
- **Why**: `G1`, `G14` - the display model must remain a generic placement/mesh structure, while the sidecar carries
  `brep` identity. `G10` - at 200,000 faces per solid, chunk entries keep the draw and object count bounded; an
  assembly adds nodes per part/instance, not per face, and repeated definitions share their buffers. A single
  `TopologyMap` for a flattened assembly would either duplicate entries per instance or make two faces with ordinal 3
  indistinguishable; per-body maps plus a node/entry owner are the smallest identity that remains exact.
- **Boundary**: tessellation never mutates the source, never welds face vertices across seams (`brep-operations.md`
  2.12), and never creates a model node per face or edge. `AssemblyTopology` is derived metadata; it is not stored in
  the source body and is invalidated/replaced as one value with the model revision it describes (`brep-display.md`
  2.9). `brep::TessellationCache` is a derived cache owned by the document/product, not by the source snapshot: it is
  keyed by the immutable `Body` revision object (holding a shared reference to the keyed body so an address cannot
  be reused while cached) plus the exact `TessellationOptions`, and `tessellateToAssembly(assembly, options, cache)`
  reuses a body's chunk entries and local records on a hit while still building fresh per-projection node tables and
  `TopologyMap` spans. A miss cannot make old model/topology records resolve against a new revision; clearing/dropping
  the cache changes no answer. Old body revisions remain cached until the owner clears the cache (`BS5` bounds
  eviction).

### 2.6 Editing produces a new body revision and an explicit element map (G4, G11, G12)

- **What**: a B-rep edit operation lives in `brep`, takes an immutable body (or part definition) plus the requested
  `ElementId`s, and returns a result carrying `ok`, `changed`, a refusal reason, the new immutable body on success,
  and a `ElementMap` covering faces and edges:

  ```text
  ElementMap
    kept      old ElementId -> new ElementId
    deleted   old ElementIds gone from the result
    created   new ElementIds with no old identity
  ```

  The first operation is `brep::deleteFaces(body, face_ids)`: it rebuilds the backend shape without those faces (for
  example through OCCT's reshape/modifier path), recomputes `Topology`, assigns fresh ids to elements whose
  identity cannot be proven, and returns the new body. An element id that is unknown, stale, or not a face refuses
  the operation without changing anything; a backend/validation failure refuses it; an edit that would leave no
  faces/geometry refuses rather than silently deleting a whole solid. Removing faces from a closed solid may leave an
  open shell - that is a legal B-rep body result, not a silent solid repair.
- **Why**: `G4`, `G11`, `G12` - the caller needs one answer shape for success/refusal and one mapping for selection;
  a command must not re-implement topological logic or guess which face survived. `G13` - the backend operation and
  its validity checks belong in `brep`, not in the product kit or a Qt panel. Returning a new revision rather than
  mutating the live `TopoDS_Shape` keeps undo, paired display revisions and concurrent readers sound (`G10`).
- **Boundary**: preservation uses backend shape identity/history where it is reliable (unchanged subshapes keep their
  ids); an element the operation cannot prove preserved gets a fresh id and old selection for it is dropped. The code
  never reuses an ordinal as identity. Editing a shared `Part` definition replaces that definition for every
  instance; editing one instance requires an explicit unique-part copy first (`BS3`), never an implicit clone. A
  future `replaceFaces`/`modifyFaces` operation follows the same result/map contract; the exact surface/trim inputs
  and replacement algorithms are a later refinement, not a second edit protocol.

### 2.7 STEP product structure comes from XCAF, not `OneShape()` (G4, G5, G12)

- **What**: the planned assembly reader in `brepio` uses OpenCASCADE's XCAF product path
  (`STEPCAFControl_Reader` with an XCAF `TDocStd_Document` / `XCAFDoc_ShapeTool`) rather than
  `STEPControl_Reader::OneShape()`:

  | XCAF / STEP fact | Source mapping |
  | --- | --- |
  | free top-level shape/assembly labels | children of the synthetic root (or the single root node) |
  | assembly label with component labels | assembly node with child instance nodes |
  | component label referencing a shape label | part-instance node with local `TopLoc_Location` transform |
  | shape label with solids/shells | `Part` with one `Body` per top-level solid/shell (or one body when the shape has no solid/shell split) |
  | `TDataStd_Name` / product instance name | node/part name when present; an unnamed component falls back to its referred label's name; body name comes from its shape name; empty otherwise |
  | repeated reference to one shape label | shared `sptr<const Part>` (and shared bodies) |

  IGES and BREP have no product structure: they map to one synthetic part with bodies from their top-level shapes
  under the synthetic root. Names and colors/visibility that XCAF provides are optional source facts; names may be
  empty or duplicate, and a display label is never used as a source identity. The existing `BrepLoader::load()`
  single-shape entry stays source-compatible for MeshStudio; `loadAssembly()` is the planned additive entry for a
  product tree and does not change the existing single-shape read semantics.
- **Why**: `G4`, `G5`, `G12` - `STEP` product structure is a separate entity graph (`PRODUCT`, `PRODUCT_DEFINITION`,
  `NEXT_ASSEMBLY_USAGE_OCCURRENCE`, shape representations), not the `TopoDS` shape hierarchy; `OneShape()` loses it.
  XCAF is the already-vendored OCCT facility that reads that graph, names, colors and locations in one pass, and
  FreeCAD's `ImportOCAF2` demonstrates the same product-label-to-document-tree mapping in a production CAD tool.
  Building a custom STEP entity parser would duplicate OCCT's interpretation (`G7`).
- **Boundary**: `brepio` reads files and answers an immutable `Assembly`; it does not own a document, selection,
  undo or tessellation cache. `brepio` may cache source snapshots by content fingerprint like `BrepLoader` does for
  shapes, but a document edit creates a new snapshot and never mutates a cached one. Colors/materials/visibility are
  carried only when a consumer exists (`BS6`); the first source contract fixes structure, names, transforms, bodies
  and element identity. A STEP writer that can save an edited assembly is a separate capability (`BS1`).

### 2.8 Merging and flattening are not representation operations (G1, G10, G13)

- **What**: the source never merges parts across an assembly boundary and never flattens the assembly into one shape
  or one topology table. Display performance is solved by chunk entries, shared part entries and node placements
  (2.5), not by merging nodes. `meshstudio::Kit`'s generic `mergeNodes()` remains a generic mesh edit on
  `models::Model`; on a B-rep-backed document it invalidates the paired topology map by the document's default
  `Invalidate` rule (`brep-display.md` 2.9), and BrepStudio does not use it as a source edit. A whole-assembly flat
  mesh is only a derived export artifact and must not be written back as the source; a geometric merge of bodies is
  an explicit B-rep/boolean edit (`../backlog/brep.md` item 1, `BS4`), not an import normalization.
- **Why**: `G1`, `G10`, `G13` - merging across parts destroys product names, instance identity, shared definitions
  and per-part visibility/edit addresses; boolean/fuse additionally changes face identity and may split faces. A
  display-only performance problem must not rewrite the document, and a topology ordinal table cannot stand in for
  an instance tree. Keeping merge as a derivative/explicit edit leaves both the source and the display mapping exact.
- **Boundary**: the document may offer a flat export (STL/OBJ) as a temporary derived copy with no promise of
  element addresses in the output; a future "merge bodies within one part" operation belongs to `brep` source edits
  and follows the element-map contract of 2.6. No automatic backend merge is reintroduced (`brep-display.md` 2.10).

### 2.9 Module and product boundaries (G2, G5, G9, G12)

| Module | Owns | Does not own | OpenCASCADE |
| --- | --- | --- | --- |
| `models` | generic `Model`, `Node`, `Entry`, `Mesh`, `Material`; `BrepShape` handle with identity and revision | product hierarchy, face/edge identity, edit operations | none (only forward declaration) |
| `brep` | `Assembly`/`Part`/`Body`/`Topology`, `ElementId`, edit operations, `TessellatedModel`/`TessellatedAssembly` and topology maps, tessellation, construction | files, product documents, Qt, selection/highlight, undo | optional, PRIVATE |
| `brepio` | STEP/IGES/BREP reading and writing, including the XCAF assembly reader | document, source ownership after load, editing | optional, PRIVATE |
| `brepstudio` | `BrepDocument` (source snapshot + derived display pair + undo), commands, panels, view, selection | OCCT algorithms, generic model/display contracts | through `brep`/`brepio` only |
| `meshstudio` | its `ModelDocument`, view, selection/highlight and mesh commands | B-rep source editing, assembly product structure | through `brep`/`brepio` only |
| `graphics` | generic scene, geometry, picking, material bindings | B-rep types, topology, assembly semantics | none |

- **What**: the table is the ownership rule for this design. `brepstudio` is a product root (`src/apps/brepstudio/`)
  that will add front ends, a product kit and a content plugin following `apps-product-template.md`; its `BrepDocument`
  is plugin-private and owns the source + display pair. `meshstudio` stays a read-only consumer of the single-body
  path and may consume an assembly projection later without becoming an editor. `brep` remains backend-private like
  `brep-operations.md` 2.1: no OCCT header or link is inherited by a consumer.
- **Why**: `G2`, `G5` - the source/edit facts live in `brep`; file parsing in `brepio`; product behavior in the
  product root; generic display in `models`/`graphics`. `G9` - a new format or edit operation extends its owner
  without touching `models` or `graphics`. `G12` - module names state the subject (`Assembly`, `BrepElemMap`,
  `TessellatedAssembly`) rather than hiding a generic type behind a product-specific field.
- **Boundary**: the source types are `brep` SDK types, not framework modules and not `models` types; no framework
  selection/element type is introduced. `brepio` depends on `brep` for the immutable source values it returns
  (`BrepLoader` exposes `Assembly` in its public header); `brep` does not depend on `brepio`. A future generic
  consumer of `Assembly` can use it without linking a product; a product view can build its own display layer
  over `TessellatedAssembly`. Inside `vn::brep` public names drop the redundant `Brep` prefix (`Assembly`, `Part`,
  `Body`, `Node`, `Topology`, `ElementMap`, `EditResult`), matching existing `TopologyMap`/`TessellationOptions`/
  `ElementId`; `BrepShape` keeps its prefix because it lives in `vn::models` beside generic `Shape`. `Edit.hpp` and
  `deleteFaces()` are core immutable-body algorithm and data values, not product business: the assembly edit plus
  projection (`deleteFacesInAssembly`/`AssemblyEditResult`), document history/undo/dirty, selection remap and
  commands stay in `brepstudio::Kit` and the BrepStudio plugin.

### 2.10 Failure, stale identity and unchanged behavior (G4, G11)

- **What**: every source/read/edit failure is a value with a reason, never an exception across the API and never a
  partial install: a failed read does not replace the document source; a refused edit returns unchanged input; a
  stale `ElementId` or body revision refuses; a display projection whose model and topology sidecar do not belong to
  the same revision is rejected at the document slot, mirroring `ModelDocument`'s paired-slot rule (`brep-display.md`
  2.9). The existing single-shape `BrepLoader::load()` and `tessellateToModel()` behavior remains unchanged until an
  explicit migration; a build without OCCT still compiles and answers capability/failure deterministically
  (`brep-operations.md` 2.3, 2.4).
- **Why**: `G4`, `G11` - a user cannot act on "some shape changed"; a stream of partial edits and stale maps is
  undebuggable. Keeping old entry points intact lets MeshStudio stay green while BrepStudio's source lands
  incrementally (`G9`).
- **Boundary**: this page does not promise ABI stability for planned types before they exist; it does promise that
  existing consumers continue to see the old read-only contracts. Backend failure detection uses the same capability
  query pattern as `brep` (`hasBackend`) and returns failure values rather than throwing.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Editable B-rep source snapshot | `brep::Assembly`/`Part`/`Body` immutable product tree with shared definitions and body shape handles | in place |
| F2 | Stable element identity and edit map | `brep::Topology` orders faces/edges and assigns `ElementId`; edits return `ElementMap` | in place |
| F3 | Assembly-preserving tessellation projection | `brep::tessellateToAssembly()` returns `TessellatedAssembly { models::Model, AssemblyTopology }` with per-body topology maps and shared entries | in place |
| F4 | Delete B-rep faces | `brep::deleteFaces()` produces a new `Body` revision or a refusal, with an element map | partial (deleteFaces in place; replaceFaces planned) |
| F5 | XCAF STEP/BREP assembly reader | `brepio` reads product structure, names, transforms, shared definitions and bodies into `Assembly` | in place |
| F6 | Derived tessellation cache by body revision | document/product caches derived body projection by immutable body revision, not in the source | in place (basic per-body cache; eviction/progress `BS5`) |

### 3.2 F1 Editable B-rep source snapshot

- **Behaviour**: an assembly value holds a synthetic/single root, named assembly nodes and part-instance nodes, and
  shared part definitions (`Part`) with bodies (`Body`). A body owns a `models::BrepShape` handle and a
  `Topology`; a part with multiple solids has multiple bodies. Editing constructs a new assembly snapshot sharing
  unchanged parts/bodies/nodes.
- **Constraints** (C1, C2, C3): source types stay in `brep`, not `models`; hierarchy is product structure, not
  `TopoDS_Compound`; bodies are immutable revisions.
- **Requirements** (R1, R8): a read preserves product hierarchy/names/transforms/shared definitions/bodies; one edit
  produces one new snapshot with no partial body replacement.
- **Acceptance** (T1): `AssemblyLoadTest.StepAssemblyPreservesSharedDefinitionsInstancesAndNames`; shared-part
  snapshot replacement is covered by the immutable value contract and remains a product-layer test.
- **Caveats** (N5, N9): a compound is not an assembly; editing a shared definition affects all instances.

### 3.3 F2 Stable element identity and edit map

- **Behaviour**: `Topology` owns ordered face and edge tables and one `ElementId` per element; tessellation
  consumes the same order to build `TopologyMap`. An edit returns `ElementMap` with kept/deleted/created ids for
  both faces and edges. Stale or unknown ids are refused; an element whose preservation is not proven gets a fresh id.
- **Constraints** (C4, C5): one source of element order per body; ordinals are revision-local and never identity.
- **Requirements** (R3, R4, R5): every edit reports a complete map; source map order matches display map order;
  stale identity/backend refusal changes nothing.
- **Acceptance** (T2): `BrepSourceTest.MakeBrepBodyIndexesShapeAndAssignsUniqueIds`,
  `BrepSourceTest.DeleteFaceKeepsSurvivingIdentityAndReportsMap`,
  `BrepSourceTest.ElementMapResolvesKeptDeletedAndCreated`.
- **Caveats** (N1, N2, N8): ordinals renumber; shared shape handles include location/orientation; model and map
  revision must move together.

### 3.4 F3 Assembly-preserving tessellation projection

- **Behaviour**: tessellating an assembly builds a generic `models::Model` whose nodes mirror the product tree and
  whose part-instance nodes reference shared face/edge chunk entries; `AssemblyTopology` holds one `TopologyMap` per
  body and the node/entry-to-part/body mapping. The single-body `tessellateToModel()` path is the one-body special
  case and keeps its API.
- **Constraints** (C1, C2, C7): no face/edge nodes, no merge across parts, no topology fields on `Model` or
  `Geometry`.
- **Requirements** (R5, R6, R10): projection is pure and pairs model+sidecar revision; two instances of one part
  share entries but resolve independently by node; old single-body behavior is unchanged.
- **Acceptance** (T3): `BrepSourceTest.TessellateAssemblySharesPartEntriesAndPairsMaps`,
  `BrepSourceTest.TessellateAssemblyRejectsMalformedGraphs`.
- **Caveats** (N3, N8, N10): display tree is not the source; topology sidecar is derived and paired.

### 3.5 F4 Delete B-rep faces

- **Behaviour**: `brep::deleteFaces(const Body&, span<const ElementId>, ...)` validates all requested face ids,
  removes them with the backend topological edit, validates the new shape, builds a new `Body` revision and
  returns `EditResult` with the new body and `ElementMap`; a refusal returns no changed body. Removing faces
  may yield an open shell; an edit leaving no faces/geometry is refused. `replaceFaces`/`modifyFaces` is planned as
  the same contract.
- **Constraints** (C3, C5, C8): immutability, stable edits with explicit map, OCCT stays behind `brep`.
- **Requirements** (R2, R3, R4, R8): valid non-empty result or refusal; no in-place mutation; no whole-solid deletion
  hidden as a face edit; unchanged bodies shared in the new assembly.
- **Acceptance** (T4): `BrepSourceTest.DeleteFaceKeepsSurvivingIdentityAndReportsMap`,
  `BrepSourceTest.DeleteRefusesStaleUnknownAndAllFacesWithoutMutation`.
- **Caveats** (N6, N7): a face delete is not a boolean or a solid repair; backend-less builds return failure values.

### 3.6 F5 XCAF STEP/BREP assembly reader

- **Behaviour**: a planned `brepio` assembly entry reads STEP with `STEPCAFControl_Reader`/XCAF and maps free
  shapes, assembly labels, components/references, names and local locations to `Assembly`; repeated references
  share `Part` definitions; IGES/BREP map to one synthetic part. The existing `BrepLoader::load()` stays
  source-compatible for a single shape.
- **Constraints** (C2, C6, C8): product structure from XCAF, not `OneShape()`; no invented source names; OCCT optional
  and private.
- **Requirements** (R1, R7, R10): names may be empty/duplicate; shared definitions preserved; no backend/no file
  returns failure value; old single-shape load unchanged.
- **Acceptance** (T5): `AssemblyLoadTest.StepAssemblyPreservesSharedDefinitionsInstancesAndNames`,
  `AssemblyLoadTest.SingleShapeStepRoundTripsIntoOneBody`,
  `AssemblyLoadTest.LoadAssemblyRefusesMissingOrUnknownSources`.
- **Caveats** (N4, N9): names are optional metadata; instance edits versus definition edits follow 2.6.

### 3.7 F6 Derived tessellation cache by body revision

- **Behaviour**: `brep::TessellationCache` caches a body's tessellated chunk entries and local face/edge records keyed
  by the immutable `Body` revision object and exact `TessellationOptions`; `tessellateToAssembly(assembly,
  options, cache)` reuses a cached body on a hit and recomputes on a miss, while building a fresh model node table and
  fresh `AssemblyTopology`/`TopologyMap` records for the projection. An edit creates a new `Body` revision whose
  address is a miss; every unchanged body/part reuses its cached projection. The cache is owned outside `Body`
  (the product document owns one) and can be cleared or dropped at any time.
- **Constraints** (C3, C7): cache never mutates source; cache hits match revision and options; `Body` lifetime is
  kept by the cache entry itself.
- **Requirements** (R5, R8, R9): project pairing stays valid; edit cost scales with changed body; dropping cache
  changes no answer.
- **Acceptance** (T6): `BrepStudioKitTest.DeleteFacesInAssemblyReplacesOneBodyAndReusesUnchangedProjection` (one body
  edited, the other body's mesh pointers shared across old/new display models; cache hit on reprojection of the new
  snapshot) plus `BrepStudioTest.EditingASharedDefinitionUpdatesBothInstancesAndRemapsSelection`.
- **Caveats** (N8): a stale cached map must never resolve against a new model; document slot owns the live pair. The
  cache currently grows with every new body revision until `clear()`/drop; bounded eviction and progress are `BS5`.

## 4. Public Interface

### 4.1 Existing contracts this design builds on

| Interface | Contract | Notes |
| --- | --- | --- |
| `models::Model` | generic node/entry/mesh/material tree | stays topology-free (`brep-display.md` 2.2) |
| `models::BrepShape` | name/revision + owned opaque `TopoDS_Shape` handle | existing handle, no topology API |
| `brep::TopologyMap` | ordered face/edge records with optional `ElementSpan` for one body revision | display sidecar (`brep-display.md` 2.3) |
| `brep::TessellatedModel` | `{models::Model, TopologyMap}` for one body | existing single-body projection (`brep-operations.md` 2.12) |
| `brep::tessellateToModel` / `tessellateToMesh` | one-body tessellation entry points | unchanged; share the face/edge order rule |
| `brepio::BrepLoader` | single-shape file load with optional OCCT backend | existing compatibility path (`meshio-brepio-design.md` 2.5) |

### 4.2 Planned source and editing interfaces

These names are design targets, not yet in the tree; the header signatures and documentation will be the contract
when implemented.

| Interface | Contract | Notes |
| --- | --- | --- |
| `Assembly` | immutable product tree: root, assembly/instance nodes, shared `Part`s | implemented in `brep` SDK |
| `Part` | named definition holding `Body`s; shared by instance nodes | implemented in `brep` SDK |
| `Body` | immutable body revision: `BrepShape` + `Topology` | implemented; no in-place mutation |
| `Topology` / `ElementId` | ordered face/edge table and stable source identities | implemented; order shared with tessellation |
| `ElementMap` | kept/deleted/created faces and edges for one revision transition | implemented; explicit, never ordinal-guessed |
| `EditResult` | ok/changed/reason + new body + element map | implemented in `brep` SDK |
| `deleteFaces` | immutable body edit over selected face ids | implemented; open shells legal, stale/all-face requests refused |
| `replaceFaces` | same edit contract for face replacement/modification | planned; not in tree yet <!-- drift-ok --> |
| `TessellatedAssembly` / `AssemblyTopology` | generic `models::Model` + per-body topology maps and owner mapping | implemented; derived projection |
| `tessellateToAssembly` | projection of `Assembly` into `TessellatedAssembly`, optional `TessellationCache*` | implemented; one-body path remains special case |
| `TessellationCache` | derived per-body projection cache keyed by immutable `Body` revision and options | implemented in `brep` SDK; clear/drop anytime; eviction `BS5` |
| `loadAssembly` | assembly-preserving file read into `Assembly` | implemented as `BrepLoader::loadAssembly`; additive to `BrepLoader` |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- `C1` `models::Model`, `Model::Node`, `Model::Entry` and `models::Mesh` remain topology-free: no B-rep source,
  assembly, face/edge or topology-map fields enter them.
- `C2` Assembly hierarchy is product structure in `Assembly` and the generic model node projection; it is never
  inferred from `TopoDS_Compound` nesting or from ranges in one topology table.
- `C3` A `Body` is an immutable revision; no edit mutates a live `Body`, `TopoDS_Shape` or earlier
  document revision in place.
- `C4` One body has one `Topology` order and one `ElementId` per element; tessellation derives its ordinals from
  that same order.
- `C5` An ordinal is revision-local position; an `ElementId` is stable source identity, unique across both face and
  edge tables of one body, and is never derived from or compared with an ordinal after an edit.
- `C6` A shared `Part` definition is one object referenced by instances; editing it changes every instance;
  changing one instance requires an explicit unique copy.
- `C7` No whole-assembly flatten or cross-part merge is a source operation; flattening is a derived export and a
  geometric merge is an explicit `brep` edit.
- `C8` OpenCASCADE headers and linkage stay private to `brep` and `brepio`; public `brep` types forward-declare only
  opaque backend handles.

### 5.2 Requirements (R#)

- `R1` An assembly read preserves product nodes, instance transforms, shared definitions, bodies and names present in
  the file; names absent from the file remain empty.
- `R2` A face deletion returns a new body whose shape is non-null and contains at least one face, or a refusal;
  removing all geometry is refused; an open shell is a legal result (backend `BRepCheck_Analyzer` validity is not
  required for an open shell) and is reported as such.
- `R3` Every topological edit returns a complete `ElementMap` for faces and edges; preserved elements keep their
  ids, removed elements are deleted, new elements get fresh ids, and unproven identity is never guessed by position.
- `R4` An unknown/stale `ElementId`, a stale body revision or a missing backend refuses with a reason and leaves the
  input/document unchanged.
- `R5` Tessellation is a pure projection: the source is not mutated, shared definitions share entry buffers, and the
  produced model + sidecar pair is structurally valid for one projection revision.
- `R6` A pick/selection address can distinguish the same part definition's element under two different instance
  nodes; resolving it uses the node/part/body context, not a global flat ordinal.
- `R7` The XCAF assembly reader maps free shapes, assembly labels, components/references, names and transforms
  deterministically; a file without product structure maps to one synthetic part under the synthetic root.
- `R8` An edit installs one new assembly snapshot and shares every unchanged part/body; no partial body update is
  observable.
- `R9` A derived tessellation cache is keyed by immutable body revision, never changes the source, and may be
  dropped at any time without changing an answer.
- `R10` Existing single-shape `BrepLoader::load()` and `tessellateToModel()` contracts remain unchanged until a
  separately decided migration; no-backend behavior stays compile-time/run-time deterministic.

### 5.3 Invariants (N#)

- `N1` Face/edge ordinals renumber after a deletion or any topology edit; a stale ordinal is not an element identity.
- `N2` `TopoDS_Shape` identity includes shape handle, location and orientation; two nodes may share a definition at
  different locations, so a raw backend pointer alone is never a product identity.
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
- `N9` Editing a shared part definition changes all its instance nodes; a user changing one instance must make it
  unique explicitly.
- `N10` The display `models::Model` is a derived projection, not an editing source; editing it directly creates a
  second truth and is outside this contract.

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
- **How to detect it**: one `TopologyMap` with no node/part owner mapping, or an assembly whose UI tree has one node.
- **How to prevent it**: read XCAF product structure into `Assembly`, project shared part entries through the
  model node tree and per-body sidecar; reject the flatten-and-encode-hierarchy option (`D4`, 2.8).

### 6.4 P4 Editing a shared definition looks like an instance edit

- **How it fails**: deleting a face on one placement of an instanced part changes the definition and therefore every
  other placement; a selection or undo expectation built around one node breaks elsewhere.
- **How to detect it**: the same face id disappears under all nodes referencing the part after a commit.
- **How to prevent it**: state definition-edit semantics in the command/document; use explicit unique-part copy
  (`BS3`) when per-instance editing is wanted; selection addresses carry the node context (2.6, `N9`).

### 6.5 P5 XCAF/STEP names are assumed present and unique

- **How it fails**: code uses `TDataStd_Name` as a dictionary key; two components share an empty or duplicated name
  and tree lookup/picking returns the wrong part.
- **How to detect it**: tree rows resolve by name string, or a unit fixture with unnamed products collides.
- **How to prevent it**: names are optional display metadata; identity is node index/part definition/`ElementId`.
  Fallback text is generated in the UI only (2.3, 2.7, `N4`).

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

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | A multi-part STEP reads into an assembly with nodes, transforms, shared part references and body counts | `AssemblyLoadTest.StepAssemblyPreservesSharedDefinitionsInstancesAndNames`, `AssemblyLoadTest.SingleShapeStepRoundTripsIntoOneBody` |
| T2 | `Topology`/`ElementMap` preserve surviving ids and report deleted/created elements without ordinal guessing | `BrepSourceTest.MakeBrepBodyIndexesShapeAndAssignsUniqueIds`, `BrepSourceTest.DeleteFaceKeepsSurvivingIdentityAndReportsMap`, `BrepSourceTest.ElementMapResolvesKeptDeletedAndCreated` |
| T3 | Assembly tessellation shares part entries across instances, pairs per-body topology maps and creates no per-face nodes | `BrepSourceTest.TessellateAssemblySharesPartEntriesAndPairsMaps`, `BrepSourceTest.TessellateAssemblyRejectsMalformedGraphs` |
| T4 | Deleting a face on a box yields a five-face open body with an element map; stale ids/refusals leave input unchanged | `BrepSourceTest.DeleteFaceKeepsSurvivingIdentityAndReportsMap`, `BrepSourceTest.DeleteRefusesStaleUnknownAndAllFacesWithoutMutation` |
| T5 | XCAF reader maps free shapes, assemblies, components, names and transforms; absent backend returns a failure value; file cache returns one immutable snapshot per content | `AssemblyLoadTest.StepAssemblyPreservesSharedDefinitionsInstancesAndNames`, `AssemblyLoadTest.SingleShapeStepRoundTripsIntoOneBody`, `AssemblyLoadTest.FileEntryReadsAndCachesImmutableAssembly`, `AssemblyLoadTest.LoadAssemblyRefusesMissingOrUnknownSources` |
| T6 | Editing one body reuses unchanged bodies' derived projection; model/revision sidecar pair remains valid | `BrepStudioKitTest.DeleteFacesInAssemblyReplacesOneBodyAndReusesUnchangedProjection`, `BrepStudioTest.EditingASharedDefinitionUpdatesBothInstancesAndRemapsSelection` |
| T7 | Merely displaying or tessellating an assembly leaves source bodies and ids unchanged | `BrepStudioKitTest.DeleteFacesInAssemblyReplacesOneBodyAndReusesUnchangedProjection` (input body revision/ids unchanged) and existing `BrepSourceTest` projection cases |
| T8 | Existing single-shape `BrepLoader`/tessellation tests remain unchanged until explicit migration | existing `test_brep`, `test_brepio` suites continue to pass |

## 9. Status and Evolution

### 9.1 Current Status

Implemented: `brep::Assembly`/`Part`/`Body`/`Topology`/`ElementId`, `ElementMap`,
`EditResult`, `deleteFaces`, `AssemblyTopology`/`TessellatedAssembly`/`tessellateToAssembly` with the optional
`TessellationCache`, and `BrepLoader::loadAssembly` over XCAF for STEP/IGES and synthetic shape wrapping for BREP
(`tests/test_brep`, `tests/test_brepio`). BrepStudio now consumes the source/cache through its `BrepDocument` and
kit edit operations (`brepstudio.md` 9.1), and its tests cover cache reuse, edit refusals and shared-definition
projection. The design's remaining gaps are `replaceFaces` (F4 second half), bounded cache eviction/progress (`BS5`),
per-instance unique copy (`BS3`) and an assembly writer (`BS1`). MeshStudio continues to use the single-shape read
path; no existing public contract changed, apart from `BrepLoader` gaining the additive `loadAssembly` entries and
`brepio` now depending on `brep` for the source value it returns.

### 9.2 Known Gaps and Backlog

- Remaining implementation: `replaceFaces` (same contract as `deleteFaces`), bounded cache eviction/progress
  (`BS5`), shared-subassembly definition support if editing needs it, and tests for unknown-backend paths optimized
  for assembly reads. BrepStudio's document/edit pipeline is in `brepstudio.md` (F5/F7 partial; modify/replace
  and save remain gaps there).
- Trigger-gated follow-ups: STEP assembly writer/save (`BS1`), shared product viewer extraction (`BS2`), per-instance
  unique copy (`BS3`), boolean/body merge (`BS4`), projection cache eviction/progress (`BS5`), XCAF colors/materials
  (`BS6`) - see `../backlog/brepstudio.md`.
- Booleans, sewing and vertex elements remain in `../backlog/brep.md` item 1 and item 2 until their consumers ask.
- No assembly writer means this design does not claim an edited assembly can be rounded back to STEP; saving stays
  a separate capability with its own contract.

### 9.3 Compatibility and Migration

Additions are additive: `BrepShape`, `TopologyMap`, `TessellatedModel`, `BrepLoader::load()` and
`tessellateToModel()`/`tessellateToMesh()` keep their current contracts and tests. `BrepLoader::loadAssembly()` and
the source/edit/projection types are new APIs; `brepio` now links `vn::Brep` publicly because its public header
returns the immutable `brep::Assembly` value, while OCCT remains private. MeshStudio continues to consume the
single-shape read path; adopting `TessellatedAssembly` for multi-part files is a later migration, not a prerequisite.
No existing `models`/`graphics` public API changes; the new source types live in `brep` and the product document in
`brepstudio`. The 2026-12-25 topology-sidecar decision remains in force; this page extends it to the editable source
and assembly layer rather than replacing it.

## 10. References

### 10.1 Code

- Existing model and shape types: `src/base/models/sdk/vine/models/Model.hpp`,
  `src/base/models/sdk/vine/models/BrepShape.hpp`.
- Current B-rep operations and topology map: `src/base/brep/sdk/vine/brep/TopologyMap.hpp`,
  `src/base/brep/sdk/vine/brep/Tessellation.hpp`, `src/base/brep/src/Tessellation.cpp` (`TessellationCache` and the
  three-argument `tessellateToAssembly` overload).
- Current file loader and its XCAF assembly read: `src/loaders/brepio/sdk/vine/brepio/BrepLoader.hpp`,
  `src/loaders/brepio/src/BrepLoader.cpp`.
- New source and edit units: `src/base/brep/sdk/vine/brep/Source.hpp`,
  `src/base/brep/sdk/vine/brep/Edit.hpp`, `src/base/brep/src/Source.cpp`, `src/base/brep/src/Edit.cpp`,
  `src/base/brep/src/TopologyOrder.hpp`, `src/base/brep/src/TopologyOrder.cpp`, and tests
  `tests/test_brep/BrepSourceTest.cpp`, `tests/test_brepio/AssemblyLoadTest.cpp`.
- Existing display/selection contract: `src/apps/meshstudio/plugins/meshstudio/src/ModelSelection.hpp`,
  `ModelDocument.hpp`, `ModelRead.hpp`.

### 10.2 Documents and ADRs

- `brep-operations.md` (runtime B-rep operations and current tessellation contract).
- `brep-display.md` (topology-map sidecar, generic model, chunk placements and display selection).
- `meshio-brepio-design.md` (file format and loader surface).
- `meshstudio-editing.md` (generic model editing and merge contract).
- `brepstudio.md` (the product that owns the editable B-rep document).
- `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`.
- `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md`.

### 10.3 External Sources

- ISO 10303-21 exchange syntax and AP203/AP214/AP242 product structure (PRODUCT, PRODUCT_DEFINITION,
  NEXT_ASSEMBLY_USAGE_OCCURRENCE, shape representation).
- OpenCASCADE XCAF (`STEPCAFControl_Reader`, `XCAFDoc_ShapeTool`, `TDataStd_Name`) and FreeCAD's `ImportOCAF2`
  product-label-to-document-object mapping as a reference for reading names, instances and transforms.
- OpenCASCADE topological editing facilities (`BRepTools_ReShape`/`BRepTools_Modifier`-style reshape and builder
  history) as implementation choices for body edits; the backend choice stays in `brep`, not in this document.
