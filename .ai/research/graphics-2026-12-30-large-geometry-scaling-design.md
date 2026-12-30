# Large geometry scaling: compact snapshots, draw batches and batched vk execution

> **Dated**: 2026-12-30
> **Status**: implemented (S1–S4 landed 2026-12-30; normative facts live in the graphics design pages and `vk-backend.md` §2.35 / F16)
> **Scope**: scaling the graphics scene publication, draw-list derivation and `gfx_backend_vk` frame path to a
> scene with hundreds of thousands of geometries (the measured case is 500k). It covers content layout, incremental
> publication, derived draw batches and the Vulkan batch execution path; it excludes shading/material semantics,
> spatial indexes, GPU-driven culling/LOD, bindless descriptors and the async/threading protocol.
> **Sources**: `ScenePublisher.cpp` / `SceneSnapshot.cpp` / `DrawListBake.hpp` under `src/viz/graphics/src`,
> `FrameDriver.cpp` / `ContentPlanner.cpp` / `ContentDraw.cpp` / `FrameAdmissions.cpp` / `ResidencyClaims.cpp` /
> `ContentGeometry.cpp` under `src/plugins/gfx_backend_vk/src/internal`, `ShaderAbi.hpp` / `ContentAbi.hpp`,
> `DrawAbi.hpp`, and the design pages `graphics-scene.md`, `graphics-frame-pipeline.md`, `graphics-geometry.md`,
> `graphics-shader-params.md`, `graphics-threading.md` and `vk-backend.md`.
> **Backlog**: `../backlog/graphics.md`
> **Measurements**: baseline numbers in §1.1 were measured on an i9-12900K / 31 GiB machine with llvmpipe, a 16x16
> target, a 1x1 viewport and 500k geometry leaves sharing position/index buffers unless stated otherwise; the CPU
> costs and memory figures are tree properties, the submit/GPU figures include llvmpipe and validation is enabled
> only where noted. These numbers are the problem statement, not a contract.

## 1. Overview

### 1.1 Problem and Background

A 500k-geometry scene currently spends most of its frame outside the GPU:

| Layer | Measured cost at 500k geometries | Root |
|---|---|---|
| Scene first `publish()` | 3.88 s, RSS 461 MB -> 1.70 GB | `buildRows` 3.17 s: one `GeometryDescription`/primitive-table write and one `std::vector<ResolvedDraw>` heap allocation per leaf; `Row` is 984 B and the snapshot deep-copies rows |
| Scene unchanged `publish()` | 237 ms | `ScenePublisher::ensureRows()` unconditionally scans every row through `refreshBoxes()` and `refreshValues()` |
| `Scene::collectDrawItems()` memo hit | 244 ms | `snapshot()`/`ensureRows()` runs before the list memo is queried |
| Cold `selectSnapshot()` | 589 ms | walks 500k rows, materialises 500k `DrawItem` (336 B each, 168 MB), builds sort keys and sorts |
| One geometry revision edit | publish 3.88 s, RSS 2.59 GB | `RowOwn::Body` change answers `RebuildTable`, rebuilding the whole table and replacing every snapshot chunk |
| VK frame head | 0.48 s (one geometry) / 1.10 s (500k distinct geometries sharing buffers) | per-command `ContentPlanner::planCommand`; per-distinct-geometry `ResidencyClaims::admit` mutex + table lookups |
| VK recording (CPU) | 0.80 s / 0.83 s | per draw: `vkCmdBindDescriptorSets` (two sets), `vkCmdPushConstants` (256 B), buffer binds, one draw command, plus matrix packing |
| VK submit + GPU | ~9.2 s on llvmpipe | 500k separate draw calls; on a discrete GPU the 500k-draw submission is still a driver/GPU fixed cost |
| Distinct buffers per geometry | first frame ~24 s extrapolated from 5k | 1M streams/`VkBuffer`s, one `(Buffer, revision)` upload each |

The frame pipeline also re-derives `DrawItem` values that the backend immediately resolves back into plans: a
`DrawPlan` is 304 B, `DrawItem` is 336 B, and a row is 984 B. The data is copied and widened at every boundary
instead of being described once and carried compactly.

The four performance defects are structural, not micro-optimisations:

1. `SurfaceWindow` calls `SceneView::publishContent()` once per frame (`SurfaceWindow.cpp:982`), so the unchanged
   path must be O(1); today it is O(rows).
2. `RowOwn::Body` is a heap-heavy value graph (vectors, `sptr`s, descriptions) instead of an index into immutable
   content tables; every copy, snapshot and edit pays for it.
3. The derive layer produces one `DrawItem` per draw; the backend then produces one `DrawPlan` and one draw call per
   `DrawItem`, with a pack of 128 B push constants and two descriptor binds per draw.
4. A value edit (`Material` / `ShaderProgram` / buffer revision) moves a global generation even when the same rows
   and the same pipeline recipes are still valid, forcing a full re-walk.

### 1.2 Goals

- **Steady state is O(1)**: with no content or view change, `Scene::publish()` and a selection memo hit perform no
  row walk, no box/value scan and no snapshot copy.
- **Change work proportional to the change**: a non-structural node edit touches its row, its subtree fold and its
  ancestors; a plain geometry shape/body edit updates the affected row instead of rebuilding the table; a
  material/program value edit updates one content-table slot and does not copy row chunks or invalidate the
  view's selection data.
- **One compact snapshot representation**: rows hold values and table indices only; descriptions, bindings and
  resolved draw recipes live once per identity in immutable content tables; snapshot rows and content tables share
  by chunk.
- **A real batching boundary**: derivation produces a backend-neutral `DrawBatchList` (recipes + compact records),
  not only a vector of `DrawItem`; a 500k-geometry same-recipe scene becomes one (or a few) batches, not 500k draw
  commands.
- **A batch-capable VK path**: a batch recipe is planned once, per-draw varying data travels in a draw-record
  storage buffer, and a batch run binds pipeline/descriptor/vertex state once and issues one
  `vkCmdDrawIndexedIndirect` for all of its records.
- **Compatibility is a first-class rule**: existing `DrawItem`-based host packets, existing host shader programs,
  full-screen draws, instanced draws and the legacy per-draw recording path keep their exact behavior and picture;
  the new path is negotiated before expansion and has a legacy fallback.
- **Clear ownership and boundaries** (`G1`, `G2`, `G5`, `G14`): scene publication owns authored facts and immutable
  snapshots; derivation owns view-dependent batch values; the backend owns device plans, buffers and draw
  submission; no layer reads a live object below its own boundary.

### 1.3 Non-goals

- No GPU-driven culling, LOD, occlusion queries or compute-based indirect submission in this version; those are the
  next trigger-gated stage after the batch path is measured.
- No spatial index over scene rows in this version; selection still walks surviving rows, made compact and
  chunk-prunable, not replaced by a BVH/loose octree.
- No bindless descriptors or descriptor indexing, no per-record material/texture tables; a batch recipe still names
  one material slot and one shadow/packet binding set. A scene with many distinct materials per contiguous order
  segment gets many runs/batches, handled by the same run splitter rather than a second material path.
- No geometry auto-merge, vertex/index buffer copying or stream compaction in the backend; batching requires
  records to share stream bindings per run, and content uses shared `BufferSlice` arenas for scale.
- No change to the public `DrawItem` contract, `VinePushRange`, `VineDrawBlock` layout, `VineMaterialBlock`,
  `VineLightsBlock`, `VineShadowBlock`, instancing semantics, full-screen draws or the content residency rules.
- No change to the single-writer content-thread / immutable-publication threading protocol, and no attempt to make
  a 500k visible scene reach 16.7 ms with per-record CPU work that still scales with every visible geometry; the
  batch path removes the structural walls first and measures what remains.

### 1.4 One-paragraph Conclusion

Introduce three owned layers of change. The scene snapshot becomes a compact, chunk-shared row table plus
immutable content tables, updated by a small root-scoped change feed (one RAII observer subscription per Scene) and
value/buffer watches so unchanged publication is O(1) and an edit is proportional to the edited rows/slots. Derivation turns a selected view into a backend-neutral
`DrawBatchList` of recipe-keyed batches and compact per-draw records, with an explicit order rule that keeps
transparent and order-sensitive draws exact. The VK backend resolves one plan per batch recipe, splits it into
runs by resolved stream/descriptor state, writes per-draw `VineDrawBlock`s and indirect commands into a staged
frame buffer, and records one indirect draw per run using a new opt-in batch content ABI (`VineBatchView` push
constants + draw-record storage buffer). The existing `DrawItem` path remains the compatibility and host-program
path, selected before expansion when the backend does not advertise batch support.

## 2. Design Points

### 2.1 Three owners, one direction

