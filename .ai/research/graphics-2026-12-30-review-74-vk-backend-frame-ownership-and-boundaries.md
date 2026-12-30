# Review 74 — the vk backend: frame-transaction ownership, source eligibility and boundary truth

Dated: 2026-12-30. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md`.

Status (2026-12-30): all findings in this batch are fixed. No public SDK API, type layout, plugin ABI or value layout
changed; the modified headers are the backend's `internal/` contracts.

Scope: `src/plugins/gfx_backend_vk/**` and `tests/test_vk/**`, with a design pass over the frame transaction,
upload-batch settlement, full-screen source eligibility, session boundaries, swapchain failure state, readback
staging, pipeline/sampler allocation failure and the memory pool's block creation.

## 1. Method

1. Followed every exit of `executeFrame` / `prepareFrame` after the frame head may record uploads, checking that the
   upload batch is settled exactly once and that no failure path can return with pending copies.
2. Checked each frame-level refusal and per-target conflict episode across a session boundary (`shutdown()` +
   `initialize()`) and compared it with the `ReportEpisodes::rearmAll` contract.
3. Traced a full-screen packet through claim, source lookup, head resolution and recording, looking for rules duplicated
   between the head and the recorder and for device work performed before a draw is known to be recordable.
4. Audited the `FrameHead` storage witness against the stated "growth only when capacity is short" rule.
5. Audited failure-state cleanup and allocation-failure paths: `ensureCompletionFence`, `Swapchain::create`,
   `Device::initialize` after a lost-device teardown refusal, `PipelineStore` / `PipelineBuilder`, `SamplerCache`,
   `MemoryAllocator::createBlock`, `ReadbackStaging::open`, and `noexcept` declarations on allocating helpers.
6. Added deterministic witnesses for each fix and ran `test_vk` plus the repository's static gates.

## 2. What holds (kept)

- **One content lock at the frame head** (`ContentLock`) and recording over resolved values only (§2.16, C3).
- **One publication rule** for uploads (`batchCompleted` / `batchRefused` / `batchUnproven`) with pending books keyed by
  content identity and driver-scoped batches (§2.21).
- **One full-screen picture-set value** (`FullscreenSource`) shared by the planner and recorder (§2.16).
- **One frame workspace/transaction** (`FrameRun`) opening claims, admissions, head/recording and books in order and
  releasing them in reverse on every exit (§2.20).

## 3. Findings fixed

### 3.1 F1 (P1, leak / stale pending content) — failed completion-fence acquisition skipped frame cleanup *(fixed)*

**Evidence.** `FrameDriver::submitFrame` returned false when `ensureCompletionFence()` failed without reporting a
diagnostic, rewinding the frame or settling the upload batch; `submitWarmupBatch` returned `Refused` without a
diagnostic. The window image stayed held, target layout records stayed advanced and pending uploads could be reused by a
later frame although their copies never ran. The pre-fence and submit-refused paths had separate cleanup verbs
(`ContentCaches::abandonFrame` versus `endFrame(..., Refused)`), which is what let the path drift.

**Why.** G1/G3/G10: settlement is one transaction obligation; a failure exit must be impossible to add without settling
it, and a frame that never reached the queue must rewind and report its own cause.

**Fix.** `FrameRun` now arms the upload-batch settlement before the frame head may record copies and settles exactly once
(`Completed` / `Refused` / `Unproven`); an armed run that exits early settles `Refused` in its destructor.
`ContentCaches::abandonFrame` was deleted in favour of the single `endFrame` verdict. A failed fence acquisition reports
`vk.frame.fence_failed` through `reportFenceFailure`, rewinds (`rewindUnrunFrame`), refuses the batch and returns false
(off-screen frame or window frame); the warm-up reports the same code and refuses its batch. `Device` gains the
`refuseNextCompletionFence()` test door, consumed by one fence acquisition.

**Tests.** `VkPrepareUploadTest.AFrameWhoseCompletionFenceFailsPublishesNothingAndTheNextFrameUploadsAgain` (one
`vk.frame.fence_failed`, no `vk.frame.did_not_complete`, target fresh / `Undefined`, next frame uploads 2 streams + 1
texture and paints the texel), `VkPrepareUploadTest.APrepareWhoseCompletionFenceFailsReportsAndTheNextFrameUploadsAgain`
(warm-up, no `prepare.batch_not_run`, next frame uploads again) and
`VkWindowPresentTest.AFrameWhoseSubmitIsRefusedAnswersLostAndTheNextOnePresents`' fence arm (`Lost`, diagnostic, next
frame presents).

### 3.2 F2 (P2, wasted device work / refusal order) — a full-screen source that cannot record still resolved stand-ins *(fixed)*

**Evidence.** After a successful `planFullscreen`, `resolveFrameHead` unconditionally called `resolveFrameTextures`
before checking whether the source record was built, had a picture and fit the ABI; the imported-texture upload was
bounded, but the 1x1 stand-ins were still built for a packet the recorder refuses. Separately, `recordFullscreen`
checked `stand_in_view` before `color_count > kFullscreenSamplerBindings`, so a missing stand-in masked the source's
real over-wide cause.

**Why.** G1/G4/G10: source eligibility is one fact owned by `FullscreenSource`; the head and recorder must share one
predicate, and the refusal must name the cause that actually stops the draw.

**Fix.** `ContentDraw::FullscreenSource` exposes `hasPicture()` and `fitsAbi()` next to `samplerBindingCount()`; the head
skips frame stand-ins and imports when either is false, and `recordFullscreen` checks `hasPicture()`, then `fitsAbi()`,
then the stand-in. The same width rule now has one owner shared by both sides.

**Tests.** `VkContentDrawTest.AFullscreenDrawWithoutABuiltSourceUploadsNoImports` (allocation witness unchanged, zero
uploads), `VkDeferredTest.AFullscreenSourceWithMoreColoursThanTheAbiIsRefused` (writer warmed, allocation witness
unchanged for the over-wide copy, one `screen_source_too_wide`, zero `screen_import_skipped`) and
`VkContentDrawTest.ATooWideFullscreenSourceIsRefusedBeforeTheStandInCheck` (recorder direct probe with null stand-in).

### 3.3 F3 (P2, session boundary) — rebuilt session inherited refusal silence and target conflicts *(fixed)*

**Evidence.** `FrameDriver::create()` re-armed only `PrepareForeignTarget`; the other `FrameCause` episodes and the
`claim_conflicts_` set survived `shutdown()` + `initialize()`. A refusal already reported before the rebuild stayed silent
in the new session, and an old target address could suppress a new conflict report after address reuse.

**Why.** G1/G4: `ReportEpisodes::rearmAll()` is the documented session-boundary reset; episode state describes one
session's answers.

**Fix.** `FrameDriver::create()` calls `episodes_.rearmAll()` and clears `claim_conflicts_`.

**Test.** `VkContentDrawTest.ASessionRestartReportsItsFirstRefusalAgain` (two frames in session one emit one
`vk.content.screen_no_source`; after rebuild the first frame emits the second).

### 3.4 F2 (P2, witness accuracy) — `storageGrows()` counted fills that fit retained capacity *(fixed)*

**Evidence.** `beginPass` incremented on every `passes_.emplace_back()` and `geometryPlanFor` on every plan vector growth
even when capacity was already reserved; `SlotStorage::begin` compared against `size()` rather than `capacity()`; the
pass source-slot vector was not counted at all. The design witness promises growth only when capacity is short.

**Why.** G10/G11: a cost witness that counts capacity-sufficient fills cannot distinguish reallocation from slot reuse.

**Fix.** `SlotStorage::begin`, `beginPass` and `geometryPlanFor` test capacity before resizing and count after a
successful allocation; the source-slot vector is counted only when its capacity grows.

**Test.** `VkFrameHeadTest.TheGrowthWitnessCountsOnlyStorageBeyondTheRetainedCapacity` (`beginFrame(4)` counts one
reservation, four passes inside it add nothing, a fifth pass adds one) and the existing steady-frame cases.

### 3.5 F3 (P2, contract clarity) — dead duplicate window report was inconsistent with the live owner *(fixed)*

**Evidence.** `FrameDriver::reportWindowState` had no callers and duplicated `DeviceWindows::reportWindowNotReady` while
omitting the `SurfaceLost` branch; the live path already reports through `DeviceWindows`.

**Fix.** Deleted the declaration and definition. `DeviceWindows::reportWindowNotReady` remains the one window-state
report site.

### 3.6 F4 (P2, failure state) — failed `Swapchain::create` left borrowed pointers behind *(fixed)*

**Evidence.** A refused `vkCreateSwapchainKHR` returned after assigning `queue_` / `device_` / `table_` / `allocator_`,
leaving non-empty borrowed pointers despite the contract "a refusal leaves the value empty"; an empty chain also reported
a fabricated 64x64 extent.

**Fix.** The failure path calls `destroy()` before returning; default/destroyed extent is 0x0 with its doc stating the
empty value.

**Test.** `VkWindowSurfaceTest.AnEmptySwapchainStatesNoExtentInsteadOfAFabricatedDefault`.

### 3.7 F5 (P2, lifecycle truth) — lost-device `initialize()` could report true while teardown was refused *(fixed)*

**Evidence.** When `device_lost` was true, `initialize()` called `shutdown()` and then answered true whenever
`impl->device != VK_NULL_HANDLE`. If teardown was refused by a non-loss `vkDeviceWaitIdle` failure, the dead session was
still there and `initialized()` remained false.

**Fix.** After the lost-session `shutdown()`, a non-null device answers false; the only true answer from that point is
rebuilding through `open()`.

### 3.8 F6 (P3, allocation failure) — pipeline/sampler host allocation paths could leak or misclassify *(fixed)*

**Evidence.** `PipelineStore::buildPipeline` created the `VkPipeline` before `std::make_shared<PipelineHandle>()`, so a
host allocation failure leaked the pipeline; `buildGraphicsPipeline` was `noexcept` while allocating vectors;
`SamplerCache::samplerFor` inserted into the sampler map after creating the sampler without rollback. Relatedly
`MemoryAllocator::createBlock` installed a live `VkDeviceMemory` only after two container inserts, and
`ReadbackStaging::open` overwrote a previous copy's handles without releasing them. The ASan run also exposed a dangling
`DeviceFacts` reference: `PipelineStore::create` stored the pointer for one boolean (`creation_feedback`), while test
fixtures passed a temporary `DeviceFacts{}` (and `TargetTableTest` did the same for the table's borrowed facts).

**Fix.** `PipelineStore` allocates the handle before calling the builder and copies only `creation_feedback` at create
instead of retaining a `DeviceFacts*`; `buildGraphicsPipeline` is no longer `noexcept` and documents that allocation
failures propagate before the driver call (no pipeline exists to leak; the caller's book is untouched and retries);
`SamplerCache` rolls back both maps and destroys the sampler on any insert failure; `MemoryAllocator::createBlock` frees
the device allocation and removes a pushed block if the id index throws; `ReadbackStaging::open` calls `release()` first
and `release()` resets borrowed facts. `TargetTableTest.AReportSinkMayReadTheTableWithoutDeadlocking` holds its borrowed
facts for the worker's lifetime.

**Test.** `VkMemoryAllocatorTest.ReopeningAReadbackStagingReleasesThePreviousPoolAndBuffer`.

### 3.9 F7 (P3, noexcept truth) — allocating frame helpers promised `noexcept` *(fixed)*

**Evidence.** `FrameDriver::resolveFrameHead` / `claimPasses` / `claimWindowPass` / `claimTargetPass` / `resolveReadSet`,
`FrameHead::beginPlans` / `geometryPlanFor` / `growGeometryIndex`, and `ContentDraw::beginFrame` allocate vectors or hash
tables but were declared `noexcept`, so a host allocation failure would terminate instead of propagating.

**Fix.** Removed `noexcept` from those allocating helpers; pure accessors, destructors and Vulkan-no-throw paths keep it.

## 4. Checked and left as is

- **`FrameHead` retained storage across sessions** and cumulative recording witnesses keep their current lifetime
  (device/driver cumulative); only the refusal episodes are session-scoped by contract.
- **`SamplerCache` duplicate-key insert** is impossible under its single content-lock caller; the rollback covers the
  allocation failure that is reachable.
- **`PipelineBuilder` allocation failure** propagates to the frame path rather than being cached as a driver refusal; the
  backend has no general `bad_alloc` policy, so it follows the host process's allocation-failure semantics.
- **`Swapchain::create` exception safety** beyond the explicit failure returns is unchanged; vector allocation failure
  during image collection is not a reachable healthy-machine path and remains outside this batch.

## 5. Verified

- `cmake --build build --target test_vk -j8` clean; `cmake --build build-asan --target test_vk -j8` clean.
- `build/bin/test_vk --gtest_brief=1`: **422 tests / 60 suites, 421 passed, 1 environment skip** (`VkResidencyTest`
  allocator address-reuse case; the allocator did not hand the withdrawn texture's address back).
- `build-asan/bin/test_vk --gtest_brief=1`: **422 tests / 60 suites, 420 passed, 2 environment skips** (address-reuse
  cases in `BuiltinProgramTest` / `ResidencyTest`), no ASan finding after the `PipelineStore` `DeviceFacts` fix.
- Static/doc gates: `check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`, `check_doc_symbols.py`,
  `check_public_docs.py`, `check_diagnostic_formats.py`, the `scripts/check_vk_*.py` gates, `check_comment_blocks.py`,
  `check_include_hygiene.py`, `check_api_style.py`, `check_export_annotations.py`, `check_header_symbols.py`,
  `check_backend_abi.py` and `git diff --check` (see the batch report).

## 6. References

- Code: `FrameDriver.{hpp,cpp}`, `ContentDraw.{hpp,cpp}`, `FrameHead.hpp`, `ContentCaches.{hpp,cpp}`,
  `Device.{hpp,cpp}`, `DeviceCore.hpp`, `Swapchain.{hpp,cpp}`, `PipelineBuilder.{hpp,cpp}`, `PipelineStore.cpp`,
  `SamplerCache.cpp`, `MemoryAllocator.cpp`, `ReadbackStaging.cpp`.
- Tests: `ContentDrawTest.cpp`, `DeferredTest.cpp`, `PrepareUploadTest.cpp`, `RingTest.cpp`, `WindowPresentTest.cpp`,
  `WindowSurfaceTest.cpp`, `MemoryTest.cpp`.
- Design: `.ai/design/vk-backend.md` §2.16, §2.20, §2.21, §3.1.1, §3.1.3, §3.1.11, §4.1, §4.3, §6.17, §6.19,
  T1, T127–T132.
- Memory: `.ai/memory/graphics.md` (2026-12-30 entry).
