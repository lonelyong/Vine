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

## 3. Large-model B-rep benchmark and chunk tuning

- **Trigger**: a fixed-machine benchmark run on a 200,000-face + 200,000-edge fixture, or the reported 7,000-face /
  200,000-triangle model needs measured thresholds.
- **What**: record draw items per frame, open time, memory, cold/warm pick latency (triangle and line picking) and
  hide/rebuild cost for the chunked model/topology-map path; tune the internal face-triangle and edge-segment chunk
  budgets from that measurement, and decide from the line-pick numbers whether a generic lazy line tree is needed.
  Structural scale work has landed: chunk entries with spatial Morton packing, topology map, lazy triangle BVH,
  generic line picking with tolerance-aware hierarchical bounds rejection and local-space conformal walks,
  shared per-body display range tables derived lazily, node-entry placement lookup, owner-resolved bulk element
  visits, an address-driven highlight planner (`../design/brep-display.md` 2.4-2.8, 8, 9.1-9.2), retained scene
  placement leaves across revisions plus `TessellationCache::retain()` seeding the first edit from the opened
  projection, hardened in follow-up (`../research/graphics-2026-12-28-review-65-brepstudio-display-reconciliation.md`,
  `../research/graphics-2026-12-28-review-66-brepstudio-reconciliation-hardening.md`), structured into per-kind scene
  partitions and view/document/Tessellation helpers
  (`../research/graphics-2026-12-29-review-67-brepstudio-structure.md`), and the vk backend's indexed
  frame admissions plus shared packet-constant ring slices
  (`../research/graphics-2026-12-28-review-64-vk-backend-large-brep.md`), and the 2026-12-29 scaling wave
  landed once-per-face chunk sanitize/direct fill, reusable task scratch, linear topology membership validation,
  document-sized `TessellationCache` with stable-body replacement, shared derived bounds/lazy triangle and segment
  BVHs, and base-material highlight binding sharing (`../design/brep-display.md`, `../design/graphics-scene.md`).
  The fixed-fixture 200,000-face/edge benchmark and chunk-budget tuning remain open (chunk budgets were left at
  65,536).

## 4. Tessellation-cache record copies on cache hits

- **Trigger**: the fixed-machine large-assembly benchmark of item 3, or an edit/reload measurement on a multi-body
  assembly, shows the per-body record copies in `TessellationCache` or the cache lock as a visible cost.
- **What**: `TessellationCacheAccess::lookup()` and `store()` copy each body's `ElementRecord` vectors under the cache
  mutex, and `tessellateToAssembly()` copies them again when rebasing `ElementSpan::entry` to the projection's global
  entry index; `TessellationCache::retain()` similarly copies a prebuilt projection's per-body records once when a
  document opens or reloads (the newest valid records that fit `capacity()`; the data is moved into the cache, not
  copied twice). The copy is structural while a `brep::TopologyMap` stores absolute projection entry indices;
  removing it needs either relative spans (a public `TopologyMap` contract change) or an immutable shared per-body
  projection (a cache API change). The 2026-12-29 wave made the cache keyed by stable `BodyId`, replacing a
  superseded revision/options entry in place and sharing immutable mesh pointers on hits, while piecewise `ElementRecord`
  copies remain; the document now sizes the cache to its assembly body count (capped at 4096). The measured cost of
  those copies on the fixed-machine benchmark remains open
  (`../research/graphics-2026-12-28-review-63-brep-display-and-pick-path.md` §5,
  `../research/graphics-2026-12-28-review-65-brepstudio-display-reconciliation.md` §5,
  `../research/graphics-2026-12-28-review-66-brepstudio-reconciliation-hardening.md` §5).
