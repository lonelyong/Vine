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

- **Trigger**: the next batch that may change the public `TopologyMap` contract/layout, or a measured projection where
  the per-body record copy becomes a visible cost.
- **What**: `TessellationCache` stores each body's projection as shared immutable data, so lookup/store move only a
  handle under the lock and copy no records; `tessellateToAssembly()` still copies and rebases each body's
  `ElementRecord` vectors once outside the lock when it materializes the projection's `TopologyMap`, because
  `ElementSpan::entry` stores absolute projection entry indices. On the 2026-12-29 fixed-machine benchmark
  (200,004 faces + 400,008 edges) this copy/rebase costs ~2.4 ms while the whole warm projection is ~3.4 ms
  (`../memory/graphics.md`). Removing it needs relative spans in `TopologyMap` (a public contract/layout change) or an
  immutable shared per-body projection exposed by `TopologyMap`; `retain()` still copies a prebuilt projection's
  records once when a document adopts it.
