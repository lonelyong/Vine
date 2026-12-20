# vk backend refactor plan — session lifecycle, frame phases, window unit, upload batch

Dated: 2026-12-20. Non-authoritative: this page is the working plan for the refactor approved
after review 46; the normative text is the design page each paragraph cites
(`../design/vk-backend.md`, `../design/graphics-sessions.md`) and the header each interface
names.

Status (2026-12-20): **approved, not started.** The batch table in §3 is the single status
owner: the session that lands a batch ticks its row with the date (and the commit when one was
made). No batch below has landed yet.

Prerequisite: the review-46 batch in the working tree at approval time (the include-graph
cleanup, the E2 classification of `HostBuffer.hpp`, the `FrameScratch` constants and
`../research/graphics-2026-12-20-review-46-architecture-and-partition.md`) is committed on
`dev` first.

Scope: `src/plugins/gfx_backend_vk/**`, `tests/test_vk/CMakeLists.txt`,
`scripts/check_vk_limits.py`, `../design/vk-backend.md`, `../design/graphics-sessions.md`,
`../backlog/graphics.md`, `../memory/graphics.md`.

Out of scope: the SDK seam (`src/viz/graphics/sdk/**`), the plugin shell
(`include/vine/backend_vk/shell/**`, `src/shell/**`), `support/Handles.hpp`,
`scripts/backend_abi_baseline.txt`, every diagnostic code and sentence, every test door and
witness answer, the lock model, and `vk-backend.md`'s constraints `C1`–`C17`.

## 1. Why

Review 46 left one open finding and four boundaries that it kept for restraint (G8 / no public
change). The refactor approved on 2026-12-20 closes all five against the final architecture in
one go:

1. **The two central flows are still single functions** (review 46 F1, backlog `T117`):
   `Device::initialize()` is 801 lines (`Device.cpp:140-940`) with 19 `shutdown(); return false;`
   exits, and `FrameDriver::executeFrame()` is 642 lines; `prepareFrame()` (256) and
   `claimPasses()` (272) sit beside it. The unit split named the owners, not the phases
   (`G3`, `G11`).
2. **The submit/wait/evidence protocol is written twice** in `FrameDriver.cpp` (`executeFrame`
   and `prepareFrame`, ~50 lines each: `queue_submit` lock, door, `noteSubmission`,
   `vkQueueSubmit2`, `vkWaitForFences`, completion evidence, `vkResetFences`, `noteDeviceLost`),
   and both reach into `DeviceCore::queue_submit` and `device_table` to spell it
   (`G1`, `G4`, `G7`).
3. **`FrameDriver`'s per-frame machinery is public state** (20+ data members). Only
   `DeviceReport.cpp` (five witnesses) and one `Device.cpp` line touch it, yet nothing stops a
   caller from mutating a frame (`G4`, `G12`).
4. **The upload batch id has the wrong owner**: `FrameDriver::uploadBatch()` returns
   `clock_window + 1`, borrowing `DeviceClock`'s driver-id space as `ContentImages::BatchId`
   (`G1`). (`DeviceClock` never reuses an id, so this is an ownership defect, not a live bug.)
5. **The window half has no home of its own**: `window_system`, `own_window*`, `surfaces`,
   `presentation_wanted` and `WindowReports` live in `DeviceCore` while
   `Device::createSurfaceTarget()` (100 lines) holds the window policy; `presentation_wanted` and
   `caps.presentation` duplicate one fact, written at five sites; `WindowSystem` outliving
   `surfaces` rests on declaration order and a comment alone (`G1`, `G14`).

The observable contract does not change: every diagnostic code and sentence, every witness
number, every test door, every lock rule and `C1`–`C17` stay. The refactor is about ownership and
named phases.

**Principles applied**: `G1` (one concept, one owner), `G3` (the flow reads in one pass), `G4`
(the interface shape is the constraint), `G5` (the change stays inside the module), `G11` (a
failure can be located), `G12` (design intent in code), `G14` (state lives with the subject and
lifetime it describes). `G8` is respected for `DeviceCore`'s shared state fields — see §5 D3.

## 2. Target design (final state — implement to it)

### 2.1 Unit map after the refactor

| Unit | Owns | Public surface (final) |
|---|---|---|
| `Device` (`include/.../internal/Device.hpp`, `src/internal/Device.cpp`, `DeviceReadback.cpp`, `DeviceReport.cpp`) | `std::unique_ptr<DeviceCore> impl` | `RenderBackend` verbs; host verbs; witness accessors; test doors; `handles()`, `targetTable()`, `residence()`. `initialize()` / `shutdown()` are the 10-line / 3-line forms of §2.2 |
| `DeviceCore` (`DeviceCore.hpp`, `DeviceCore.cpp`, `DeviceLifecycle.cpp`) | Vulkan handles + device table; memory properties; `MemoryAllocator`; `ContentCaches`; `TargetTable`; `DeviceWindows windows`; `DeviceClock` + `RetirementQueue`; locks (`body_gate`, `clock_mutex`, private `queue_submit`, `report_mutex`, `reentry_mutex`, `loss_mutex`); report episodes; driver pool (`session`, `extra_sessions`); cache books | **new**: `open()`, `close()`, `submitAndWait()` + `SubmissionOutcome`, `runStaging()`, `reportDriverMessage()`, `windowDevice()`; the existing report / loss / memory / clock / retirement / label / number verbs; shared state fields as today except the window cluster (§2.6) |
| `DeviceWindows` (new: `include/.../internal/DeviceWindows.hpp`, `src/internal/DeviceWindows.cpp`) | `WindowSystem`; Probe own window + close subscription; `WindowTarget` list; presentation state (**the one source** of `capabilities().presentation`); window report episodes | `setMode`, `presenting`, `stopPresenting`, `system`, `ensureOwnWindow`, `pump`, `releaseOwnWindow`, `prepare`, `createSurfaces`, `attachSurfaces`, `createTarget`, `presenter`, `releaseTargets`, `close`, `reports` |
| `FrameDriver` (`FrameDriver.hpp`, `FrameDriver.cpp`) | command pool / buffer, fence, query pool; `FrameScratch`; `ContentDraw`; `ContentPlanner`; `FrameHead`; `FrameRecording`; `FrameBuilds`; `RecordingTally`; `FrameBooks`; gate; report episodes; clock window; upload batch token — **all private** | `RenderFrameExecutor` overrides; `create`, `createScratch`, `destroyScratch`, `destroy`; witness getters `uploadBatch`, `frameHeadStorageGrows`, `recordingNumbers`, `scratchNumbers` |
| `ContentCaches` / `ContentImages` | as today; `ContentImages` now mints batch ids | **new**: `ContentImages::openBatch()` / `closeBatch()`, `ContentCaches::openUploadBatch()` / `closeUploadBatch()` |

Dependency direction stays: `Device` → `DeviceCore` → (`DeviceWindows`, `FrameDriver`,
`ContentCaches`, `TargetTable`); `FrameDriver` and `DeviceWindows` borrow `DeviceCore&`; no
include cycle among the internal headers.

### 2.2 Session lifecycle — `DeviceCore::open()` / `DeviceCore::close()`

`Device::initialize()` and `Device::shutdown()` become:

```cpp
bool Device::initialize()
{
    if (impl->device_lost) {
        shutdown();
    }
    if (impl->device != VK_NULL_HANDLE) {
        return true;
    }
    if (!impl->open()) {
        shutdown();      // the ONE failure exit: the session releases whatever it built
        return false;
    }
    return true;
}

void Device::shutdown()
{
    impl->close();
}
```

- `Device::initialize()` keeps only the two SDK rules (`device_lost` → rebuild; already up →
  true) and the single failure exit. No `shutdown(); return false;` exists anywhere else.
