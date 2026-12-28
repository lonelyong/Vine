# Review 64 — the vk backend at large B-rep scale: frame admissions and per-draw ring constants

Dated: 2026-12-28. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md`, `.ai/design/graphics-sessions.md` and `.ai/design/brep-display.md`.

Status (2026-12-28): both findings are fixed in this batch. No public SDK API, type layout, backend ABI or core-layer
state changed.

Scope: `src/plugins/gfx_backend_vk/**` and `tests/test_vk/**`, with the large-face/large-edge B-rep workload as the
target: bounded chunk entries keep draw counts far below face/edge counts, but a large assembly still produces many
chunk placements (and repeated part occurrences) in one scene, and one draw packet can carry hundreds of chunk commands.

## 1. Method

1. Traced a frame from `FrameDriver::executeFrame` through `claimPasses` -> `resolveFrameHead` ->
   `ContentPlanner::planCommand` -> `ContentGeometry::ensureGeometry` -> `FrameAdmissions` -> `ContentDraw::record`,
   looking for per-frame work that scales with the number of chunk placements or commands.
2. Audited every frame-head lookup and borrow site for its container and complexity, after reviews 55-56 indexed the
   content caches themselves.
3. Audited the per-draw constant path against what each block belongs to: material/draw are DrawItem facts; lights and
   shadow are DrawPacket facts.
4. Checked which large-body costs belong to the backend's control (steady-state recording and submission) and which
   belong to content/product state (rasterised lines, PBR shading, shadow pass, culling choice) so no semantic or
   product-only change was hidden in a backend batch.
5. Added deterministic witnesses and re-ran the full `test_vk` suite plus the module's static gates.

## 2. What holds (kept)

- **Chunking still bounds draws**: one large body has bounded chunk entries and draws; no per-face or per-edge draw is
  introduced, and the backend still does no geometry/draw auto-merging (`brep-display.md` 2.10).
- **Recording state is still shadowed**: repeated pipeline/state/viewport/scissor/vertex/index-buffer binds issue no
  second command (`ContentDraw::RecordedState`), and descriptor sets remain cached by bound resources.
- **The frame-head lock discipline still holds**: one content-cache acquisition per frame head, no cache lock on the
  recording path; the new indexes live in the driver-owned frame book and touch no shared cache table.
- **The draw-independent GPU costs are owned elsewhere**: line rasterisation (including wide-line support), PBR
  fragment shading, the optional shadow pass and the product's culling choice are pass/content/shader facts, not
  backend overhead; changing them would change the picture's contract or require a product decision. The
  fixed-machine 200,000-face/edge benchmark remains the trigger for those (`../backlog/brep.md` item 3).

## 3. Findings fixed

### 3.1 F1 (P2, performance / scalability) — frame admissions memo and borrow set were linear scans *(fixed)*

**Evidence.** `FrameAdmissions::entryOf`, `noteUsed` and `noteCopy` walked `resolved_` linearly, and `borrow` walked
`borrowed_` linearly to deduplicate entries by address. The header assumed "a frame resolves a handful of
geometries", but BrepStudio's chunk placements and repeated part occurrences make each distinct `Geometry` leaf its
own `ContentRef`: N chunks or placements in one frame paid O(N²) across the `Use` memo and the geometry-instance
borrows. `ContentGeometry::ensureGeometry` also calls `entryOf` for every command in every pass of the frame.

**Why.** `G10` / `G11`: the frame head should scale with the number of distinct resolved entries, not quadratically
with it, and the memo/borrow book is exactly the kind of frame-scoped identity map that should be indexed like the
content caches. A linear scan was a measured-cost assumption that the chunked large-model path invalidated.

**Fix.** `FrameAdmissions` now keeps its resolved-geometry memo and borrow set as reusable open-addressing indexes
(linear probing, power-of-two tables, SplitMix64-mixed `ContentRef` and pointer keys in `FrameAdmissions.cpp`).
Rows carry an epoch stamp: `clear()` advances the epoch in O(1) and keeps every slot's storage, so a steady frame
still allocates nothing here and a stale row can never answer a later frame. Insertion/update grows at 70% load and
rehashes only the current epoch's live rows. The storage sits behind a lazily created `Impl`, so the existing
noexcept constructors still allocate nothing for an empty book. `FrameAdmissions::numbers()` exposes the two
cumulative slot-probe totals as the deterministic witness.

**Test.** `VkContentPlannerTest.FrameAdmissionsIndexesManyGeometriesAndBorrows` inserts 4096 distinct geometry
entries and 4096 distinct borrowed owners, verifies every lookup, update, miss, detached copy, borrow deduplication
(through `use_count`) and `begin()` reset, and asserts both probe deltas stay under 8 probes per lookup (a linear
walk would be quadratic). `test_vk` stays green.

### 3.2 F2 (P2, performance / per-draw bandwidth) — every draw copied packet-constant light and shadow blocks *(fixed)*

**Evidence.** `FrameScratch` gave each draw a single aligned slice of the four ABI blocks: with the content ABI at
256-byte alignment, 80 B material + 528 B lights + 128 B draw + 80 B shadow occupied 1360 B of blocks in a 1536 B
slice. `ContentDraw::record` wrote all four blocks for every command, although the lights and shadow block were
already resolved once per packet in `setupCall`. A packet with 400 chunk draws therefore reserved 614,400 B of ring
(the 256 KiB initial ring overflowed) and copied the same 608 B of packet constants into 400 slices; the full-screen
path also reserved a draw slice it never binds (its set has only the lights/shadow dynamic bindings).

**Why.** `G1` / `G10` / `G14`: a value's writer and lifetime decide its slice scope. Lights and shadow describe the
draw packet; material and draw describe the DrawItem. Copying packet facts per command was memory traffic and ring
space proportional to draw count with no new meaning.

**Fix.** `FrameScratch` now owns two slice scopes with their own aligned layouts: a DRAW slice (material + draw,
512 B at 256 alignment) reserved per content DrawItem, and a PACKET slice (lights + shadow, 1024 B at 256 alignment)
reserved once per DrawPacket and shared by every command of that packet through its dynamic offsets. A full-screen
packet reserves only its packet slice. `FrameDriver::recordFrame` counts both scopes from the claimed passes and
calls `beginFrame(draw_slices, packet_slices)` so the ring is still sized before recording. `ContentDraw` writes the
packet slice once in `writePacketSlice` (before the command loop for content, once for full-screen) and writes the
per-draw blocks with `writeDrawSlice`; the two scope sizes are `drawSliceSize()` / `packetSliceSize()`, so the
alignment policy still lives in one place. A ring-full refusal now skips a content packet at its shared slice once.

**Tests.** `VkFrameScratchTest.AStatedSliceCountGrowsTheRingBeforeRecording` asserts both scopes' exact aligned
layouts and reserves both from a sized ring; `VkFrameScratchTest.AFrameThatOverflowsTheRingGrowsItToTheFramesWholeDemand`
keeps covering the fallback demand growth on draw slices. On the device, `VkUniformRingTest.AOnePacketOfManyDrawsSharesItsPacketConstants`
draws one packet of 400 commands (which now fits the 256 KiB initial ring and leaves `ring_builds` unchanged, while the
old four-block per-draw slice would have grown it) and verifies the picture and steady set/ring counts; the existing
heavy-frame case runs 600 draws with zero `ContentSkipped`.

## 4. Checked and kept

- **No backend auto-merge, instancing rewrite or line-rasterisation path** was added: the first would violate the
  `brep-display.md` 2.10 boundary, the second belongs to scene/product content, and the third would change either the
  picture's line-width contract or require a shader/vertex-buffer rewrite of generic `Topology::Lines` content. Their
  cost is a content/measurement question, not a hidden backend optimisation.
- **No descriptor-set or pipeline-key redesign**: state/buffer-bind shadows and the set cache already make a steady
  draw's per-command cost linear in its own bindings; the remaining per-draw plan lookup work is O(1) hash work and
  was left unchanged without a benchmark pointing at it.
- **No broader uploader rewrite**: stream uploads are already one upload per `(Buffer, revision)` with shared slices
  and device-local residency (`T67`/`T74`).

## 5. Deferred and recorded

Two remaining large-assembly costs were observed and left for measurement rather than pre-optimised:

1. The per-draw material block (80 B, padded to a 256 B slice) is still packed and copied once per DrawItem even when
   consecutive commands share one material and texture-presence tuple. Sharing material slices per `(material identity,
   texture flags)` could halve the draw slice again (512 -> 256 B at 256 alignment) and skip repeated packing; its
   trigger and shape are recorded as backlog `T124`.
2. `MemoryAllocator::allocate` / `release` still scan a block's ordered range list on every slice operation. Chunk
   buffers are one `VkBuffer` per channel/index (plus staging on discrete GPUs), so a very large assembly open with
   thousands of chunk buffers could make the first upload frame's pool placement cost visible even though it is not on
   the steady frame path. Recorded as backlog `T125` with the large-assembly benchmark as its trigger.

## 6. Verified

- `test_vk`: **373 cases / 56 suites**, 371 passed, 2 environment skips (`VkBuiltinProgramTest.ARecycledAddressDoesNotInheritThePreviousInstanceBytes`,
  `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels`).
- `cmake --build build --target test_vk` (serial build) clean.
- Static gates green: `check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`,
  `check_doc_symbols.py`, `check_public_docs.py`, `check_api_style.py`, `check_include_hygiene.py`,
  `check_export_annotations.py`, `check_comment_blocks.py`, `check_header_symbols.py`, the `check_vk_*` gates,
  `check_backend_abi.py`, and `git diff --check`.

## 7. References

- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/FrameAdmissions.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/FrameAdmissions.cpp`,
  `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/FrameScratch.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/FrameScratch.cpp`,
  `src/plugins/gfx_backend_vk/src/internal/ContentDraw.cpp`,
  `src/plugins/gfx_backend_vk/src/internal/FrameDriver.cpp`.
- Tests: `tests/test_vk/ContentPlannerTest.cpp`, `tests/test_vk/FrameScratchTest.cpp`, `tests/test_vk/RingTest.cpp`.
- Design: `.ai/design/vk-backend.md` §2.16, §3.1.8 F8, §6.6 P6, §4.3; `.ai/design/graphics-content-lifecycle.md` §4.2;
  `.ai/design/brep-display.md` §2.5, §9.
- Backlog: `.ai/backlog/graphics.md` `T124` / `T125`; `.ai/backlog/brep.md` item 3.
