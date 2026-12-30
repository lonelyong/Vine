# Model subset: derived model filtering for export and projection

> **Status**: current (implemented in `models`; used by BrepStudio mesh export and MeshStudio selected export)
> **Last verified**: 2026-12-30
> **Scope**: the generic `models::ModelSubset` plan that derives a filtered `models::Model` from an existing model by
> node, entry and per-entry triangle selection. It excludes product selection state and typed identities
> (`appfw-selection.md`, `brepstudio.md` 2.4, `meshstudio-editing.md` 2.1), B-rep source/topology
> (`brep-source.md`), file formats and writers (`meshio-brepio-design.md`), and document/undo ownership.
> **Sources**: `src/base/models/sdk/vine/models/ModelSubset.hpp`, `src/base/models/src/ModelSubset.cpp`,
> `tests/test_meshio/ModelSubsetTest.cpp`,
> `src/apps/brepstudio/kit/sdk/brepstudio/kit/Export.hpp`, `src/apps/brepstudio/kit/src/Export.cpp`,
> `src/apps/meshstudio/plugins/meshstudio/src/commands/ExportCommand.cpp`.
> **Backlog**: `../backlog/brepstudio.md` (export progress/cancellation remains `BS5`; mesh export is landed).

## 1. Overview

### 1.1 Problem and background

A `models::Model` is a placement tree of nodes referring to shared mesh entries. Several consumers need a derived
model that keeps only part of it:

- BrepStudio exports the tessellated assembly as a mesh, either whole, visible-only, or only the selected occurrences,
  placed bodies or faces. A selected face is a triangle span inside one body entry, and two occurrences of a shared
  part definition may select different faces of the same source entry.
- MeshStudio exports the current mesh model, either whole or only the selected node subtree or selected triangles.
- Display code already filters entries by family (faces vs edges) into a derived model; doing that ad hoc in each
  product duplicates index remapping, entry sharing and triangle slicing.

The generic model layer therefore needs one derived-subset operation that knows nodes, entries, meshes and materials
only. It must not know what a B-rep face, occurrence, selection domain or export format is.

### 1.2 Goals

- One `models::ModelSubset` plan over a borrowed source `Model`: include nodes (with ancestor closure), entries and
  per-entry triangles; build a derived `Model` or refuse.
- Preserve node names and local transforms, entry materials, and shared mesh pointers when a whole entry is kept.
- Support per-node entry/triangle overrides so two placements of one shared source entry can export different
  triangle sets without leaking one placement's selection into the other.
- Compact vertices and per-vertex channels when a triangle subset is built; share one derived entry when two nodes
  request the same source entry and triangle set.
- Refuse malformed source models and empty subsets with no value; never mutate the source model.

### 1.3 Non-goals

- No selection state, selection modes, domain layout or picking; products own selection and map it to subset calls.
- No B-rep source/topology, `TopologyMap`, `AssemblyTopology` or `ElementId` vocabulary in `models`.
- No file I/O, format choice or writer behavior; `meshio` writes the derived model.
- No new model type, no topology fields on `Model`/`Entry`/`Mesh`, and no in-place edit of the source model.
- No automatic merge/flatten of the model; a writer may flatten a derived model for a format that cannot carry
  transforms, as `meshio` already does.

### 1.4 One-paragraph conclusion

**`models::ModelSubset` is a borrowed-source plan that selects nodes, entries and per-entry triangles and builds a
derived generic `Model`: node inclusion closes over ancestors, entry inclusion intersects with included nodes,
per-node overrides let placements of a shared entry keep different triangle sets, whole entries share the source mesh
pointer, triangle subsets compact vertices/channels into a new `TriangleMesh`, and malformed or empty plans return no
value; products map their typed selection to the plan and hand the derived model to `meshio`.**

```mermaid
flowchart LR
    S["source models::Model<br/>nodes + shared entries"] --> P["models::ModelSubset<br/>node / entry / triangle plan"]
    P --> D["derived models::Model<br/>shared whole entries or compacted subsets"]
    D --> E["meshio::MeshExporter<br/>format writer"]
    B["BrepStudio selection<br/>occurrence / body / face"] --> P
    M["MeshStudio selection<br/>node / triangle"] --> P
```

