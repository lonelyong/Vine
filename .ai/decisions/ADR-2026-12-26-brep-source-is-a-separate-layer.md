# ADR-2026-12-26: B-rep source and assembly structure stay outside the generic model

- Status: accepted (source/edit/assembly projection, stable-id definition/occurrence DAG, multi-kind `Topology` element tables with shared `ElementKind`, atomic `AssemblyEdit` transaction with shared source validation, XCAF loader and per-body tessellation cache implemented; BrepStudio product/edit/undo/selection/reload round landed; modify/replace, save writer and close question not started)
- Date: 2026-12-26
- Related: `../design/brep-source.md`, `../design/brepstudio.md`, `../design/brep-display.md` 2.2, 2.3, 2.9,
  `../design/brep-operations.md` 2.12, `../backlog/brepstudio.md`,
  `ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`,
  `ADR-2026-12-26-brep-product-structure-is-a-definition-occurrence-dag.md`

## Background

The current B-rep path reads one shape with `brepio::BrepLoader`, tessellates it into one generic `models::Model`
node over chunk entries plus one `brep::TopologyMap`, and MeshStudio displays/selects face/edge ordinals. It is
read-only: `BrepShape` is released after tessellation and element ordinals are revision-local.

BrepStudio introduces three facts the current path does not carry:

1. A STEP file can be a multi-part assembly with product structure, names, instance transforms and repeated
   references to one part definition.
2. BrepStudio must modify/delete `TopoDS_Face` elements, so the editable `TopoDS_Shape` source must be retained,
   edits must produce a new source revision, and selection must survive a revision through stable element identity.
3. Merging the whole assembly into one `TopoDS_Compound` or one flat topology table was considered as a shortcut:
   the whole model is one object and existing ordinal selection mostly works.

Two repository boundaries constrain any answer:

- `models::Model` is a generic placement/mesh tree shared by mesh loaders, exporters, `SceneBuild`, kit operations
  and viewers; it is topology-free (`brep-display.md` 2.2, 2.3; `ADR-2026-12-25`).
- Selection is view state (no framework selection type); B-rep topology identity belongs to `brep` sidecars, not to
  `models` or `graphics`.

The alternative of storing editable B-rep data directly in `models::Model` or in the `brepio` loader cache was
also evaluated, as was flattening the assembly into one shape.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Add B-rep source/assembly/topology fields to `models::Model` or `Model::Entry` | One model object; editing and display share one value | Pollutes every generic loader/exporter/scene consumer; reverses the `brep -> models` dependency; B-rep facts live on a modeling type (`G2`, `G5`, `G13`) |
| B. Introduce a `BrepModel` beside or replacing `models::Model` for B-rep display | Keeps generic `Model` clean | Duplicates loaders, exporters, `SceneBuild`, kit operations and document pairing; two model identities drift (`G1`, `G5`, `G6`); already rejected in `ADR-2026-12-25` |
| C. Keep editable source in `brepio`'s loader cache / `BrepShape` only | Minimal new type | File layer would own product structure, edit lifetime and undo; cache eviction can invalidate a live document; one shape cannot express shared definitions/instances/names (`G1`, `G12`) |
| D. Flatten all parts into one `TopoDS_Compound`/one `TopologyMap`, encode assembly by ordinal ranges or compound nesting | Single object and one existing map | Loses product names, instances, shared definitions, transforms and per-instance selection; part ranges duplicate product structure and drift; boolean/merge changes face identity (`G1`, `G13`, `G14`) |
| E. Keep `models::Model` generic; add a `brep`-owned immutable `Assembly`/`Part`/`Body` source with stable element ids and edit operations; document owns source + derived projection; tessellation returns generic `Model` + per-body topology sidecars; XCAF reads product structure | Preserves every existing boundary; assembly structure and edit identity have one owner; display remains chunked/shared and generic; old single-shape path stays compatible | New source types, stable-id/element-map machinery and a paired document slot; per-body cache and product-aware reader must be implemented and tested; edits/undo/caches must stay revision-coherent |

## Decision

Choose **E**:

1. **`models::Model` stays generic.** It remains a node tree of ordinary mesh entries and materials. No B-rep source,
   assembly, face/edge or topology-map field enters `models::Model`, `Model::Entry`, `models::Mesh` or
   `graphics::Geometry`.
2. **The editable B-rep source is owned by `brep` and by the B-rep document.** `brep::Assembly` is an immutable
   definition/occurrence graph of stable-id shared `brep::AssemblyDefinition`s and `brep::Part`s (refined by
   `ADR-2026-12-26-brep-product-structure-is-a-definition-occurrence-dag.md`); a part owns immutable `brep::Body`
   revisions with stable `BodyId`s, each holding one `models::BrepShape` handle and one `brep::Topology` ordered
   face/edge table with stable `ElementId`s. A product occurrence/part is not inferred from `TopoDS_Compound`.
3. **Assembly hierarchy is product structure, not topology.** Product nodes/instances/transforms live in
   `Assembly` and are mirrored into the display `models::Model` node tree as ordinary names/transforms/children.
   Faces/edges are not model nodes. The whole assembly is never merged or flattened into one shape/topology table.
4. **Edits produce immutable revisions and explicit maps.** A B-rep edit (first: `brep::deleteFaces`) operates on an
   immutable body revision through an OCCT backend, returns a new body revision plus `ElementMap`
   (kept/deleted/created for faces and edges), and leaves the input/document unchanged on refusal. Sharing a part
   definition means an edit changes all instances; per-instance editing requires an explicit unique copy.
