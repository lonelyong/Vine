# Review 70 — the vk backend: key completeness, resolve bounds and window edges

Dated: 2026-12-29. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md`.

Status (2026-12-29): twelve findings are fixed in this batch; two window items are left trigger-gated in
`.ai/backlog/graphics.md` (`T125`-`T126`). No public SDK API, type layout, backend ABI or core-layer state changed; the
modified headers are the backend's `internal/` contracts.

Scope: `src/plugins/gfx_backend_vk/**` and `tests/test_vk/**`, covering the content frame head, the persistent cache
and descriptor-set keys, the target table, the dynamic-rendering entry, driver timing, Probe bring-up and the cache
file write path.

## 1. Method

1. Traced the frame-head memo keys against their persistent `ContentPrograms` keys and against the values each cache
   entry actually stores: target compatibility, vertex layout, descriptor image info, ring generation.
2. Followed a full-screen packet from claim -> read-set resolution -> head planning/import upload -> recording, checking
   which resources are uploaded before the recorder can decide whether the draw is recordable.
3. Audited every fallible cache-file and target-table path for contract wording versus failure behavior, including
   `ReportOnce` episode coverage and diagnostic accuracy.
4. Checked `DynamicRendering`'s resolve/store rule against per-attachment roles and hand-built attachment sets.
5. Checked device-wide capabilities against per-driver machinery (timestamps) and per-window host paths (Probe bring-up,
   host-side idle waits, surface loss, XCB reconnect).
6. Added deterministic witnesses for each fix and ran `test_vk` plus the repository's static gates.

## 2. What holds (kept)

- **One content lock at the frame head**, with recording reading resolved values only (§2.16, C3).
- **Identity-keyed caches** (`ContentRef` / `StreamKey` / `ContentRef` texture keys) with `ContentParkFn` retirement;
  no address-keyed lookup guard was reintroduced.
- **Publication proof**: streams, textures and geometry claims become resident only on completion evidence.
- **One image/buffer factory** and the BarrierPlan layout table: the new reserve/store rules still read the table's rows.

## 3. Findings fixed

### 3.1 F1 (P2, identity/efficiency) — pipeline memo keyed compatibility by target address *(fixed)*

**Evidence.** `ContentPlanner::PipelineLookupKey` held `const RenderPassCompatibility* compatibility` and hashed its
pointer; `PipelineMemoEntry` stored a second value snapshot only to catch a changed record at the same address. Two
different off-screen targets with the same shape missed each other, so a frame drawing into both reached
`ContentPrograms::ensureContentPipeline` twice (the persistent cache returned the same pipeline, but the per-head memo
witness grew by 2 and rebuilt the key/hash per target).

**Why.** G1/G4/G10: a recipe's identity is its value, not the address of a record that happens to carry it. The pointer
also leaked a target-lifetime address into a memo row that already had the value snapshot.

**Fix.** `PipelineLookupKey` stores `RenderPassCompatibility` by value; `PipelineLookupHash` hashes its formats,
depth, samples and device formats; `PipelineMemoEntry` drops the duplicate snapshot; `tryPipelineMemo`/store helpers no
longer take a compatibility parameter. `resolveContentPipeline` / `resolveFullscreenPipeline` assign the value from the
target's compatibility (the scratch key's vectors are reused across frames).

**Test.** `VkUniformRingTest.TwoTargetsWithOneShapeShareOnePipelineMemoEntry`: two same-shape targets share one program,
one pipeline, one material pack and one content-set reuse, and both read the rendered picture.

### 3.2 F2 (P2, wasted uploads / duplicated rule) — a full-screen source did not bound import uploads *(fixed)*

**Evidence.** `FrameDriver::resolveFrameHead` called `resolveImports` for every full-screen packet whose recipe built,
and `ContentPlanner::resolveImports` only capped imports at `kFullscreenSamplerBindings` (5). A source with four colours
plus a readable depth fills all five bindings, yet the import was uploaded before `recordFullscreen` reported that it had
no binding; a packet with no built source (or an over-wide source) likewise uploaded imports/stand-ins for a draw that
could never record. The target picture-set rule was also written separately in `FrameDriver::recordPass` and
`ContentDraw::recordFullscreen`.

**Why.** G1/G3/G10: the head knows which source was claimed, so it can bound the work; a source picture set should be
one value shared by the head and recorder.

**Fix.** `ContentDraw::FullscreenSource::fromTarget(const TargetObjects&)` owns the colour views plus the sampleable
depth picture (when the ABI leaves a binding for it and the target owns a readable picture). `FrameDriver` uses it in
`recordPass` and in `resolveFrameHead`: when the source is absent, unreadable or wider than the ABI, the head skips
frame stand-ins and imports; otherwise it computes `slot_capacity = kFullscreenSamplerBindings - used` and calls
`resolveImports(inputs, slot_capacity, ...)`. `resolveImports` reports `vk.content.screen_import_skipped` when a
declaration exceeds the source's free bindings and never uploads that texture.

**Tests.** `VkContentDrawTest.AFullscreenDrawWithoutABuiltSourceUploadsNoImports` (unbuilt source, zero texture
uploads) and `AFullscreenImportTheSourceLeavesNoBindingForUploadsNothing` (four colours + readable depth, zero uploads,
one `vk.content.screen_import_skipped`). Existing four-colour source tests still report their own causes.

### 3.3 F3 (P2, data loss / concurrency) — a failed cache-file rename deleted the valid cache first *(fixed)*

**Evidence.** `PipelineCacheFile::write` renamed the temporary file onto the target; on any error it removed the target
and retried the rename. That path is normal on Windows, but also ran on unrelated POSIX rename failures (for example an
existing directory at the cache path, or a permissions error when the directory was writable enough to delete the target
but not replace it). A failed write could therefore destroy the previous valid cache, and two writers could delete each
other's freshly renamed file.

**Why.** G4/G10: the header promises a failed write leaves what was there before; delete-then-rename is not a replacing
write.

**Fix.** `replaceFileAtomically` uses `MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)` on Windows and
`std::filesystem::rename` on POSIX. A failed replacement removes only the temporary file and returns false; the existing
target is never removed first.

**Test.** `VkPipelineCacheFileTest.AFailedReplacementLeavesTheExistingPathAlone` (a directory at the cache path survives
a refused write and no temporary file remains).

### 3.4 F4 (P2, key completeness) — descriptor-set cache omitted layout and ring buffer *(fixed)*

**Evidence.** `DescriptorSetCache::SetKey` stored only view/sampler handles, the shadow pair and the full-screen flag,
while `buildContentSet`/`buildFullscreenSet` write the full `VkDescriptorImageInfo` (including `imageLayout`) and bind
the current ring buffer for dynamic UBOs. Current callers always pass `SHADER_READ_ONLY` and clear the cache when the
ring changes, so the hole was latent, but the key was documented as "the binding value" and did not contain it.

**Why.** G4/G10: a cache key must name every input the cached value depends on; otherwise a future caller (or a missed
ring clear) receives a set whose descriptors name another layout/buffer.

**Fix.** `SetKey` carries `layouts` per slot and `ring_buffer`; hash and equality include both; `keyOf` copies
`slots[slot].imageLayout` and the ring buffer.

**Test.** `VkFrameScratchTest.ASetKeyIncludesTheImageLayout` (same view/sampler with another layout builds a second set
and each layout maps to its own cached set).

### 3.5 F5 (P2, latent sample loss) — resolve store policy was role-wide instead of per attachment *(fixed)*

**Evidence.** `DynamicRendering::beginRendering` set `colour_resolved = !attachments.picture.empty()` (and
`depth_resolved = depth_picture.present()`, which tests the image handle) and downgraded every attachment's store to
`DontCare` when true. `colorAttachmentInfo`/depth resolve fields used the actual resolve VIEW. A picture role with an
image but no view (or a shorter role) left an attachment unresolved while discarding its sample buffer.

**Why.** G4/G10: only the attachment whose resolve view exists has a resolver consuming its contents; unresolved
samples must be stored.

**Fix.** The store decision is per attachment from `attachments.picture.viewAt(index) != VK_NULL_HANDLE`; depth uses
`attachments.depth_picture.view != VK_NULL_HANDLE` for both `resolveMode` and `storeOp`.

**Tests.** `AttachmentOpsTest.AColourWithoutAResolveViewKeepsItsStore` and
`ADepthWithoutAResolveViewKeepsItsStore` (a captured rendering info asserts `DontCare` only for the resolved entry and
`Store` for the entry without a resolve view).

### 3.6 F6 (P2, advertised feature mismatch) — borrowed drivers never got a timestamp query pool *(fixed)*

**Evidence.** `DeviceCore::probeCapabilities` created the timestamp pool only on `core_.session`; extra drivers created
through `createDriverScratch` or `Device::createFrameDriver` called `create()` / `createScratch()` but never
`ensureTimestampQueries(2)`. `recordFrame` only attempted to grow the pool when `timestamps_` was already true, so
borrowed drivers answered `FrameReport::timing` disengaged forever while the device advertised `GpuTimings`.

**Why.** G4/G11: a device feature and the per-frame report that carries it must agree for every driver.

**Fix.** `FrameDriver::createScratch` creates the driver's initial two-query pool when
`queueWritesTimestamps(owner_.timestamp_valid_bits, owner_.timestamp_period)`.

**Test.** `VkPassTimingTest.ABorrowedDriverReportsItsOwnFrameTiming` (a borrowed driver reports its two named pass
spans when the feature is advertised).

### 3.7 F7 (P2, diagnostic flood) — target build/resize allocation failures bypassed episode gating *(fixed)*

**Evidence.** `TargetTable::ensureLocked` built `vk.target.build_failed` / `vk.target.resize_failed` diagnostics
directly when `sink` existed, rather than through the `episodes_` `ReportOnce` path used by every other target refusal.
A frame retrying a target whose attachments cannot be allocated emitted the same error every ensure.

**Why.** G4/G11: the repository's rule is one report per episode, ended where the condition ends; a persistent failure
must not flood the host report channel.

**Fix.** `BuildCause` gains `BuildFailed` and `ResizeFailed`; the failures use `refuseTarget(episodes_[...], ...)`;
successful rebuild/resize re-arms the matching episode.

**Test.** `VkMemoryFailureTest.ARepeatedTargetBuildFailureReportsOncePerEpisode` (two failed ensures produce one
`vk.target.build_failed`; a successful build re-arms it for the next failure).

### 3.8 F8 (P3, contract drift) — `ShaderCompiler` promised `out` untouched on failure *(fixed)*

**Evidence.** Both `compileStage` declarations documented `out` as untouched on failure, while `compileWithDefines`
resets `out.words`, `out.input_locations` and `input_locations_known` at entry, and `VertexInputTest` pins that
clearing.

**Why.** G4: the header is the contract; a lying doc leads a caller to rely on a stale module surviving a failed
compile.

**Fix.** Header docs state that `out` is cleared on failure (empty words, unknown input metadata), matching the
implementation and the existing test.

### 3.9 F9 (P2, Probe promise) — surface creation/attach failure silently degraded a Probe session *(fixed)*

**Evidence.** `DeviceWindows::createSurfaces` / `attachSurfaces` reported a `Warning` and called `stopPresenting()`
regardless of `ownsWindow()`. `prepare()` correctly fails a Probe session when no surface extension exists, but a
surface that failed to create later left `initialize()` true, `capabilities().presentation == false` and no picture.

**Why.** G3/G4: a Probe device promised a window; the same refusal must not change from fatal to a warning one step
later.

**Fix.** Both functions return bool; a Probe failure reports `Error` / `InitFailed` and returns false, and
`SessionOpen::run` fails bring-up. Handle sessions keep the warning + off-screen degradation.

### 3.10 F10 (P3, report accuracy) — `PipelineCacheReport::loaded_bytes` counted a read before hand-over *(fixed)*

**Evidence.** `SessionOpen::loadPipelineCache` set `cache_books.loaded_bytes = initial_pipeline_cache_.size()` right
after decoding. If `open()` failed later before `ContentPrograms::create` passed the blob to `vkCreatePipelineCache`
(for example a layout creation failure), the report kept non-zero loaded bytes beside `preload_handed == false`.

**Why.** G4: the report promises "accepted from the file and handed to `vkCreatePipelineCache`".

**Fix.** `finishBooks` sets `loaded_bytes = preload_handed ? initial_pipeline_cache_.size() : 0`.

### 3.11 F11 (P3, contract drift) — `FrameTimeline` claimed open frames hold the completion watermark *(fixed docs)*

**Evidence.** `FrameTimeline::begin` documented an unspent token as holding the completion watermark back, while
`SubmissionTimeline::updateWatermark` computes it solely from `unproven_` submissions and `RetirementQueue::retirePoint`
only from `submissions()`; open frame tokens are not consulted. Parks with an empty `named` handle rely on the frame's
own submission/waits rather than an implicit open-frame check.

**Fix.** The header now states that the open-token set is frame bookkeeping, not completion evidence; retirement is
dated by `SubmissionTimeline` and named shares.

### 3.12 F12 (P2, graph invariant) — a live lender could be rebuilt as a borrower *(fixed, backlog `T124`)*

**Evidence.** `TargetTable::ensureLocked` rejected a borrower whose already-built lender borrowed in turn, and a
self-borrow by name, but nothing checked the reverse edge when an already-borrowed-from target rebuilt into a state
that could no longer lend. With A borrowing B and B rewired to borrow C, B.`built()` was true through C while
B.`depthAttachmentView()` / `depthPictureView()` answered null for A; A could record with a null depth attachment and
its layout write forwarded through B to C. The same null attachment followed when B dropped its depth or declared a
multisampled depth unread.

**Why.** `G1` / `G4`: a borrow edge means the borrower attaches the lender's OWN picture, so a live lend edge requires
that record to keep an attachable depth picture. The one live `depth_lender` edge is the fact to read; a second
reverse-dependency book could drift from it.

**Fix.** After `planTarget` / `borrow_moved` decides a Rebuild, `TargetTable::ensureLocked` checks whether the new
state owns an attachable depth picture (`lender == nullptr`, depth present, single-sampled or a multisampled readable
picture). If it does not, it scans the live records' `depth_lender` edges under the map lock for one pointing at this
record; if one exists, the rebuild is refused with `BuildCause::BorrowSourceInUse` / `vk.target.borrow_source_in_use`
(one `ReportOnce` episode, re-armed on the next allowed ensure) and the target keeps its existing record. The scan runs
only on a rebuild that would stop lending, never on a steady frame.

**Witnesses.** `VkContentTargetTest.ALenderWithALiveBorrowerCannotBecomeABorrower` (borrowing in turn is refused, one
episode re-arms after the borrower is released, then the lender borrows its source) and
`ALiveBorrowerKeepsItsLendersOwnedDepthPicture` (a multisampled unread rebuild that would drop the lent picture is
refused, then succeeds after release).

## 4. Checked and left trigger-gated

- **Host-side window waits and surface loss (`T125`)**: `WindowTarget::setWindowHandle` -> `destroySwapchainWhenIdle`
  calls `vkDeviceWaitIdle` outside the device body gate / queue-submit lock; `WindowTarget::acquire` does not classify
  `VK_ERROR_SURFACE_LOST_KHR` as `Lost`/reattach-needed. Needs a device-provided idle/wait seam and a shared surface-lost
  state; backlog `T125`.
- **XCB reconnect lifetime (`T126`)**: `WindowSystem::Impl::openXcb` closes/reloads a connection that live
  `VkSurfaceKHR`s still name. Needs per-connection surface tracking/retention; backlog `T126`.
- **Target allocation failure episodes for resize** use the same `ReportOnce` path as build failures; build has the
  dedicated witness, resize shares the mechanism.
- **`MemoryAllocator` fresh-block `Internal` branch** and `ReadbackStaging` failed-wait teardown remain as previously
  noted unreachable/driver-loss-bounded paths; no new trigger.

## 5. Verified

- `cmake --build build --target test_vk -j8` clean.
- `build/bin/test_vk --gtest_brief=1`: **402 tests / 56 suites, 400 passed, 2 environment skips** in the last run
  (`VkBuiltinProgramTest.ARecycledAddressDoesNotInheritThePreviousInstanceBytes` and
  `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels` - the allocator did not hand the withdrawn
  addresses back).
- Static gates green: `check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`, `check_doc_symbols.py`,
  `check_public_docs.py`, `check_api_style.py`, `check_include_hygiene.py`, `check_export_annotations.py`,
  `check_comment_blocks.py`, `check_header_symbols.py`, `check_backend_abi.py`, all `scripts/check_vk_*.py`, and
  `git diff --check`.

## 6. References

- Code: `ContentPlanner.{hpp,cpp}`, `ContentDraw.{hpp,cpp}`, `FrameDriver.{hpp,cpp}`, `PipelineCacheFile.{hpp,cpp}`,
  `DescriptorSetCache.{hpp,cpp}`, `DynamicRendering.{hpp,cpp}`, `TargetTable.{hpp,cpp}`, `ShaderCompiler.hpp`,
  `FrameTimeline.hpp`, `DeviceWindows.{hpp,cpp}`, `DeviceLifecycle.cpp`.
- Tests: `RingTest.cpp`, `ContentDrawTest.cpp`, `PipelineCacheTest.cpp`, `FrameScratchTest.cpp`, `AttachmentOpsTest.cpp`,
  `PassTimingTest.cpp`, `MemoryTest.cpp`, `ContentTargetTest.cpp`.
- Design: `.ai/design/vk-backend.md` §2.16, §2.18, §3.1.3, §3.1.4, §3.1.6, §3.1.9, §3.1.12, §3.1.13, T45-T52.
- Backlog: `.ai/backlog/graphics.md` T125-T126.