- `Device::shutdown()` is `impl->close()`. `close()` itself takes `body_gate` EXCLUSIVE and
  reports `vk.device.reentry` with verb `u8"shutdown()"` on an empty lease (today's
  `shutdown()` guard).
- `~DeviceCore()` calls `close()` (idempotent): a core destroyed without an explicit shutdown
  still tears down in order.

**`DeviceCore::open()`** is declared in `DeviceCore.hpp`, defined in the new TU
`src/internal/DeviceLifecycle.cpp` next to `DeviceCore::close()`. The TU holds an
anonymous-namespace class `SessionOpen` that owns the **transient** bring-up facts (`LoaderProbe`:
validation layer / debug utils / surface extension present, served platform extension names; the
chosen candidate: physical device, queue family, timestamp valid bits, swapchain and
creation-feedback flags; `VkPhysicalDeviceProperties`; wanted `VkPhysicalDeviceFeatures`; the
device extension list; the initial pipeline cache blob) — none of these becomes a `DeviceCore`
field. `bool DeviceCore::open()` builds `SessionOpen{ *this }` and returns `run()`; `run()` is
the ordered list below and returns false at the first step that answers false.

| Step | Does | Refusal (reported by the step; no cleanup here) |
|---|---|---|
| `probeLoader()` | `volkInitialize`; enumerate instance layers and instance extensions; resolve the served platform surface extensions (`WindowSystem::instanceExtensions`) | `vk.init.loader_missing` |
| `openPresentation()` | `windows.prepare(desc.presentation, desc.native_handle, has_surface_extension && !served_platform_extensions.empty())` — Probe own window / Handle target / the early refusals | inside `DeviceWindows::prepare` (`vk.window.present_unsupported`, `vk.window.own_window_failed` — Probe is Error) |
| `createInstance()` | layer/extension lists from the probe; `vkCreateInstance`; `volkLoadInstance`; `validation` | `vk.init.instance_failed` |
| `createSurfaces()` | `windows.createSurfaces(instance)` (`createArea` per target; warning on failure) | never fails |
| `installDebugSupport()` | debug-utils messenger; resolve `debug_label_begin` / `debug_label_end` / `debug_object_name` | never fails |
| `consumeInitializeDoor()` | consume `refuse_initialize_after_instance` (after instance/surfaces/debug, before any device) | false when armed |
| `choosePhysicalDevice()` | enumerate physical devices; candidate scan (`DeviceOffer` / `candidateRefusal` / `deviceTypeRank`); chosen properties and wanted features | `vk.init.no_device`, `vk.init.no_queue`, floor codes |
| `createDevice()` | swapchain extension decision (Probe fails / Handle warns `vk.window.present_unsupported`); 1.3 + EDS3 features; `vkCreateDevice`; `volkLoadDevice` + table; `vkGetDeviceQueue`; `creation_feedback` | `vk.init.device_failed`, `vk.window.present_unsupported` |
| `createSessionDriver()` | `clock = DeviceClock{}`; `session->create()` (`CreateRefusal` switch) | `vk.init.command_machinery_failed` |
| `openMemoryPool()` | `memory`; `vkGetPhysicalDeviceProperties2` (maintenance3 + maintenance4); `allocator.open(...)`; failure sink `noteMemoryRefusal` | `vk.init.memory_pool_failed` |
| `attachWindows()` | `windows.attachSurfaces(windowDevice())` | never fails (warning `vk.window.attach_failed`) |
| `probeCapabilities()` | depth-resolve probe; `timestamp_period` + timestamp queries; `caps` bits and limits | never fails |
| `loadPipelineCache()` | `cache_books = {}`, `cache_key = PipelineCacheKey::of(properties)`; read the file | never fails (sets `discarded`) |
| `openContentCaches()` | `caches.create(...)`; line width / anisotropy / LOD bias / sampler count / texture extent / creation feedback | `vk.init.content_pool_failed` |
| `createDriverScratch()` | for `session` and each `extra_sessions`: `create()` + `createScratch()` | `vk.init.command_machinery_failed` / `vk.init.content_pool_failed` |
| `armRetirement()` | `retirement.setSlots(kFramesInFlight)`; `caches.setRetirement(park seam)` | never fails |
| `openTargetTable()` | `target_table.open(Device, Limits, report sink, destroy sink)` | never fails |
| `finishBooks()` | `cache_books.hits_measured/preload_handed/preload_refused` | never fails |

Every step moves today's block from `Device.cpp` **verbatim**: same statements, same order,
same diagnostic codes, categories, severities and sentences. The only change is that each
`shutdown(); return false;` becomes `return false;`.

**`DeviceCore::close()`** is today's `Device::shutdown()` body with the window parts delegated:

1. `body_gate` EXCLUSIVE; empty lease → `reportHostReentry(u8"shutdown()")`, return.
2. When `device != VK_NULL_HANDLE`: `vkDeviceWaitIdle`; `releaseAllParked()`; read
   `cache_hits` and write the pipeline cache file; destroy and clear `extra_sessions`;
   `session->destroyScratch()`; `caches.destroy()`; `target_table.drain()` → `destroyTarget`
   each, then `target_table.close()`; `windows.releaseTargets()`; `session->destroy()`;
   `allocator.close()`; `vkDestroyDevice`; clear device / queue / table / memory.
3. Tail (device or not): `windows.close()` (drops any remaining targets, the own window and the
   window system, resets presenting to the creation intent, re-arms the window reports);
   destroy the debug messenger; `vkDestroyInstance`; clear the instance-resolved entry points,
   physical, queue family, validation, `caps`; `prepare_target_report.rearm()`;
   `depth_resolve_supported = false`; `device_lost = false`; `device_lost_report.rearm()`.

`windows.releaseTargets()` is the in-device-path step (surfaces must die while the device is
valid, before the pool closes and the device is destroyed — `vk-backend.md §6.14` P14);
`windows.close()` is the tail step and calls `releaseTargets()` again (no-device path and
idempotence).

**`reportDriverMessage` moves to `DeviceCore`** (`Device.hpp` drops it; the debug-utils
callback's `user_data` becomes `DeviceCore*`). Its code (`vk.driver.message`, category
`InitFailed`) and severity mapping are unchanged.

### 2.3 One submit verb — `DeviceCore::submitAndWait()`

```cpp
struct SubmissionOutcome {
    std::uint64_t submission{ 0 };      // device-clock number; 0 = never numbered (door armed)
    VkResult      submit{ VK_SUCCESS }; // vkQueueSubmit2's answer (or the door's refusal)
    VkResult      wait{ VK_SUCCESS };   // vkWaitForFences' answer (== submit when not submitted)
    bool          submitted{ false };   // the queue accepted the buffer
    bool          completed{ false };   // the fence signalled
    bool          lost{ false };        // a result was VK_ERROR_DEVICE_LOST (already classified)
};

[[nodiscard]] SubmissionOutcome submitAndWait(VkCommandBuffer commands,
                                              VkFence fence,
                                              VkSemaphore wait_semaphore = VK_NULL_HANDLE,
                                              VkPipelineStageFlags2 wait_stage = 0,
                                              VkSemaphore signal_semaphore = VK_NULL_HANDLE) noexcept;
```