## 2. Design Points

### 2.1 The plan borrows the source and stores indices only (G1, G10, G14)

- **What**: `ModelSubset` holds a pointer to the source `Model` and per-node/per-entry index selections plus triangle
  ordinal lists. `build()` validates the source graph, resolves filters and creates the derived model; the source is
  never modified and no geometry is copied until a triangle subset needs a new mesh.
- **Why**: `G1`, `G14` - the source model owns nodes, entries and meshes; a subset is a derived artifact with its own
  lifetime. Storing indices keeps the plan small and lets callers compose filters before paying for geometry copies
  (`G10`).
- **Boundary**: the source must outlive the builder and `build()`; the builder is not a cache and does not own the
  source. A caller that wants a persistent derived model keeps the returned `Model`/`sptr<Model>`.

### 2.2 Node inclusion closes over ancestors and prunes empty leaves (G3, G4)

- **What**: `includeNode()` marks one node; `includeSubtree()` marks a node and every reachable descendant;
  `includeAllNodes()` marks every reachable node. `build()` adds every ancestor of an included node, validates that
  the graph is acyclic and reachable from the root, and prunes included nodes that have no included mesh and no kept
  child. The root is kept when any descendant survives.
- **Why**: `G3`, `G4` - keeping an ancestor preserves the node's local transform and name, so the derived model draws
  the selected subtree in the same world position without baking transforms. Pruning empty leaves avoids exporting
  nodes that draw nothing.
- **Boundary**: a malformed model (empty node table, root out of range, child/entry index out of range, cycle) yields
  no value. Orphan nodes unreachable from the root are ignored.

### 2.3 Entry and triangle filters are per entry, with per-node overrides (G1, G4, G10)

- **What**: global entry inclusion is `includeAllEntries()` or `includeEntry(entry)`; `includeTriangle(entry,
  triangle)` marks the entry included and filters its triangles. Per-node `includeNodeEntry(node, entry)` and
  `includeNodeTriangle(node, entry, triangle)` add entries for one node and override the global entry/triangle filter
  for that node and entry. A node with no per-node override uses the global filter; a node with overrides unions them
  with the global entries it references.
- **Why**: `G1`, `G10` - a shared source entry can be placed by several nodes, and an occurrence-qualified face
  selection belongs to one placement. A global-only filter would either leak one placement's selected faces into the
  other or force the caller to duplicate the whole model; per-node overrides keep the plan exact while preserving
  sharing when the filters match.
- **Boundary**: an entry named for a node is kept only when that node actually references it. An entry with no
  triangle selection keeps its whole mesh; an entry with at least one valid triangle selection keeps only those
  triangles. Out-of-range triangle ordinals are ignored; an entry whose requested triangles are all invalid is
  omitted.

### 2.4 Derived entries share by source entry and triangle set (G10, G14)

- **What**: `build()` keys derived entries by `(source entry, normalized triangle set)`. A whole entry reuses the
  source `Mesh` pointer and `Material` pointer; a triangle subset builds one compacted `TriangleMesh` (vertices in
  first-use order, valid per-vertex normals/texcoords/colors remapped, source name preserved) and shares that derived
  mesh across nodes requesting the same set. Selecting every triangle of an entry collapses to the whole-entry key.
- **Why**: `G10` - export must not copy vertex buffers for unchanged entries or duplicate a shared entry per
  placement; `G14` - entry identity in the derived model is the source entry plus the filter that produced it.
- **Boundary**: a triangle subset creates a new `TriangleMesh`; it does not mutate the source mesh or its channels.
  Materials are shared, never cloned.

### 2.5 Failure is a value, not a partial model (G4, G11)

- **What**: `build()` returns `std::optional<Model>`; no value means malformed source, no included node/entry, an
  included mesh that is null or invalid, or no surviving triangle. The source model is unchanged on every refusal.
- **Why**: `G4`, `G11` - an export that cannot produce geometry must report refusal rather than write an empty or
  half-filtered file; the caller (kit/command) turns no value into a diagnostic reason.
- **Boundary**: `ModelSubset` does not carry a reason string; the product kit owns the user-facing diagnostic and
  validates selection addresses against its own source/projection before calling the builder.

