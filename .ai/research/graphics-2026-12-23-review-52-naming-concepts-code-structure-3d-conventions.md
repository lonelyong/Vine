# Review 52 — the vk backend: naming, concepts, code structure against 3D / Vulkan conventions

Dated: 2026-12-23. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md` and the header each finding cites.

Status (2026-12-23): all eight findings are fixed in this batch. No public SDK API or ABI changed. One P2, seven P3.

Scope: `src/plugins/gfx_backend_vk/**` and the tests that pin it (`tests/test_vk/**`) in the working tree on top of
review 51 (46 internal headers, 37 sources / ~28k lines). This pass asks the next questions in order: do the
module's nouns and verbs mean what a Vulkan / 3D practitioner reads them as, is one concept spelled one way, is an
internal value's description true of the value, and is the remaining vocabulary still the vocabulary of the code
that ships (dynamic rendering, submission timeline, tiling, attachments).

## 1. Method

1. Compared every `internal/` type, enum value, field and parameter name with the Vulkan 1.3 vocabulary it maps to:
   surface vs area, tiling vs "kind", memory purpose vs buffer/image usage flags, topology vs dynamic state,
   timestamp clock vs submission timeline, render pass/framebuffer vs rendering instance/attachment set.
2. Checked each value's fields against what its consumers read: `DynamicState` versus `recordCallState`;
   `MemoryRefusalReport` fields versus `memoryRefusalSentence`; `PassAttachmentOps` parameters versus the fields
   they carry; `DeviceWindows` members versus the `WindowTarget` instances they own.
3. Swept prose and error sentences for a concept named in two words (`fallback` / `stand-in`) and for descriptions
   left over from a model the backend no longer has (`framebuffer`, `render pass`, stale field counts).
4. Read the matching living design rows (`vk-backend.md` §2.7 / §2.11 / §2.15 / §2.18 / §2.19 / §2.30, the unit
   table and `graphics-sessions.md` / `graphics-rendering.md` references) against the renamed members.
5. Re-measured: `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 error, 0 warning from the plugin), `test_vk`
   **322 cases / 49 suites** (320 passed, 2 environment skips — both allocator address-recycling skips), 18 static
   gates green.

## 2. What holds (measured)

- **Review 51's mechanisms still hold**: `TargetTable::Episodes::rearmAll()`, `reportMemoryEpisode`,
  `reportClaimConflict` / `reportContentRefusal`, `SlotStorage<T>`, the single plugin-shell registration and the
  private `Device::releaseStreams` are unchanged in behaviour.
- **The frame-head split holds**: `FrameHead`'s retained storage and `storageGrows()` witness still pass, and the
  recording path still takes no cache lock.
- **The exposure boundary holds**: only `support/Handles.hpp` names handles outside `internal/`; the shell still
  names only the `RenderBackend` seam.
- **The `ImageLayout` purpose table and the "picture" vocabulary remain deliberate**: they are this backend's
  semantic input and its resolved-image term, documented in §2.7 / §2.18; this pass did not churn them.

## 3. Findings

### 3.1 F1 (P2, semantics / diagnostics) — a `Stream` allocation refusal named host-visible memory *(fixed)*

**Evidence.** `memoryRefusalSentence` in `DeviceCore.cpp` printed
`report.usage == MemoryUsage::DeviceLocal ? " of device-local memory" : " of host-visible memory"`. There are
three `MemoryPurpose` values, and `Stream` is the one that resolves to the **largest device-local heap** (host-
writable when that heap also offers a coherent host-visible type); it was the `else` branch and therefore told a
host that a vertex/index stream allocation failed in *host-visible* memory. The refusal is reachable whenever a
stream allocation exhausts or breaks the device-local heap; the host was given the wrong memory class.

**Why.** `G4` / `G11`: a diagnostic is a contract a host acts on; a ternary over a growing enum with no per-value
phrase left the third value unstated and silently wrong.

**Fix.** `MemoryAllocator.hpp` exports `memoryPurposeClause(MemoryPurpose)` next to `memoryRefusalClause`, with one
phrase per purpose and no `default` arm: `device-local memory`, `host-visible memory`, `device-local stream
memory`. `memoryRefusalSentence` builds `u8" of " + memoryPurposeClause(report.purpose)`. The new
`VkMemoryAllocatorTest.EveryMemoryPurposeHasItsOwnClauseAndStreamNamesDeviceLocalMemory` walks the three clauses
for distinctness and drives `DeviceCore::noteMemoryRefusal` with a `Stream` report, asserting the sentence contains
`device-local stream memory` and not `host-visible`.

### 3.2 F2 (P3, naming / concept) — `DeviceClock` named the submission watermark, colliding with the GPU clock *(fixed)*

**Evidence.** The class `DeviceClock` (and `DeviceClock.hpp` / `.cpp`) was the submission sequence, completion
watermark and frame-driver id namespace; its header opened "The completion evidence of a DEVICE". At the same
time the design's F13 feature and the SDK's `FrameReport.hpp` use *device clock* for the GPU timestamp query
clock, `DeviceClockTest.AFrameReportsItsDeviceTime` tests GPU timing, and `FrameTimeline.hpp` called itself "the
frame clock" while `DeviceCore::timestamp_period` called the GPU clock tick "the device's clock tick". A reader
asking for the device clock could reach two unrelated mechanisms; the class also exposed an unused `timeline()`
accessor.

**Why.** `G1` / `G6`: one concept, one word, and the industry distinction is clear — Vulkan and its peers call the
monotonic queue sequence a *submission timeline* (D3D12 completed fence value, WebGPU submission index, Metal
completed handler) and reserve *clock* / *timestamp* for the GPU timer.

**Fix.** Renamed `DeviceClock` -> `SubmissionTimeline` (`SubmissionTimeline.hpp` / `.cpp`), its `DeviceCore` member
`clock` -> `timeline`, `clock_mutex` -> `timeline_mutex`, and `FrameDriver::clock_window_` -> `driver_id_` with
`clock_window_live_` -> `driver_id_live_`. Removed the unused `timeline()` accessor and renamed its private
`timeline_` to `frames_`. `RetirementQueue::ReleaseFn` / `retire` / `advance` / `retirePoint` now take the
`SubmissionTimeline`; comments and the living design pages use "submission timeline" and "frame-token timeline"
where they meant this mechanism, while the GPU timestamp feature keeps "timestamp clock"/"frame timing". The
tests rename `CoreDeviceClockTest` -> `CoreSubmissionTimelineTest` (`VkDeviceClockTest`, which measures GPU time,
is unchanged). `SubmissionTimeline.hpp` is the new include in its consumers; the design unit table and
`graphics-sessions.md` are updated.

### 3.3 F3 (P3, semantics / structure) — `DynamicState` duplicated the resolved state, dropped depth fidelity and claimed topology *(fixed)*

**Evidence.** `DynamicState` held `DepthPolicy depth` plus a separate `CompareOp compare` and a `Topology topology`.
`resolveDynamicState` projected `ResolvedRenderState::depth` (a `DepthState` with `test` / `write` / `compare`) into
`DepthPolicy`, losing the legal test-off / write-on combination, and copied `ResolvedCommandState::topology`.
`ContentDraw::recordCallState` took both `ResolvedCommandState` and `DynamicState`, read depth, compare, cull,
polygon and blend from the former, read only `line_width` and `polygon_offset` from the latter, and no
`vkCmdSetPrimitiveTopology` call existed. The key audit table nevertheless described `DynamicState` as carrying
topology delivered per draw, and `PipelineKey` described topology as a "class" while the engine keeps one pipeline
per topology enum value (`Topology.hpp`).

**Why.** `G1` / `G6` / `G4`: a second copy of the resolved state was simultaneously lossy, mostly unread, and
claimed a Vulkan dynamic state the recorder never writes; topology is identity in this engine.

**Fix.** `DynamicState` is now the faithful snapshot `recordCallState` consumes: `DepthState depth` (test / write /
compare), `CullMode cull_mode`, `PolygonMode polygon_mode`, `PolygonOffset polygon_offset`, `float line_width`,
`BlendState blend`; no `compare` duplicate and no topology. `resolveDynamicState` copies the SDK state whole; the
recorder's `recordCallState` takes only `commands`, `viewport`, `scissor`, `dynamic`, `color_attachments` and
`reverses_winding` and reads every dynamic item from that value (full-screen zeroes `polygon_offset` before the
call). `PipelineKey` keeps the exact primitive topology, and the audit table / `DrawState.hpp` / design text say
so. New `CoreKeysTest.TheDynamicSnapshotCarriesEveryCommandStateAndNoTopology` pins a test-off / write-on depth
state surviving the snapshot, every field copy, and topology appearing under `PipelineKey` only.

### 3.4 F4 (P3, naming) — `createArea` created a `VkSurfaceKHR`, and `surfaces_` held `WindowTarget`s *(fixed)*

**Evidence.** `WindowSystem::createArea` and `WindowTarget::createArea` took a `VkSurfaceKHR& surface`, returned
whether the surface was created, and their messages said "a window surface needs..."; the private platform helpers
were `createXcbArea` / `createXlibArea`. `DeviceWindows::surfaces_` was a vector of `std::unique_ptr<WindowTarget>`
(its comment calls them windows/targets), and its loops named each `WindowTarget` `surface`; the SDK's
`RenderArea` uses "area" for the host-side engine surface area, a different concept.

**Why.** `G1` / `G6`: Vulkan calls the object a surface; "area" is the SDK host abstraction, and a vector named
`surfaces_` holding targets invited readers to look for `VkSurfaceKHR`s where there were `WindowTarget`s.

**Fix.** Renamed both `createArea` methods to `createSurface`, the platform helpers to `createXcbSurface` /
`createXlibSurface`, and `DeviceWindows::surfaces_` to `targets_` with its loop variables named `target`. Tests
and the `DeviceWindows::prepare` parameter `surfaces_available` were left as-is (that flag is about surface
extensions). Comments in `DeviceWindows.hpp` / `Device.hpp` / `WindowSystem.hpp` follow.

### 3.5 F5 (P3, naming) — memory vocabulary reused "usage" and called tiling "kind" *(fixed)*

**Evidence.** `MemoryUsage` named the memory type selector, while `createBuffer` already had a `usage` parameter
of type `VkBufferUsageFlags`; `MemoryKind` (`Linear` / `Optimal`) named the tiling class that governs
`bufferImageGranularity`, one step away from Vulkan's `VkImageTiling`. `MemoryRefusalReport::usage` / `kind` and
the allocator's `usage` / `kind` parameters carried the same double meaning.

**Why.** `G1` / `G6` / `G10`: Vulkan gives "usage" to buffer/image usage flags and "tiling" to linear/optimal
layouts; "kind" is a catch-all that says nothing about the granularity rule it feeds.

**Fix.** Renamed `MemoryUsage` -> `MemoryPurpose` and `MemoryKind` -> `MemoryTiling`, with record fields and
parameters `purpose` / `tiling` (`MemoryRefusalReport::purpose` / `tiling`, `MemoryAllocator::allocate` /
`acceptsBufferSize`, `HostBuffer` factory's `purpose`). `MemoryPurpose` keeps its three values; `MemoryTiling`
keeps `Linear` / `Optimal`. Comments, tests and the design's memory sections follow. Generic uses of "kind" in
prose were left as English.

### 3.6 F6 (P3, naming) — `PassAttachmentOps` was passed as `load`, and the `AttachmentPolicy` as `clear` *(fixed)*

**Evidence.** `DynamicRendering::beginRendering`, `TargetObjects::beginPass`, `WindowTarget::beginPass`,
`PassTarget::begin` and `resolveAttachmentOps` named their `PassAttachmentOps` parameter `load` although the struct
carries both `load` and `store` (and clear values), and `resolveAttachmentOps` named its
`const AttachmentPolicy*` parameter `clear` although the policy carries preserve flags, per-attachment ops and
clear values.

**Why.** `G1` / `G4`: the parameter name is the call site's only description of the argument; a name naming one half
of a two-half value misleads at every call.

**Fix.** Renamed the parameters to `ops` (`beginRendering`, both `beginPass` verbs, `PassTarget::begin`,
`FrameDriver`'s local) and `policy` (`resolveAttachmentOps`); doc blocks and `@param` lines follow.

### 3.7 F7 (P3, naming) — one 1x1 image was a "stand-in" in prose and a "fallback" in the API *(fixed)*

**Evidence.** The frozen diagnostic code is `vk.content.stand_in_missing`, the design page, tests and most headers
say "stand-in", while the API names were `ContentImages::FallbackViews`, `ensureFallback`, `fallbackView`,
`fallbackCubeView`, `fallbackSampler`, `FrameHead::fallback_view` / `fallback_cube_view` / `fallback_sampler` and
`ContentPlanner.cpp`'s `fallbacks` / `base_fallback`; error strings in `ContentImages.cpp` said "the 1x1 cube
fallback image" beside "stand-in" sentences, and the header briefly described `fallbackView` beside "the 2D
stand-in's view".

**Why.** `G1` / `G6`: one shared constant with two names makes searches and reports miss one spelling; the frozen
code cannot be renamed, so the internal vocabulary should agree with it.

**Fix.** Renamed the internal vocabulary to the stand-in spelling: `StandInViews`, `ensureStandIns`, `standInView`,
`standInCubeView`, `standInSampler`, `FrameHead::stand_in_view` / `stand_in_cube_view` / `stand_in_sampler`,
`ContentPlanner`'s `stand_ins` / `base_stand_in`, and `ContentImages::Impl`'s `stand_in_sampler`; error strings and
the remaining docs follow. `vk.content.stand_in_missing` and generic uses of "fallback" (composite fallback,
default fallback) are untouched.

### 3.8 F8 (P3, clarity) — comments still described the retired render-pass/framebuffer model and stale counts *(fixed)*

**Evidence.** `TargetPlan.hpp` / `.cpp` said `ResizeInPlace` replaces "framebuffers" and re-points descriptors and
`Rebuild` rebuilds "the pass graph, the framebuffer"; `TargetTable.cpp` spoke of a "framebuffer" the borrower is
bound into / the rebuild compares; `TargetObjects.hpp` said a HUD pass avoids "a fourth render pass";
`RetirementQueue.hpp` used a swapped render pass as its replacement example; `ContentPrograms.cpp` said the
rasterisation sample count "must equal the subpass' colour attachment count" (it must equal the sample count the
attachments are created with); `planTarget`'s doc said a rebuilt target's fresh attachments answer
`Repair(Bootstrap)` on the next plan although they carry `fresh`; `DeviceLifecycle.cpp` still said "the target
table's six episodes" after review 51 replaced the count with an aggregate; `ContentCaches.hpp` said the three
units were dated against "three clocks"; `vk-backend.md` said uploads are recorded "before the render pass" and a
HUD case avoids "a fourth render pass". The design's own §9.2 says the backend has no render-pass or framebuffer
object left; these sentences were the residue.

**Why.** `G4` / `G11` / `G6`: a reader who trusts a sentence about a framebuffer looks for an object that does not
exist and may reintroduce the old model; a wrong sample-count rule is worse because it describes a validation
constraint incorrectly.

**Fix.** Rewrote those sentences in the shipped vocabulary: attachment set / rendering instance / compatibility
shape / per-frame descriptors; corrected the sample-count statement; corrected `planTarget`'s fresh-set sentence
and `Repair`'s comment to say no GPU object changes and a fresh/invalidated set clears on first use; removed the
stale episode count and clock phrase; updated `vk-backend.md`'s upload/render-pass and load-op wording. While in
`MemoryAllocator.cpp`, fixed its duplicate `@brief` and `///\n` comment block (the allocator lock note). The
remaining `framebuffer`/`render pass` references are Vulkan limit names (`maxFramebufferWidth`, etc.), the
`RenderPassKey` compatibility vocabulary, or historical comparison notes.

## 4. Checked and kept

- **`ImageLayout` and the `picture` vocabulary** stay: the five purposes plus the two transfer rows are the
  backend's documented pass/device vocabulary (§2.7 / §2.18); renaming them would churn the design's public
  internal vocabulary without changing a concept.
- **`TargetAction::Repair` / `RepairReason`** names stay; only their comments were corrected. `Repair` is the
  "no GPU object changes" action consumed by `TargetTable::ensure`, and the pure `planTarget` tests pin the table.
- **`RenderPassCompatibility` / `RenderPassKey` / `kSingleSubpassRenderPass`** stay: they are the Vulkan pipeline
  compatibility class (pipeline format/shape key), and the backend stocks it with opaque values rather than
  render-pass objects.
- **`MemoryPurpose::Stream`** remains a purpose rather than a fourth memory property; it is the policy that picks
  the largest device-local heap and prefers a coherent host-visible type there.
- **`FrameTimeline` / `FrameToken`** names stay: the timeline that mints frame-token numbers is distinct from the
  submission timeline; its prose no longer calls itself "the frame clock".
- **`VkDeviceClockTest`** stays: it is the GPU timestamp test (F13) and now no longer shares a class name with a
  backend mechanism.
- **Frozen diagnostic codes** (`vk.content.stand_in_missing`, `vk.content.screen_*`, and the other `vk.*`
  spellings) and their `scripts/diagnostic_codes.txt` rows are unchanged.
- **`ContentDraw::record`'s per-command `PushConstants` / draw-block path, `ContentImages`' single 1x1 copy, and
  `FrameHead`'s `SlotStorage<T>`** were re-read and left as reviewed in reviews 50–51.

## 5. Verified

- `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 error, 0 warning from the plugin).
- `test_vk`: **322 cases / 49 suites** (320 passed, 2 environment skips — the
  `VkBuiltinProgramTest.ARecycledAddressDoesNotInheritThePreviousInstanceBytes` and
  `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels` allocator address-recycling skips on this
  machine; the two new cases are `CoreKeysTest.TheDynamicSnapshotCarriesEveryCommandStateAndNoTopology` and
  `VkMemoryAllocatorTest.EveryMemoryPurposeHasItsOwnClauseAndStreamNamesDeviceLocalMemory`).
- 18 static gates green: `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`,
  `check_include_hygiene`, `check_comment_blocks`, `check_api_style`, `check_export_annotations`,
  `check_diagnostic_formats`, `check_vk_exposure`, `check_vk_bindings`, `check_vk_buffer_creation`,
  `check_vk_dynamic_states`, `check_vk_layout_literals`, `check_vk_limits`, `check_backend_abi`,
  `check_header_symbols`, `check_public_docs`.

## 6. References

- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{SubmissionTimeline,DeviceCore,FrameTimeline,FrameDriver,RetirementQueue,DrawState,ContentDraw,ContentImages,FrameHead,ContentPlanner,MemoryAllocator,HostBuffer,DynamicRendering,TargetObjects,TargetPlan,TargetTable,DeviceWindows,WindowSystem,WindowTarget}.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/{SubmissionTimeline,DeviceCore,DeviceLifecycle,FrameDriver,RetirementQueue,DrawState,ContentDraw,ContentImages,ContentPlanner,MemoryAllocator,DynamicRendering,TargetObjects,TargetPlan,TargetTable,DeviceWindows,WindowSystem,WindowTarget}.cpp`.
- Tests: `tests/test_vk/BackendMechanismTest.cpp`
  (`CoreKeysTest.TheDynamicSnapshotCarriesEveryCommandStateAndNoTopology`),
  `tests/test_vk/MemoryTest.cpp`
  (`VkMemoryAllocatorTest.EveryMemoryPurposeHasItsOwnClauseAndStreamNamesDeviceLocalMemory`),
  `tests/test_vk/CMakeLists.txt` (`SubmissionTimeline.cpp`).
- Design: `.ai/design/vk-backend.md` §2.11 / §2.15 / §2.18 / §2.19 / §2.30 / §4.3,
  `.ai/design/graphics-sessions.md` §2.6 / §3.1.6 / §4 / §6.4 / §9.2 / §10.1,
  `.ai/design/graphics-rendering.md` §2.8 / §2.11.
- Prior pass: `graphics-2026-12-23-review-51-code-structure-main-body-clarity-framework.md`.
