# ADR-2026-12-26: B-rep product structure is a stable-id definition/occurrence DAG

- Status: accepted (landed in `brep::Source`, `brep::Tessellation`, the XCAF assembly reader, `brepstudio::Kit` and the BrepStudio view/selection model; kit ABI 2u)
- Date: 2026-12-26
- Related: `../design/brep-source.md`, `../design/brepstudio.md`,
  `ADR-2026-12-26-brep-source-is-a-separate-layer.md`,
  `ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`, `../backlog/brepstudio.md`

## Background

The first B-rep source round represented an assembly as one dense node tree:

```text
Assembly { root: index; nodes: Node[]; parts: sptr<Part>[] }
Node { name; transform; children: index[]; optional part: index }
```

That was enough for one STEP assembly with shared leaf parts, but it is not an industrial product-structure foundation:

- **Indices are not identities.** A part instance, part definition, body or node was addressed by its position in a
  vector. Any structural edit (unique copy, insert/remove occurrence, merge/split body, reorder) shifts later indices,
  and selection/visibility/history would silently retarget the wrong object unless every consumer is rebuilt.
- **Only leaf parts were shared.** A repeated subassembly definition read from STEP was expanded into copied nodes per
  occurrence. Deep or repeated subassemblies grow the source as a tree (potentially exponentially) and lose the fact
  that they are one definition.
- **The display projection and source tree were accidentally tied together.** Display model node indices were treated
  as the product identity in view selection and visibility, even though a display tree is derived and changes when a
  body or definition changes.
- **The first edit API used part/body indices.** `deleteFacesInAssembly(part, body, ...)` and `ElementTransition`
  encoded dense positions, making future edits and persistence inherit the wrong identity model.

The generic `models::Model` boundary, the immutable body revision and the topology-map sidecar decisions remain sound.
The product structure layer above them needs the same rigor as the body/element layer.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep dense node/part/body indices and expand shared subassemblies in the source | Smallest change; one tree walk for display/UI | Indices break on structural edits; source repeats shared subtrees; selection/visibility cannot name a placement of a shared definition (`G1`, `G4`, `G14`) |
| B. Store GUIDs on the existing node tree only | Stable lookup keys for nodes/parts/bodies | Still expands shared subassemblies; still lacks a distinct placement path for repeated definitions; two occurrence kinds remain conflated in one node vector |
| C. Replace `models::Model` with a CAD occurrence graph for display | One graph everywhere | Reverses `brep -> models`; forces every generic mesh consumer, scene builder and exporter to carry CAD product structure (`G2`, `G5`, `G13`) |
| D. Model the source as stable-id shared `AssemblyDefinition`s + `Part`s and `Occurrence` edges; expand only in the derived display projection | Stable identities across snapshots/edits; bounded DAG for repeated subassemblies; occurrence path is the placement identity; generic display stays generic | New ID/occurrence-path types, lookup helpers, display node records and tests; writer must preserve the graph later |
| E. Flatten everything into one shape/topology table | Simple renderer/export input | Destroys names, definitions, occurrences, shared structure and per-placement selection/edit (`G1`, `G13`, `G14`) |

## Decision

Choose **D**:

1. **Stable source identities are value types.** `PartId`, `BodyId`, `AssemblyId`, `OccurrenceId` and `ElementId` are
   opaque non-zero-value handles; dense vector indices are storage details only. `Body` keeps its `BodyId` when an edit
   creates a new immutable body revision; `Part` keeps its `PartId`; definitions and parts are stored sorted by id.
2. **The source is a definition/occurrence DAG.** `brep::Assembly` owns a root `AssemblyId`, shared
   `AssemblyDefinition`s (named lists of `Occurrence`s) and shared `Part`s (named lists of `Body`s). An `Occurrence`
   places exactly one target, either a `PartId` or an `AssemblyId`, with its local transform. Repeated leaf parts and
   repeated subassemblies both share one definition. Cycles are invalid.
3. **An occurrence path names an expanded placement.** `OccurrencePath` is the sequence of `OccurrenceId`s from the
   snapshot root; the empty path names the root definition. Occurrence ids are unique inside their owning definition,
   and their path distinguishes the same shared definition placed under different parent paths.
4. **Only projection expands.** `tessellateToAssembly()` expands the DAG into the generic `models::Model` node tree;
   `AssemblyTopology` records one `{path, PartId}` per model node and one `{PartId, BodyId, topology_map, entries}` per
   body definition. Shared part definitions still produce one set of chunk entries and each placement references them;
   no face/edge becomes a model node.