- **What it is**:
  - `ScenePublisher` owns the mutable authoring read, row bake and immutable `SceneSnapshot` (compact rows +
    immutable content tables).
  - Derivation (`selectSnapshot` / `SnapshotSource`) owns view-dependent values: `DrawBatchList` with recipes,
    records and batches.
  - `gfx_backend_vk` owns Vulkan plans, runs, record storage, pipelines, descriptors and draw submission.
- **Why**: `G1` / `G2` / `G5`. Each question has one owner: "what is the authored content" (scene), "what would
  this view draw" (derive), "how is that submitted" (backend). The backend reads no live scene, node, material or
  geometry object; it reads immutable values. The derive layer contains no Vulkan type and no backend policy.
- **Boundary**: the SDK seam carries values (`SceneSnapshotRef`, `DrawPacket` with `DrawBatchList` or legacy
  `commands`); a backend may not call back into a scene, a node or a material to resolve a batch.

### 2.2 Rows are compact values, content lives in identity tables

- **What it is**:
  - A snapshot row keeps only fixed-size POD-ish facts: identity/links, fold inputs and resolved fold values
    (`Mat4d` world/parent, boxes, opacity/layers/order, state, flags), serials and small indices into content
    tables. It holds no `sptr`, no `std::vector` and no per-row heap allocation.
  - Immutable **`SceneContent` tables**, owned by the snapshot, hold each unique content description once:
    `GeometrySlot` (live geometry lease and immutable `GeometryDescription`), `MaterialSlot` (identity/binding plus
    current `MaterialDescription`), `ProgramSlot` (identity plus current `ShaderProgramDescription`), and
    `DrawBindingSlot` entries for per-primitive resolved material/program/instance facts. A row's drawable body is
    a small range into the draw-binding table.
  - Rows and content tables are chunked with the same chunk-sharing mechanism; a new snapshot shares unchanged
    chunks and copies only the chunks it changed (content table updates are copy-on-write).
- **Why**: `G14` / `G10` / `G1` / `G12`. The current `Row` mixes authored identity, fold state, descriptions and a
  per-row `std::vector<ResolvedDraw>` (984 B plus per-row allocations), and the snapshot copies all of it. In a
  500k scene the same handful of materials/programs appear in every row; keeping descriptions once in identity
  tables removes duplicated `sptr` copies, removes per-row allocation and makes a snapshot chunk copy a compact
  value copy.
- **Boundary**: a row may name a content slot index but never own or mutate the slot's object. A published snapshot
  owns the content table it references; a live `Geometry` / `Material` / `ShaderProgram` is never read through a
  published row on the engine side. Descriptions remain immutable per revision as today.

### 2.3 Publication is driven by change clocks, not by rescanning

- **What it is**:
  - **Node edits** run `Node::announceContentChange()` after the mutation has landed and climb ancestors. The tree
    root is the subject and owns a small observer list; **`SceneChangeFeed`** is the one receiver per Scene and
    owns an RAII `NodeSubscription` (one per Scene, so scenes sharing a root observe independently). The callback
    only records the changed `NodeId` into the feed's inbox - it reads no graph state and runs no policy. There is no
    process-wide observer registry, no raw sink list to leak, and no callback from a destructor: the subscription
    detaches in its destructor while the feed still holds the root share. `ScenePublisher` pulls the inbox when it
    brings its rows up to date, maps each id to its row and refreshes that row/subtree and ancestors; a structural
    or hidden-node change falls back to rebuilding the affected table; a non-structural edit never rebuilds the
    whole table.
  - **Value edits** that do not pass through a node setter (`Buffer::Edit`/`setRevision`, `Material`/
    `ShaderProgram` revisions) are owned by the same `SceneChangeFeed`: it watches the graphics material/program
    value clock and the unique position/instance buffers its rows read (by weak handle and revision). The feed
    answers only which source moved; the publisher refreshes only the content slots or leaf boxes that source can
    affect. When node inbox, value clock and watched revisions are all unchanged, `ensureRows()` returns immediately.
- **Why**: `G10` / `G11` / `G4`. `SurfaceWindow` publishes every frame, so an unchanged publish must cost no row
  scan. Today `refreshBoxes()` and `refreshValues()` loop over all rows every call because a byte/value edit has no
  node epoch; two coarse clocks plus a watched dependency table make the unchanged check constant and the changed
  path proportional to touched content without introducing a callback per content object or a global registry.
- **Boundary**: the clocks only say "something in this module moved"; the scene still owns the dependency mapping
  and decides what is stale. A clock is not a validity stamp for a row and does not replace `Buffer::revision` /
  `Material::revision` / `Geometry::revision`; exact revisions remain the correctness keys. A shared buffer edit
  may legitimately mark every dependent row (500k rows if every leaf reads one arena buffer); that is an
  O(affected rows) edit, not an O(N) steady-frame tax.

### 2.4 Two snapshot revisions: selection data and content values

- **What it is**:
  - A snapshot exposes **`selection_revision`** (moves when row structure, fold values, visibility/layers/order or
    geometry shape references move) and **`content_revision`** (moves when a content-table value such as a
    material/program description changes without changing rows).
  - `SnapshotSource` memoises the view-dependent **selection data** (rows -> compact records -> batches) under
    `(view, snapshot revision pair where content only is excluded from selection)`. A value-only publication
    reuses the selection data and binds the new immutable `SceneContent` table; a structural/fold/shape
    publication re-selects.
  - `Scene::collectDrawItems()` keeps its exact public answer for content-thread queries, but its memo path checks
    the selection revision and skips `ensureRows()` when no clock moved; the full-row query remains available for
    callers that ask for `DrawItem`s.
- **Why**: `G1` / `G10` / `G4`. Material/program value edits are common in editing and must not force a 500k-row
  walk, a 500k-record rebuild or an entire sort. Separating "what is drawn where" from "which values a slot
  currently carries" gives publication chunk sharing and selection reuse their own invalidation keys instead of one
  coarse snapshot id.
- **Boundary**: value-only reuse is valid only if selection/batch recipes reference content slots by stable
  identity (not copied description values); recipes name material/program/geometry slots and authored facts, while
  the backend resolves actual descriptions/variants from the snapshot's content table at frame head. A geometry
  shape revision that changes channel layout/bounds/primitive set moves `selection_revision`; a shape revision
  that only changes material values does not.

### 2.5 A batch separates the recipe from the record

