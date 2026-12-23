# Review 57 — the vk backend: a bug, lifetime and design-defect audit

Dated: 2026-12-23. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md` and the header each finding cites.

Status (2026-12-23): all ten findings are fixed in this batch. No public SDK API or ABI changed. Nine P2, one P3.

Scope: `src/plugins/gfx_backend_vk/**` and the tests that pin it (`tests/test_vk/**`) on the tree after review 56
(`9a79fcfe`; 46 internal headers, 34 internal sources / ~28.6k lines). This pass reads each unit against its stated
invariants rather than looking for another hot path: which object owns a borrowed resource when a host releases it
mid-frame, whether the decision table and the built record agree, what a skipped pass still claims or reports, what a
release does to a pending copy, and which counter, cache-file or capability edge can disagree with the record.

## 1. Method

1. Traced every borrow edge in `TargetTable` / `TargetObjects` / `PassTarget` (`shareDepth`, borrowed depth picture,
   borrowed depth layout), the park's `use_count` rule and release paths, including a release followed by frames that
   name only the borrower; compared `TargetPlan`'s decision table with the branches `TargetTable::ensureLocked` runs.
2. Walked `FrameDriver::claimPasses` / `resolveFrameHead` / `recordPass` and `ContentDraw` against the SDK's
   `passHasEffect` / `packetDraws` definitions and the full-screen / content guards for work that must not claim,
   acquire, compile, draw or report.
3. Re-read the cache tables (`ContentGeometry`, `ContentImages`, `ContentPrograms`, `MemoryAllocator`, `FrameScratch`)
   against every release, withdrawal, promotion, republish and frame-end path after the indexed-cache changes of
   reviews 55–56.
4. Audited every callback reachable while a table lock is held, and every host value that crosses a batch, a failed
   compile, a stale slice copy or an overflow.
5. Checked the remaining device seams (`DeviceReadback`, `ShaderCompiler`, `PipelineCacheFile`, `SampleCounts`,
   `DeviceWindows`, `WindowTarget`, `WindowSystem`) against their stated contracts.
6. Added one device or pure test per corrected behavior, then ran the full `test_vk` suite and the 18 static gates.

## 2. What holds (kept)

- The exposure boundary is unchanged: `support/Handles.hpp` remains the only Vulkan escape door and frozen diagnostic
  codes are not changed; `backend_abi` / `check_vk_exposure` stay green.
- Publication, replacement and ownership rules remain as reviews 55–56 stated; the weak lender observation is held
  strong by a claiming frame's `PassTarget`, never by the borrower record.
- The frame-head split and lock discipline still hold: the head is resolved once under `ContentLock::Lock`, the
  recording path takes no cache lock, and the allocation-report capture is thread-local (other drivers' sinks are
  untouched).
- The content units still do not include one another; claims stay per driver; records still park behind the timeline.
- Validation stays clean: all device cases pass with `VK_LAYER_KHRONOS_validation` enabled.

## 3. Findings

### 3.1 F1 (P2, lifetime / target graph) — a borrower pinned its released lender, invalid borrow edges built records, and an unbuilt record came back as a "bootstrap repair" *(fixed)*

**Evidence.** `TargetObjects::depth_lender` was a strong `std::shared_ptr`: releasing a lender erased its map row and
parked its record, but a borrower's strong share kept the park's `use_count` above one, so the lender's images survived
for the session. `TargetTable::ensureLocked` accepted a target borrowing itself (`built()` then recursed through the
same record and the edge formed a `shared_ptr` cycle) and a lender that itself borrowed (the chain built a target with
a null depth attachment). The extent check compared both hosts' live `width()` / `height()` declarations rather than the
built lender's record. A never-built record whose stored shape matched the request fell into `Repair / Bootstrap`,
which `TargetTable` returned as a non-null unbuilt record: a frame reached the rendering instance with no attachments.
`planTarget` still encoded that bootstrap rule while `TargetTable` silently overrode it.

**Why.** `G4` / `G12`: "a table record observes what it borrows" and "a frame keeps what it draws against alive" are
two different lifetimes; a borrow is a relationship between two built records, not between host declarations. A pure
decision table must be the one table production follows; a record without attachments can only rebuild.

**Fix.** `depth_lender` is a `std::weak_ptr<TargetObjects>` observation; `built()` and the borrow accessors lock it (an
expired observation answers unbuilt / null). `TargetTable::ensure` returns the lender's strong share through
`lender_out` only on a non-null answer, and `FrameDriver::claimTargetPass` hands it to `PassTarget::forTarget`, which
keeps it until the pass ends. Self-borrows are refused by name (`vk.target.borrow_source_missing`); a lender that
borrows in turn is refused with `vk.target.borrow_source_unreadable`; the extent check reads the built lender's
dimensions; `borrow_moved` compares the lock result against the new record. `planTarget` answers `Rebuild` for a
never-built record; `RepairReason::Bootstrap` and the unreachable `TargetTable` override are removed, so `Repair` is
only the unusable extent (`SizeUnknown`).

**Tests.** `VkContentTargetTest.ABorrowChainAndASelfBorrowAreRefused`,
`VkContentTargetTest.ABorrowExtentIsCheckedAgainstTheBuiltLender`,
`VkContentTargetTest.ReleasingALenderTargetDoesNotPinItsImagesBehindABorrower`,
`VkContentTargetTest.ATargetWithNoAttachmentsIsNeverHandedBackAsABootstrapRecord`, and the updated
`CoreTargetPlanTest.*` action-table cases.

### 3.2 F2 (P2, readback) — depth readback followed the live borrow declaration instead of the built record *(fixed)*

**Evidence.** `DeviceReadback::readDepthImage` checked `target->depthSource()` in both phases. After a built borrowed
target dropped its host sharing, the check passed, `images.depthPicture()` returned `VK_NULL_HANDLE`, and the copy was
recorded with a null `VkImage`; declaring a borrow on an already-built owned target conversely refused a depth the
record still owned. `TargetTable::Peek` did not carry the built borrow fact.

**Why.** `G4`: a readback answers from the record that exists, not from the host's next declaration; a missing picture
is `Unsupported`, not a null-handle driver call.

**Fix.** `TargetTable::Peek` carries `borrowed_depth`, filled under the map lock; both readback phases ask
`peek.borrowed_depth` / `images.borrowsDepth()` and guard a null record picture as `Unsupported`. The depth format
still comes from the record. Test:
`VkContentTargetTest.DepthReadbackFollowsTheBuiltRecordNotTheCurrentBorrowDeclaration`.

### 3.3 F3 (P2, concurrency / callbacks) — an allocation refusal raised during a target build re-entered the target-table map lock *(fixed)*

**Evidence.** `TargetTable::ensure` held its non-recursive `map_mutex_` across `ensureLocked`'s build, and a refusal
from `MemoryAllocator::allocate` / `acceptsBufferSize` reached the device's diagnostic sink synchronously. That sink
forwards to the host route, which is documented as allowed to call back into the table (`peek` / `release`), so the
callback deadlocked against the lock the build held. The table's own refusal already traveled through a value
delivered after unlock; allocation reports did not.

**Why.** `G4` / `G11`: a callback is code, not data; a lock held across a host callback cannot keep its re-entry
promise. The deferral must cover every report a locked build can emit without touching another thread's sink.

**Fix.** A thread-local `MemoryFailureBatch` guard captures this thread's `MemoryRefusalReport` values while
`TargetTable::ensure` holds the map lock; `MemoryAllocator::deliverFailure` forwards each captured report through the
currently installed sink after the lock is released (and still captures under an outer guard). Nested guards restore
the previous capture. Test:
`VkContentTargetTest.AnAllocationReportMayReadAndReleaseTheTableWithoutDeadlocking`.

### 3.4 F4 (P2, memory pool / lifetime) — a stale copy of a released slice could free the next allocation that reused its range *(fixed)*

**Evidence.** `MemoryAllocator::release` matched a live range only by `(block, offset, size)`. After a release, the
warm block is reused for the next allocation at the same offset and size; releasing a stale copy of the old
`MemorySlice` then freed the new owner's live range (double release / corruption). A slice carried no generation.

**Why.** `G4` / `G10`: a slice names one allocation, not a byte rectangle; the pool's reuse makes `(offset, size)` not
an identity.

**Fix.** Each live range carries a monotonic generation token (`Range::token`, `Impl::next_slice_token_` reset with the
pool); `MemorySlice` gains `token`, written by both allocation paths and checked by `release` beside offset and size. A
stale copy matches no live range and is cleared without touching the new allocation. Test:
`VkMemoryAllocatorTest.AStaleCopyOfAReleasedSliceCannotFreeTheNextAllocation`.

### 3.5 F5 (P2, frame protocol and draw reporting) — skipped work still claimed, acquired, compiled or reported, and a depth-only fullscreen source was refused *(fixed)*

**Evidence.** `claimPasses` called `claimWindowPass` / `claimTargetPass` before checking `passHasEffect`, so an
effect-less pass still claimed and built its target while counting no pass. `claimWindowPass` acquired a surface image
before claiming its sampled targets, so a later sampled-claim failure skipped the pass after taking an image.
`resolveFrameHead` and `recordPass` planned / compiled a packet with `view.camera.present == false` although the
recorder issues nothing for it. A second window pass in a frame whose first acquire failed called `acquire` again (a
rebuild and another device wait). `ContentDraw` assigned light counts as soon as a plan had a pipeline, before the draw
could be skipped for a missing stand-in, a full ring slice or a missing descriptor set (both content and fullscreen
paths); `recordFullscreen` accepted a scene packet (no reverse path guard) and refused a depth-only source because
`source.views.empty()` despite a readable depth picture at binding 0.

**Why.** `G1` / `G4` / `G10`: `passHasEffect` and `packetDraws` are the SDK's single definitions of what a pass or
packet asks for; the walk and resolver must read them instead of discovering them later. One frame owns one acquire
answer. Light counts describe the issued draw; a source is a picture set, not colour-only.

**Fix.** `claimPasses` skips effect-less passes before counting or claiming; `claimWindowPass` claims sampled targets
before `acquire` and uses `window_refused` to stop retries; `resolveFrameHead` / `recordPass` skip camera-less packets;
both record paths report `packed_lights` only immediately before issuing the draw; `recordFullscreen` refuses a
scene packet with `WrongPath` and accepts a depth-only source (refusing only when both `views` and `depth_view` are
empty).

**Tests.** `VkFrameRecordTest.APassWhoseDrawAnnouncesNoEffectIsNotClaimedOrBuilt`,
`VkPrepareUploadTest.APacketWithoutACameraIsNotPreparedOrCompiled`,
`VkContentDrawTest.ADepthOnlyTargetIsAFullscreenSource`,
`VkContentDrawTest.AScenePacketReachingTheFullscreenRecorderIsRefused`, and the extended two-pass
`VkWindowPresentTest.ARebuildThatFailsIsRetriedByTheNextFrame`.

### 3.6 F6 (P2, content release / publication) — releases left pending copies publishable, counted one entry twice or too few, and a failed republish left a residency claim stuck *(fixed)*

**Evidence.** `ContentGeometry::dropUploads` cleared and erased resident stream rows but nothing in each batch's
`pending` map: a frame that had recorded an upload but had not completed still published the released bytes at
`batchCompleted`. `ContentImages::releaseTexture` incremented `released` once even when it dropped both a resident row
and a pending revision. `ContentImages::batchCompleted` checked only `source.expired()`; a live texture whose
revision moved on left the old pending revision publishable (briefly making a stale row resident). A failed
`ContentGeometry::republish` left the residency key `Resident` over the failed row, so no later frame could re-admit
the key and observe the remembered refusal.

**Why.** `G4` / `G6`: a release names every copy of the buffer/texture, pending copies included; cancelling one must
park its device-local buffer and clear its bindings; counts name entries, not calls; publication must require the
source's current revision, not mere liveness; and a failed fill must withdraw its residency claim.

**Fix.** `dropUploads` walks every batch's pending map after clearing bindings, erases matching entries, counts and
parks them through `parkDiscarded`; `ContentImages::releaseTexture` adds `dropped` to `released`; `batchCompleted`
retires a pending texture entry when the live source's `ref()` no longer equals the pending key; a failed geometry
republish calls `residency.forget(ref)` before returning.

**Tests.** `VkResidencyTest.ReleasingABufferCancelsItsPendingStreamCopy`,
`VkContentImagesTest.ReleasingResidentAndPendingRevisionsCountsEveryEntry`,
`VkContentImagesTest.APendingRevisionSupersededBeforeCompletionIsRetired`,
`VkResidencyTest.AFailedRepublishDoesNotLeaveTheGeometryKeyResident`.

### 3.7 F7 (P2, program / compiler / pipeline cache) — duplicate stages overwrote modules, compiler metadata crossed stages and failed compiles, and refused pipelines were retried every frame *(fixed)*

**Evidence.** `ContentPrograms::ensureProgram` stored the last vertex / fragment module into one field while creating
a new `VkShaderModule` per stage: a program with two stages of a kind leaked the first module and made the pipeline
depend on list order. `buildPipeline` did not remember a driver refusal per pipeline key, so the same failing state was
sent to `vkCreateGraphicsPipelines` again every frame. `ShaderCompiler::compileStage` ran `describeInputLocations` for
every stage (a fragment varying at location 5 became a vertex-input location, narrowing pipeline declarations) and a
failed compile into a reused `SpirvModule` kept the previous module's metadata.

**Why.** `G1` / `G4` / `G11`: a graphics pipeline states one vertex and one fragment module; a refused state costs one
driver attempt and one report until its key changes; vertex input locations belong to a vertex stage only and
metadata belongs to the new compilation.

**Fix.** `ensureProgram` refuses a second vertex or fragment stage by name before creating its module. A
`refused_pipelines` map remembers each driver refusal (`PipelineFailure` + sentence) keyed by `ContentPipelineKey`,
cleared with its program / pipelines. `compileStage` clears metadata at entry, fills input locations only for a
vertex stage, and answers a non-vertex stage known-and-empty.

**Tests.** `VkContentDrawTest.ADuplicateStageIsRefusedRatherThanOverwritingItsModule`,
`VkVertexInputTest.ANonVertexStageDeclaresNoInputsAndAFailedCompileClearsMetadata`,
`VkContentProgramsTest.ADriverRefusedPipelineIsRememberedOncePerKey`.

### 3.8 F8 (P2, resource bounds) — ring overflow remembered one slice of demand, and sample counts above 64 passed as one sample *(fixed)*

**Evidence.** `FrameScratch::Impl::reserveSlice` returned false at the ring's end without advancing the cursor, so
every rejected slice of one frame recorded the same demand; `beginFrame` grew one doubling per frame instead of to
the frame's whole demand. `ensureBuildableSamples` accepted any positive power of two; `StateMapping::sampleCount`
maps unknown counts to 1, so a 128-sample target passed as a supported one-sample target while `desc.samples` still
said 128.

**Why.** `G10`: a capacity report must state what the frame actually asked for; a sample-count gate must reject
values its mapping cannot represent.

**Fix.** A rejected slice advances `ring.cursor` and records the whole unmet extent in `ring.demand`; the next
`beginFrame` grows once to it. `ensureBuildableSamples` rejects `samples > 64`.

**Tests.** `VkFrameScratchTest.AFrameThatOverflowsTheRingGrowsItToTheFramesWholeDemand`,
`CoreTimelineTest.APowerOfTwoAboveSixtyFourIsNotASampleCount`.

### 3.9 F9 (P2, window / session) — surface capability was tied to the creation handle, a dead XCB connection was reused, and the present transition was uncounted *(fixed)*

**Evidence.** `DeviceWindows::prepare` set `presenting_` false for a Handle device whose creation handle was invalid,
and instance/device creation read that flag, so surface extensions / `VK_KHR_swapchain` were never enabled; a valid
handle supplied later could never attach to the live session. `WindowSystem::createXcbSurface` skipped `openXcb`
whenever `connection != nullptr`, even after `xcb_connection_has_error` reported a dead connection.
`WindowTarget::recordPresentTransition` recorded its dependency without the frame's `BarrierTally`, so
`Device::recordingNumbers` did not count it.

**Why.** `G4` / `G11`: capability is a fact about the instance/device created, not about whether a handle happened to
be valid at bring-up; a retryable platform connection must be rechecked; every recorded barrier belongs to the
frame's witness.

**Fix.** `DeviceWindows` owns `surfacesEnabled()` / `swapchainEnabled()`, set from the presentation mode and machine
availability independently of the creation-handle failure; `DeviceLifecycle` uses them for extension selection and
reports a missing swapchain as a warning when the session is not presenting; `createSurfaceTarget` refuses attach
with an explicit sentence when either capability is absent. `createXcbSurface` always goes through `openXcb` (which
reopens a dead connection); `recordPresentTransition` takes the frame `BarrierTally` and `FrameDriver` passes it.
Test: `VkWindowPresentTest.AValidWindowAfterAnInvalidHandleCanStillPresent`.

### 3.10 F10 (P3, pipeline-cache files) — concurrent writers shared one temp name, and an unreadable directory was classified as Missing *(fixed)*

**Evidence.** `PipelineCacheFile::write` used one shared `<name>.tmp`, so two sessions or threads writing the same
cache directory could truncate/rename each other's partial file; `read` treated an `std::filesystem::exists` error as
`Missing`, hiding an unreadable directory from the session report.

**Why.** `G4` / `G11`: a file that exists but cannot be inspected is not a clean first run (`Unreadable`), and
concurrent writers need distinct partial names before the atomic rename.

**Fix.** Each write uses a unique temp name (steady-clock stamp + thread hash + atomic sequence + stack address);
`read` reports `Unreadable` when `exists` sets an error. Tests:
`VkPipelineCacheFileTest.TwoWritersToOneDirectoryKeepOneWholeBlob`,
`VkPipelineCacheFileTest.AnUnreadableDirectoryIsNotMissing`.

## 4. Checked and kept

- **Borrowed depth still loads and stores** (`TargetObjects::beginPass`): the weak lender observation changes lifetime,
  not the rule that a pass may not clear or discard another target's depth.
- **`TargetTable::ensure` still returns the record, not a boolean**: `lender_out` is additive and written only on a
  non-null answer; `PassTarget` keeps the lender strong for the frame, the table record does not.
- **`FrameDriver::frameReport`'s concurrent read** stays as reviewed in 53; the new capture solves the allocation-sink
  half without making the map lock recursive.
- **The publication rule and pending-map keys are unchanged**: pending copies are still keyed by `ContentRef` /
  `StreamKey`; release now removes them before `batchCompleted`.
- **Pipeline cache format and key validation are unchanged**: only the partial-file naming and the error
  classification changed; a missing directory is still a clean miss.
- **The eight static-gate categories and frozen diagnostic codes are unchanged**.

## 5. Verified

- `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 error, 0 warning from the plugin).
- `test_vk`: **365 cases / 54 suites** (363 passed, 2 environment skips:
  `VkBuiltinProgramTest.ARecycledAddressDoesNotInheritThePreviousInstanceBytes` and
  `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels` - both skip when the allocator does not hand a
  withdrawn address back). New cases: 23 across `ContentDrawTest`, `ContentImagesTest`, `ContentProgramsTest`,
  `ContentTargetTest`, `FrameRecordTest`, `FrameScratchTest`, `MemoryTest`, `PipelineCacheTest`, `PrepareUploadTest`,
  `StreamSharingTest`, `VertexInputTest`, `WindowPresentTest` and `BackendMechanismTest` (listed under the findings).
- 18 static gates green: `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`,
  `check_include_hygiene`, `check_comment_blocks`, `check_api_style`, `check_export_annotations`,
  `check_diagnostic_formats`, `check_vk_exposure`, `check_vk_bindings`, `check_vk_buffer_creation`,
  `check_vk_dynamic_states`, `check_vk_layout_literals`, `check_vk_limits`, `check_backend_abi`,
  `check_header_symbols`, `check_public_docs`.

## 6. References

- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{TargetObjects,TargetTable,TargetPlan,PassTarget,MemoryAllocator,DeviceWindows,WindowTarget,SampleCounts}.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/{TargetObjects,TargetTable,TargetPlan,PassTarget,DeviceReadback,MemoryAllocator,FrameDriver,FrameScratch,ContentDraw,ContentGeometry,ContentImages,ContentPrograms,DeviceLifecycle,DeviceWindows,WindowSystem,WindowTarget,PipelineCacheFile,ShaderCompiler}.cpp`.
- Tests: `tests/test_vk/{ContentTargetTest,ContentDrawTest,ContentImagesTest,ContentProgramsTest,FrameRecordTest,FrameScratchTest,MemoryTest,PrepareUploadTest,StreamSharingTest,WindowPresentTest,VertexInputTest,PipelineCacheTest,BackendMechanismTest}.cpp`.
- Design: `.ai/design/vk-backend.md` §2.5 / §2.6 / §2.7 / §2.12 / §2.17 / §2.18 / §2.20 / §2.21 / §2.22 / §2.24 / §2.27 /
  §2.28 / §3.1.3 / §3.1.4 / §3.1.5 / §3.1.6 / §3.1.8 / §3.1.10 / §3.1.11 / §3.1.12 / §4.3.
- Prior pass: `graphics-2026-12-23-review-56-indexed-caches-and-allocation-hot-paths.md`.