5. **Tessellation is a derived assembly projection.** `brep::tessellateToAssembly()` returns a generic
   `models::Model` plus `brep::AssemblyTopology`: shared part definitions share chunk entries, each body definition
   owns its `brep::TopologyMap`, and the sidecar maps display nodes/entries to part/body identity. The existing
   single-shape `tessellateToModel()` path remains a one-body special case with its current API.
6. **STEP product structure is read through XCAF.** `brepio`'s planned assembly entry uses
   `STEPCAFControl_Reader`/XCAF labels to read product names, assemblies, component references, transforms and
   shared definitions into `Assembly`; names may be empty/duplicate and are not identities. IGES/BREP map to a
   synthetic product structure. The existing `BrepLoader::load()` single-shape entry stays compatible.
7. **Merge/flatten is a derivative, not the source representation.** Generic `mergeNodes()` stays a mesh operation on
   `models::Model`; applying it to a topology-paired B-rep document invalidates the topology map and is not a source
   edit. A flat export (STL/OBJ) is a temporary derived copy; a geometric merge/fuse is a separate explicit
   `brep` boolean edit (backlog `../backlog/brep.md` item 1).
8. **The product owns the document, not the algorithms.** `brepstudio` will own `BrepDocument` (source snapshot +
   paired projection + revision + undo/dirty), commands/panels/view and selection remapping; OCCT operations stay in
   `brep`, file reading in `brepio`, generic display in `models`/`graphics`. No product-to-product include exists.

## Consequences

- Good:
  - `models::Model` and `graphics` stay generic; MeshStudio and non-CAD consumers are unaffected.
  - Multi-part STEP assemblies preserve names, shared part definitions, instance transforms and per-instance
    selection/picking context; faces/edges stay chunked and bounded in display.
  - BrepStudio can delete/modify `TopoDS_Face` through immutable revisions with selection remap, undo and one atomic
    source+projection install; stale ids/ordinals are refusable instead of silently misaddressing geometry.
  - Display performance and source structure are decoupled: no cross-part merge needed for chunked rendering.
- Bad / cost:
  - New source/topology/edit types and an `AssemblyTopology` mapping add implementation and test surface; a paired
    document slot must keep source and derived model/sidecar revisions consistent.
  - Stable `ElementId` allocation, OCCT history/preservation mapping and per-body tessellation caches are real
    complexity (some edits may conservatively clear identity when preservation is unproven).
  - XCAF product reading adds a heavier read path; an assembly STEP writer is not available until a separate
    contract lands (`BS1`), so edited assemblies cannot yet round-trip to STEP.
  - Product display/selection code may be duplicated before a shared product viewer is extracted (`BS2`); this is
    accepted until the second consumer exists and its shape is measured.
- Trigger (when to reopen):
  - A real consumer needs vertex-level/adjacency queries beyond face/edge records (extend the source topology index,
    not `models::Model`/`graphics`).
  - A single-part reader can no longer carry product structure cheaply (revisit XCAF/`brepio` boundary, not Model).
  - Per-instance overrides or boolean/body merge become required product features (extend `brep` source edits and
    backlog `BS3`/`BS4`, not flattening).

## Evidence

- Current read-only path and boundaries: `src/base/models/sdk/vine/models/Model.hpp`,
  `src/base/models/sdk/vine/models/BrepShape.hpp`, `src/base/brep/sdk/vine/brep/TopologyMap.hpp`,
  `src/base/brep/sdk/vine/brep/Tessellation.hpp`, `src/loaders/brepio/sdk/vine/brepio/BrepLoader.hpp`.
- Prior sidecar decision: `.ai/decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`,
  `.ai/design/brep-display.md` 2.2, 2.3, 2.9, `.ai/design/brep-operations.md` 2.12.
- Gap statements and read path: `.ai/design/brep-display.md` 2.2, 2.3, 2.9, 9.2; `.ai/design/meshio-brepio-design.md`
  2.5-2.7.
- Implemented source/edit/projection units and tests: `src/base/brep/sdk/vine/brep/Source.hpp`,
  `src/base/brep/sdk/vine/brep/Edit.hpp`, `src/base/brep/sdk/vine/brep/Tessellation.hpp`,
  `src/loaders/brepio/sdk/vine/brepio/BrepLoader.hpp`, `tests/test_brep/BrepSourceTest.cpp`,
  `tests/test_brepio/AssemblyLoadTest.cpp`.
- Product skeleton: `src/apps/brepstudio/` (`brepstudio::Kit`, `brep` document type/view/panels) with `tests/test_brepstudio` and the `brepstudio_product_layout` CTest.
- External reference for product-label mapping: FreeCAD `ImportOCAF2` over OpenCASCADE XCAF shape labels; ISO
  10303-21/AP203/AP214/AP242 product structure entities.

## Erratum (2026-12-27)

The status clause saying the save writer and close question had not started is superseded in part: `brepio` now
writes a validated `Assembly` source graph to STEP product structure (`BrepExporter::exportAssembly()`), and
BrepStudio registers writable `step` save + a dirty-document close/quit question (`brep-source.md` 2.11,
`brepstudio.md` 2.9). Modify/replace face edits remain future work.
