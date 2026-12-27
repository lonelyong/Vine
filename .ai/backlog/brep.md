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
  (`../design/brep-source.md` 2.4), but `tessellateToModel()`/`tessellateToAssembly()` emit only face and edge chunk
  entries with a `brep::TopologyMap` over those face/edge records. B-rep vertex display records and point geometry are
  not part of `../design/brep-display.md`; a future consumer would add a vertex/shell display path keyed by the
  existing source `ElementId` rather than adding vertices to `Model` or minting a second source identity.

## 3. Large-model B-rep benchmark and chunk tuning

- **Trigger**: a fixed-machine benchmark run on a 200,000-face + 200,000-edge fixture, or the reported 7,000-face /
  200,000-triangle model needs measured thresholds.
- **What**: record draw items per frame, open time, memory, cold/warm pick latency (triangle and line picking) and
  hide/rebuild cost for the chunked model/topology-map path; tune the internal face-triangle and edge-segment chunk
  budgets from that measurement, and decide from the line-pick numbers whether a generic lazy line tree is needed.
  Structural scale work (chunk entries, topology map, lazy triangle BVH, line picking, element selection/highlight,
  selection-domain switching UI/chords and a headless 200,000-face/edge selection/highlight case) has landed per
  `../design/brep-display.md` 8/9.1-9.2.