### 2.6 Consumers and boundaries (G2, G5, G13)

- **What**: BrepStudio's kit maps `MeshExportScope`/`MeshExportSelection` (occurrence paths, placed bodies, face
  addresses, hidden paths) to `ModelSubset` calls, decorates the derived model with one deterministic named/palette
  material per part node when `MeshExportMaterialMode::PerPart` is selected, and writes it through `meshio`;
  MeshStudio's `export` command maps its view selection (node or triangles) to the same plan. `models` depends on
  neither product, `brep` nor `meshio`.
- **Why**: `G2`, `G5`, `G13` - generic model filtering belongs in `models`; B-rep selection/address mapping belongs in
  the BrepStudio kit; product selection state stays in the view; file writing stays in `meshio`.
- **Boundary**: no selection type, B-rep type or format enum enters `ModelSubset`. Export is a derived artifact and
  never changes the document, source assembly or display projection.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Node/entry/triangle subset plan | `ModelSubset` includes nodes/subtrees, entries and triangles; `build()` returns a derived model or no value | in place |
| F2 | Ancestor closure and empty-node pruning | included nodes keep root-to-node transforms; empty leaves are pruned; malformed/cyclic graphs refuse | in place |
| F3 | Triangle filtering and compaction | whole entries share source meshes; triangle subsets build compacted `TriangleMesh` with remapped channels | in place |
| F4 | Per-node overrides and derived-entry sharing | per-node entry/triangle filters override global filters; identical filters share one derived entry | in place |
| F5 | Product export consumers | BrepStudio mesh export (all/visible/selected occurrence/body/face) and MeshStudio selected export use the plan | in place |

### 3.2 F1 Subset plan and build

- **Behaviour**: `includeAll()`, `includeAllNodes()`, `includeNode()`, `includeSubtree()`, `includeAllEntries()`,
  `includeEntry()`, `includeTriangle()`, `includeNodeEntry()` and `includeNodeTriangle()` populate the plan;
  `build()` returns `std::optional<Model>`.
- **Constraints** (C1, C2): source borrowed; no mutation; indices only in the plan.
- **Requirements** (R1, R2): deterministic output; source model unchanged.
- **Acceptance** (T1): `ModelSubsetTest.AllKeepsHierarchyTransformsAndSharedEntries`,
  `ModelSubsetTest.NodeSubsetKeepsAncestorsAndDropsUnrelatedBranches`.

### 3.3 F2 Ancestor closure and malformed-source refusal

- **Behaviour**: including a node keeps its ancestor path; unreachable/orphan nodes are ignored; malformed root,
  child/entry indices and cycles return no value; empty plans return no value.
- **Constraints** (C2, C4): no partial model; no cycle recursion.
- **Requirements** (R2, R5): transforms preserved; refusal leaves source untouched.
- **Acceptance** (T1): `ModelSubsetTest.NodeSubsetKeepsAncestorsAndDropsUnrelatedBranches`,
  `ModelSubsetTest.MalformedOrEmptySubsetsReturnNoModel`.

### 3.4 F3 Triangle filtering and compaction

- **Behaviour**: an entry with a triangle filter keeps only valid selected triangles in sorted order; vertices are
  compacted in first-use order and valid normals/texcoords/colors follow the remap; source mesh name is preserved;
  selecting all triangles reuses the source mesh.
- **Constraints** (C3): source mesh/channels never mutated; invalid source mesh refuses.
- **Requirements** (R3): compacted mesh is valid and carries the same material.
- **Acceptance** (T2): `ModelSubsetTest.TriangleSubsetCompactsVerticesAndKeepsChannels`,
  `ModelSubsetTest.GlobalTriangleFilterAppliesToEveryNodeReferencingTheEntry`.

### 3.5 F4 Per-node overrides and derived-entry sharing

- **Behaviour**: per-node entry/triangle calls add entries for that node and override the global filter for that
  node/entry; two nodes requesting the same source entry with different triangle sets get distinct derived entries;
  identical filters share one derived entry.
