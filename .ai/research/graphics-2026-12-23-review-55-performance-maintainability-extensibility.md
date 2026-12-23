# Review 55 — the vk backend: performance, maintainability and extensibility

Dated: 2026-12-23. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md` and the header each finding cites.

Status (2026-12-23): all six findings are fixed in this batch. No public SDK API or ABI changed. Five P2, one P3.

Scope: `src/plugins/gfx_backend_vk/**` and the tests that pin it (`tests/test_vk/**`) on the tree after review 54
(46 internal headers, 37 sources / ~28.5k lines; `test_vk` 331 cases / 50 suites). This pass asks the three questions
a correctness pass leaves open: what the per-frame and per-draw paths cost as scenes grow, whether the code's lookup
tables and helpers keep one shape as the backend grows, and whether a capacity or policy is stated in one place or
duplicated between its owner and its consumer.

## 1. Method

1. Walked the per-frame path (`FrameRun` -> `contentNumbers()` -> `ContentCaches::numbers()` -> the three units'
   `progress`, then `resolveFrameHead` -> `ContentPlanner::resolveTextures` -> `ContentDraw::record`) and measured what
   grows with the scene rather than with the frame.
2. Audited every lookup table on the frame-head and recording paths for its container and complexity: samplers,
   per-batch pending uploads, descriptor-set cache, geometry live totals, frame-level texture facts.
3. Compared the documented contracts in `vk-backend.md` §2.16 / §2.21 / §3.1.7 / §3.1.9 with the implementation
   (frame-level facts resolved once, pending copies keyed by identity, descriptor-set capacity and eviction).
4. Swept the two record verbs for duplicated per-call setup and the two content caches for duplicated batch shapes.
5. Re-ran the full `test_vk` suite and the module's 18 static gates.

## 2. What holds (measured)

- **The exposure boundary and ABI still hold**: only `support/Handles.hpp` exposes Vulkan types outside `internal/`,
  the shell names only the `RenderBackend` seam, and `backend_abi` / `check_vk_exposure` stay green.
- **The publication rule still holds**: texture revisions, stand-ins and geometry streams still publish only on
  `batchCompleted`; the pending maps change the lookup shape, not when an entry becomes visible.
- **The frame-head lock discipline still holds**: `ContentPlanner` still takes the cache lock once at the frame head,
  and the recording path still takes no lock; the new counters are written under the same lock.
- **The cost-model witnesses still hold**: `ring_builds` / `set_builds` / `sets_live` and `RecordingNumbers` keep
  their meanings; the new `stand_in_requests` / `sampler_lookups` counters witness the frame-head resolution.
- **Validation stays clean**: all device cases pass with `VK_LAYER_KHRONOS_validation` enabled.

## 3. Findings

### 3.1 F1 (P2, performance) — `ContentGeometry::progressLocked` walked every resident stream on every frame *(fixed)*

**Evidence.** `ContentGeometry::Impl::progressLocked` computed `streams_live` / `stream_bytes_live` by iterating the
whole `streams` table. `FrameDriver::FrameRun` calls `owner_.contentNumbers()` at frame open and `closeFrameBooks`
calls it again at frame close (and `prepareFrame` calls it twice more); each call reaches `ContentCaches::numbers()`
-> `geometry_.progress(held)` -> that walk, under the content lock. A scene with many uploaded buffers paid
O(#streams) twice per frame just to read cumulative counters.

**Why.** `G10` / `G11`: a frame's own bookkeeping must not scale with the scene's resident content, and the live
totals are facts the table already knows at the one place an entry enters or leaves it.

**Fix.** `ContentGeometry::Impl` maintains `streams_live_` and `stream_bytes_live_` incrementally: `batchCompleted`
adds a published live entry, `withdrawStream` subtracts one, and `destroyStreams` / `destroyAll` reset both.
`progressLocked` now returns the stored totals in O(1).

**Test.** `VkResidencyTest.AFrameWithManyDistinctStreamsUploadsEachOnceAndCountsThem` uploads sixteen distinct
buffers in one frame, checks the residency row's live count and bytes, then releases one geometry and checks both
move with the table.

### 3.2 F2 (P2, performance / scalability) — `ContentImages::samplerFor` linearly scanned every cached sampler *(fixed)*

**Evidence.** `ContentImages::Impl::samplers` was a `std::vector<std::pair<Sampler, VkSampler>>`, and `samplerFor`
walked it comparing `Sampler` values. `samplerFor` runs for every textured material slot at the frame head and for
the shadow sampler; the device's `maxSamplerAllocationCount` floor is 4000, so a session with many distinct states
paid an O(#samplers) walk per lookup.

**Why.** `G10`: a cache lookup on the frame-head path should not grow with the session's distinct states. The value
is already the key (`Sampler` has value equality), so a hash table is the natural shape.

**Fix.** `samplers` is `std::unordered_map<Sampler, VkSampler, SamplerHash>`. `SamplerHash` mixes exactly the fields
`Sampler::operator==` reads and normalizes `-0.0F` to `+0.0F` before reading the float bits, so equal states
(including the two zeros) hash equally; non-finite values are still refused before insertion. `ContentImages::Progress`
gains `sampler_lookups` as the lookup witness.

**Test.** `VkContentImagesTest.SamplerCacheReusesEqualStatesAndRefusesInvalidOnes` pins equal-state reuse, the
`-0.0F` / `+0.0F` row, distinct states, non-finite / inverted-LOD / mirror-clamp refusals and the mirror-clamp
feature gate.

### 3.3 F3 (P2, performance / scalability) — per-batch pending uploads were linear scans in both content caches *(fixed)*

**Evidence.** `ContentImages::Impl::Batch::pending` and `ContentGeometry::Impl::StreamBatch::pending` were
`std::vector<std::shared_ptr<...>>`, and `viewFor` / `ensureStream` walked the whole vector to find a copy the same
batch had already recorded. A frame uploading N distinct textures or streams paid O(N²) probes, and the pending list
is exactly the list that grows during an upload-heavy frame.

**Why.** `G10`: the pending copy is keyed by the same identity as the resident table (`ContentRef` for textures,
`StreamKey` for streams); a linear walk made the upload path quadratic in the number of uploads.

**Fix.** Both pending books are `std::unordered_map` keyed by the content identity (`ContentRef` / `StreamKey` with
`StreamKeyHash`). `viewFor` and `ensureStream` find their own pending copy in O(1); `batchCompleted`,
`batchAbandoned`, `releaseTexture`, `progress`, `destroy` and `destroyBatches` iterate the map values. A stale
pending stream found under a key is retired through `discardPending` before the new copy is filed under the same key.

**Tests.** `VkContentImagesTest.TwoTexturesInOneBatchAreBothPendingAndPublished` pins two pending textures, the
same-batch repeat lookup and publication; `VkResidencyTest.AFrameWithManyDistinctStreamsUploadsEachOnceAndCountsThem`
pins many distinct streams in one frame.

### 3.4 F4 (P2, performance / extensibility) — the descriptor-set cache was a tree with no eviction trigger *(fixed; backlog T69)*

**Evidence.** `FrameScratch::Impl::sets` was `std::map<SetKey, SetEntry>` with a `SetKey::operator<` comparing up to
thirteen handles per tree step; every draw's `contentSetFor` / `fullscreenSetFor` paid that lookup. The pool was
sized from `detail::kMaxCachedSets` in `create`, while the cache had no eviction path at capacity: a scene whose
distinct resource sets exceeded the pool got `VK_NULL_HANDLE` (`vk.content.descriptor_set_missing`) while stale
entries sat in the cache until the 600-frame sweep. This was the stated backlog `T69` / `K8`.

**Why.** `G10` / `G11`: a per-draw lookup should be a hash probe, and a capacity must have one owner and a stated
trigger. A set named by an earlier command of the current command buffer must stay alive until the frame is
submitted, so eviction may only take entries not used in the current frame.

**Fix.** `SetKey` gains `operator==` and `SetKeyHash`; `sets` is `std::unordered_map<SetKey, SetEntry, SetKeyHash>`
reserved to capacity. `FrameScratch::create` takes `max_cached_sets` (default `detail::kMaxCachedSets`, 0 selects
the default); the pool sizes and the eviction trigger read that one field. A miss at capacity calls
`evictOneStaleSet`, which frees the least-recently-used entry with `last_frame < frame_index`; if every cached set
was used this frame, the miss still returns `VK_NULL_HANDLE` and the draw reports the existing refusal.

**Test.** `VkFrameScratchTest.AFullSetCacheEvictsAStaleSetButNeverOneUsedThisFrame` creates a scratch with capacity
2, proves a third key in the same frame is refused, then proves the next frame evicts the least-recently-used stale
entry and never evicts a set used in the current frame.

### 3.5 F5 (P2, performance) — frame-level texture facts were resolved once per draw packet *(fixed)*

**Evidence.** `ContentPlanner::resolveTextures` ran for every draw packet of a frame, and each call asked the image
cache for the stand-ins (`ensureStandIns`), the stand-in views/sampler and the shadow sampler (`samplerFor`), even
though those facts are the same for every packet of one frame and the header already described them as frame-level.
A frame with many packets repeated those cache asks per packet.

**Why.** `G1` / `G10`: the head is where frame-level facts are resolved once; repeating them per packet made the
frame head's cost grow with the packet count for values that cannot differ.

**Fix.** `FrameHead` records `texture_facts_resolved` and keeps `shadow_sampler_refusal`; `resolveTextures` fills the
stand-ins, their sampler and the shadow sampler only on the first call for a head, and later calls reuse them. The
shadow-sampler refusal is kept on the head so every packet of the frame still reports the same frame-level refusal.
`ContentImages::Progress` gains `stand_in_requests` / `sampler_lookups` as the witnesses.

**Test.** `VkContentPlannerTest.FrameLevelTextureFactsAreResolvedOncePerHead` resolves two packets on one head and
asserts one stand-in request and one sampler lookup, then starts a new head and asserts both counters move again.

### 3.6 F6 (P3, maintainability) — the two record verbs duplicated their per-call prologue *(fixed)*

**Evidence.** `ContentDraw::record` and `ContentDraw::recordFullscreen` each recomputed the sampled layout, the
shadow view/sampler fallback, the packed light block and the shadow block from the same scope and packet facts, and
each repeated the same field aliases. A change to the shadow ABI or the sampled layout had to be made twice.

**Why.** `G1` / `G6`: one concept, one spelling. The two paths differ in their payload (content slots/streams vs
source/imports), not in how a call's shared facts are derived.

**Fix.** A private `ContentDraw::CallSetup` value and `setupCall(scope, draw)` helper resolve the shared facts once;
both record verbs use it and keep only their path-specific checks and payload. The light-count assignment stays at
the point each path originally made it, so a skipped plan still reports no lights.

**Test.** Existing `VkContentDrawTest` content and full-screen cases cover both paths (including the shadowed
full-screen bindings and the repeated-state/binding cases); no behavior changed.

## 4. Checked and kept

- **Samplers are still never evicted**: the hash table changes lookup cost, not the session-long sampler budget
  (`max_sampler_count`); the count refusal and its diagnostic are unchanged.
- **Pending maps still publish only on `batchCompleted`**: a competing driver still gets its own copy; the map key is
  the content identity, not a publication shortcut.
- **The set cache still sweeps unused entries every 120 frames after 600 frames**: eviction at capacity is the
  pressure path; the sweep remains the idle-cache path, and neither frees a set used in the current frame.
- **`FrameHead::clear()` resets the new frame-level facts** (`texture_facts_resolved`, `shadow_sampler_refusal`), so a
  reused head cannot carry a previous frame's stand-in or refusal into the next frame.
- **`ContentImages::Progress` / `ContentGeometry::Progress` keep their existing fields and meanings**; the new
  counters are additive internal witnesses, and `ContentTotals` / `FrameReport` are unchanged.
- **Frozen diagnostic codes, ABI and `Handles.hpp`** are unchanged; all 18 static gates stay green.

## 5. Verified

- `vn_plugin_gfx_backend_vk` + `test_vk` build clean.
- `test_vk`: **336 cases / 53 suites** (335 passed, 1 environment skip - `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels`).
  New cases: `VkContentImagesTest.SamplerCacheReusesEqualStatesAndRefusesInvalidOnes`,
  `VkContentImagesTest.TwoTexturesInOneBatchAreBothPendingAndPublished`,
  `VkContentPlannerTest.FrameLevelTextureFactsAreResolvedOncePerHead`,
  `VkFrameScratchTest.AFullSetCacheEvictsAStaleSetButNeverOneUsedThisFrame`,
  `VkResidencyTest.AFrameWithManyDistinctStreamsUploadsEachOnceAndCountsThem`.
- 18 static gates green: `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`,
  `check_include_hygiene`, `check_comment_blocks`, `check_api_style`, `check_export_annotations`,
  `check_diagnostic_formats`, `check_vk_exposure`, `check_vk_bindings`, `check_vk_buffer_creation`,
  `check_vk_dynamic_states`, `check_vk_layout_literals`, `check_vk_limits`, `check_backend_abi`,
  `check_header_symbols`, `check_public_docs`.

## 6. References

- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{ContentImages,ContentGeometry,ContentPlanner,ContentDraw,FrameHead,FrameScratch}.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/{ContentImages,ContentGeometry,ContentPlanner,ContentDraw,FrameScratch}.cpp`.
- Tests: `tests/test_vk/{ContentImagesTest,ContentPlannerTest,FrameScratchTest,StreamSharingTest,CMakeLists.txt}`.
- Design: `.ai/design/vk-backend.md` §2.16 / §2.21 / §2.27 / §3.1.7 / §3.1.9 / §4.3 / §5.3 N1 / §9.2 T69.
- Prior pass: `graphics-2026-12-23-review-54-performance-bugs-and-3d-standards.md`.
