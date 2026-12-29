# Review 68 — the vk backend: pipeline memo identity, refused fills, batch books and failed-frame rewind

Dated: 2026-12-29. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md`.

Status (2026-12-29): all seven findings are fixed in this batch. No public SDK API, type layout, backend ABI or
core-layer state changed; the modified headers are the backend's `internal/` contracts.

Scope: `src/plugins/gfx_backend_vk/**` and `tests/test_vk/**`, centred on the per-head content planner, program and
pipeline refusal memory, per-driver upload batch books, refused texture uploads and failed-frame layout rewind.

## 1. Method

1. Traced `FrameDriver::resolveFrameHead` through `ContentPlanner::planCommand` / `planFullscreen` ->
   `ContentPrograms` -> `ContentGeometry` / `ContentImages` / `StreamCache`, checking each memo key against what the
   cached object actually depends on.
2. Audited refusal paths after the error/report boundary: what is remembered, what sentence a later frame receives,
   and what work a repeated refusal repeats.
3. Audited upload-batch lifetime against its own contract (`ContentBatch.hpp`: a batch is a frame driver, opened with
   its scratch and closed with it) and the per-frame `endFrame` path.
4. Audited failed-frame undo (`FrameDriver::rewindUnrunFrame`) against `TargetObjects`'s layout records when a target is
   both written and sampled in one frame.
5. Checked the existing identity fields of `PipelineKey` against every construction and reader.
6. Added deterministic tests for each finding and ran the full `test_vk` suite plus the repository's static gates.

## 2. What holds (kept)

- **Publication is still proof-based**: a texture or device-local stream enters the resident table only in
  `batchCompleted` (fence waited) and is parked in `batchAbandoned`; `prepare` records nothing and `record` fails
  nowhere (`§2.21`, `§2.23`).
- **One lock at the frame head**: the frame head still takes `ContentLock` once; the recording path reads only
  `FrameHead` values and takes no cache lock.
- **Content identity is still `ContentRef` / `StreamKey`**: no address-keyed lookup guard came back; `FailedUpload` is
  keyed by the same `(id, revision)` identity as the resident texture table.
- **Release remains two-part**: released entries leave the table immediately and their Vulkan objects park on the
  completion watermark / entry share.

## 3. Findings fixed

### 3.1 F1 (P1, correctness and per-command performance) — pipeline memo key omitted the geometry layout *(fixed)*

**Evidence.** `ContentPlanner::PipelineLookupKey` was `(program identity, compatibility pointer, variant, topology,
instanced)`, while one `PipelineMemoEntry` carried a single `geometry_layout` snapshot that a hit verified. Two commands
alternating two vertex layouts used the same key, so each command overwrote the snapshot; every lookup missed,
rebuilt the pipeline key and called `ContentPrograms::ensureContentPipeline` again. `pipeline_resolutions` grew with the
command count and the memo was doing nothing in exactly the multi-layout content set it claimed to serve.

**Why.** `G4` / `G10` / `G11`: a memo key must name everything the cached value depends on. A snapshot checked after a
lookup turns a varying recipe into a same-key overwrite and leaves a witness that lies. The key must carry the vertex
layout (the geometry's non-empty channels with locations and component counts, plus the four instance-matrix columns
when instanced) directly.

**Fix.** `PipelineLookupKey` now holds the `VertexLayoutKey` itself (and the draw kind). `resolveContentPipeline`
builds the key in one reused `ContentPlanner::pipeline_key_scratch_` so a steady lookup still allocates no vector; the
hash mixes the layout slots and kind. A hit no longer needs the layout snapshot, only the compatibility snapshot check
against the key's pointer. `PipelineMemoEntry` also stores a refused recipe's failure and sentence.

**Test.** `VkUniformRingTest.AlternatingVertexLayoutsResolveOnePipelineEachPerHead` alternates two custom-channel widths
across eight commands: `pipeline_resolutions` delta is 2 per head (and 2 on the next head), not 8; the picture is
checked red at the centre. The earlier single-layout chunk cases keep their delta of 1.

### 3.2 F2 (P1, correctness and diagnostics) — failed compiles lost their reason and stage-missing pipelines were not remembered *(fixed)*

**Evidence.** `ContentPrograms::ProgramEntry::failed` existed, but `ensureProgram` returned `nullptr` for an existing
failed row without writing `why`. A later frame therefore reported the generic "could not be compiled" instead of the
glslang or stage-list cause. In `buildPipeline`, `StageMissing` returned before the `refused_pipelines` lookup/insert,
so a missing stage was re-evaluated on every pipeline resolution and never joined `program_pipelines`; the planner's
program and pipeline memos also cached only successes, so a failed recipe was re-resolved per command in one head.

**Why.** `G4` / `G11`: a refused result is an answer too, and one failed state should cost one attempt and keep one
sentence until its key changes or its program is withdrawn.

**Fix.** `ProgramEntry::failure` stores the failed compile's sentence and the existing-row branch copies it to `why` on
every lookup. `ProgramMemoEntry` (`{entry, failure}`) and `PipelineMemoEntry` (`{pipeline, compatibility, handle,
borrowed_by, failure, why}`) memoize both success and refusal per head; `tryPipelineMemo` returns a remembered refusal
without reaching `ContentPrograms`. `buildPipeline` now checks the pipeline cache, then `refused_pipelines`, then the
stage requirement, and stores both `StageMissing` and `DriverRefused` through one `rememberRefusal` body that also
records the key in `program_pipelines`, so `withdrawProgram` clears both kinds.

**Tests.** `VkContentProgramsTest.AFailedCompileAndAMissingStageKeepTheirReason` checks the failed row keeps its
sentence and a stage-missing pipeline keeps `StageMissing` with the same sentence. In `VkContentDrawTest`,
`AFailedProgramAndPipelineRecipeAreResolvedOncePerHead` runs three commands of a failed program and three commands of a
fragment-only content program: `program_resolutions` is 1 for the failed program and `pipeline_resolutions` is 1 for the
stage-missing recipe (the other counter stays 0/1 as expected), and the next frame resolves each once again.

### 3.3 F3 (P1, lifetime correctness) — failed-frame rewind left a written-then-sampled target in an attachment layout *(fixed)*

**Evidence.** `rewindUnrunFrame` reset this frame's own targets with `TargetPass::rewind()` (to `Undefined`) and only
then replayed `recording_.moved_layouts` in reverse. A target that pass 1 wrote (`ColorAttachment`) and pass 2 sampled
as a full-screen source logged `previous = ColorAttachment`, so after a failed submit the log put `ColorAttachment`
back over `Undefined` while the image was still marked fresh. The image had never been written by the failed frame.

**Why.** `G6` / `G10` / `P17`: the rewind answers for commands that never ran. The moved-layout log holds exact
pre-move records for images this frame does NOT own; for an image this frame owns, its final answer must be the
own-target reset to `Undefined`. Restore order is therefore log first, own-target reset last.

**Fix.** `FrameDriver::rewindUnrunFrame` replays `moved_layouts` in reverse first and then calls every pass target's
`rewind()`; external sources and lender depths still get their exact pre-frame record, while every image this frame owns
ends `Undefined` (fresh).

**Test.** `VkContentDrawTest.AFailedFrameThatSamplesItsOwnTargetLeavesItUndefined` warms up a two-pass frame (write
source, full-screen sample source into destination), refuses the next submit, and asserts the source record is fresh and
every colour/depth layout is `Undefined`, then runs the frame normally and reads the red copy. The old order leaves the
source's colour layout non-`Undefined`.

### 3.4 F4 (P1, performance/resource defect; backlog T71) — a refused texture upload was retried every frame *(fixed)*

**Evidence.** `ContentImages::viewFor` had no per-revision refusal fact: when `createTextureImage` or `prepareUpload`
failed, the entry was discarded and the next frame rebuilt the image, device memory, view, staging buffer and refused
`vkAllocateMemory` again. T71 existed for exactly this trigger and was reached by this review.

**Why.** `G6` / `G11`: a refused fill is the same lifecycle asymmetry the instance stream already solved with
`StreamEntry::failed`; under sustained memory pressure the repeated device work is the cost, and a remembered sentence
also keeps the host diagnosis stable.

**Fix.** `ContentImages::Impl::FailedUpload` stores `{weak source, reason}` under `ContentRef` in `failed_textures`.
`viewFor` checks it after the resident lookup and before creating a batch entry or any object, returning the stored
sentence. Failures from either prepare step share one `remember_failure` lambda and never alter `builds`, `live`, or
`pending`. The row is cleared by `releaseTexture` (the explicit host retry door), by the unheld sweep when the source
ended/moved past its revision, and by `destroy`.

**Tests.** `VkContentImagesTest.ARefusedUploadIsRememberedUntilReleaseOrNewRevision` asserts a repeated lookup pays no
allocator block and gets the same sentence, a new revision retries, clearing the injection alone does not clear the
memory, and `releaseTexture` restores service. `VkResidencyTest.ARefusedTextureUploadRecordsNothingSoTheFrameNamesNoDestroyedImage`
now additionally asserts repeated refused frames do not reach the block creator, and recovers through
`releaseContent(texture)`.

### 3.5 F5 (P2, performance and contract consistency) — upload batch books were erased every frame *(fixed)*

**Evidence.** `ContentImages::batchCompleted` / `batchAbandoned` and `StreamCache::batchCompleted` / `batchAbandoned`
erased `batches[batch]` after settling a frame, so the next upload built a fresh book (maps/vectors) even though
`ContentBatch.hpp` says a batch is a driver's book opened with its scratch and closed with it. `ContentCaches::closeUploadBatch`
also only dropped the image book; the stream cache had no close-batch counterpart.

**Why.** `G1` / `G6` / `G14`: the batch id describes a driver, and its book's lifetime should follow the driver, not
one frame or one upload. The frame end should settle contents, not destroy the container that exists to be reused.

**Fix.** Both units materialize their book on the first upload via `batchBook(batch)`, clear its contents/staging/retired
vectors in `batchCompleted` / `batchAbandoned`, and leave the map entry in place. `ContentCaches::closeUploadBatch` now
drops both books; `ContentGeometry::closeBatch` forwards to `StreamCache::closeBatch` (and both close paths abandon any
unproven work before erasing). `Progress::batch_books` in both units counts creations as the deterministic witness.

**Tests.** `VkContentImagesTest.ABatchBookIsReusedAcrossFramesAndDroppedByCloseBatch` and
`VkResidencyTest.AStreamBatchBookIsReusedAcrossFramesAndDroppedByCloseBatch`: one batch over two completed frames keeps
`batch_books == 1`; after `closeBatch` and a new batch upload it becomes 2.

### 3.6 F6 (P2, consistency/performance) — the full-screen path bypassed the per-head program and pipeline memos *(fixed)*

**Evidence.** `planFullscreen` did not take the frame head, incremented `program_resolutions_` directly for both the
fragment and built-in vertex programs, and called `ensureFullscreenPipeline` directly. Two full-screen packets sharing
the same fragment program resolved it twice per packet and pipeline resolution was not counted at all, contradicting
§2.16's per-head recipe memo claim.

**Why.** `G1` / `G6` / `G11`: both draw kinds share the frame head and the same cache units; one resolution rule and
one witness are simpler and make the full-screen path benefit from the same memo.

**Fix.** `planFullscreen` takes `FrameHead&`, calls `openHead(head)`, resolves both programs through `resolveProgram`,
and uses `resolveFullscreenPipeline` over the same `PipelineMemoEntry` keyed by draw kind `Fullscreen` (empty vertex
layout, canonical topology). `RecordingNumbers::pipeline_resolutions` now includes full-screen lookups.

**Test.** `VkContentDrawTest.AFullscreenRecipeIsMemoizedOncePerHead` has two packets in one pass: each head resolves 2
programs (fragment + built-in vertex) and 1 pipeline, and the next head repeats those deltas instead of resolving per
packet; the copied picture is checked.

### 3.7 F7 (P2, dead identity surface) — `PipelineKey` carried three never-read identity fields *(fixed)*

**Evidence.** `depth_sampleable`, `sampled_color_count` and `sampled_depth_count` were always assigned false/0 in both
`ensureContentPipeline` and `ensureFullscreenPipeline`, never read by the builder, yet participated in equality, hashing
and the audit table text.

**Why.** `G1` / `G4` / `G8`: an identity key should name only what the compiled object depends on; dead fields make the
key lie about its contract and invite a future reader to populate one of them without a consumer.

**Fix.** Removed the three fields from `DrawState.hpp`, `PipelineKey::operator==`, `PipelineKeyHash` and the
`keyAuditTable()` `PipelineKey` line in `DrawState.cpp`. The header note now lists only the real identity inputs
(draw kind, program + revision, vertex layout, compatibility, variant, topology).

**Test.** The key/audit tests in `BackendMechanismTest` continue to pass; compilation proves no reader/setter remained.

## 4. Checked and left alone

- **`MemoryAllocator` success report pair**: on an `Ok` report `free_bytes` / `largest_free_run` stay 0 because the
  success path copies the running counters without walking free runs; the reporting consumer only uses `Ok` to re-arm
  episodes, and populating those fields would add a pool walk to every allocation (the T125 cost). Left as the existing
  cost trade rather than changing allocator hot-path accounting for a diagnostic no consumer reads on `Ok`.
- **`FrameHead::SlotStorage` retained slots**: entries above the live count keep their capacity until reused, which is
  the head's stated storage-reuse rule; no live object is held there.
- **`DescriptorSetCache` stale sets after resource destruction**: the cache keys handles and sweeps on its 600-frame
  retention policy; rewriting invalidation would be the descriptor-indexing/T69 design, out of this batch.
- **Backlog T101 / T103** remain open trigger-gated items in `.ai/backlog/graphics.md`; this batch does not change their
  geometry/stream retry or partial-upload designs.

## 5. Verified

- `cmake --build build --target test_vk -j8` clean.
- `build/bin/test_vk --gtest_brief=1`: **388 tests / 56 suites, 386 passed, 2 environment skips** in the last run
  (`VkBuiltinProgramTest.ARecycledAddressDoesNotInheritThePreviousInstanceBytes`,
  `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels` - allocator did not hand the withdrawn address
  back).
- Static gates green: `check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`, `check_doc_symbols.py`,
  `check_public_docs.py`, `check_api_style.py`, `check_include_hygiene.py`, `check_export_annotations.py`,
  `check_comment_blocks.py`, `check_header_symbols.py`, `check_backend_abi.py`, the `check_vk_*` gates, and
  `git diff --check`.

## 6. References

- Code: `ContentPlanner.{hpp,cpp}`, `ContentPrograms.{hpp,cpp}`, `ContentImages.{hpp,cpp}`, `StreamCache.{hpp,cpp}`,
  `ContentGeometry.{hpp,cpp}`, `ContentCaches.{hpp,cpp}`, `ContentBatch.hpp`, `DrawState.{hpp,cpp}`,
  `FrameDriver.{hpp,cpp}`, `DeviceReports.hpp`.
- Tests: `ContentProgramsTest.cpp`, `ContentImagesTest.cpp`, `ContentDrawTest.cpp`, `RingTest.cpp`,
  `ResidencyTest.cpp`, `StreamSharingTest.cpp`.
- Design: `.ai/design/vk-backend.md` §2.16, §2.21, §2.22, §6.17, §6.21, T13/T15/T38/T39/T40.
- Backlog: `.ai/backlog/graphics.md` (T71 closed and removed).
