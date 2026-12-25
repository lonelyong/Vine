# brep backlog

> Only items that are **not done and carry a trigger condition**; a finished item is deleted, and so is one that is
> decided against (the reason goes to an ADR).
> Current design: `../design/brep-operations.md`; large-model display/topology design is
> `../design/brep-display.md` (implemented).

## 1. Booleans and sewing

- **Trigger**: a concrete need appears (a robot link's difference, an assembly fuse, a capsule).
- **What**: `TKBO` / `TKBool`, switched on through `vn_link_opencascade(... BOOLEANS)`; not introduced before the need
  appears.

## 2. B-rep vertices in the tessellated model

- **Trigger**: a consumer needs B-rep vertices as model data (vertex display, vertex picking or snapping), not only
  faces and edges.
- **What**: `tessellateToModel()` emits face and edge chunk entries with a `brep::TopologyMap` covering all face and
  edge records. B-rep vertex records and point geometry are not part of `../design/brep-display.md`; a future consumer
  would extend the topology map and add a generic point/vertex record path rather than adding vertices to `Model`.

## 3. Large-model B-rep benchmark and chunk tuning

- **Trigger**: a fixed-machine benchmark run on a 200,000-face + 200,000-edge fixture, or the reported 7,000-face /
  200,000-triangle model needs measured thresholds.
- **What**: record draw items per frame, open time, memory, cold/warm pick latency (triangle and line picking) and
  hide/rebuild cost for the chunked model/topology-map path; tune the internal face-triangle and edge-segment chunk
  budgets from that measurement, and decide from the line-pick numbers whether a generic lazy line tree is needed.
  Structural scale work (chunk entries, topology map, lazy triangle BVH, line picking, element selection/highlight,
  pick-kind switching UI/chords and a headless 200,000-face/edge selection/highlight case) has landed per
  `../design/brep-display.md` 8/9.1-9.2.