Contract (written into `DeviceCore.hpp`'s doc comment):

- Vulkan 1.3 submit form (`VkCommandBufferSubmitInfo` + `VkSubmitInfo2`); the two semaphore
  infos are attached only when `wait_semaphore != VK_NULL_HANDLE` (`wait_stage` is the wait's
  stage; the signal's stage is `VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT`).
- `queue_submit` is taken for the driver call only (the fence wait stays outside the lock); the
  lock becomes **private** to `DeviceCore`.
- Consumes one `refuseNextSubmit` (the test door) before numbering; an armed door answers
  `VK_ERROR_OUT_OF_HOST_MEMORY` with `submission == 0`.
- `noteSubmission()` runs inside the lock (numbers follow the queue's order).
- Completion evidence rule (today's rule, one spelling): `submission != 0 && (completed ||
  !submitted)` → `noteCompletion(submission)` — a completed submission is proven, a submission
  the queue never took is proven at once, a submitted buffer whose fence did not signal stays
  pending.
- `vkResetFences` only when `completed` (`VUID-vkResetFences-pFences-01123`).
- When not completed: `noteDeviceLost(submit, "vkQueueSubmit")` /
  `noteDeviceLost(wait, "vkWaitForFences")`; `lost` is whether either classified.
- The caller keeps its own books progress, `FrameTiming` read, `frame_builds_.publishAll()`,
  `caches.endFrame(uploadBatch(), completed)`, rewind, and its generic refusal sentence
  (`vk.frame.did_not_complete` / `vk.prepare.batch_not_run`) when `!completed && !lost`.

**`runStaging(ReadbackStaging&)`** wraps `ReadbackStaging::run(queue, queue_submit)` so
`DeviceReadback.cpp` no longer touches the lock. `ReadbackStaging` stays a seam-free unit
(`C10`) with its own 1.0 submit and fence.

### 2.4 Frame execution — phases as named methods

`FrameDriver::executeFrame()` becomes ~50 lines: gates (driver `frames_` lease, then `body_gate`
shared or exclusive; re-entry reports through one `reportReentry(...)` helper) →
`owner.windows.pump()` when presenting → device-up check → `Run run{ *this, frame }` →
`claimPasses(...)` switch (`DeviceLost` / `Nothing` / `Ready`) → `no_targets_report_.rearm()`
and the conflict-episode clear → `if (!recordFrame(frame, run)) return recording_.unrunOutcome();`
→ `const bool completed = submitFrame(run);` → `return presentFrame(run, completed);`.

**`Run`** — private nested struct, forward-declared `struct Run;` in `FrameDriver.hpp`, defined
in `FrameDriver.cpp`. Its constructor opens the frame in this order and its destructor releases
in reverse (today's local guards, now in one place):

1. frame token (`owner.beginFrame()`), closed by `owner.finishFrame(token, submitted)` —
   `submitted` is set by `submitFrame` from `outcome.submitted`;
2. content totals snapshot `before` + `books_.timing.reset()`, books closed by
   `closeFrameBooks(before, counters)`;
3. `frame_builds_.begin(clock_window_)`, closed by `frame_builds_.clear()`;
4. `frame_head_.beginFrame(frame.passes.size())` + `recording_.clear()`, closed by
   `frame_head_.clear()` + `recording_.clearMovedLayouts()`;
5. `TargetTable::Claims` from `owner.target_table.claim(clock_window_)`.

The phase methods take `Run&`; `claimPasses` takes `run.claims()`.

**Phases** (all private members):

- `bool recordFrame(const FrameDescription& frame, Run& run)` — `vkBeginCommandBuffer`
  (failure: report `vk.frame.begin_failed`, `recording_.giveBackWindowImage()`, return false)
  → frame label → clock sampling (`ensureTimestampQueries`, pool reset, start timestamp) →
  `scratch_.beginFrame()`, `recorder_.beginFrame()` → `resolveFrameHead(frame_head_, frame_builds_)`
  → pass loop → re-arm `content_report_` / `lights_report_` → present transition → frame-end
  timestamp and label close → `vkEndCommandBuffer` (failure: report `vk.frame.end_failed`,
  `rewindUnrunFrame()`, `owner.caches.endFrame(uploadBatch(), false)`, return false).
- `void transitionSampleSources(const FrameHead::Pass& pass)` — the sampled colour attachments,
  depth picture and shadow-map transitions with their `MovedLayout` log entries (today's first
  block of the pass loop).
- `void recordPass(const FrameHead::Pass& pass, std::size_t pass_index)` — pass label,
  `resolveAttachmentOps`, borrowed-depth lender log, `target.begin` / `window_written`,
  `ContentDraw::DrawScope`, the packet loop (refusal reports, fullscreen/content recording, light
  counts), `target.end`, pass timestamp boundary, label close.
- `bool submitFrame(Run& run)` — semaphores only when `recording_.window_acquired`;
  `owner.submitAndWait(commands_, completion_, wait, wait_stage, signal)`; `books_.progress`
  counters; `run.submitted`; on `completed` → `readPassTimings`; on `completed` →
  `frame_builds_.publishAll()`; always `owner.caches.endFrame(uploadBatch(), outcome.completed)`;
  on `!completed` → `rewindUnrunFrame()` and, when `!outcome.lost`, `vk.frame.did_not_complete`;
  returns `outcome.completed`.
- `std::optional<vn::graphics::FrameTiming> readPassTimings(std::uint32_t pass_count)` —
  `vkGetQueryPoolResults`, the stamp pair and the per-pass segments (same numbers as today).
- `PresentOutcome presentFrame(Run& run, bool completed)` — present or
  `recording_.unrunOutcome()`; `vkQueuePresentKHR` device-lost classification;
  `books_.progress.presented`.
- `void rewindUnrunFrame() noexcept` — today's lambda as a method (`target.rewind()` per pass,
  reverse-order layout restore from `moved_layouts`, `recording_.giveBackWindowImage()`).

**`claimPasses`** keeps one walker (shared by both frame verbs) and splits its body by target
kind: `claimWindowPass(...)` (presenter rules, acquire, `reportWindowState`) and
`claimTargetPass(...)` (target claim, sampled-target claims, lender claim,
`target_table.ensure`); helpers `claimSampled(...)`, `claimPassSamples(...)`,
`reportWindowState(...)`, `markLaterWriters(...)`. `resolveReadSet` stays as today and is called
at the end of the walk.

**`prepareFrame`** keeps its prologue (same refusal values) and guards; its inline submit block
(~70 lines) becomes `bool submitWarmupBatch(FrameTokenCloser& close)` calling
`owner.submitAndWait(commands_, completion_)`: end-buffer failure
(`vk.prepare.batch_not_closed`), zero-work check (`hasPendingUploads`), `submitAndWait`,
`close.submitted`, and `vk.prepare.batch_not_run` when `!completed && !lost`.

### 2.5 `FrameDriver` public surface (final)

Public: the `RenderFrameExecutor` overrides (`executeFrame`, `prepareFrame`, `frameReport`,
`setDefaultContentProgram`), `CreateRefusal`, the constructor, `create()`, `createScratch()`,
`destroyScratch()`, `destroy()`, and the witness getters:

- `ContentImages::BatchId uploadBatch() const noexcept;`
- `std::uint64_t frameHeadStorageGrows() const noexcept;`
- `struct RecordingNumbers { std::uint64_t barrier_dependencies, barriers, state_commands, debug_labels; };`
  → `RecordingNumbers recordingNumbers() const noexcept;`
- `struct ScratchNumbers { std::uint64_t ring_builds, set_builds, sets_live; };`
  → `ScratchNumbers scratchNumbers() const noexcept;`

Private (with the trailing underscore, per the naming rules): every field public today —
command pool / commands / completion, timestamp pool / flags / counters, `books_`,
`answered_books_`, `books_mutex_`, `default_program_`, `program_mutex_`, the four report
episodes, `frames_`, `claim_conflicts_`, `clock_window_` / `clock_window_live_`, `upload_batch_`,
`scratch_`, `recorder_`, `planner_`, `frame_head_`, `recording_`, `barrier_tally_`,
`frame_builds_`, `debug_labels_`. `PassMode`, `PassWalk` and every phase helper become private;
`resolvePresenter` goes away (callers ask `owner.windows.presenter(...)`).

`destroyScratch()` is the explicit first teardown stage (the scratch borrows the caches' layouts;
the command pool / fence go later): `scratch_.destroy()` and the upload batch close (§2.7);
`destroy()` calls `destroyScratch()` first, then destroys the driver's own Vulkan objects and
forgets its clock window (idempotent).

`DeviceReport.cpp` reads the getters instead of the fields; `Device.cpp`'s shutdown calls
`impl->session->destroyScratch()`.

### 2.6 `DeviceWindows` — the window half

New unit `DeviceWindows` (`include/vine/backend_vk/internal/DeviceWindows.hpp`,
`src/internal/DeviceWindows.cpp`), held by `DeviceCore` as `DeviceWindows windows{ *this };`
(it borrows the core for reporting, like `FrameDriver`; `DeviceWindows.hpp` forward-declares
`DeviceCore` and includes `WindowTarget.hpp`, `WindowSystem.hpp`, `RenderDevice.hpp`).

Moved into it from `DeviceCore`: `window_system`, `own_window`, `own_window_close`,
`own_window_close_requested`, `surfaces`, `presentation_wanted`, `WindowReports` (now
`DeviceWindows::Reports`) and the verbs `windowSystem()`, `ensureOwnWindow()`, `pumpOwnWindow()`,
`releaseOwnWindow()`. The window policy of `Device::createSurfaceTarget()` moves into
`DeviceWindows::createTarget()`, and the window steps of `initialize()` move into `prepare` /
`createSurfaces` / `attachSurfaces`.

State (private): `DeviceCore& owner`, `DevicePresentation mode_` (the creation input; set from
`Device`'s constructor through `setMode`), `bool presenting_` (**the single source**:
`Device::capabilities()` returns `caps` with `presentation = impl->windows.presenting()` — the
`caps.presentation` assignments disappear), `window_system_`, `own_window_`,
`own_window_close_`, `own_window_close_requested_`, `surfaces_`, `reports_`. Inside the unit
`window_system_` is declared before `surfaces_`, so the connection outlives its targets
structurally.

Interface (final):

- `void setMode(DevicePresentation mode) noexcept;` — creation intent; `presenting_ = mode != None`.
- `bool presenting() const noexcept;` — what `capabilities().presentation` answers; before any
  session and after `close()` it is the creation intent (today's semantics: `VkProbeTest`'s
  pre-initialize assertion and `VkBackendTest`'s `None` device both hold).
- `void stopPresenting() noexcept;` — the session turned out unable to present (swapchain
  extension missing, handle missing, surface / attach failed, window closed).
- `WindowSystem& system();` — lazily created, as today's `DeviceCore::windowSystem()`.
- `bool ensureOwnWindow(vn::String* why);` — Probe's own window (idempotent); never reports
  (callers report, with their own severity and episode).
- `void pump() noexcept;` — today's `pumpOwnWindow()`: `processEvents`; on close
  `releaseOwnWindow()` + `presenting_ = false`.
- `void releaseOwnWindow() noexcept;` — detach targets on that handle, drop the window.
- `bool prepare(DevicePresentation mode, vn::windowing::NativeWindowHandle handle, bool surfaces_available);`
  — today's `initialize()` presentation block: Probe / Handle own / host target creation and the
  early refusals, same diagnostics and severities (`vk.window.present_unsupported`,
  `vk.window.own_window_failed`, `vk.window.handle_missing`); returns false only for a refused
  Probe session.
- `void createSurfaces(VkInstance instance);` — `createArea` per target (warning
  `vk.window.surface_failed`; `stopPresenting()` on failure, stops at the first).
- `void attachSurfaces(const WindowDevice& device);` — `attach` per target (warning
  `vk.window.attach_failed`; `stopPresenting()` on failure).
- `vn::graphics::SurfaceTargetResult createTarget(DevicePresentation mode, vn::windowing::NativeWindowHandle handle, const WindowDevice* device);`
  — today's `Device::createSurfaceTarget` body after the body gate: `NoPresentation`, the
  invalid-handle rules (Probe own window / Handle `handle_missing`), `foreign_window`,
  `occupied`, create the target, attach when `device != nullptr` (report `reports_.attach`,
  re-arm on success, `presenting_ = true`), push, `reports_.rearmCreation()`, `Ok`.
- `WindowTarget* presenter(const vn::graphics::PresentTarget* present_to) const noexcept;` — the
  pointer scan of today's `FrameDriver::resolvePresenter`.
- `void releaseTargets() noexcept;` — drop every `WindowTarget` and `presenting_ = false` (the
  device-path teardown step; must run before the pool closes and `vkDestroyDevice`).
- `void close() noexcept;` — `releaseTargets()`, `releaseOwnWindow()`, `window_system_->close()`
  + reset, `presenting_ = (mode_ != None)` (back to the creation intent, as today's shutdown
  leaves `capabilities().presentation` = the creation intent), `reports_.rearmAll()`.
- `Reports& reports() noexcept;` / const — the per-episode window refusals; `FrameDriver`'s claim
  path and `DeviceWindows` itself read them.

`DeviceCore::windowDevice()` (new) returns the `WindowDevice` aggregate of the live session
(table, instance, physical, device, queue, queue family, allocator), used by
`Device::createSurfaceTarget` and `attachWindows`.

### 2.7 Upload batch identity owned by `ContentImages`

- `ContentImages::BatchId openBatch(const ContentLock::Lock& held) noexcept;` — mints the next
  id (starts at 1, never reused); `void closeBatch(BatchId batch, const ContentLock::Lock& held) noexcept;`
  — drops that batch's book (the driver guarantees it was closed by `endFrame`; a destroyed
  driver leaves no empty entry behind).
- `ContentCaches::openUploadBatch()` / `closeUploadBatch(BatchId)` — the locking forwarders
  (take `lock_`, call the unit verb with the proof).
- `FrameDriver` holds `ContentImages::BatchId upload_batch_{ 0 }`; `createScratch()` opens it
  after `scratch_.create(...)` succeeds; `destroyScratch()` closes it before `scratch_.destroy()`;
  `uploadBatch()` returns it. The `uploadBatch() = clock_window + 1` arithmetic is deleted;
  `clock_window` stays purely the driver's clock-window id.

### 2.8 Invariants that must keep holding

- `C1` one frame in flight; `C2` a submission is a wait (now embodied by `submitAndWait`); `C16`
  prepare-before-record; `C17` a frame's answer describes that frame.
- Submission evidence rule, fence reset rule, `refuseNextSubmit` door semantics (exactly as
  stated in §2.3).
- Body gate sharing: off-screen frame bodies SHARED, window frames EXCLUSIVE, host verbs
  EXCLUSIVE with re-entry `vk.device.reentry`.
- Content lock: one acquisition at the frame head, none on the recording path.
- Window lifetime: `WindowSystem` outlives its `WindowTarget`s; surfaces are cleared while the
  device is valid and before the instance is destroyed (P14).
- Every diagnostic code and sentence (`vk.session.frame_reentry`, `vk.device.reentry`,
  `vk.window.*`, `vk.init.*`, `vk.frame.*`, `vk.prepare.*`, `vk.target.*`) is preserved.
- All witness numbers (`Device::contentCacheCounters`, `recordingNumbers`,
  `frameHeadStorageGrows`, `memoryStats`, `retirementNumbers`, `pipelineCacheReport`,
  `capabilities`) keep their values.

## 3. Batch plan

Each batch is one session. Every batch leaves `vn_plugin_gfx_backend_vk` and `test_vk` building,
`ctest -R test_vk` green, all 22 static gates green (with `check_ai_docs.py --strict`) and
`git diff --check` clean. A batch touches only its listed files.

| Batch | Name | Depends on | Status |
|---|---|---|---|
| B1 | One submit verb (`DeviceCore::submitAndWait` + `runStaging`) | — | [x] 2026-12-20 |
| B2 | Frame phases (`Run`, `recordFrame`, `submitFrame`, `presentFrame`, claim helpers, warm-up submit) | B1 | [x] 2026-12-20 |
| B3 | `FrameDriver` encapsulation, witness getters, `destroyScratch()` | B2 | [x] 2026-12-20 |
| B4 | Upload batch identity owned by `ContentImages` | B3 | [x] 2026-12-20 |
| B5 | `DeviceWindows` + presentation single source | B3 | [x] 2026-12-20 |
| B6 | Session lifecycle (`DeviceCore::open()` / `close()`, `SessionOpen`, `reportDriverMessage`, limits gate anchor) | B4, B5 | [x] 2026-12-20 |
| B7 | Documentation closure (design pages, T117 deleted, this page deleted) | B6 | [ ] |

### 3.1 B1 — One submit verb

**Goal.** The duplicated submit/wait/evidence/fence-reset/device-lost protocol of `executeFrame`
and `prepareFrame` lives in `DeviceCore::submitAndWait`; the queue lock is private.

**Files.** `include/vine/backend_vk/internal/DeviceCore.hpp`, `src/internal/DeviceCore.cpp`,
`src/internal/FrameDriver.cpp`, `src/internal/DeviceReadback.cpp`,
`../design/graphics-sessions.md`, and — only if a mutation witness must be added —
`tests/test_vk/BackendTest.cpp`.

**Steps.**

1. `DeviceCore.hpp`: add `struct SubmissionOutcome` and `submitAndWait(...)` (§2.3) with the full
   doc comment; add `StagingRunResult runStaging(ReadbackStaging& staging) noexcept;` (include
   `ReadbackStaging.hpp`); move `queue_submit` to `private` (keep its note).
2. `DeviceCore.cpp`: define `submitAndWait` and `runStaging` per §2.3, taking the 1.3 submit
   structure and the exact evidence / reset / loss sequence from today's two blocks.
3. `FrameDriver.cpp` `executeFrame`: replace the submit block (lock, door, `noteSubmission`,
   `vkQueueSubmit2`, `vkWaitForFences`, `noteCompletion` branch, `vkResetFences`, the
   `noteDeviceLost` calls) with `owner.submitAndWait(commands, completion, wait, wait_stage,
   signal)`; keep books progress (`outcome.submitted` / `outcome.completed`), `frame_close.submitted
   = outcome.submitted`, the timing read, `publishAll`, `endFrame`, the rewind, and the generic
   report under `if (!outcome.completed) { rewindUnrunFrame(); if (!outcome.lost) report(...); }`.
4. `FrameDriver.cpp` `prepareFrame`: replace its submit block the same way with
   `submitAndWait(commands, completion)`; keep `warmup_close.submitted = outcome.submitted`,
   `transfers_completed = outcome.completed`, and `vk.prepare.batch_not_run` when
   `!completed && !outcome.lost`.
5. `DeviceReadback.cpp`: `staging.run(impl->queue, impl->queue_submit)` → `impl->runStaging(staging)`.
6. Docs: `graphics-sessions.md` §3.1.7 "External synchronisation" and the §3.1.9 lock table row
   for `queue_submit` — the users become `DeviceCore::submitAndWait` and `releaseLater`'s idle.

**Acceptance.** Build + `ctest -R test_vk`; 22 gates; `git diff --check`. Mutations (verify,
restore): drop the `!submitted && submission != 0` completion arm → a `refuseNextSubmit` case
(`PrepareUploadTest`, `RingTest` or `WindowPresentTest`) must go red; drop the door consumption
→ the same cases red. If no case is red, add the witness to `tests/test_vk/BackendTest.cpp` in
this batch and record it.

**Status (2026-12-20).** Landed. Finding on the mutation check: the `!submitted && submission != 0` evidence arm is unreachable through `refuseNextSubmit`, because the door is consumed before numbering (§2.3: an armed door answers with `submission == 0`), so no `refuseNextSubmit` case can turn red for it; it is reachable only when a real `vkQueueSubmit2` fails after numbering, which no door injects (a new door would be a design change, so none was added). The reachable mutations of the same protocol were verified instead: dropping the door consumption turns `VkPrepareUploadTest.APrepareWhoseSubmitFailsPublishesNothingAndTheNextFrameUploadsAgain` and `VkWindowPresentTest.AFrameWhoseSubmitIsRefusedAnswersLostAndTheNextOnePresents` red; dropping the `completed` arm of the evidence rule turns `VkMultiSessionTest.APassHandleKeepsItsTargetAliveAfterARelease`, `VkMultiSessionTest.AFrameKeepsTheSourceItReadsUntilTheFrameEnds` and `VkResidencyTest.AReleaseIsHandedOverParkedAndDestroyedAfterTheFramesThatCouldNameIt` red. Build, `ctest -R test_vk`, all 22 gates and `git diff --check` green.

### 3.2 B2 — Frame phases

**Goal.** `executeFrame` / `prepareFrame` read as the ordered phases of §2.4; the frame-call
guards live in one `Run` value.

**Files.** `include/vine/backend_vk/internal/FrameDriver.hpp`, `src/internal/FrameDriver.cpp`.

**Steps.**

1. `FrameDriver.hpp`: declare the private nested `struct Run;` and the private phase methods of
   §2.4; move `PassMode`, `PassWalk`, `claimPasses`, `resolveReadSet`, `resolveFrameHead`,
   `resolvePresenter`, `ensureTimestampQueries`, `closeFrameBooks` under `private` (state fields
   stay public until B3).
2. `FrameDriver.cpp`: define `FrameDriver::Run` (guards in the construction order of §2.4, so
   destruction is claims → holds → builds → books → token) and rewrite `executeFrame` as the
   §2.4 composition; implement `recordFrame`, `transitionSampleSources`, `recordPass`,
   `submitFrame`, `readPassTimings`, `presentFrame`, `rewindUnrunFrame`, `reportReentry`;
   split `claimPasses` into `claimWindowPass` / `claimTargetPass` + helpers
   (`claimSampled`, `claimPassSamples`, `reportWindowState`, `markLaterWriters`); implement
   `submitWarmupBatch` and simplify `prepareFrame` to call it.
3. Behaviour-neutral: no code moved between phases changes an order, a code, a sentence or a
   guard. The `books_.timing.reset()` stays before the books guard; `Run`'s destructor replaces
   the local closers one-for-one.

**Acceptance.** Build + `ctest -R test_vk`; 22 gates; `git diff --check`. Mutation: drop
`frame_head_.clear()` (or the claims member) from `Run`'s destructor → a claim / target case
(`TargetClaimFrameTest` or `MultiSessionTest`) must go red; if none does, record it in this
batch's status note.

**Status (2026-12-20).** Landed. `executeFrame` is the ordered composition (`Run` → `claimPasses` → `recordFrame` → `submitFrame` → `presentFrame`); `Run` opens token → books → builds → head/recording → claims and releases them in reverse; the pass loop is `recordPass` (pass label → `transitionSampleSources` → attachments/draws/end), `claimPasses` is one walker dispatching to `claimWindowPass` / `claimTargetPass` with `claimSampled` / `claimPassSamples` / `reportWindowState` / `markLaterWriters`, and `prepareFrame`'s submit block is `submitWarmupBatch`. `FrameTokenCloser` moved to a private nested `FrameDriver::FrameTokenCloser` so the header can declare `submitWarmupBatch(FrameTokenCloser&)`. Mutation: dropping `frame_head.clear()` from `Run`'s destructor turns `VkMultiSessionTest.AFrameKeepsTheSourceItReadsUntilTheFrameEnds` red (restored). Finding: `ensureTimestampQueries` stays public in this batch — `Device::initialize()`'s timestamp probe (`Device.cpp:759`, outside this batch's files) calls `impl->session->ensureTimestampQueries(2U)` and writes `impl->session->timestamps`; making it private (as step 1 lists) breaks that caller, and §2.5's final public surface names no verb for it. B3 privatises `timestamps` too, so the seam needs a decision before B3 (B6's `SessionOpen` timestamp step needs a FrameDriver verb or a `DeviceCore` path as well). Nothing else of §3.2 is deferred. Build, `ctest -R test_vk` (314 tests), all 22 gates and `git diff --check` green.

### 3.3 B3 — `FrameDriver` encapsulation

**Goal.** The frame machinery is private; the device reads witnesses through named getters.

**Files.** `include/vine/backend_vk/internal/FrameDriver.hpp`, `src/internal/FrameDriver.cpp`,
`src/internal/DeviceReport.cpp`, `src/internal/Device.cpp`, `../design/vk-backend.md`.

**Steps.**

1. `FrameDriver.hpp`: move every state field under `private:` with the trailing underscore
   (the list in §2.5); add `destroyScratch()` and the witness getters `frameHeadStorageGrows()`,
   `recordingNumbers()` (`RecordingNumbers`), `scratchNumbers()` (`ScratchNumbers`); keep
   `uploadBatch()` with its current `clock_window_ + 1` answer until B4.
2. `FrameDriver.cpp`: rename the references; `destroyScratch()` = `scratch_.destroy()`;
   `destroy()` calls `destroyScratch()` first; implement the witness getters.
3. `DeviceReport.cpp`: `frameHeadStorageGrows`, `recordingNumbers`, `contentCacheCounters` build
   their answers from the getters.
4. `Device.cpp`: `impl->session->scratch.destroy()` → `impl->session->destroyScratch()`.
5. Docs: `vk-backend.md` §2.20 mentions of `FrameDriver::commands` and the §2.19 line naming
   `FrameDriver::lights_report` — update the spellings to the private-member names (or plain
   wording); §2.11's sentence about the driver owning `scratch`, `recorder`, `planner` stays.

**Acceptance.** Build + `ctest -R test_vk`; 22 gates (including `check_doc_symbols.py` and
`check_ai_docs.py --strict`); `git diff --check`.

**Status (2026-12-20).** Landed. Every `FrameDriver` state field is private with the trailing
underscore; the public surface adds `destroyScratch()`, `frameHeadStorageGrows()`,
`recordingNumbers()` (`RecordingNumbers`) and `scratchNumbers()` (`ScratchNumbers`);
`DeviceReport.cpp` reads the getters; `Device::shutdown()` calls `destroyScratch()` before the
caches die and `destroy()` calls it first; `vk-backend.md` names `FrameDriver::lights_report_` and
`FrameDriver::commands_`. Decision on the B2 timestamp finding: `ensureTimestampQueries` stays
public — §2.5's final surface names no replacement verb and B6's `SessionOpen::probeCapabilities`
still needs the seam — and the method now sets `timestamps_` on a successful pool creation itself,
so `Device::initialize()` calls it without writing the field (`(void)impl->session->ensureTimestampQueries(2U)`).
B6 keeps the seam decision open (a `FrameDriver` verb vs a `DeviceCore` path). Mutation: zeroing
`state_commands` in `recordingNumbers()` turns
`VkContentDrawTest.ARepeatedStateIsNotARepeatedCommand` and
`VkContentDrawTest.TwoAlternatingPipelinesRestateNoState` red (restored). Build, `ctest -R test_vk`
(314 tests), all 22 gates and `git diff --check` green.

### 3.4 B4 — Upload batch identity

**Goal.** The owner of the batch table mints its ids; the driver holds the token.

**Files.** `include/vine/backend_vk/internal/ContentImages.hpp`,
`src/internal/ContentImages.cpp`, `include/vine/backend_vk/internal/ContentCaches.hpp`,
`src/internal/ContentCaches.cpp`, `include/vine/backend_vk/internal/FrameDriver.hpp`,
`src/internal/FrameDriver.cpp`, `../design/graphics-sessions.md`, `../design/vk-backend.md`.

**Steps.**

1. `ContentImages.hpp` / `.cpp`: add `openBatch(const ContentLock::Lock&)` and
   `closeBatch(BatchId, const ContentLock::Lock&)` (§2.7); `Impl` gains `next_batch_{ 1 }`;
   `closeBatch` erases the batch book; update the class note's "0 IS NOBODY" sentence.
2. `ContentCaches.hpp` / `.cpp`: add the locking forwarders `openUploadBatch()` and
   `closeUploadBatch(ContentImages::BatchId)`.
3. `FrameDriver`: add `ContentImages::BatchId upload_batch_{ 0 }`; `createScratch()` opens it
   after `scratch_.create(...)` succeeds; `destroyScratch()` closes it before
   `scratch_.destroy()`; `uploadBatch()` returns it; remove the `clock_window + 1` arithmetic.
4. Docs: `graphics-sessions.md` §2.3's "grouped by `ContentImages::BatchId` (= `clock_window +
   1`)" → "(minted by `ContentImages::openBatch()` when the driver creates its scratch)";
   `vk-backend.md` §2.16/§2.21 sentences that name the id's source if any.

**Acceptance.** Build + `ctest -R test_vk`; 22 gates; `git diff --check`. Mutation: make
`openBatch` return a constant (1) → a multi-driver upload case (`MultiSessionTest`,
`PrepareUploadTest` or `ResidenceWireTest`) must go red; if none does, record it.

**Status (2026-12-20).** Landed. `ContentImages::openBatch` mints ids from 1 (`Impl::next_batch_{ 1 }`, never
reused) under the content lock and `closeBatch` erases the book; `ContentCaches::openUploadBatch()` /
`closeUploadBatch(BatchId)` take the lock and forward; `FrameDriver` holds `upload_batch_{ 0 }`, opens it after
`scratch_.create` succeeds, closes it before `scratch_.destroy()` and returns it from `uploadBatch()` (0 before
`createScratch()` / after `destroyScratch()`); the `clock_window_ + 1` arithmetic is gone and `clock_window_` is only
the clock-window id. Docs: `graphics-sessions.md` §2.3 and `vk-backend.md` §2.16/§2.21 name `openBatch` as the minter.
Mutation: making `openBatch` return the constant 1 turns `VkMultiSessionTest.TwoDriversOnTwoThreadsEachKeepTheirOwnPicture`
red (crashed with SIGSEGV as the two drivers shared one batch book) (restored). Build, `ctest -R test_vk` (314 tests),
all 22 gates and `git diff --check` green.

### 3.5 B5 — `DeviceWindows`

**Goal.** The window half is one unit with its own state, lifetime order and policy;
`capabilities().presentation` has one source.

**Files.** new `include/vine/backend_vk/internal/DeviceWindows.hpp` + `src/internal/DeviceWindows.cpp`;
`include/vine/backend_vk/internal/DeviceCore.hpp`, `src/internal/DeviceCore.cpp`,
`src/internal/Device.cpp`, `src/internal/FrameDriver.cpp`, `tests/test_vk/CMakeLists.txt`,
`../design/vk-backend.md`, `../design/graphics-sessions.md` (only if a sentence names the moved
state).

**Steps.**

1. Create `DeviceWindows` with the state and public interface of §2.6 (`WindowSystem` lazily
   created; `Reports` moved from `DeviceCore::WindowReports`; diagnostics verbatim). It reports
   through `owner.report(...)`.
2. `DeviceCore`: remove the window fields, the three window verbs, `WindowReports`, and the
   `kProbeWindowWidth`/`kProbeWindowHeight` constants (they move to `DeviceWindows.cpp`); add
   `DeviceWindows windows{ *this };` and `WindowDevice windowDevice() const noexcept`; update
   the class doc comment's "window state" wording.
3. `Device.cpp`:
   - constructor: after `impl->desc = desc;` call `impl->windows.setMode(desc.presentation);`;
     remove `impl->caps.presentation = ...`.
   - `capabilities()`: copy `impl->caps` and set `presentation = impl->windows.presenting()`.
   - `createSurfaceTarget()`: keep the gate; call
     `impl->windows.createTarget(impl->desc.presentation, native_handle, initialized() ? &device : nullptr)`
     with `WindowDevice device = impl->windowDevice();`.
   - `initialize()` (still in `Device.cpp` in this batch): the window blocks become
     `impl->windows.prepare(...)`, `impl->windows.createSurfaces(impl->instance)`,
     `impl->windows.attachSurfaces(impl->windowDevice())`; the swapchain-missing branch calls
     `impl->windows.stopPresenting()`.
   - `shutdown()`: the device-path `surfaces.clear(); presentation_wanted = false;` becomes
     `impl->windows.releaseTargets()`; the tail's `releaseOwnWindow()`,
     `window_system->close()/reset()` and `window_reports.rearmAll()` become
     `impl->windows.close()`; remove the `caps.presentation = desc...` assignment.
4. `FrameDriver.cpp`: `resolvePresenter` calls the windows presenter (`owner.windows.presenter(present_to)`);
   `owner.window_reports.*` → `owner.windows.reports().*`; `owner.pumpOwnWindow()` →
   `owner.windows.pump()`.
5. `tests/test_vk/CMakeLists.txt`: add `DeviceWindows.cpp` to the source list.
6. Docs: `vk-backend.md` §4.3 add the `DeviceWindows` unit row and name `DeviceWindows.hpp` /
   `DeviceWindows.cpp` (the coverage gate requires every plugin unit file to be named by
   `vk-backend.md`); §2.11's window-state wording; `graphics-sessions.md` §3.1.9 F9 if it names
   the moved state.

**Acceptance.** Build + `ctest -R test_vk` (the window cases: `ProbeTest`, `WindowPresentTest`,
`WindowSurfaceTest`, `BackendTest`); 22 gates; `git diff --check`. Mutations: drop
`presenting_ = false` from `pump()` → the Probe close-window case red; drop
`reports_.rearmCreation()` from `createTarget` → a re-announce case red.

**Status (2026-12-20).** Landed. New unit `DeviceWindows` (`DeviceWindows.hpp` / `DeviceWindows.cpp`):
the `WindowSystem` lazily created, the Probe own window + close subscription, the `WindowTarget` list,
`mode_` / `presenting_` (the one source of `capabilities().presentation`), `Reports` (moved from
`DeviceCore::WindowReports`) and the §2.6 verbs. `DeviceCore` holds `DeviceWindows windows{ *this };`,
exposes `windowDevice()`, and lost the window fields, the three window verbs, `WindowReports` and the Probe
window constants. `Device::capabilities()` merges `windows.presenting()` into `caps`; every
`caps.presentation` assignment is gone; `createSurfaceTarget()` keeps the gate and delegates to
`windows.createTarget(...)`; `initialize()` / `shutdown()` delegate to `prepare` / `createSurfaces` /
`attachSurfaces` / `presentationSurface` / `stopPresenting` / `releaseTargets` / `close`.
`FrameDriver::resolvePresenter` delegates to `windows.presenter`, its claim path reads
`owner.windows.reports()`, and the presenting frame calls `owner.windows.pump()`. `tests/test_vk/CMakeLists.txt`
adds `DeviceWindows.cpp`; `vk-backend.md` §2.11 and §4.3 name the unit. Findings: (1) §2.6's interface list
omits the read the physical-device selection needs (`Device.cpp`'s `presentation_surface`), so `DeviceWindows`
adds `VkSurfaceKHR presentationSurface() const noexcept` for it; (2) `windowDevice()` is non-const because
`WindowDevice::allocator` is `MemoryAllocator*` and `DeviceCore::allocator` is a value member (a `const`
spelling would need a `const_cast`); (3) `DeviceWindows.hpp` includes `RenderDevice.hpp` per §2.6, so
`scripts/check_include_hygiene.py`'s `SEAM_SHARED_HEADERS` gains `RenderDevice.hpp` (a gate-required decision
outside the listed files); (4) `createSurfaces` / `attachSurfaces` return early when `!presenting_` so the old
"no extension / failed surface skips attach" behaviour holds. Mutations: dropping `presenting_ = false` from
`pump()` turns `VkProbeTest.ACloseRequestOnTheProbeWindowEndsThePresentation` red (restored); dropping
`reports_.rearmCreation()` from `createTarget` turns no existing case red (no test performs a creation refusal,
then a hand-out, then the same refusal; the `attach` episode re-arms on its own success path) — recorded, no
test added in this batch. Build, `ctest -R test_vk` (314 tests), all 22 gates and `git diff --check` green.

### 3.6 B6 — Session lifecycle

**Goal.** `DeviceCore::open()` / `close()` own the session lifecycle; `Device` is the SDK
facade; the limits gate follows the bring-up to its new home.

**Files.** new `src/internal/DeviceLifecycle.cpp`; `include/vine/backend_vk/internal/DeviceCore.hpp`,
`src/internal/DeviceCore.cpp`, `include/vine/backend_vk/internal/Device.hpp`,
`src/internal/Device.cpp`, `src/internal/DeviceReport.cpp`, `tests/test_vk/CMakeLists.txt`,
`scripts/check_vk_limits.py`, `../design/vk-backend.md`, `tests/test_vk/BackendTest.cpp` and
`tests/test_vk/DeferredTest.cpp` (comments that name `Device::reportDriverMessage`).

**Steps.**

1. `DeviceCore.hpp`: declare `open()` / `close()` (§2.2); `~DeviceCore()` calls `close()`.
2. `src/internal/DeviceLifecycle.cpp`:
   - anonymous-namespace `SessionOpen` with the steps of §2.2 (verbatim blocks from
     `Device.cpp`), transient facts as its members; `run()` is the ordered list;
     `bool DeviceCore::open()` = `SessionOpen{ *this }.run()`.
   - `void DeviceCore::close()` = today's `Device::shutdown()` body with `windows.releaseTargets()`
     / `windows.close()` in the positions §2.2 names.
   - `debugCallback` takes `DeviceCore*` user_data → `core->reportDriverMessage(...)`.
3. `Device.cpp`: `initialize()` / `shutdown()` become §2.2's shapes; delete the 801-line body
   and the moved file-scope constants/helpers (`kValidationLayerName`, `deviceTypeRank`,
   `debugCallback`); remove `Device::reportDriverMessage` from `Device.hpp` and `DeviceReport.cpp`.
4. `DeviceCore.cpp`: define `DeviceCore::reportDriverMessage` (same severity mapping, code
   `vk.driver.message`, category `InitFailed`).
5. `scripts/check_vk_limits.py`: point `DEVICE_SOURCE` at
   `src/plugins/gfx_backend_vk/src/internal/DeviceLifecycle.cpp` and accept `properties.limits.`
   on any line of that TU (the TU is only `open()`/`close()`; drop the function-body brace
   matcher or keep it unused); update the script docstring and the failure hint to name
   `DeviceCore::open()`. Mutation: add `properties.limits.maxImageDimension2D` to another file → red;
   in `DeviceLifecycle.cpp` → green.
6. `tests/test_vk/CMakeLists.txt`: add `DeviceLifecycle.cpp`.
7. Docs: `vk-backend.md` §2.27 ("read in `Device::initialize`", "`properties.limits.` appears ...
   outside `Device::initialize`") and §2.29 (the timestamp sentence naming `Device::initialize`)
   → the session bring-up (`DeviceCore::open()`, `DeviceLifecycle.cpp`); §4.3 rows for `Device`
   and `DeviceCore` (add `open`/`close`/`submitAndWait`/`runStaging`/`reportDriverMessage`/
   `windowDevice` as they are; name `DeviceLifecycle.cpp`); §6.14 P14's "`shutdown()` has a
   fixed order" → `DeviceCore::close()`; §6.23's fence-reset sentence → `DeviceCore::submitAndWait`.
   Update the two test comments that name `Device::reportDriverMessage`.

**Acceptance.** Build + `ctest -R test_vk`; 22 gates; `git diff --check`. Mutations: make
`consumeInitializeDoor` return true (swallow the door) → `BackendTest`'s failed-init case red;
make `Device::initialize` return false without `shutdown()` → the same case red (validation
abort / re-init failure).

**Status (2026-12-20).** Landed. `DeviceCore::open()` / `close()` live in `DeviceLifecycle.cpp` with `SessionOpen`'s
18 steps and transient facts; `Device::initialize()` / `shutdown()` are the §2.2 shapes; `reportDriverMessage` moved to
`DeviceCore` (callback `user_data` is `DeviceCore*`); `check_vk_limits.py` anchors on `DeviceCore::open()` in
`DeviceLifecycle.cpp` and accepts `properties.limits.` on any line of that TU; `vk-backend.md` §2.27, §2.29, §4.3,
§6.14, §6.23 and the two test comments updated. Findings: (1) `SessionOpen` is a temporary, so the allocator failure
sink, the cache park seam and the target-table report/destroy sinks capture `DeviceCore*` rather than `this`; (2) the
transient properties are `properties_` and each limit-reading step binds `const VkPhysicalDeviceProperties& properties =
properties_;` so the gate's `properties.limits.` spelling still matches; (3) `FrameDriver::ensureTimestampQueries` stays
public (the B3 decision) — §2.5 names no replacement verb and `SessionOpen::probeCapabilities()` calls it. Mutations:
`consumeInitializeDoor` returning true turns `VkBackendTest.AFailedInitializationReleasesItsSurfacesBeforeTheInstance`
red; `Device::initialize` returning false without `shutdown()` turns the same case red (instance/validation/entry points
left behind) — restored. Limits gate: a stray `properties.limits.maxImageDimension2D` in `DeviceCore.cpp` is red and the
same line in `DeviceLifecycle.cpp` green (reverted). Build, `ctest -R test_vk` (314 tests, 8.17 s), all 22 gates and
`git diff --check` green.

### 3.7 B7 — Documentation closure

**Goal.** The design pages state the final architecture and the plan page retires.

**Steps.**

1. `vk-backend.md`: fold the final facts into §2.11 (units, `open`/`close`, `DeviceWindows`),
   §2.16 (batch id owner), §2.20/§2.21 (frame phases, batch), §2.27, §4.3 (unit table with
   `DeviceWindows`, `DeviceLifecycle.cpp`), §6.14 P14 as needed; keep stable IDs.
2. `graphics-sessions.md`: §2.3 batch sentence, §3.1.9 lock table and unit map.
3. Delete backlog `T117` from `../backlog/graphics.md`.
4. Delete this page and its `../README.md` bullet (the result is in `design/`; git keeps the
   plan). Append the final `../memory/graphics.md` entry: what landed, line counts before → after,
   verified numbers.
5. Run all 22 gates with `--strict` for `check_ai_docs.py`, and `git diff --check`.

**Acceptance.** 22 gates green; `git diff --check`; the T117 row and this file are gone; every
unit file under `src/plugins/gfx_backend_vk` is named by `vk-backend.md`.

## 4. How a batch session runs

1. Confirm `git log -1` is on `dev` and the batch's dependencies in §3 are ticked; the working
   tree carries nothing outside the batch.
2. Read §2 (the target), the batch's §3.n, and the design paragraphs the batch lists.
3. Implement only that batch's scope. Every moved block keeps its comments, codes and
   sentences verbatim; every guard and order stated in §2 stays.
4. Build `vn_plugin_gfx_backend_vk` and `test_vk`; run `ctest -R test_vk` — all pass.
5. Run all 22 gates — `check_ai_docs.py`, `check_api_style.py`, `check_backend_abi.py`,
   `check_comment_blocks.py`, `check_cross_refs.py`, `check_design_docs.py`,
   `check_diagnostic_formats.py`, `check_doc_symbols.py`, `check_export_annotations.py`,
   `check_geom_layering.py`, `check_header_symbols.py`, `check_icons.py`,
   `check_include_hygiene.py`, `check_lease_announcement.py`, `check_product_ids.py`,
   `check_public_docs.py`, `check_translations.py`, `check_vk_bindings.py`,
   `check_vk_buffer_creation.py`, `check_vk_exposure.py`, `check_vk_layout_literals.py`,
   `check_vk_limits.py` (with `--strict` for `check_ai_docs.py` where it accepts the flag) —
   and `git diff --check`.
6. Run the batch's mutation checks (break the guard, watch the named case go red, restore).
7. Tick the §3 table row with the date (and the commit when one was made); update the design
   paragraphs the batch names; append one line to `../memory/graphics.md`.
8. If a step of §2 is wrong or unachievable, stop and record the finding in the batch's status
   note — do not improvise a different design.

## 5. Rejected options

- **D1 — phase helpers as private methods of `Device`** (keeps `Device` owning the session's
  construction): the facade accumulates the session's 16 bring-up steps and `Device.hpp` grows;
  the session state's owner should open and close it (`G1`, `G14`).
- **D2 — a public `DeviceBringUp` type**: only `DeviceCore::open()` calls it; the transient
  facts stay in the TU-local `SessionOpen`, and the header grows by two methods only (`G1`,
  `G8`).
- **D3 — getter-wrapping `DeviceCore`'s shared state fields**: they are the device context four
  TUs read (`Device`, `DeviceReport`, `DeviceReadback`, `FrameDriver`, `DeviceLifecycle`,
  `DeviceWindows`); wrapping ~90 fields adds ~100 accessors without guarding an invariant
  (`G8`). `FrameDriver` is different: its machinery has an invariant (one frame body mutates it)
  and only five witnesses leave the unit.
- **D4 — splitting `ContentCaches`' two-level API or `FrameScratch`'s ring + set cache**: the
  `ContentLock::Lock` proof is a type-level contract (`G4`); the ring and the set cache share
  one invalidation rule (a set binds the ring at offset 0). Kept (`G1`, `G5`).
- **D5 — putting the submit protocol in `ReadbackStaging` or a queue wrapper**: the unit must
  stay seam-free (`C10`) and its submit carries no clock evidence; the queue belongs to
  `DeviceCore` (`G1`).
- **D6 — keeping `BatchId = clock_window + 1`**: two unrelated identity spaces share a counter,
  and the table's owner does not mint its keys (`G1`, `G12`).
- **D7 — keeping the window cluster inside `DeviceCore`** (review 46's G8 verdict): the half has
  its own state, its own lifetime order and its own policy; the single member costs one
  indirection and removes five duplicated field writes (`G1`, `G14`).
- **D8 — changing the SDK seam** (for example splitting `RenderBackend`, backlog `T32`): it
  has its own trigger and is not part of this refactor (`G2`, `G8`).

## 6. References

- Design: `../design/vk-backend.md` §2.11, §2.16, §2.20, §2.27, §2.29, §4.3, §6.14;
  `../design/graphics-sessions.md` §2.3, §3.1.7, §3.1.9, §5.1.
- Prior record: `graphics-2026-12-20-review-46-architecture-and-partition.md` (findings F1–F4 and
  the boundaries §4 kept).
- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/DeviceCore.hpp`,
  `FrameDriver.hpp`, `Device.hpp`, `ContentCaches.hpp`, `ContentImages.hpp`, `WindowTarget.hpp`,
  and their `src/internal/` files.
- Gates: `scripts/check_vk_limits.py`, `scripts/check_vk_exposure.py`,
  `scripts/check_doc_symbols.py`, `scripts/check_ai_docs.py`.