- **Constraints** (C1, C3): node must reference the entry; out-of-range indices ignored.
- **Requirements** (R1, R4): shared placements never leak one another's selected triangles.
- **Acceptance** (T2): `ModelSubsetTest.PerNodeTriangleFiltersCreateDistinctEntriesForSharedSourceEntry`,
  `ModelSubsetTest.GlobalTriangleFilterAppliesToEveryNodeReferencingTheEntry`.

### 3.6 F5 Product export consumers

- **Behaviour**: BrepStudio `buildMeshExportModel()`/`exportMesh()` derive a mesh model from `TessellatedAssembly`
  for all/visible/selected scopes (selected occurrences, placed bodies, faces) and single/per-part materials and write
  it through `meshio`; `PerPart` decorates each part node's face entries with one derived `ColorMaterial`
  (`part_<ordinal>[_<sanitized node name>]`, palette color) while derived entries keep sharing the source mesh
  pointer; MeshStudio `export --scope selected` derives from the view's selected node subtree or selected triangles.
- **Constraints** (C5, C6): product selection stays in the view; B-rep topology/address mapping stays in the
  BrepStudio kit; export never mutates the document/source/projection.
- **Requirements** (R6, R7): edge-only selection is refused for mesh export; per-occurrence face selection is exact;
  per-part material decoration is deterministic and keeps each placement's source mesh pointer shared.
- **Acceptance** (T3): `BrepStudioKitTest.BuildMeshExportModel*`, `BrepStudioKitTest.ExportMeshWritesSelectedOccurrenceToStl`,
  `BrepStudioKitTest.ExportMeshWritesPerPartMaterialsAsObjGroups`,
  `BrepStudioTest.ExportMeshCommandExportsSelectedOccurrenceBodyAndFace`,
  `MeshStudioTest.ExportCommandExportsSelectedNodeAndTriangle`.

## 4. Public Interface

| Interface | Contract | Notes |
| --- | --- | --- |
| `ModelSubset` | borrowed-source subset plan; `includeAll`, `includeAllNodes`, `includeNode`, `includeSubtree`, `includeAllEntries`, `includeEntry`, `includeTriangle`, `includeNodeEntry`, `includeNodeTriangle`, `build` | `src/base/models/sdk/vine/models/ModelSubset.hpp` |
| `ModelSubset::build` | returns `std::optional<Model>`; no value on malformed source or empty subset | source unchanged |
| `brepstudio::kit::buildMeshExportModel` | derives a mesh export model from `Assembly` + `TessellatedAssembly` + `MeshExportOptions` | `Export.hpp` |
| `brepstudio::kit::exportMesh` | derives and writes a mesh file through `meshio::MeshExporter` | `Export.hpp` |
| `brepstudio::kit::MeshExportScope` | `All`, `Visible`, `Selected` | fixed `std::uint8_t` |
| `brepstudio::kit::MeshExportMaterialMode` | `Single`, `PerPart` | fixed `std::uint8_t`; flat structure-material grouping |
| `brepstudio::kit::MeshExportSelection` | selected occurrences, bodies, faces and hidden occurrence paths | product maps view selection to it |
| `brepstudio::kit::MeshExportOptions` | scope + material mode + selection | value passed to kit |
| `brepstudio::kit::MeshExportModelResult` / `MeshExportResult` | ok/reason/model/counts or ok/reason/counts | refusal carries reason |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- `C1` `ModelSubset` operates on generic `models::Model` only; no B-rep, selection, graphics or format vocabulary.
- `C2` The source model is borrowed and never mutated; the plan stores indices and triangle ordinals only.
- `C3` Whole entries share source mesh/material pointers; triangle subsets build new compacted `TriangleMesh` values
  without mutating source channels.
- `C4` Malformed source graphs (empty/out-of-range/cyclic) and empty subsets return no value.
- `C5` Product selection state stays in product views; the BrepStudio kit maps typed source addresses to the plan.
- `C6` Export is a derived artifact; it never changes the document, source assembly or display projection.

### 5.2 Requirements (R#)

- `R1` Output node order, entry order and triangle order are deterministic and independent of selection call order.
- `R2` Included nodes keep their ancestor path, names and local transforms; empty leaves are pruned.
- `R3` A triangle subset keeps valid per-vertex channels remapped to compacted vertices and preserves the mesh name.
- `R4` Two nodes requesting the same source entry with different triangle sets get distinct derived entries;
  identical filters share one derived entry.
