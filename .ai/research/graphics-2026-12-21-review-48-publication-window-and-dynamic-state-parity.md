# Review 48 — the wrap-up pass: publication, window consent and the lost dynamic-state witness

Dated: 2026-12-21. Non-authoritative: this page records the audit and the fix shapes;
the normative text is `.ai/design/*` and the header each finding cites.

Status (2026-12-21): all six findings are fixed in this batch. No public API and no ABI changed.
No P1 finding.

Scope: the vk backend's 2026-12-20/21 work **after** review 47's fix batch (`f9e066fa` + `8ddb23f1`):
the `DeviceCore` / `DeviceWindows` / `DeviceLifecycle` / `Device` surfaces those fixes touched, every `vk.window.*`
code's sites and episodes, the `capabilities()` path from `RenderEngine` to `DeviceCore::caps`, the living design pages
and headers that cite the recorder / cache / planner units, and the dynamic-state rule
(`graphics-rendering.md` 2.8).

## 1. Method

1. Re-read the review-47 fix diff (`git diff 12eadf6d..HEAD`) and the files it routes into.
2. Traced every `vk.window.*` code to its sites, episode and severity; compared the fallback sentences.
3. Traced `Device::capabilities()` to its storage and its writers against `graphics-sessions.md` N6 ("askable from any
   session at any time").
4. Swept living headers and `.ai/design` pages for `Type::member` spellings with no declaration in the tree.
5. Checked the dynamic-state list rule (`graphics-rendering.md` 2.8) against the tests in `tests/test_vk`.
6. Re-measured: `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 error), `test_vk` **316 cases / 49 suites**,
   the new `vk_dynamic_states` gate and the 21 checked static gates green, doc gates zero findings.

## 2. What holds (measured)

- **Review 47's fixes are in place and consistent**: the creation intent's first owner is `DeviceWindows::mode_`
  (`prepare` / `createTarget` read it), `presenting_` is a relaxed atomic, `vk.window.handle_missing` is one Warning
  through `reports_.handle_missing` at both sites, the two `DeviceClock.hpp` includes are direct, and the M0-era
  comments match the units they moved into.
- **The window report table has one episode per condition**: `Reports::rearmCreation` ends the creation episodes when a
  target is handed out, the frame episodes re-arm where the condition ends (a presenter found, an image acquired), and
  `close()` re-arms all of them.
- **The content split's surfaces are coherent**: `ContentCaches` / `ContentPlanner` / `ContentDraw` / `FrameScratch` /
  `FrameHead` own their stated halves; the recorder's state shadow and `ContentDraw::beginFrame` are the per-frame
  reset; `ContentCaches::endFrame` is the cache's own sweep.
- **The material/model and mechanism moves from review 47 still read as audited** (no change in this batch).

## 3. Findings

### F1 (P2) — `capabilities()` still reads the rest of `Capabilities` unlocked (F5's remainder)

**Evidence.** `Device::capabilities()` (`Device.cpp:269-275` before this batch) copied `impl->caps` as one struct;
`SessionOpen::probeCapabilities()` (`DeviceLifecycle.cpp:765-829`) wrote `core_.caps` field by field during
`initialize()`, and `DeviceCore::close()` (`DeviceLifecycle.cpp:1065`) cleared it to `Capabilities{}` during
`shutdown()`. `graphics-sessions.md` N6 says capabilities are "a device-level read-only fact, askable from any session
at any time"; review 47 F5 made only the `presenting_` bool atomic.

**Why.** A caller asking `capabilities()` from another thread while bring-up or teardown runs has a data race on the
whole struct (UB) and can observe a half-written value (e.g. `render_targets = true` beside zero limits).

**Fix shape.** `DeviceCore::publishCapabilities(value)` / `DeviceCore::capabilities()` under a small `caps_mutex`:
bring-up assembles the value in a local and publishes it once (`probeCapabilities`), `close()` publishes an empty
value, the later bring-up steps that read limits (`openContentCaches`, `openTargetTable`) read the snapshot, and
`Device::capabilities()` takes a snapshot and merges `windows.presenting()` (already atomic). `vk-backend.md` §2.11's
lock list names the capabilities lock.

### F2 (P3) — the creation intent is still read outside its owner in `SessionOpen::createDevice()`

**Evidence.** `DeviceLifecycle.cpp:606` derived the Probe-promise branch from
`core_.desc.presentation == DevicePresentation::Probe` after review 47 F3 had named `DeviceWindows::mode_` the one
carrier of the creation intent. The question "does this device own the window it promised" is window policy.

**Why.** `G1` / `G12`: one fact with two readers; the window half's own Probe checks and the session's device choice
must ask the same question.

**Fix shape.** `DeviceWindows::ownsWindow()` returns `mode_ == DevicePresentation::Probe`; `SessionOpen::createDevice()`
and the window half's Probe branches (`ensureOwnWindow`, `prepare`, `createTarget`) call it.

### F3 (P3) — the bring-up attach refusal bypasses the `attach` episode and the fallback sentences disagree

**Evidence.** `DeviceWindows::attachSurfaces()` (`DeviceWindows.cpp:195-206` before this batch) reported
`vk.window.attach_failed` by a direct `owner.report(...)`, while `createTarget()` reported the same code through
`reports_.attach` (`:277-287`); the fallback sentences for `handle_missing`, `own_window_failed` and `attach_failed`
differed between the bring-up and target-ask sites. `Reports::attach`'s comment claimed "surface / swapchain could not
be created", while attach failures are a failed `createArea` or a queue family that cannot present (the swapchain is
built lazily by `acquire`, whose refusal has its own codes).

**Why.** `G4` / `G6`: one code with two episode rules, two sentences and an overstated doc line; the retry the episode
protects against (`createTarget` after a failed bring-up attach) double-reports the same condition.

**Fix shape.** `attachSurfaces()` gates its report on `reports_.attach.shouldReport()`; the three fallback sentences
are the bring-up site's (one string each); `Reports::attach`'s doc names what attach actually does.

### F4 (P3) — living text still cites names the split removed

**Evidence** (grep over `src/plugins/gfx_backend_vk` and `.ai/design/*.md`):

- headers/sources: `Device.hpp` "see `ContentDraw::prepare`" and "see `ContentDraw::Progress`"; `Device.cpp`
  "`ContentDraw::releaseStreams`"; `ContentImages.cpp` "see `ContentDraw::setRetirement`".
- `vk-backend.md` §2.11: `ContentDraw` "has only `prepare` / `prepareScreen` / `record` / `recordFullscreen`" and
  "`ContentDraw`'s `beginFrame` / `endFrame`"; §3.1.5 F5: `recordRasterState`.
- `graphics-rendering.md` 2.8 (and two later references): `ContentCaches`'s `buildPipeline`, `recordRasterState`.
- `graphics-shader-params.md`: `ContentDraw::foldToDeviceClip` (it is a file-local function in `ContentDraw.cpp`).
- `graphics-sessions.md`: `FrameSnapshot` at four places (the resolved frame value is `FrameHead` / `FrameHead::DrawPlan`;
  `FrameScratch` holds the ring, pools, set tables and counters, not the snapshot).

Also `DeviceWindows::close()`'s contract claimed it ends "the creation intent", while the code and its own comment keep
`mode_` and restore `presenting_` from it (`DeviceWindows.hpp` `close()`; the survival is what makes a shut-down Probe
device still answer the creation intent).

**Why.** `G4` / `G11`: a reader following a name lands on nothing, and the `close()` sentence contradicts both the
implementation and `Device`'s constructor note.

**Fix shape.** Point each sentence at the owner that exists: `ContentPlanner::planCommand`; `FrameDriver::ScratchNumbers`
+ `ContentCaches::Numbers`; `ContentCaches::releaseStreams` / `setRetirement`; `ContentDraw::beginFrame` / `record` /
`recordFullscreen` / `recordCallState`; `ContentPrograms`'s `buildPipeline`; `foldToDeviceClip` in `ContentDraw.cpp`;
`FrameHead` / `FrameHead::DrawPlan`; and `close()`'s contract says the creation intent survives.

### F5 (P3) — the `handle_missing` episode witness covered only one call order

**Evidence.** Review 47's `VkWindowPresentTest.AHandleDeviceWithoutAHandleWarnsOnceAndRunsOffScreen` asks for the target
after `initialize()`. The SDK's documented creation-input order allows the target to be asked for before `initialize()`
(the same source says so at `DeviceWindows.cpp:215-218`), which is the order where the ask site reports first and the
bring-up site has to read the consumed episode.

**Why.** A regression that reset or bypassed the episode at `prepare()` would pass the after-bring-up case when the ask
comes first.

**Fix shape.** New `VkWindowPresentTest.AHandleDeviceAskedBeforeBringUpWarnsOnce`: the pre-initialize ask reports one
Warning (`vk.window.handle_missing`), `initialize()` runs off-screen and does not repeat it.

### F6 (P3) — the dynamic-state list parity lost its witness with the reference backend

**Evidence.** `graphics-rendering.md` 2.8 required the declared list (`buildPipeline`) and the writer
(`recordRasterState`) to be "pinned by one test 'every item the commands write is declared in the pipeline, and vice
versa'". That test was `ContentPipelineTest.TheEditableHalfIsDeclaredDynamic` in `tests/test_vsg`, deleted with the
reference backend in `85a4a780` (T60, `ADR-2026-11-23` D4). A Vulkan pipeline's declared dynamic state cannot be read
back from the driver, so after the retirement nothing in `test_vk` checked the pair; only the optional validation layer
would notice a `vkCmdSet*` an active pipeline does not declare.

**Why.** An undeclared `vkCmdSet*` write is a validation error whose write is silently ignored (the pipeline keeps the
create-info default), and a declared state nothing writes trusts a neutral value the draw meant to replace - both are
silent wrong-pictures.

**Fix shape.** `scripts/check_vk_dynamic_states.py` (ctest `vk_dynamic_states`): scans the plugin's `vkCmdSet*` call
sites (comments stripped) and maps each to its `VK_DYNAMIC_STATE_*`, reads `ContentPrograms.cpp`'s `dynamic_states`
initializer and `dynamicStateCount`, requires the two sets to be equal and the array bound / count to agree, and fails
when the expected twelve-state set moves. Mutation: dropping `VK_DYNAMIC_STATE_FRONT_FACE` from the declaration turns it
red (4 findings); restored, green (12 states / 12 states). `graphics-rendering.md` 2.8 and `vk-backend.md` §10.1 name
the gate; the design text's stale `recordRasterState` and `ContentCaches`'s `buildPipeline` names were corrected with it.

## 4. Checked and kept

- **`vk.window.present_unsupported` keeps its Probe/Handle severity pair** (`Error` / `Warning`): the code registry
  states both outcomes ("a Probe session fails, a Handle session runs off-screen"), and `prepare()` and
  `createDevice()` agree on the pair for each mode - the code names a machine fact whose consequence the mode decides,
  unlike review 47 F6's `handle_missing` (same mode, same consequence, two severities).
- **`vk.window.own_window_failed` keeps `Error` at bring-up and `Warning` at a target ask**: `prepare()` fails the Probe
  session; `createTarget()` refuses one ask while the session keeps running. Both sentences and categories state which
  consequence it was.
- **`vk.window.surface_failed` has no episode**: `createSurfaces()` runs once per session (the session closes or the
  episode list re-arms before another bring-up), so there is no repeat for an episode to suppress.
- **`ContentDraw::record`'s per-command set lookup and descriptor arrays** are the recorder's studied cost model
  (`vk-backend.md` §9.1, `FrameScratch` set cache); no measurement was taken in this pass and no speculative change is
  made (`G10`).
- **`Device::capabilities()`'s presentation merge** stays a separate atomic load after the snapshot: the two values
  cannot be read as one atomic pair anyway, and the presentation bit is the one documented to move during a session
  (a window pump or a close request).
- **`DeviceWindows::prepare()`'s `surfaces_.empty()` guards** and the Handle-invalid flow were re-read: an invalid
  creation input still stops the presentation and never pushes an invalid target.

## 5. References

- Commits in scope: `f9e066fa`, `8ddb23f1` (review 47's fixes) and the 2026-12-20 refactor commits they sit on.
- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{DeviceCore,DeviceWindows,Device}.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/{DeviceCore,DeviceLifecycle,DeviceWindows,Device,ContentImages}.cpp`,
  `tests/test_vk/WindowPresentTest.cpp`.
- Gates: `scripts/check_vk_dynamic_states.py` (ctest `vk_dynamic_states`, registered in `tests/test_vk/CMakeLists.txt`).
- Design: `.ai/design/{vk-backend,graphics-rendering,graphics-sessions,graphics-shader-params}.md`.
