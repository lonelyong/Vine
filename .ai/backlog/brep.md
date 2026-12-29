# brep backlog

> Only items that are **not done and carry a trigger condition**; a finished item is deleted, and so is one that is
> decided against (the reason goes to an ADR).
> Current design: `../design/brep-operations.md`; large-model display/topology design is
> `../design/brep-display.md` (implemented).

## 1. Booleans and sewing

- **Trigger**: a concrete need appears (a robot link's difference, an assembly fuse, a capsule).
- **What**: General boolean/sewing operations (`TKBO` / `TKBool` APIs exposed through `brep`) remain absent until a
  consumer asks. Note `TKBO`/`TKBool` are already linked transitively by `TKFeat` for the planar
  `brep::offsetFace()` edit (`FACE_EDIT`), but no generic fuse/cut/sewing API is exposed until this trigger is met.

## 2. B-rep vertices in the tessellated model

- **Trigger**: a consumer needs B-rep vertices as model data (vertex display, vertex picking or snapping), not only
  faces and edges.
- **What**: source `brep::Topology` already indexes vertices, edges, faces and shells with stable `ElementId`s
  (`../design/brep-source.md` 2.4), but `tessellateToAssembly()` emits only face and edge chunk entries with
  per-body `brep::TopologyMap` records. B-rep vertex display records and point geometry are
  not part of `../design/brep-display.md`; a future consumer would add a vertex/shell display path keyed by the
  existing source `ElementId` rather than adding vertices to `Model` or minting a second source identity.

## 3. Relative spans for `TopologyMap` (per-projection record copy)

- **Trigger**: the next batch that may change the public `TopologyMap` contract/layout, or a measured multi-body
  projection where the per-body record copy at a nonzero entry base becomes a visible cost.
- **What**: `TessellationCache` stores each body's projection as a shared immutable entries vector plus local-index
  `TopologyMap`, so lookup/store move only a handle under the lock and copy no records. `tessellateToAssembly()`
  shares that immutable map directly when the body sits at model entry base zero (a single-body or first-body
  projection copies no element records; warm 200,004-face/400,008-edge projection is ~0.5 ms, validation ~0.5 ms);
  a body placed after another still copies and rebases both `ElementRecord` vectors once outside the lock (~2.4 ms
  for the 600k records before base-zero sharing), because `ElementSpan::entry` stores absolute projection entry
  indices. Removing that remaining copy needs relative spans in `TopologyMap` (a public contract/layout change) or an
  immutable shared per-body projection exposed by `TopologyMap`; `retain()` still copies a prebuilt projection's
  records once when a document adopts it (`../memory/graphics.md`).