- `R5` A refused build leaves the source model unchanged.
- `R6` BrepStudio mesh export supports all/visible/selected scopes; selected occurrences, bodies and faces are
  additive; edge-only selection is refused.
- `R7` MeshStudio selected export supports the selected node subtree and selected triangles; an empty selection is
  refused, and B-rep faces are BrepStudio's export selection (`R6`).

### 5.3 Invariants (N#)

- `N1` A derived model is a temporary export artifact, not a second document or source.
- `N2` A shared source entry with different per-node triangle filters cannot share one derived entry.
- `N3` Selecting every triangle of an entry collapses to the whole-entry key and shares the source mesh.
- `N4` `ModelSubset` does not carry a diagnostic string; the product kit/command owns the user-facing reason.
- `N5` A malformed model with a cycle is refused rather than traversed indefinitely.

## 6. Caveats and Traps

### 6.1 P1 Global triangle filter leaks across shared placements

- **How it fails**: two occurrences of one shared part select different faces, but a global entry filter gives both
  occurrences the same triangle set.
- **How to detect it**: exported occurrences have identical triangle counts despite different selected faces.
- **How to prevent it**: use per-node `includeNodeTriangle()` for occurrence-qualified selections; the builder keys
  derived entries by `(entry, triangle set)`.

### 6.2 P2 Source model outlives the plan

- **How it fails**: the builder stores a pointer to a temporary `Model` and `build()` reads freed nodes.
- **How to detect it**: use-after-free under ASan or corrupted output.
- **How to prevent it**: keep the source model alive for the builder and `build()` call; the header states the
  borrow contract.

### 6.3 P3 Triangle subset keeps stale vertex channels

- **How it fails**: positions are compacted but normals/colors still have source vertex count, so consumers drop or
  misread them.
- **How to detect it**: derived mesh channel sizes differ from `vertexCount()`.
- **How to prevent it**: remap every valid channel through the same old-to-new vertex map; omit channels whose source
  length did not match the source vertex count.

### 6.4 P4 Export mutates the document or source

- **How it fails**: a filter writes into `Model::Entry` or source assembly while deriving the export.
- **How to detect it**: document revision/dirty state changes after export; source mesh pointer changes.
- **How to prevent it**: `ModelSubset` builds a new `Model`; BrepStudio/MeshStudio export commands call the kit and
  never install the derived model into the document.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Implement export filtering separately in BrepStudio and MeshStudio | duplicates node/entry remapping, triangle compaction and shared-entry rules; two answers drift (`G1`, `G5`, `G6`) | — |
| D2 | Put B-rep occurrence/body/face selection types in `models` | reverses layering and pollutes generic model consumers with CAD identity (`G2`, `G13`) | `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` |
| D3 | Mutate or copy the whole source model for every export | copies vertex buffers and loses sharing; a mutated source becomes a second truth (`G10`, `G14`) | — |
| D4 | Global-only triangle filter | cannot express per-occurrence face selection of a shared part definition (`G1`, `G4`) | — |
| D5 | Flatten in the subset builder | loses node transforms/names and duplicates writer flattening rules; flattening belongs to a format writer (`G1`, `G13`) | `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md` |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | All/node subsets keep hierarchy, transforms, shared entries; ancestors kept; malformed/empty plans refuse | `tests/test_meshio/ModelSubsetTest.cpp`: `AllKeepsHierarchyTransformsAndSharedEntries`, `NodeSubsetKeepsAncestorsAndDropsUnrelatedBranches`, `MalformedOrEmptySubsetsReturnNoModel` |
| T2 | Triangle subsets compact vertices/channels; global filters share derived entries; per-node filters create distinct entries | `ModelSubsetTest.TriangleSubsetCompactsVerticesAndKeepsChannels`, `ModelSubsetTest.GlobalTriangleFilterAppliesToEveryNodeReferencingTheEntry`, `ModelSubsetTest.PerNodeTriangleFiltersCreateDistinctEntriesForSharedSourceEntry` |
| T3 | BrepStudio mesh export covers all/visible/selected occurrence/body/face, single/per-part materials and writes STL/OBJ; MeshStudio selected export covers node/triangle | `BrepStudioKitTest.BuildMeshExportModelAllPreservesHierarchyAndSkipsEdgeEntries`, `BrepStudioKitTest.BuildMeshExportModelPerPartAssignsDistinctStructureMaterials`, `BrepStudioKitTest.BuildMeshExportModelSelectedOccurrenceExportsOnlyThatSubtree`, `BrepStudioKitTest.BuildMeshExportModelSelectedBodyExportsOnlyThatBody`, `BrepStudioKitTest.BuildMeshExportModelSelectedFacesArePerOccurrenceForSharedPart`, `BrepStudioKitTest.BuildMeshExportModelVisibleExcludesHiddenOccurrenceAndDescendants`, `BrepStudioKitTest.BuildMeshExportModelRefusesEmptyAndInvalidSelections`, `BrepStudioKitTest.ExportMeshWritesSelectedOccurrenceToStl`, `BrepStudioKitTest.ExportMeshWritesPerPartMaterialsAsObjGroups`, `BrepStudioTest.ExportMeshCommandExportsSelectedOccurrenceBodyAndFace`, `MeshStudioTest.ExportCommandExportsSelectedNodeAndTriangle` |