5. **Product identity uses stable ids and paths.** `BrepElementAddress` is
   `{OccurrencePath, PartId, BodyId, ElementKind, ElementId}`. Node selection and visibility are keyed by
   `OccurrencePath`, not by a display node index. Edit results/transitions carry `PartId`/`BodyId` plus `ElementMap`.
   `brepstudio::Kit` ABI moves to 2u because `AssemblyEditResult` and `deleteFacesInAssembly()` use stable ids.
6. **The XCAF reader preserves the graph.** STEP/IGES assembly labels map to shared `AssemblyDefinition`s; repeated
   assembly references reuse one definition; shape labels map to shared `Part`s with `BodyId`s; components become
   occurrences targeting those ids; cycles refuse the read.
7. **The graph and its ids survive edits and guide future writers.** A body edit replaces one part definition by
   `PartId`, creates a new `Body` revision with the same `BodyId`, shares every other definition/body/occurrence and
   reports the transition. A future STEP writer must write the definition/occurrence graph and stable references where
   STEP can carry them, rather than flattening it.

## Consequences

- Good:
  - Large assemblies with repeated subassemblies stay bounded in source memory and keep shared definitions instead of
    expanding them at read time.
  - Selection, visibility, edits and undo can address a placement after a projection rebuild without trusting a model
    node index; two placements of one shared subassembly remain independently selectable/hideable.
  - Structural edits (unique copy, node/part/body changes, future writer) now have an identity model to build on:
    `PartId`/`BodyId`/`AssemblyId`/`OccurrenceId`/`OccurrencePath`.
  - The generic `models::Model` and `graphics` boundaries stay untouched.
- Bad / cost:
  - More source types and lookup helpers; projection walks definitions/occurrences recursively and builds expanded
    model node records; malformed graphs require cycle/target/duplicate-id validation.
  - `Assembly` construction is no longer a caller-owned dense node vector; tests and loaders supply stable ids.
  - The source snapshot still shares definitions via reference-counted values; a persistent map/arena can replace
    sorted vectors if measurement shows copy cost matters.
- Trigger (when to reopen):
  - Structural edits become frequent enough that copying the definitions/parts vectors per snapshot dominates; replace
    dense storage with a persistent map/arena while keeping the same ids/occurrence-path contract.
  - Shared-subassembly editing semantics need a definition-level edit API (the occurrence path already distinguishes
    placements; unique copy remains `BS3`).
  - A native persistence format or STEP writer needs stable ids beyond one snapshot; the id value types are ready to
    become persistent keys/serialization fields without changing the source model.

## Evidence

- New source types and lookups: `src/base/brep/sdk/vine/brep/Source.hpp`, `src/base/brep/src/Source.cpp`.
- Expansion and sidecar records: `src/base/brep/sdk/vine/brep/Tessellation.hpp`,
  `src/base/brep/src/Tessellation.cpp`.
- XCAF shared-definition reader: `src/loaders/brepio/src/BrepLoader.cpp`.
- Kit/edit/document/view consumption: `src/apps/brepstudio/kit/sdk/brepstudio/kit/Editing.hpp`,
  `src/apps/brepstudio/kit/src/Edit.cpp`, `src/apps/brepstudio/plugins/brepstudio/src/BrepDocument.hpp`,
  `BrepElements.hpp`, `BrepRenderView.hpp`, `BrepStructurePanel.hpp`.
- Tests: `tests/test_brep/BrepSourceTest.cpp` (`AssemblyResolvesStableDefinitionIdsAndSortsById`,
  `TessellateAssemblyExpandsSharedSubassemblyDefinitionsWithUniquePaths`),
  `tests/test_brepio/AssemblyLoadTest.cpp` (`StepAssemblyKeepsSharedSubassemblyDefinitionInsteadOfExpandingIt`),
  `tests/test_gui/BrepStudioTest.cpp` (`SharedSubassemblyOccurrencesKeepDistinctSelectionAndVisibilityPaths`).
- Prior source boundary: `ADR-2026-12-26-brep-source-is-a-separate-layer.md`.

## Correction (2026-12-26)

- The product element identity is the source-owned `brep::ElementAddress { owner: PlacedBody { occurrence, part, body },
  kind, element }`: the concept previously called `ElementOwner` is `PlacedBody`, and BrepStudio imports
  `brep::PlacedBody`/`ElementAddress` directly instead of carrying `BrepElementAddress`/`BrepBodyAddress` aliases. The
  stable-id and occurrence-path identity rule above is unchanged.
