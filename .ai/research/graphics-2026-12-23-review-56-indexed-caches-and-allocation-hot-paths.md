# Review 56 — the vk backend: indexed cache withdrawals and allocation hot paths

Dated: 2026-12-23. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md` and the header each finding cites.

Status (2026-12-23): all six findings are fixed in this batch. No public SDK API or ABI changed. Five P2, one P3.

Scope: `src/plugins/gfx_backend_vk/**` and the tests that pin it (`tests/test_vk/**`) on the tree after review 55
(`test_vk` 336 cases / 53 suites). This pass follows the per-frame numbers and the upload/release paths beyond the
lookups review 55 replaced: what a cache still walks when many objects leave at once, what `progress()` costs while
uploads are pending, and what the memory pool allocates or scans on each slice.

## 1. Method

1. Traced `ContentCaches::endFrame` and every host release verb through `ContentPrograms`, `ContentGeometry`,
   `ContentImages` and `MemoryAllocator`, looking for loops over full resident tables inside per-object operations.
2. Re-read `ContentImages::progress()` and `ContentImages::batchCompleted()` against the geometry incremental-counter
   and pending-map changes from review 55.
3. Audited `MemoryAllocator::allocate` / `release` / `map` for heap traffic and full-block scans on the slice path.
4. Re-ran the targeted new cases, the full `test_vk` suite and the module's 18 static gates.

## 2. What holds (measured)

- **The publication rule is unchanged**: textures, streams and stand-ins still become visible only through
  `batchCompleted`; `pending` / `pending_bytes` now move where the pending books move, not at different times.
- **The one-resident-row-per-texture rule is unchanged**: the new `resident_by_id` index mirrors the table's
  `(id, revision)` key, including replacement, older-revision retirement, release and sweep.
- **The one-withdrawal-body rules are unchanged**: every stream ends through the shared `eraseStream` / `withdrawStream`
  path, and program variants and pipelines are removed with their identity.
- **The range invariant is unchanged**: in-place splits restore the ordered alternating live/free ranges and the
  byte account still matches `stats()`, coalescing and granularity tests.
- **The exposure boundary, frozen codes and ABI still hold**; `check_vk_exposure`, `check_backend_abi` and the other
  static gates stay green.

## 3. Findings

### 3.1 F1 (P2, performance / scalability) — program withdrawal walked every resident program and pipeline *(fixed)*

**Evidence.** `ContentPrograms::Impl::withdrawProgram` iterated the whole `programs` and `pipelines` maps looking for
rows whose key named the program being withdrawn. `sweepUnheldPrograms` called it once per ended identity, and its
dedup itself used `std::find` over `ended_programs`, so a frame that ended many programs (or a host releasing many
program revisions) paid O(#ended x #resident rows).

**Why.** `G10` / `G11`: withdrawal is keyed by the program identity, and a cache that grows for the session should not
make release quadratic in the resident set. `ProgramKey` and `ContentPipelineKey` already carry the identity; a
secondary index costs one vector entry at compile/build time and makes release per-family.

**Fix.** `program_variants` groups variant numbers by `ContentRef` and `program_pipelines` groups pipeline keys by the
same identity. `ensureProgram` / `buildPipeline` add their newly inserted keys to the index; `withdrawProgram` looks up
only that identity's vectors, erases the rows from `programs` / `pipelines`, and erases the index entries.
`sweepUnheldPrograms` walks one identity per entry in `program_variants`, checks its variants' leases, and calls
`withdrawProgram` once per ended identity. `destroyPrograms` / `destroyPipelines` clear the indexes with their tables.

**Test.** `VkResidencyTest.ReleasingAProgramWithSeveralVariantsDropsEveryVariantAndPipeline` draws one program under
two variants (untextured and textured material), asserts two resident pipelines, releases the program once and asserts
both rows and pipelines are retired, then draws again and asserts both variants are compiled again.

### 3.2 F2 (P2, performance) — `ContentImages::progress` walked every batch's pending uploads on every call *(fixed)*

**Evidence.** `ContentImages::progress` computed `pending` and `pending_bytes` by looping over every batch's pending
map and stand-in array. `FrameDriver` calls `contentNumbers()` at frame open and frame close (and a warm-up calls it
once before and once after), so an upload-heavy frame paid O(#pending uploads) twice per run under the content lock -
the same cost review 55 removed from `ContentGeometry::progressLocked`.

**Why.** `G10`: progress is bookkeeping about rows the table already owns; the totals should move at the one place a
pending entry enters or leaves the batch, and reading them should be O(1).

**Fix.** `ContentImages::Impl` maintains `pending_count_` / `pending_bytes_` through `addPending` / `removePending`.
Every site that adds, publishes, abandons or releases a pending texture or pending stand-in updates them;
`progress()` returns the stored values. The existing `Progress::pending` / `pending_bytes` contract is unchanged.

**Test.** `VkContentImagesTest.PendingTotalsFollowCompletedAbandonedReleasedUploads` records two uploads in one batch
and one in a second, completes the first, releases a resident texture, abandons the second batch, and releases a still
pending texture, asserting the pending and live totals at each step. `TwoTexturesInOneBatchAreBothPendingAndPublished`
also checks the byte total directly.

### 3.3 F3 (P2, performance / scalability) — texture promotion scanned every resident texture to find the same id *(fixed)*

**Evidence.** `ContentImages::batchCompleted` first looked the pending key up exactly (`textures.find(key)`), then, when
a texture was being uploaded for the first time (no exact key), walked the entire `textures` map comparing `id` to find
an earlier revision's row. A frame uploading N distinct first-time textures in one batch therefore paid O(N) segments
per promotion - O(N^2) in the upload batch. `releaseTexture` walked the same table by id.

**Why.** `G10`: the table already keeps one resident row per texture id. Promotion replaces that row by id and release
drops it by id; both are identity lookups, not scans. `Handle` already has a hash (`ContentId.hpp`).

**Fix.** `ContentImages::Impl` keeps `resident_by_id` (`Handle -> ContentRef`) beside the texture table. Promotion uses
the id index to find the row it replaces (same key reuses it; newer revision replaces the key and updates the index;
older revision is retired; a first upload inserts the index row). `releaseTexture` and `sweepUnheldTextures` remove
the index row with the table row, and `destroy` clears it.

**Test.** `VkContentImagesTest.ManyTexturesInOneBatchPromoteAndReplaceByIdentity` uploads twelve distinct textures in
one batch, completes it, checks live count/bytes, sets a new revision on one texture, checks the replacement keeps one
row and updates the totals, then releases it through the index and checks the row count/bytes fall.

### 3.4 F4 (P2, performance) — every slice allocation built a temporary `std::vector<Range>` *(fixed)*

**Evidence.** `MemoryAllocator::Impl::takeAt` built a local `std::vector<Range> replacement`, pushed up to three ranges
into it, then erased/inserted into the block's range list. Every texture image, stream buffer, target attachment,
staging buffer and ring allocation paid a heap allocation for that temporary (plus another allocation whenever the
local vector grew), on the allocation path that content uploads and first frames take.

**Why.** `G10` / `R24`: the pool exists to make slices cheap; carving one from a free range has a fixed shape (exact fit,
leading/trailing remainder, or both). The range list already owns its storage; a temporary container is pure overhead.

**Fix.** `takeAt` overwrites the free range in place: exact fit writes the live range; one remainder writes the live and
inserts one range; both remainders write the leading free and insert a two-element `std::array` (`live`, trailing free).
No temporary container is constructed, and the ordered alternating invariant is unchanged.

**Test.** `VkMemoryAllocatorTest.ExactFitAndLeadingSplitsKeepOneBlockAndReleaseCleanly` allocates two exact halves of a
block, asserts the free bytes reach zero, releases both and asserts they merge back into one whole-block free run.
`VkMemoryAllocatorTest.LinearAndOptimalDoNotShareAGranularityPage` and `FreeNeighboursMergeSoThePoolIsReused`
continue to cover leading splits, coalescing and reuse.

### 3.5 F5 (P3, performance) — `blockOf` and the slice paths walked the block list *(fixed)*

**Evidence.** `MemoryAllocator::Impl::blockOf` linearly scanned `blocks` for the id a slice carries. `map()`,
`release()` and `hostVisible()` each called it, so every upload's mapping, every staging release and every host query
paid O(#blocks) even though ids are monotonic and unique.

**Why.** `G10`: the slice carries a block id; looking a block up by its id is a map lookup. The pool's block count is
small in many scenes but grows with large one-off allocations, and the cost was paid on every slice operation.

**Fix.** `Impl::blocks_by_id` (`uint32_t -> Block*`) is populated in `createBlock` and erased when a wholly empty block
is destroyed in `release`; `blockOf` is a single hash lookup, and `close` clears the index with `blocks`. Block
destruction still locates the vector slot once, which is the cold path.

**Test.** `VkMemoryAllocatorTest.BlocksAreFoundByIdAfterGrowthAndRelease` forces three whole-block allocations (three
blocks), reads `hostVisible` through each distinct block id, releases two (destroying those blocks and their index rows),
releases the third (warm block remains), allocates again and asserts the warm block is reused without a new block, with
the same host-visibility answer.

### 3.6 F6 (P2, performance / scalability) — stream withdrawal rescanned every geometry per stale stream or shape buffer *(fixed)*

**Evidence.** `ContentGeometry::Impl::withdrawStream` called `clearBindings` (a full walk of `geometries`, copying each
affected entry) before erasing one stream. `sweepUnheldStreams` called `withdrawStream` per stale stream, so a frame end
that collected N deleted buffers scanned all geometries N times. `dropUploads(buffer)` also cleared bindings once and
then called `withdrawStream` per matching stream, rescanning geometries for each; `releaseGeometry` called
`dropUploads` once per channel, primitive index and primitive instance buffer of its shape.

**Why.** `G10`: bindings are keyed by the upload they name, and a bulk withdrawal (frame-end sweep or a geometry's
shape release) has one set of readers to clear. Clearing per element turns one pass into a quadratic product of deleted
buffers and resident geometries; the single-stream path is the only one that needs a per-stream predicate.

**Fix.** `eraseStream(iterator)` now owns the table erase, counters and park without touching geometries;
`withdrawStream(iterator)` keeps the single-stream path by clearing that stream's bindings first and then calling
`eraseStream`. `sweepUnheldStreams` collects all stale iterators, builds one set of their entries, calls `clearBindings`
once for all of them and then erases each through `eraseStream`. `dropUploads` has a single-buffer forwarding overload
and a `std::span<const void*>` form that clears all listed buffers' bindings in one pass and erases matching streams in
one pass; `releaseGeometry` collects its shape's channel / index / instance buffer addresses and calls it once.

**Test.** `VkResidencyTest.SweepingDeletedGeometriesWithdrawsEveryStreamAndBinding` uploads six geometries (twelve
streams), drops every geometry and runs an empty frame: the end sweep withdraws all entries, clears their bindings in
one pass and leaves the geometry residency row at zero with twelve retired streams.

## 4. Checked and kept

- **`FrameScratch` eviction** remains a capacity-miss path scanning the cached set table; its capacity is bounded by
  `max_cached_sets` and it runs only when the cache is full and a stale entry exists, so review 56 left its LRU scan
  as the simpler statement of the rule.
- **`ContentImages` sampler cache** remains one hash table keyed by `Sampler`, unbounded only by the device's
  `maxSamplerAllocationCount` ceiling; no eviction was introduced.
- **Sampler/pending map key equality** is unchanged: `SamplerHash` still normalizes zeros, and pending maps still key
  by `ContentRef` / `StreamKey`.
- **`ContentImages::Progress::live` / `live_bytes` and geometry live totals** remain the incremental values from
  earlier passes; only the pending side gained counters.
- **The memory pool's range list still orders and alternates live/free ranges**; `takeAt` writes the same three shapes
  without changing placement or granularity rules.
- **The stream binding-clear predicate still compares shared entry identity** (`named.get()`); pending vs resident
  entries remain separate rows, and `clearBindings` still replaces entries copy-on-write.
- **Frozen diagnostic codes, ABI and `Handles.hpp`** are unchanged; all 18 static gates stay green.

## 5. Verified

- `vn_plugin_gfx_backend_vk` + `test_vk` build clean.
- `test_vk`: **342 cases / 53 suites** (340 passed, 2 environment skips:
  `VkBuiltinProgramTest.ARecycledAddressDoesNotInheritThePreviousInstanceBytes` and
  `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels` - both skip when the allocator does not hand
  the withdrawn address back, so the count between runs is 1 or 2 skips with the same 342 cases).
  New cases: `VkResidencyTest.ReleasingAProgramWithSeveralVariantsDropsEveryVariantAndPipeline`,
  `VkResidencyTest.SweepingDeletedGeometriesWithdrawsEveryStreamAndBinding`,
  `VkContentImagesTest.PendingTotalsFollowCompletedAbandonedReleasedUploads`,
  `VkContentImagesTest.ManyTexturesInOneBatchPromoteAndReplaceByIdentity`,
  `VkMemoryAllocatorTest.ExactFitAndLeadingSplitsKeepOneBlockAndReleaseCleanly`,
  `VkMemoryAllocatorTest.BlocksAreFoundByIdAfterGrowthAndRelease`.
- 18 static gates green: `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`,
  `check_include_hygiene`, `check_comment_blocks`, `check_api_style`, `check_export_annotations`,
  `check_diagnostic_formats`, `check_vk_exposure`, `check_vk_bindings`, `check_vk_buffer_creation`,
  `check_vk_dynamic_states`, `check_vk_layout_literals`, `check_vk_limits`, `check_backend_abi`,
  `check_header_symbols`, `check_public_docs`.

## 6. References

- Code: `src/plugins/gfx_backend_vk/src/internal/{ContentPrograms,ContentGeometry,ContentImages,MemoryAllocator}.cpp`.
- Tests: `tests/test_vk/{ContentImagesTest,MemoryTest,ResidencyTest,StreamSharingTest}.cpp`.
- Design: `.ai/design/vk-backend.md` §2.16 / §2.21 / §3.1.7 / §3.1.10 / §4.3 / §9.1.
- Prior pass: `graphics-2026-12-23-review-55-performance-maintainability-extensibility.md`.