## 9. Status and Evolution

### 9.1 Current Status

`ModelSubset` is implemented in `models` and covered by `test_meshio`. BrepStudio's kit exposes
`buildMeshExportModel()`/`exportMesh()` and the `export_mesh` command with `all`/`visible`/`selected` scopes and
`single`/`per_part` material modes;
MeshStudio's `export` command accepts `--scope selected` for node/triangle selection. BrepStudio's structure panel
selects placed bodies as an exclusive `Body` domain, so a multi-body part can export one body. The derived model is
never installed into a document.

### 9.2 Known Gaps and Backlog

- STEP assembly save is the separate source-graph path in `brep-source.md` 2.11 / `brepstudio.md` 2.9; mesh export is derived and lossy, not a round-trip save.
- Export progress/cancellation remains with `BS5`; `meshio`'s exporter has no progress seam.
- BrepStudio selected export refuses edge-only selection because mesh formats carry triangles; line export would be
  a separate format capability.
- Per-occurrence unique copy (`BS3`) and boolean/body merge (`BS4`) remain source-edit backlog items.

### 9.3 Compatibility and Migration

`ModelSubset` is additive in `models`; no existing `Model`/`Mesh` layout or API changed. BrepStudio's kit adds
`Export.hpp` and links `vn::MeshIO` publicly because the installed header names `MeshFormat`; no existing kit struct
layout changed, so `BREPSTUDIO_KIT_ABI_VERSION` stays 2u. BrepStudio's `SelectionDomain` gains `Body` (value 5) and
`SelectionChange` grows from 5 to 6 domains; plugin-private pre-release headers and tests moved with it. MeshStudio's
`export` command adds an optional `scope` parameter with default `all`, so existing invocations are unchanged.

## 10. References

### 10.1 Code

- `src/base/models/sdk/vine/models/ModelSubset.hpp`, `src/base/models/src/ModelSubset.cpp`.
- `tests/test_meshio/ModelSubsetTest.cpp`.
- `src/apps/brepstudio/kit/sdk/brepstudio/kit/Export.hpp`, `src/apps/brepstudio/kit/src/Export.cpp`.
- `src/apps/brepstudio/plugins/brepstudio/src/commands/ExportMeshCommand.hpp/.cpp`.
- `src/apps/brepstudio/plugins/brepstudio/src/BrepStudioBackstage.hpp/.cpp`.
- `src/apps/meshstudio/plugins/meshstudio/src/commands/ExportCommand.cpp`.

### 10.2 Documents and ADRs

- `brepstudio.md` 2.4, 2.9, 2.10, F7.
- `meshstudio.md` 2.4, F5.
- `appfw-selection.md` 2.2, 3.6.
- `brep-source.md` 2.8 (merge/flatten is a derivative).
- `meshio-brepio-design.md` (writer flattening and format vocabulary).
- `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`,
  `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md`.