- **What it is**:
  - **`DrawBatchRecipe`** is the uniform, pipeline-relevant part of a draw: program slot/reference, material
    slot/reference, authored render state, topology, instanced/transparent flags and vertex-layout recipe. It is a
    value with equality/hash; any two records in one batch have equal recipes.
  - **`DrawBatchRecord`** is the compact per-placement part: geometry slot, primitive ordinal, model matrix,
    opacity and reversal flag (plus the content slot needed for instance arguments). It contains no material or
    program description copies and is sized as a value (target at most ~160 B, against `DrawItem`'s 336 B).
  - **`DrawBatch`** is a recipe plus an ordered borrowed view (`std::span`) over a contiguous record range in an
    immutable `DrawBatchList`; **`DrawBatchList`** owns the content-table reference, record storage and batch
    storage.
- **Why**: `G1` / `G4` / `G12` / `G10`. Today both `DrawItem` and the backend's `DrawPlan` repeat the same
  program/material/state facts per draw and widen them at each boundary. A recipe says once what every record in a
  batch shares; a record says only what varies. The batch is a pure derivation of immutable values, not an
  authoring object and not a backend plan.
- **Boundary**: recipes hold no Vulkan handles and no target compatibility (that is a pass/target fact resolved by
  the backend's pipeline key). Derivation must be able to build a batch list from a snapshot without knowing a
  device. A host-built `DrawPacket` with no `DrawBatchList` is not converted by the backend; the old path records
  it.

### 2.6 Batching has an explicit order contract

- **What it is**:
  - The existing `SortKey` total order remains the authority for records that are order-sensitive (transparent
    draws, blended states, any state where the resolved state does not prove order independence, and draws in
    different `(draw_order, layer)` segments). Those records are emitted in exact order and only **consecutive
    compatible records** are grouped into a batch/run.
  - Within one `(draw_order, layer, opaque)` segment, a record whose resolved state proves order-independence
    (opaque, no blend, depth test+write with the strict depth compare) may be grouped by recipe independent of
    depth order; records in one recipe keep their original tie order. `draw_order` and `layer` remain hard
    boundaries: batching never crosses them.
  - The order predicate is one SDK-side fact/resolver beside `resolveRenderState` (not a backend guess); the
    derive layer records the resulting batch order in `DrawBatchList`.
- **Why**: `G4` / `G12`. Grouping by material/pipeline is what turns 500k draws into a few batches, but reordering
  blended or draw-ordered draws changes pixels. Opaque depth-tested draws are the established order-independent
  class; equal-depth cross-recipe ties are not ordered by the current contract either and remain undefined unless
  content uses `drawOrder`/separate passes.
- **Boundary**: the backend never reorders records inside a batch and never merges batches across an order
  boundary; `vkCmdDrawIndexedIndirect` preserves command order, so runs emitted in batch order reproduce the
  derived order.

### 2.7 Backend plans recipes once and records runs

- **What it is**:
  - `FrameHead` gains compact **`BatchPlan`** and **`RecordPlan`** storage. A batch recipe is resolved once:
    program/variant compile memo, target-compatibility pipeline key, resolved state, material entry and texture
    slots/shadow pair. A record resolves its geometry entry and geometry-stream plan; records referencing the same
    geometry share one entry/plan.
  - The record list is split into **`BatchRun`**s wherever a run would change a bound thing: pipeline, descriptor
    set (material/packet shadow pair), vertex layout/buffer bindings or index buffer. A single-recipe, shared-arena
    batch has one run and one indirect draw; distinct vertex/index buffers split into runs rather than forcing a
    per-record bind.
  - Recording writes one `VineDrawBlock` per record and one `VkDrawIndexedIndirectCommand` per record into a
    frame-owned staged data area, then binds pipeline/descriptor/vertex state per run and issues one indirect call
    per run. Camera/view push constants are written once per packet (or per differing push layout), not per record.
  - `RecordingNumbers` gains batch witnesses (`batches`, `runs`, `indirect_draws`, `batch_records`, `fallback_draws`)
    so "one indirect call for 500k same-recipe records" is a testable claim, not a comment.
- **Why**: `G10` / `G11` / `G3` / `G6`. The existing recorder spends three driver calls and two descriptor binds
  per draw; planning each command repeats lookups whose answer is uniform per recipe; and a `DrawPlan` carries
  304 B per draw. Planning once per recipe and binding once per run removes per-draw state traffic while keeping
  the recording path `O(records + runs)` with a small constant.
- **Boundary**: a run's key contains every fact that is bound by command recorder state; if a fact is not in the
  key it may not vary inside the run. The derive layer never knows about runs; run splitting is entirely a backend
  concern over resolved geometry/stream bindings. Legacy `DrawItem`s and full-screen draws retain their existing
  recording path (`ContentDraw::record` / `recordFullscreen`) unchanged.

### 2.8 Batch content ABI: view push constants + draw-record storage buffer

- **What it is**:
  - Add an opt-in **batch content ABI** alongside the existing per-draw ABI:
    - Set 1 binding 0 is a storage buffer of `VineDrawBlock` records (`VineDrawRecords`, std430 array). A shader
      reads its draw block at `records[gl_InstanceIndex]`; batch records are issued with `instanceCount = 1` and
      `firstInstance = record index` (or one record per indirect command), so no per-draw push constant or
      dynamic offset is needed.
    - Push constants shrink conceptually to packet view facts: `VineBatchView` (128 B, same push budget) carries
      the folded `projection * view` (`clip_from_world`) and `view` matrices. The built-in vertex stages compute
      `clip_from_world * (model * position)` (two matrix-vector multiplies, same count as today) and use the
      record's `normal`; host batch programs can reconstruct `view * model` from `view` and the record's `model`.
    - `VineDrawBlock`'s 128 B shape, `packDrawBlock` and the normal-matrix rule (`ADR-2026-12-21`) stay unchanged;
      only the **delivery** of the block changes. Material, lights and shadow blocks stay in set 0 with the
      existing dynamic-offset bindings, bound once per run.
  - A program enters the batch ABI only when its SPIR-V declares the batch draw-record binding (one reflection
    fact; the backend already parses stage interfaces). Built-in engine programs migrate to the new declarations;
    existing host programs keep the legacy `VinePushRange` + `VineDrawBlock` contract and stay on the legacy
    recording path. Host opt-in to the batch declarations is documented as an additive capability, not a
    requirement for this stage.
- **Why**: `G1` / `G4` / `G14` / `G6`. `vkCmdPushConstants` is command-buffer state, so it cannot vary inside one
  indirect/multi-draw call; a storage buffer indexed by `gl_InstanceIndex` is the smallest standard way to give
  each indirect record its own `VineDrawBlock`. Keeping the block bytes and packing rule unchanged preserves the
  normal-matrix decision and all shader-parameter tests; keeping the legacy ABI preserves every existing host
  program. The cost is a second pipeline layout/descriptor type (set 1), stated rather than hidden behind a flag.
- **Boundary**: `ContentAbi.hpp` remains the one C++ home for binding numbers and `ShaderAbi.hpp` the one home for
  the block/push shapes; GLSL `vine_params.glsl` declares the batch block once and `check_vk_bindings.py` /
  `check_vk_layout_literals.py` extend to it. No second shader parameter ABI is invented in the backend.

### 2.9 Capability gate and legacy fallback

- **What it is**:
  - Device bring-up queries and enables the indirect-fix features the batch path needs
    (`multiDrawIndirect`, `drawIndirectFirstInstance`, and the storage-buffer range limit), and `Capabilities`
    advertises one additive fact that batched draws are available for this device.
  - The engine decides **before expansion** whether a pass collects batches or legacy `DrawItem`s, so a
    `DrawPacket` carries exactly one of `batches` / `commands` (no doubled 500k draw list for fallback).
  - On a device without the capability, `SnapshotSource` falls back to `collectDrawItems` and the backend records
    the legacy path exactly as today; host-built packets and instanced draws always use the legacy path in this
    version.
- **Why**: `G4` / `G9` / `G6`. The batch ABI is an optional execution capability, not a correctness dependency; a
  fallback that still works on every device and keeps the exact legacy picture is required for a backend that
  already serves a broad device floor. Negotiating before expansion avoids paying the expanded `DrawItem` memory
  (168 MB at 500k) simply to throw the batch path away.
- **Boundary**: capability absence is not an error and emits no new refusal code; it is a recorded fallback
  (witness counter). A packet carrying batches handed to a backend without the capability is refused/falls back
  according to the seam contract, never silently dropped.

### 2.10 Residency admission is a batch read, geometry tables are dense

- **What it is**:
  - A batch frame head gathers the unique geometry identities of its records once, asks `FrameAdmissions` once per
    identity (already open-addressed), and performs one `ResidencyClaims` batch admit under the table's one lock
    for the missing keys (`Use` / `Build` / `Copy` answers unchanged); a `Build` still publishes its claims only
    at the frame completion evidence.
  - `ContentGeometry`'s identity table becomes a dense/open-addressed index like `FrameAdmissions` rather than
    `unordered_map<ContentRef, shared_ptr<GeometryEntry>>`; geometry entries and their stream bindings are
    referenced by frame-local dense indices from `RecordPlan`s. `ContentPlanner` keeps one program/pipeline/material
    memo per recipe, not per record.
  - Geometry stream bindings keep the existing `StreamCache` key `(Buffer, revision)` and shared arena slices;
    batching never creates a per-geometry `VkBuffer` or copies bytes.
- **Why**: `G10` / `G11` / `G4`. The measured 0.48 s head for one repeated geometry is per-command plan overhead;
  the 1.10 s head for 500k distinct shared-buffer geometries adds one mutex take and two `unordered_map` probes per
  identity. One batch lock read and a dense table remove the lock and pointer-chase cost while preserving the
  single-publisher residency protocol.
- **Boundary**: the batch admission is not a second residency policy; it is the same `Use`/`Build`/`Copy`
  decisions, claim token and publish/withdraw rule. A temporary `Copy` remains frame-owned; a released geometry
  mid-frame is still held by the frame's borrow list. Distinct geometries still cost O(N) admission in one frame;
  the design removes the per-geometry lock/table overhead, not the need to name each distinct geometry.

### 2.11 Batch data is staged, frame-owned and reused

- **What it is**:
  - `FrameScratch` owns a per-driver **`FrameBatchData`**: a host-writable staging range for draw blocks and
    indirect commands, and a device-local storage/indirect buffer (allocated from `MemoryAllocator`, capacity retained
    across frames, grown only when the frame demand grows). At frame head the packed data is copied once with
    `vkCmdCopyBuffer` into the device buffer and a barrier makes it visible to subsequent draws; the existing
    `BarrierTally` records the copy barrier rows.
  - Because the vk frame path submits and waits for completion in `executeFrame`, the staging data is valid until
    the submit completes; a future asynchronous frame path must put the staging range in the same per-frame ring
    it already needs for uniforms (stated as a compatibility rule).
  - The data/indirect buffer is rebound once per frame/batch descriptor set (not per record); its size is reported
    by the memory/recording witnesses.
- **Why**: `G10` / `G14` / `G3` / `G11`. A 128 B record × 500k plus indirect commands is ~74 MB per frame; writing
  it into a host-visible buffer read by a discrete GPU would put had-hoc traffic on PCIe and hide the cost in the
  upload path. A frame-owned staging copy is one explicit transfer, keeps device-local read performance, and its
  lifetime is the frame transaction rather than a global buffer allocator.
- **Boundary**: the batch data buffer is frame scratch, not content residency; it is never keyed by content and never
  shared with another driver. `prepareFrame` may plan/pack no frame draw data into a submitted frame; it only
  performs head resolution (and existing transfer uploads), so a warm-up does not copy draw data.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Compact rows and immutable content tables | Rows hold values/indices only; descriptions and per-primitive bindings live once in snapshot-owned `SceneContent` tables; no per-row heap | proposed |
| F2 | Change-driven publication | Root observer subscription owned by `SceneChangeFeed` + value clock + watched buffers; unchanged publish O(1), edits touch changed rows/slots | proposed |
| F3 | Chunk-shared snapshot with split revisions | Row/content chunks share across snapshots; selection revision and content revision invalidate different memos; value edits do not copy rows | proposed |
| F4 | `DrawBatchList` derivation | Selection emits recipes, compact records and order-safe batches; exact order rules; batch memo reuse | proposed |
| F5 | Draw packet seam and legacy coexistence | Additive batch payload/source method and capability negotiation; legacy `commands` and host programs untouched; fallback before expansion | proposed |
| F6 | Batch content ABI | Opt-in `VineBatchView` push constants + `VineDrawRecords` storage buffer indexed by `gl_InstanceIndex`; legacy ABI unchanged | proposed |
| F7 | VK batch planning and indirect recording | Batch/record/run plans, one recipe resolution, per-run binds, staged records/indirect buffer, one indirect call per run, counters | proposed |
| F8 | Batch residency admission and dense geometry table | One lock batch admit for unique refs, dense geometry/entry indices, retained stream cache keys, unchanged residency proof | proposed |

#### 3.1.1 F1 Compact rows and immutable content tables

- **Behaviour**: `Row` becomes a compact value with `RowOwn::Body` represented by indices/ranges into immutable
  content tables; `GeometrySlot`, `MaterialSlot`, `ProgramSlot`, `DrawBindingSlot` hold descriptions and resolved
  primitive bindings once per identity; snapshot chunks copy row values without per-row heap allocation. Legacy
  `DrawItem` construction reads the same content tables, so the public command value remains available without
  duplicating description ownership in rows.
- **Constraints** (C1, C2): a published row never reads or holds a live object through a borrowed pointer; content
  table entries are immutable once a snapshot publishes them; a row cannot mutate a content table.
- **Requirements** (R2): no per-row `vector`/heap allocation in bake or snapshot; target row size at most 400 B
  from the measured 984 B, and descriptions stored once per identity.
- **Acceptance** (T1, T2): a 500k scene publication has zero per-row `new`/`delete` allocations (allocation
  witness) and the row-size static check holds; content table sharing/revision tests prove old snapshots keep old
  values.
- **Caveats** (P1): a live `Geometry` can be edited after a snapshot publishes; only its immutable description
  captured in the content table may be read by engine-side consumers.

#### 3.1.2 F2 Change-driven publication

- **Behaviour**: each `ScenePublisher` owns one `SceneChangeFeed`. The feed holds the root share and one RAII
  `NodeSubscription`, receives a changed `NodeId` after every node mutation, watches the material/program value
  clock and the unique position/instance buffers of its geometry slots. `ScenePublisher` pulls the inbox and watches
  at ensureRows, refreshes non-structural rows/subtrees in place, and rebuilds the row set on root replacement,
  opacity/structural shape change or while hidden. Value edits update content slots/descriptions; buffer revision
  moves refresh only leaf bounds. When nothing moved, `ensureRows()` returns after an O(1) inbox/clock/watch check
  with zero row visits.
- **Constraints** (C3, C4, N1): single content-thread writer; observer callbacks run after mutation and only record
  an id; receiver owns the subscription (RAII) and feed owns the root share; failure to map a reported node to a row
  triggers a rebuild; clocks/watch shadows never replace exact content revisions as correctness keys.
- **Requirements** (R1, R3): unchanged `publish()` and memo-hit collection visit zero rows; one geometry revision
  edit touches only that row/subtree (not the whole table); one material/program value edit touches only its slot
  and dependent rows; shared buffer edit marks its dependent rows.
- **Acceptance** (T3, T4, T5): counters for `rowsVisited`/`slotsCopied`/`chunksCopied` and allocation counts pin
  steady and edit paths; shared-root multi-scene feed test (independent subscriptions, detach on scene/root teardown,
  hidden rows trigger a rebuild); a single geometry revision at 500k has publish time proportional to the changed
  row plus ancestors, not O(N) rows.
- **Caveats** (P2): a root shared by two scenes must deliver changes to every attached publisher and detach one
  without invalidating the other; an edit arriving during a publish (out of contract on the content thread) must not
  be partially applied.

#### 3.1.3 F3 Chunk-shared snapshot with split revisions

- **Behaviour**: `SceneSnapshot` owns chunked row storage and chunked immutable content tables; a new publication
  shares unchanged chunks copy-on-write. `selection_revision` moves on row structure/fold/geometry shape changes;
  `content_revision` moves on content-table value changes. A value-only publication updates content chunks and
  keeps row chunks; selection data (view memo) is reused when only `content_revision` moved, binding the new content
  table.
- **Constraints** (C1, C4, N1): both revision halves are monotonic per publication; a batch list and a snapshot
  never share a mutable table; old snapshots remain valid while frames/holders pin them.
- **Requirements** (R1, R2, R4): value-only edit copies only affected content chunks and no row chunks; material
  edit reuses selection data for the same view; unchanged publish returns the same snapshot handle with no
  allocation.
- **Acceptance** (T5, T6): chunk-sharing/chunk-copy counters for material vs geometry body vs transform edits; a
  material value edit changes pixel output in the next frame without re-selecting 500k rows; stale snapshot pixels
  keep the old material value while a newer publication draws the new one.
- **Caveats** (P3): content slot indices must remain stable across value updates (or selection data carries slot
  identities that the new table still resolves); deleting/compacting slots can only happen on a publication that
  moves `selection_revision` and invalidates selection data.

#### 3.1.4 F4 `DrawBatchList` derivation

- **Behaviour**: `selectSnapshot` on the batch path produces a `DrawBatchList` with a shared immutable content-table
  reference, compact `DrawBatchRecord`s, `DrawBatchRecipe`s and ordered batches. Selection fills records and sort keys
  without constructing `DrawItem`s; it applies the order rule of §2.6 and groups order-independent opaque records by
  recipe within `(draw_order, layer)` segments, while transparent/order-sensitive records form consecutive compatible
  runs. Batch list storage is retained/reused when possible; the memo key is `(view, selection_revision)`.
- **Constraints** (C5, C6, C9): every pipeline/descriptor/state/vertex-layout fact that can differ must be in the
  recipe; records contain all per-placement facts; derive contains no Vulkan type; ordering rule is one SDK resolver
  shared with state resolution.
- **Requirements** (R4): batch path emits no `DrawItem` vector; a 500k same-recipe scene yields one batch; records
  are compact values; camera reset cache reuse works; material-only edits reuse selection data.
- **Acceptance** (T7, T8, T9): deterministic batch/record counts and recipe keys for repeated geometry, mixed
  materials, transparent interleaving and `drawOrder`/layer boundaries; batch-path pixels equal legacy for opaque,
  transparent, textured, shadowed and instanced content; order predicate unit tests.
- **Caveats** (P4): equal-depth opaque overlap across different recipes can change winner when opaque recipe grouping
  reorders them; this is the same ambiguous class `drawOrder` exists to resolve, and is pinned by a documented test.
  An `order_independent` state with depth write disabled or blend enabled must stay ordered; the predicate owns
  that decision.

#### 3.1.5 F5 Draw packet seam and legacy coexistence

- **Behaviour**: add an additive `DrawBatchList` payload to `DrawPacket` and a `DrawListSource::collectDrawBatches`
  path; `expandPass` asks the selected source for batches or legacy commands depending on the backend's advertised
  batch capability. A `DrawPacket` carries exactly one payload. Backend without batch support records legacy
  commands after expansion; host-built packets, `DrawItem` callers, full-screen packets and instanced `DrawItem`
  records keep using the existing path. `RenderPass::execute` (single-pass host path) uses the same negotiation.
- **Constraints** (C7, C10): `DrawItem` fields and behavior unchanged; legacy path byte/picture unchanged; no
  double expansion; capability read before frame build; plugin/backend ABI major bump recorded in the ABI baseline.
- **Requirements** (R6, R7): all existing tests green with legacy path; a backend reporting no batch capability
  never receives a batch-only packet; host programs compiled before the change still render identically; multi-pass
  sharing one snapshot/view collects batches once per source memo.
- **Acceptance** (T10, T11): legacy test suites and pixel oracles; mixed device-fallback test (fake capability off
  -> legacy counts); engine/expand test that a packet never carries both `commands` and `batches`; ABI gate updated.
- **Caveats** (P5): batching is only selected when the capability is known at expansion; if a packet with batches
  reaches an unsupported backend, the seam answers a refusal/diagnostic rather than silently skipping the pass.
  Capability state must be part of the session's device snapshot, not a per-frame mutable field.

#### 3.1.6 F6 Batch content ABI

- **Behaviour**: `ShaderAbi.hpp` defines `VineBatchView` (128 B: folded `clip_from_world`, `view`, column-major) and
  the batch draw-record declaration contract; `vine_params.glsl` declares the set 1 binding 0 `VineDrawBlock[]`
  storage buffer once; `ContentAbi.hpp` states its binding number and layout/range static checks. Built-in content
  programs use the batch declarations; the backend reflects the declared binding to choose the batch pipeline layout
  and vertex stage; a program without it keeps legacy set 1 UBO + push range. Material/lights/shadow set 0 bindings
  and dynamic offsets are unchanged. `drawIndirectFirstInstance`/`multiDrawIndirect` capability is queried at device
  bring-up.
- **Constraints** (C8, C9): one C++/GLSL owner for shapes/bindings; no change to `VineDrawBlock` bytes,
  `packDrawBlock`, normal-matrix rule, material/light/shadow blocks or full-screen ABI; storage-buffer range under the
  device's `maxStorageBufferRange` and layout checked by static gates.
- **Requirements** (R5, R8): built-in batch draws produce the same pixels (including non-uniform normal transform,
  textured/material slots, shadow and depth-only paths) as legacy; batch shader reads the correct record for each
  indirect record; a device lacking the required features falls back without validation errors.
- **Acceptance** (T12, T13, T14): pixel equivalence matrix across built-in programs and state variants; non-uniform
  normal test still passes; GLSL/C++ layout/binding gate and validation layer clean; synthetic device without
  `drawIndirectFirstInstance`/`multiDrawIndirect` uses legacy path.
- **Caveats** (P6): storage buffer `std430` layout of `VineDrawBlock` must be static_asserted against the SDK struct
  (128 B, 16-byte alignment); an incorrect `firstInstance`/`gl_InstanceIndex` mapping reads another record's block;
  batch shaders must not be mixed with legacy pipeline layout without selecting the matching layout.

#### 3.1.7 F7 VK batch planning and indirect recording

- **Behaviour**: `FrameHead` resolves each batch recipe once and builds `BatchPlan` / compact `RecordPlan`s;
  records split into `BatchRun`s by `(pipeline, descriptor/shadow pair, vertex buffer bindings/offsets, index
  buffer)`. `FrameScratch` owns `FrameBatchData` (host staging + device-local storage/indirect buffer with retained
  capacity). At frame head the packed records/commands are copied to device memory once with a copy barrier; during
  recording each run binds pipeline, descriptor sets, vertex/index buffers (honoring state shadows) and issues one
  `vkCmdDrawIndexedIndirect`; packet view constants are pushed once per packet/batch. Recording numbers report
  batches, runs, indirect draws, records, fallback draws and batch-buffer bytes.
- **Constraints** (C5, C11, N3, N4): run key contains every bound fact; no per-record pipeline/descriptor/push/bind
  commands on the batch path; copy/barrier happens before the first draw reading the data; buffer lifetime is the
  frame; `prepareFrame` never submits frame draw data; `FrameRun` settlement and failure rewind paths still hold for
  batch frames.
- **Requirements** (R5, R9): 500k same-recipe records in one pass produce one run and one indirect call (within target
  state/binding splits); multi-geometry shared-arena records render each geometry's indices/model correctly; legacy
  path counters unchanged; record buffer copy/barrier is validation-clean and size-bounded by frame demand.
- **Acceptance** (T15, T16, T17): `RecordingNumbers` assertions for one indirect run, per-record geometry/index
  correctness (each triangle at its own placement/colour), mixed-material run splitting, buffer reuse across
  frames, validation/ASan runs and a 500k benchmark target; failure/abandon test proves staged data never survives
  a refused frame.
- **Caveats** (P7): indirect commands share the bound vertex/index buffers; emitting records with different
  geometry plans in one run silently draws the wrong streams. `maxStorageBufferRange`/feature limits must be queried
  before claiming batch support; staging data must not be overwritten while a frame is in flight (the synchronous
  vk frame waits today, future async needs a ring).

#### 3.1.8 F8 Batch residency admission and dense geometry table

- **Behaviour**: `FrameAdmissions` gathers unique geometry refs from a batch and asks `ResidencyClaims` in one batch
  call under one lock for keys not already `Use`-memoized; `ContentGeometry` keeps geometry entries in a dense
  open-addressed table (same pattern as `FrameAdmissions`) with a vector of entries and per-frame dense binding
  indices; `ContentPlanner` resolves program/pipeline/material recipes once and records compact references in
  `RecordPlan`s. `ResidencyClaims` returns the same `Use`/`Build`/`Copy` decisions and claim tickets; claims still
  publish at completion evidence and withdraw on every failure path.
- **Constraints** (C11, N2): single-publisher claim protocol unchanged; batch admission is one table lock acquisition,
  not a per-geometry lock; a batch whose geometry build fails carries the first refusal sentence and skips that
  record/batch consistently with the existing refusal rule; temporary copies remain frame-owned.
- **Requirements** (R8): 500k distinct geometry refs (one shared buffer) pay one admission lock per batch/head and one
  `ContentGeometry` lookup per ref; no `unordered_map<shared_ptr>` pointer chase per record; claims publish/withdraw
  exactly as legacy tests require; distinct-buffer geometries still work from shared `BufferSlice` streams without
  per-geometry `VkBuffer` creation by the batch path.
- **Acceptance** (T18, T19): admission lock/probe counters for many distinct geometries; multi-driver concurrent
  `Build`/`Copy` and release-mid-frame tests for batch path; refused geometry memo/refusal tests extended to batch
  records; 500k shared-buffer head benchmark shows the lock/table drop.
- **Caveats** (P8): flattening the geometry table must preserve entry lifetime and borrow semantics while frames
  record; releasing or replacing entries while a batch plan names them requires the same shared ownership/borrow
  protection as the existing geometry entries today.

## 4. Public Interface

> Proposed interface names below; none of these declarations exist in the tree yet. Each stage updates the headers
> and ABI baseline when implemented. Full signatures and contracts live in the new headers, not in this page.

### 4.1 Proposed SDK values and seams

`DrawBatch.hpp` (new SDK header; all values immutable once published):

| Interface | Contract | Notes |
|---|---|---|
| `DrawBatchRecipe` | Uniform pipeline-relevant facts of a batch: program slot/ref, material slot/ref, authored state, topology, layout key, instanced/transparent flags; value equality/hash | No Vulkan handles, no target compatibility |
| `DrawBatchRecord` | Per-placement facts: geometry/content slot, primitive ordinal, model matrix, opacity, reversal/instance arguments; compact value | Contains no copied material/program descriptions |
| `DrawBatch` | Recipe + ordered borrowed span of records in its `DrawBatchList` | Borrowed view valid while list lives |
| `DrawBatchList` | Immutable selection/update value owning content-table reference, records and batches; exposes recipe/record/batch spans and revision pair | Backend consumes read-only; no live objects |
| `DrawPacket::batches` | Optional shared `DrawBatchList` payload; mutually exclusive with `commands` | Existing `commands` stays the legacy/host payload |
| `DrawListSource::collectDrawBatches` | Additive virtual with default "not provided"; `SnapshotSource` overrides with memoised batch selection | Legacy source still answers `collectDrawItems` |
| `Capabilities::features` (`BatchedDraws`) | Additive capability fact negotiated before frame expansion | Fallback is legacy path, no refusal |

### 4.2 Proposed shader ABI additions (`ShaderAbi.hpp` / `vine_params.glsl`)

| Interface | Contract | Notes |
|---|---|---|
| `VineBatchView` | 128-byte push range: folded `clip_from_world` + `view`, column-major, matching `VinePushRange` size budget | Packet/view facts, not per-draw |
| `VineDrawRecords` (GLSL block) | std430 array of `VineDrawBlock` at set 1 binding 0, indexed by `gl_InstanceIndex` | Legacy set 1 UBO `VineDrawBlock` and `VinePushRange` unchanged |
| `VineDrawBlock` | Existing 128 B struct: model, params, normal; packed by existing `packDrawBlock` | No layout change; only delivery buffer changes |
| `ContentAbi` | One home for batch set/binding numbers and compile-time layout/range checks | Extends `check_vk_bindings.py` / `check_vk_layout_literals.py` |

### 4.3 Proposed internal owners

| Interface | Contract | Notes |
|---|---|---|
| `SceneContent` | Immutable chunked tables for geometry/material/program/draw-binding slots | Owned by `SceneSnapshot`; shared by chunk |
| `SceneContentTable` / `SceneSnapshot` revisions | `selection_revision` and `content_revision`; snapshot accessors only | Old snapshots pin old chunks/tables |
| `SceneChangeFeed` | One RAII `NodeSubscription` per Scene + value clock + watched position/instance buffers; callback records node ids only | Content-thread only; owns root share and subscription; no global registry |
| `FrameHead::BatchPlan` / `RecordPlan` / `BatchRun` | Backend-owned resolved plan values; run key covers every bound state | Reused storage; no per-record 304 B plan |
| `FrameScratch::FrameBatchData` | Per-driver staged draw-record/indirect buffer with retained capacity | Frame-owned; copy barrier before reads |
| `ContentGeometry::admitBatch` / `ResidencyClaims::admitMany` | One lock/dense lookup batch admission returning existing decisions/claims | Preserves single-publisher proof |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- **C1** A published snapshot, its content tables and a `DrawBatchList` are immutable values; no engine-side or
  backend read dereferences a live scene/node/material/geometry object.
- **C2** Snapshot rows contain fixed-size values/indices only; descriptions and resolved bindings are stored once per
  identity in snapshot-owned content tables.
- **C3** Scene publication is single-writer on the content thread; engine/derive/backend read published values only;
  the existing threading protocol is unchanged.
- **C4** Unchanged publication/selection is O(1); an edit refreshes only changed rows, affected chunks/slots and
  affected ancestors/dependents; non-structural edits never rebuild the whole row table.
- **C5** A batch recipe contains every fact that can change pipeline/key/state/descriptor class; a batch run key
  contains every fact bound by the recorder; a fact absent from the key must be identical inside it.
- **C6** Batching preserves `(draw_order, layer)` and opaque/transparent order boundaries; transparent and
  order-sensitive draws stay in exact `SortKey` order; no record inside a batch is reordered.
- **C7** The legacy `DrawItem`/commands path, host-program contract, full-screen path and instanced path are
  unchanged and remain the fallback whenever batch capability is absent.
- **C8** New batch ABI declarations are opt-in; shapes/bindings have one C++ home and one GLSL home; existing
  `VineDrawBlock`, `VineMaterialBlock`, `VineLightsBlock`, `VineShadowBlock`, `VinePushRange` and normal-matrix
  packing rules stay byte-identical.
- **C9** Derivation contains no Vulkan type or backend policy; the backend reads batch values only.
- **C10** `DrawPacket` carries exactly one of legacy `commands` or batch payload; capability negotiation happens
  before expansion.
- **C11** Batch record/indirect data is frame-owned, staged/copied explicitly before reads and never shared across
  drivers; residency admission preserves one lock and the existing claim publish/withdraw protocol.

### 5.2 Requirements (R#)

- **R1** At 500k geometries, unchanged `Scene::publish()` and a memo-hit selection visit zero rows and return in
  <1 ms on the measurement machine (witness counters: `rows_visited == 0`, `chunks_copied == 0`).
- **R2** First publication of 500k geometries has no per-row heap allocations; row snapshot value target ≤400 B;
  descriptions are stored once per identity; old ignored snapshots release their chunks when unpinned.
- **R3** A single geometry body/shape edit at 500k publishes without rebuilding the 500k-row table (target <10 ms,
  row/chunk counters show changed subtree only); a material/program value edit copies no row chunks and reuses
  view selection data.
- **R4** The batch selection path contains no 500k `DrawItem` vector; records are compact values; same-recipe 500k
  view yields a small fixed number of batches (one for one material/program/layout/state).
- **R5** A 500k same-recipe pass records one batch run and one `vkCmdDrawIndexedIndirect` call per run, with no
  per-record pipeline bind, descriptor bind, buffer bind or push-constant command; `RecordingNumbers` bears this.
- **R6** Batch-path pictures are pixel-equal to legacy for built-in content (opaque/transparent/textured/shadowed,
  non-uniform normal, depth-only, MRT/deferred) and legacy tests stay green.
- **R7** A device or backend without batch capability falls back to legacy recording with no new refusal and no
  validation error; host-built packets and host shader programs remain legacy-compatible.
- **R8** Batch admission uses one lock per head/batch and dense lookups; multi-driver `Use`/`Build`/`Copy` and
  release-mid-frame behavior is preserved with existing tests extended.
- **R9** The staged batch buffer copy/barrier is correct for every frame path (normal, refused, abandoned warm-up,
  validation/ASan), never reads uninitialized or another frame's records, and retains capacity across steady frames.
- **R10** All existing static gates and suites stay green; ABI baselines and design docs are updated in the same
  stage that changes a public/backend contract.

### 5.3 Invariants (N#)

- **N1** A snapshot owns every row chunk and content chunk it references; shared chunks are only readable.
- **N2** A `DrawBatchList` holds a shared ownership of its content table and owns all records/batches it exposes;
  spans returned by it borrow from that list only.
- **N3** Every indirect command in a run names records whose geometry plan, pipeline, descriptor state and bound
  buffers equal the run key.
- **N4** The record index read by the vertex shader equals the record index written into the staging buffer for that
  draw command (`gl_InstanceIndex` ↔ `firstInstance` mapping).
- **N5** A node observer receives only a changed `NodeId` after the mutation; the root owns its observer list and
  every observer owns its RAII subscription; shared-root scenes hold independent subscriptions and no destructor
  invokes an observer.
- **N6** Content table slot identity is stable for the lifetime of a selection revision; a value mutation replaces the
  description inside the new content table chunk without mutating a published chunk.
- **N7** Residency claim publication still occurs only on completion evidence; every failed frame path withdraws
  unresolved claims and drops temporary copies.

## 6. Caveats and Traps

### 6.1 P1 — Reading a live object through a row

- **How it fails**: after a snapshot publishes, a caller edits `Geometry`/`Material`/`ShaderProgram`; a stale pointer
  or a row-side read observes new bytes under an old publication and breaks immutability or races the content thread.
- **How to detect it**: an engine-side test edits the live object after publish and asserts the old snapshot still
  selects/draws old values; address-sanitizer catches freed descriptions; an allocation/identity test compares
  description refs.
- **How to prevent it**: only content tables hold descriptions; rows and batches store indices/refs and never an
  owning/borrowed live object; refresh paths copy a new immutable description into a new chunk.

### 6.2 P2 — Change feed misses or lifetime leaks

- **How it fails**: a buffer edit after `Buffer::Edit` or a material setter never bumps the watched clock, so
  publication skips the edit and draws stale values; or a subscription outlives its root and detaches through a
  freed pointer; or a setter announces before writing its field and the receiver observes half-updated state.
- **How to detect it**: edit tests for buffer bytes, geometry revision, material/program values and transform/state
  changes each assert the next publish moves the right revision; multi-scene shared-root teardown under ASan; a
  mutation-order test observes the new value inside the callback/inbox result.
- **How to prevent it**: mutation clocks moved at the single write/announcement sites; every mutator writes its field
  before announcing; `NodeSubscription` is RAII and the feed holds a root share; callbacks only record an id;
  watched sets updated whenever rows/recipes rebuild.

### 6.3 P3 — Content slot invalidation reused by selection

- **How it fails**: a value edit compacts/replaces a content slot index or changes material texture presence so the
  variant changes, while selection data is reused under `content_revision`; a record points to the wrong slot or a
  stale pipeline variant.
- **How to detect it**: material slot presence toggle test (untextured -> textured) and material deletion/recreation
  test; render pixels and pipeline counters must move; slot index assertions after value-only publication.
- **How to prevent it**: `content_revision` reuse allowed only while slot indices remain stable; variant/pipeline
  resolution always runs from the new content table at backend head; slots are compacted only with
  `selection_revision` invalidation.

### 6.4 P4 — Order changes visible pixels

- **How it fails**: recipe grouping reorders opaque overlapped draws with equal depth, changing which sample is
  drawn; or a blended/transparent primitive joins an opaque recipe batch and loses order.
- **How to detect it**: pixel oracles with overlapping equal-depth materials and transparent interleaving; an order
  predicate unit test; legacy-vs-batch picture comparison for every state variant.
- **How to prevent it**: group only inside `(draw_order, layer, opaque)` segments and only when the resolved state
  satisfies the explicit order-independent predicate; keep exact runs for order-sensitive states; document
  `drawOrder` as the tie-break contract and test the caveat.

### 6.5 P5 — Capability negotiation leaks or double expansion

- **How it fails**: the packet carries both batches and commands (double memory/cost), or a batch-only packet reaches
  a backend without the capability and is skipped as "nothing to draw".
- **How to detect it**: engine expansion test asserts exactly one payload per packet; fallback test with a fake
  capability-off backend asserts legacy draw counters and picture; an unsupported backend receiving batches answers
  a refusal/diagnostic.
- **How to prevent it**: decide before expansion in one engine helper; make the packet payload variant-like
  (one optional), not two independently populated fields; test both capability states.

### 6.6 P6 — Batch ABI mismatch or wrong record indexing

- **How it fails**: an indirect command's `firstInstance` is not honored (`drawIndirectFirstInstance` missing) or
  the shader indexes the wrong record / mixes std430 layout padding; every draw reads another draw's model or normal.
- **How to detect it**: static_assert on `sizeof`/`alignof`/offsetof vs GLSL gate; a two-record test with distinct
  colours/translations; a device without the feature takes legacy path with validation clean.
- **How to prevent it**: query/enable features at bring-up; index records by `gl_InstanceIndex` only under the batch
  layout; one `ContentAbi.hpp` + `vine_params.glsl` declaration and gate.

### 6.7 P7 — Run key missing a bound fact or wrong stream binding

- **How it fails**: records with different index/vertex buffers or vertex layouts share a run; the indirect draw uses
  the last bound buffer and draws wrong vertices or out-of-range indices.
- **How to detect it**: mixed shared-buffer/multi-geometry pixel test; run-count and bound-state tests; validation
  layer; index out-of-bounds readback.
- **How to prevent it**: split runs on every bound fact (pipeline, descriptor key, vertex bindings/offsets, index
  buffer); keep run key as one value object compared by equality; assert every record in a run shares the plan's
  geometry binding shape.

### 6.8 P8 — Staged batch data lifetime/barrier

- **How it fails**: draw reads stale/uninitialized records because the copy barrier or frame ordering is missing; a
  retained buffer grows/reallocates while a previous frame still records; a refused frame publishes data meant for
  another frame.
- **How to detect it**: validation layer and ASan runs, a forced-refusal test inspecting the next frame's records,
  a reallocation/growth test that draws two consecutive frames with different record counts.
- **How to prevent it**: `FrameBatchData` writes/copies inside the frame transaction before render passes with a
  BarrierPlan row; `prepareFrame` never copies frame draw data; capacity growth waits for the synchronous completion
  and resets next frame's cursor.

### 6.9 P9 — Distinct geometry with own buffers still explodes

- **How it fails**: a scene whose leaves each own a position/index buffer produces one run per geometry (or 1M
  `VkBuffer` uploads) even with batching, so the design appears not to help.
- **How to detect it**: run count and stream build/bytes witnesses on a per-buffer geometry case; emission of
  `vkCreateBuffer` per leaf.
- **How to prevent it**: document and test the shared `BufferSlice` arena content shape; batch stream resolution
  uses the existing `(Buffer, revision)` cache; a content migration/loader path packs chunks into shared arenas;
  backend never copies/merges buffers as a hidden fallback.

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Keep per-row `Row`/`DrawItem`/`DrawPlan` and micro-optimise allocations only | `G10`/`G8`: leaves O(N) publish scans, per-row heap copies and 500k draw calls; does not meet the structural goal | — |
| D2 | Backend auto-merges or re-sorts scene geometries into batches | `G2`/`G5`/`G1`: backend would need scene semantics/tree/state/order and become a second derive layer; backend only executes values it was handed | — |
| D3 | Make `DrawItem` itself the batch record and change its public layout in place | `G6`/`G4`: breaks existing host callers, tests and command ABI; the legacy path must stay byte/picture compatible | — |
| D4 | One batch per material with per-record pause/bind descriptors, no run splitter | `G4`/`G10`: records with different stream bindings or a material change need state binds; an explicit run key keeps validity and lets stream/matrix grouping stay one mechanism | — |
| D5 | GPU-driven culling/LOD/bindless descriptors in this version | `G8`: high complexity/optional features; first land the structural batch path and measure what remains visible before committing to GPU-driven stages | — |
| D6 | Per-draw push constants with multi-draw/indirect | `G4`: push constants are command-buffer state and cannot vary per indirect record; a storage-buffer record array is the standard mapping | — |
| D7 | Merge/copy vertex/index buffers in the backend at render time | `G1`/`G14`: shape/storage belongs to content; hidden copies cost memory/bandwidth and hide the content-shape requirement (`BufferSlice` arenas) | — |
| D8 | Put material values/texture arrays in the record SSBO in v1 | `G8`: requires bindless/descriptor indexing and a new material ABI; one material slot per recipe covers the measured CAD/shared-material case and leaves a clean trigger | — |
| D9 | Move all host programs to the new batch ABI in one break | `G6`/`G4`: breaks existing authored shaders; opt-in reflection detection plus legacy fallback preserves them and lets built-ins migrate first | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command (proposed or existing) |
|---|---|---|
| T1 | 500k publish has no per-row heap allocations and row value ≤400 B | new scene-scale test with allocation counter; static row-size assertion (when S1 lands) |
| T2 | Content descriptions live once per identity and old snapshots keep old values | new `SceneSnapshot` content-table sharing/revision test |
| T3 | Unchanged publish/collect visits zero rows and returns <1 ms at 500k | new `ScenePublisherScaleTest` counters; existing scene tests plus `rows_visited`/`chunks_copied` witnesses |
| T4 | One geometry body edit at 500k avoids full table rebuild; one buffer/material edit refreshes only dependents | `SnapshotTest.ABufferEditRefreshesOnlyDependentRowsAndSharesUntouchedChunks`, `SceneChangeFeedTest.WatchesReportOnlyDependentRowsAndPruneOnUnwatch`, `DrawListBakeTest.AContentSlotEditReusesItsDrawRangeAndKeepsOldSnapshots`, `DrawListBakeTest.ContentCompactionIsBoundedByLiveSlotsAndWaste` |
| T5 | Material value edit copies content chunk only and reuses view selection data | new value-edit test with chunk-copy counters; pixel test old/new publication |
| T6 | Shared-root subscriptions stay independent and detach safely | new multi-scene feed teardown test under ASan; hidden-row rebuild test; mutation-order test |
| T7 | Batch derivation emits one batch for 500k same-recipe records and compact records | new `DrawBatchSelectionTest`; recipe/batch/record counts; no `DrawItem` allocation on batch path |
| T8 | Order contract: transparent/drawOrder/layer exact; opaque recipe grouping pinned, pre-grouped default-depth regrouping refused off `TestAndWrite`; compile fallback and record chunks pinned | `DrawBatchTest.OpaqueGroupingReportsWhenItReliesOnTheDefaultDepthPolicy`, `VkBatchDrawTest.PreGroupedOpaqueBatchesAreRefusedUnderAnotherDepthPolicy`, `VkBatchDrawTest.ABatchCompileFailureFallsBackToTheLegacyProgram`, `VkBatchDeviceFactsTest.BatchRecordChunksFitStorageRangeAndAlignment`, legacy pixel comparisons |
| T9 | Selection memo reuses value-only snapshots and misses appropriately on camera/structure | new memo test with `SnapshotSource` hits/stores counters |
| T10 | Batch seam carries exactly one payload and falls back before expansion | new engine/expand test with fake capability off; packet invariant test |
| T11 | ABI/plugin version and baseline updated with legacy suite green | `python3 scripts/check_backend_abi.py`; `build/bin/test_graphics --gtest_brief=1`; `build/bin/test_vk --gtest_brief=1` |
| T12 | Built-in batch shader pixels equal legacy across material/state variants and non-uniform normal | new `VkBuiltinBatchTest` matrix + existing `VkContentDrawTest`/`VkDeferredTest`/`VkShadowTest` |
| T13 | Batch GLSL/C++ layout/bindings match and validation clean | `scripts/check_vk_bindings.py`, `scripts/check_vk_layout_literals.py`, validation test run |
| T14 | Device without indirect features uses legacy path without refusal | fake capability/feature test |
| T15 | 500k same-recipe pass: one run, one `vkCmdDrawIndexedIndirect`, no per-record bind/push/descriptor commands | new `VkBatchRecordingTest` + `RecordingNumbers` assertions; existing counters stay unchanged on legacy |
| T16 | Multi-geometry shared arena records draw every geometry in its own indices/model | new two/three-geometry batch pixel test |
| T17 | Staged buffer copy/barrier correct, reusable, and not leaked on refused frame | validation/ASan + growth/refusal/rewind tests |
| T18 | Batch admission one lock per head/batch, one lookup per distinct ref, residency proof preserved | new admission counter test + multi-driver `Build`/`Copy`/release tests extended |
| T19 | 500k scale benchmark compares scene publish/edit, selection and VK head/record before/after | new scale benchmark target (not a CI timing gate); record machine and method |
| T20 | All documentation/static gates stay green | `python3 scripts/check_ai_docs.py --strict; python3 scripts/check_design_docs.py; python3 scripts/check_cross_refs.py; python3 scripts/check_doc_symbols.py; python3 scripts/check_public_docs.py` |

Performance acceptance is expressed as **witness counters and ratios** first (zero row visits, zero per-row
allocations, one batch/run for same-recipe records, no per-record binds) and as a recorded benchmark second; a wall
clock gate is not introduced as a brittle fine-grained unit test.

## 9. Status and Evolution

### 9.1 Current Status

Implemented (2026-12-30), review-hardened 2026-12-31: compact chunk-shared rows and `SceneContent` tables with the
root-scoped `SceneChangeFeed` and split selection/content revisions (S1); `DrawBatchList` derivation with the order
predicate and `requiresDepthTestAndWrite` pass-depth contract, additive packet/source seam, capability negotiation before
expansion and legacy fallback (S2); `VineBatchView` / `VineDrawRecords` batch ABI, batch/record/run plans, staged
`FrameBatchData`, indirect runs split at aligned dynamic record-chunk boundaries, counters, dense `ContentGeometry` table
and batch `admitMany` admission (S3/S4). The 2026-12-31 hardening removed the unused owned-frame mirror, made the change
feed a flat watched-buffer dependency table with world-leaf refresh and content-slot copy-on-write reuse/compaction, added
the pre-grouped depth-policy refusal and batch-compile legacy retry, and fixed shared batch-cache retention and host batch
metrics. `VN_RENDER_BACKEND_ABI_VERSION` is 42u; the normative facts are in `graphics-scene.md`,
`graphics-frame-pipeline.md`, `graphics-shader-params.md`, `vk-backend.md` §2.35 / F16 and `graphics-sessions.md`.
The legacy `DrawItem`/host-program path remains the fallback and keeps its picture.

### 9.2 Staged Landing

1. **S1 — Scene publication core (no public SDK change)**: compact rows + chunked content tables; two mutation clocks +
   SceneChangeFeed subscription + watched buffers/value clock; snapshot chunk sharing; split selection/content revisions;
   steady publish/collect O(1), non-structural edits incremental; existing `DrawItem` API answers from content
   tables. Land with scene tests/counters; measure scene half.
2. **S2 — Batch derivation and seam**: `DrawBatch.hpp` values, `DrawListSource::collectDrawBatches`,
   `DrawPacket` batch payload, `Capabilities::BatchedDraws`, order resolver and batch memo; batch path selected
   before expansion, legacy path preserved; ABI baseline/version update; pixel/order tests and scale selection
   benchmark.
3. **S3 — VK batch execution**: opt-in batch shader ABI (`VineBatchView`, `VineDrawRecords`), built-in program
   migration, `FrameHead` batch/record/run plans, `FrameScratch::FrameBatchData`, indirect recording and counters;
   capability query/enable and legacy fallback; validation/ASan and pixel equivalence matrix.
4. **S4 — Batch residency/dense geometry tables**: `ResidencyClaims::admitMany`, dense `ContentGeometry` index,
   compact `RecordPlan`s; concurrency/refusal/release tests extended; 500k scale benchmark re-run.
5. **S5 — Next measurement-driven stage**: if the batch path plus content compaction still misses the interactive
   target for 500k visible geometry (or a product has many distinct materials per order segment), open separate
   backlog items for GPU-driven culling/LOD, spatial row index and bindless/material-records; do not pre-build them
   in S1–S4 (`G8`).

### 9.3 Compatibility and Migration

- `DrawItem`-based packets, host shader programs and full-screen paths remain valid; the legacy recording path is
  kept and selected when `Capabilities` lacks batch support or a packet carries legacy commands.
- Built-in engine programs migrate in S3 to the batch ABI; the legacy ABI header/GLSL declarations stay for host
  programs and existing tests. No existing shader source has to change.
- Adding `DrawPacket::batches`, `DrawListSource::collectDrawBatches` and a capability bit changes public SDK/plugin
  ABI layouts; S2 updates `VN_RENDER_BACKEND_ABI_VERSION`, plugin ABI/baselines and the public-docs gate in that same
  stage.
- Design pages to update when each stage lands: `graphics-scene.md` (row/content table/publication revisions),
  `graphics-frame-pipeline.md` (draw batch values, order rule, selection memo split), `graphics-shader-params.md`
  (batch ABI declarations), `vk-backend.md` (batch plan/runs/data buffer/residency), `graphics-material.md` (recipe
  material slot / value-edit reuse if behavior changes), `graphics-threading.md` (content change feed scope if
  it adds a threading obligation). Backlog items opened/closed only when the relevant stage lands.

## 10. References

### 10.1 Code

- Scene publication and selection: `src/viz/graphics/src/ScenePublisher.cpp`, `ScenePublisher.hpp`,
  `SceneSnapshot.cpp`, `SceneSnapshot.hpp`, `DrawListBake.cpp`, `DrawListBake.hpp`, `DrawListMemo.cpp`,
  `SnapshotSource.cpp`, `SnapshotSource.hpp`, `SceneSnapshotRef.hpp`.
- Scene node/content: `src/viz/graphics/sdk/vine/graphics/Node.hpp`, `Geometry.hpp`, `Material.hpp`,
  `ShaderProgram.hpp`, `DrawItem.hpp`, `FrameDescription.hpp`, `DrawListSource.hpp`, `Capabilities.hpp`;
  `src/viz/graphics/src/Geometry.cpp`, `Material.cpp`, `DrawItem.cpp`, `SceneView.cpp`.
- VK frame path: `src/plugins/gfx_backend_vk/src/internal/FrameDriver.cpp`, `ContentPlanner.cpp`, `ContentDraw.cpp`,
  `ContentGeometry.cpp`, `FrameAdmissions.cpp`, `ResidencyClaims.cpp`, `StreamCache.cpp`, `FrameScratch.cpp`,
  `MemoryAllocator.cpp`, `DeviceLifecycle.cpp`; internal headers `FrameHead.hpp`, `ContentAbi.hpp`, `FrameScratch.hpp`,
  `ContentGeometry.hpp`, `DeviceReports.hpp`, `DeviceCore.hpp`.
- Shader/content ABI: `src/viz/graphics/sdk/vine/graphics/ShaderAbi.hpp`, `DrawAbi.hpp`, `MaterialAbi.hpp`,
  `LightAbi.hpp`, `src/viz/graphics/shaders/vine_params.glsl`, `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/ContentAbi.hpp`.
- App driver: `src/fw/appfw/src/gui/SurfaceWindow.cpp` (`publishContent` per frame), `src/viz/graphics/src/RenderEngine.cpp`,
  `EngineCompile.cpp`, `FrameExpand.cpp`, `RenderPassExecute.cpp`.

### 10.2 Documents and ADRs

- `.ai/design/graphics-scene.md` — scene tree, rows, collection, order and picking.
- `.ai/design/graphics-frame-pipeline.md` — snapshot/derive/execute layers, content lifecycle and memos.
- `.ai/design/graphics-geometry.md` — channels, primitives, instancing, buffer sharing and revisions.
- `.ai/design/graphics-shader-params.md` — block/push ABI, host-program contract and normal matrix.
- `.ai/design/graphics-material.md` — material slots, instances, texture set and alpha semantics.
- `.ai/design/vk-backend.md` — normative backend design (frame head, captures, residency, recording).
- `.ai/design/graphics-threading.md` — content/engine thread protocol and publication boundary.
- `.ai/decisions/ADR-2026-12-21-normal-matrix-is-packed-per-draw.md` — unchanged normal block rule.
- `.ai/decisions/ADR-2026-11-26-host-program-contract-is-the-push-range.md` — legacy host-program contract preserved.
- `.ai/decisions/ADR-2026-12-10-a-key-is-the-identity-the-value-carries.md` — content identity/revision keys.
- `.ai/backlog/graphics.md` — open trigger-gated work (batch scale items enter only as each stage is adopted).

### 10.3 External Sources

- Vulkan specification: `vkCmdDrawIndexedIndirect`, `VkDrawIndexedIndirectCommand`, `firstInstance`,
  `gl_InstanceIndex`, `multiDrawIndirect`, `drawIndirectFirstInstance` and storage-buffer descriptor limits.
- Vulkan standard layout rules for std430 `VineDrawBlock` arrays and push-constant size limits (128 B floor).
- Industry batching practice: recipe/state-key grouping, indirect multi-draw and per-instance/per-draw data
  buffers; this proposal keeps Vine's existing values (`DrawItem`, `VineDrawBlock`, `packDrawBlock`) and only
  changes the delivery/grouping boundary.
