# ADR-2026-12-27: Single-shape tessellation has no paired model value

- Status: accepted (landed: `brep::TessellatedModel` and both `brep::tessellateToModel()` overloads removed;
  `brep::tessellateToMesh()` and `brep::TopologyMap` stay)
- Date: 2026-12-27
- Related: `../design/brep-operations.md`, `../design/brep-source.md`, `../design/brep-display.md`,
  `../design/brepstudio.md`, `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`,
  `../decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md`,
  `../decisions/ADR-2026-12-27-brep-operations-observe-progress-on-a-worker.md`

## Background

`brep::TessellatedModel` (`{ model, topology_map }`) was introduced so the single-shape `tessellateToModel(BrepShape)`
entry could return a generic `models::Model` paired with its revision-local `TopologyMap`. Its only product consumer
was MeshStudio's old single-shape STEP/topology-map display path.

MeshStudio is now mesh-only (`ADR-2026-12-27-meshstudio-is-mesh-only.md`). BrepStudio opens through
`brepio::BrepLoader::loadAssembly()`, edits through the source `Assembly`/`Body` layer and displays
`tessellateToAssembly()`'s `TessellatedAssembly` with per-body `AssemblyTopology`/`TopologyMap` records. The only
remaining callers of `tessellateToModel()` / readers of `TessellatedModel` are its own tests and documentation
comments; no product constructs or consumes the pair.

`brep::tessellateToMesh()` remains useful as a direct `BrepShape` → `TriangleMesh` conversion (construction/bounds
tests and a caller that explicitly wants flat triangles), and `brep::TopologyMap` remains the per-body display sidecar
used by `AssemblyTopology` and BrepStudio. Neither needs `TessellatedModel`.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep `TessellatedModel` and `tessellateToModel()` as a convenience API | No API removal; a standalone caller can get chunks plus a map from one shape | No consumer; a second output path beside `tessellateToAssembly` with a different product model; invites a new product to bypass the source graph and its stable ids (`G8`, `G1`) |
| B. Keep `tessellateToModel()` returning `sptr<models::Model>` only | Smaller diff; keeps a single-shape structured model | Drops the topology map or separates it from the model, losing the revision pairing the map requires (`G4`, `G11`); callers could pair mismatched values |
| C. Remove `TessellatedModel` and `tessellateToModel()`; keep `tessellateToMesh()` and `TopologyMap`; migrate tests to `tessellateToAssembly()` | One structured B-rep projection (the assembly/source path); no dead pair type; direct flat triangulation stays; `TopologyMap` keeps its live per-body use | Removes a pre-release public `brep` API and changes the tests/docs that named it; a caller wanting structured single-shape display wraps a one-body assembly |
| D. Also remove `tessellateToMesh()` and `TopologyMap` | Fewer public symbols | `tessellateToMesh()` has real direct-mesh uses (construction round-trips, tests) and `TopologyMap` is required by BrepStudio's per-body projection; removing them would delete live capability (`G8`) |

## Decision

Choose **C**:

1. Delete `brep::TessellatedModel` and both `brep::tessellateToModel()` overloads from `Tessellation.hpp` and
   `Tessellation.cpp`. The single-shape `brep::tessellateShapeBody()` worker stays internal and is shared by
   `tessellateToAssembly()`.
2. Keep `brep::tessellateToMesh()` as the direct flat mesh conversion and `brep::TopologyMap` as the revision-local
   face/edge display sidecar (its live consumers are `AssemblyTopology`/`TessellatedAssembly` and BrepStudio's
   `BrepDisplayMap`).
3. Structured display projection has one entry: `brep::tessellateToAssembly(assembly, options, cache, progress)`
   returning a paired `TessellatedAssembly { model, AssemblyTopology }`. A caller holding one `BrepShape` gets the
   structured path by putting it in a `Body`/`Part`/`Assembly` source value, which is what the B-rep product model
   already uses; a caller wanting flat triangles uses `tessellateToMesh()`.
4. Migrate the tessellation tests and the `SceneBuild` chunk-placement test to a one-body assembly projection; remove
   the no-model overload fixtures that duplicated the assembly rejection tests. Update `brep-operations.md`,
   `brep-display.md`, `brep-source.md`, `brepstudio.md`, `base-progress.md`, `Geometry.hpp`, memory notes and README
   to describe the current entry points; the old `tessellateToModel` references in dated ADRs remain historical
   records.

## Consequences

- Good: one structured B-rep projection model and one pairing owner (`TessellatedAssembly` +
  `AssemblyTopology`/per-body `TopologyMap`); `TessellatedModel` no longer suggests a product-facing single-shape
  display path that no product uses. The dead API and its two overloads disappear (`G8`, `G1`).
- Good: `tessellateToMesh()` still serves direct mesh consumers without dragging in assembly structure, and
  `TopologyMap` retains a clear revision-local sidecar role.
- Cost: `brep`'s pre-release SDK surface loses `TessellatedModel`/`tessellateToModel`; any out-of-tree caller that
  used them must move to a one-body `Assembly` projection or `tessellateToMesh()`. The `brep` header docs and tests
  move with it; the framework plugin ABI is unchanged and no in-tree product needs a signature change.
- Trigger to revisit: a real consumer needs structured single-shape chunks/topology without a source `Assembly`; it
  should state that need in a new API design (probably a small projection helper over a `Body`/`Assembly`), not
  restore a second unpaired model type.

## Evidence

- Removed definitions and worker reuse: `src/base/brep/sdk/vine/brep/Tessellation.hpp`, `src/base/brep/src/Tessellation.cpp`
  (`tessellateShapeBody`, `tessellateToAssembly`, `tessellateToMesh`).
- Migrated tests: `tests/test_brep/TessellationTest.cpp` (one-body `projectOneBody` over `tessellateToAssembly`),
  `tests/test_graphics/SceneBuildTest.cpp` (`ABrepProjectionBecomesChunkedOrdinaryGeometryLeaves`).
- Live consumers kept: `src/apps/brepstudio/kit/src/Read.cpp`/`Edit.cpp` (`tessellateToAssembly`), `BrepElements.hpp`
  (per-body `TopologyMap`).
- Prior product removal: `.ai/decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md`.
