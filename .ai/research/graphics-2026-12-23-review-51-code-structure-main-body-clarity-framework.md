# Review 51 — the vk backend: code structure, main body, clarity, framework level

Dated: 2026-12-23. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md` and the header each finding cites.

Status (2026-12-23): all eight findings are fixed in this batch. No public SDK API or ABI changed. One P2, seven P3.

Scope: `src/plugins/gfx_backend_vk/**` and the tests that pin it (`tests/test_vk/**`) on the tree after review 50
(`ae00e63c`: 47 internal headers, 65 sources / 28k lines). This pass asks the next four questions in order: is the
main body readable as one shape per rule, does each nested unit state its mechanism once, do the module's comments and
public-facing metadata describe the backend that ships, and does the plugin shell fit the framework's registration /
data-directory / metadata contract.

## 1. Method

1. Read every internal header and its `.cpp` against the unit table and contracts in `vk-backend.md` §2 / §4.3;
   listed the repeated report, claim-conflict, retained-storage and release shapes.
2. Swept every `ReportOnce` field and its re-arm sites, comparing each aggregate's session reset with its field list.
3. Checked the plugin shell (`Plugin`, `BackendFactory`, plugin metadata) against `PluginLoadContext`,
   `RenderBackendRegistry::Registrar`, `docs/guides/graphics-backends.md` and the module's own design text.
4. Swept the module for dead internal surface and stale statements that named a retired backend or a mechanism that
   no longer exists (`rearmFrames`, "three kinds" vs four residency rows, milestone/reference narration).
5. Checked the module's mechanical hygiene: internal include order, continuation columns and malformed comment
   indentation in the files this pass touched.
6. Re-measured: `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 error, 0 warning from the plugin), `test_vk`
   **320 cases / 49 suites** (319 passed, 1 environment skip — one new regression case), 18 static gates green.

## 2. What holds (measured)

- **The ownership and lock axes of reviews 46–50 still hold**: `DeviceCore` owns device-shared state, `FrameDriver`
  owns per-frame state, the three content units do not include each other, `ContentLock::Lock` types every table verb,
  and the frame head is resolved once per frame under one cache lock.
- **`FrameHead`'s retained storage still holds**: packets, plans and their stream-binding vectors survive `clear()`;
  the `SlotStorage<T>` extraction in F4 keeps the same storage and `storageGrows()` witness.
- **The shell still exposes only the seam**: `shell/` names `RenderBackend` / `RenderBackendFactory` only; Vulkan stays
  under `internal/`; `support/Handles.hpp` remains the only escape door.
- **`DeviceCore::enterHostVerb`, `readImage<T>`, `refuseTarget` and `DeviceReports.hpp`** (review 49) and the
  `Lease<shared_side>` / `decode` passes (review 50) are unchanged and still coherent.

## 3. Findings

### 3.1 F1 (P2, semantics / structure) — `TargetTable::open` left one refusal episode unrearmed *(fixed)*

**Evidence.** `TargetTable` kept ten `ReportOnce` fields loose (`size_unknown_report_` … `color_format_report_`) and
`TargetTable::open()` re-armed nine of them: `borrow_unreadable_report_` (reported as
`vk.target.borrow_source_unreadable`) was missing from the reset list. After a session that reported that refusal,
`shutdown()` + `initialize()` opened a new table whose episode was still closed, so the next session's first identical
refusal was silently swallowed. The counts had also drifted in three places: `TargetTable.hpp` called them "the eight
refusal episodes", `TargetTable.cpp` called them "the nine refusals", and `vk-backend.md` §2.18 said "seven
target-refusal episodes" while the struct held ten fields.

**Why.** `G1` / `G6` / `G11`: the session reset was a second list of the same episodes, and a forgotten entry is
invisible to the compiler; the design's `R3` ("when the condition ends rearm happens where it ended") is complemented
by a clean session boundary that must include every episode.

**Fix.** The fields moved into one private `TargetTable::Episodes` aggregate with one sentence per field and one
`rearmAll()` method; `open()` calls `episodes_.rearmAll()` (now including `borrow_unreadable`), and the three count
phrases were replaced with the aggregate name. The new regression
`VkContentTargetTest.ATargetRefusalEpisodeRearmsInTheNextSession` drives a multilayered lender / borrower refusal in
one session, repeats it (still one report), then shuts down, initialises a new session and asserts the refusal is
reported again.

### 3.2 F2 (P3, structure) — `DeviceCore::noteMemoryRefusal` repeated the report ritual eight times *(fixed)*

**Evidence.** Each non-loss memory refusal (`OutOfMemory`, `BeyondAllocationLimit`, `BeyondBufferLimit`,
`DriverRefused`, `NoType`, `InvalidRequest`, `NotOpen`, `Internal`) repeated the same six-line block:
`memory_reports.<class>.shouldReport()`, then `report(deviceDiagnostic(severity, category, code,
memoryRefusalSentence(memoryRefusalClause(account.refusal), account)))`. Only the episode, severity, category and code
differed; a new class could copy the shape and omit the episode gate or misname the clause.

**Why.** `G1` / `G6`: one rule with eight carriers; the episode gate and sentence builder belong in one body.

**Fix.** A file-local `reportMemoryEpisode` helper in `DeviceCore.cpp` owns `shouldReport()` and the diagnostic
construction; the switch states only the four facts that differ per class. `scripts/check_diagnostic_formats.py`'s
`CODE_BUILDER_NAMES` gained `reportMemoryEpisode` (the same step review 49 took for `refuseTarget`, so every
`vk.memory.*` code is still seen as stated at its call site). Behaviour, codes, categories and re-arm sites are
unchanged.

### 3.3 F3 (P3, structure) — claim-conflict and packet-refusal reporting were copied per site *(fixed)*

**Evidence.** `FrameDriver.cpp` spelled the same `claim_conflicts_.insert(target).second` episode check,
`vk.target.claim_conflict` report, `recording.claim_refused = true` and `recording.refused_pass = true` at three sites
(`claimSampled`, `claimTargetPass`'s drawn target, and its borrowed-depth lender). The packet refusal report
(`content_report_.shouldReport()` + `recording_.content_refused` + `deviceDiagnostic(Warning, refusal.category(),
refusal.code(), refusal.message())`) was copied in `recordPass` (packet refusal and recorder refusal) and in
`prepareFrame`.

**Why.** `G1` / `G6`: a change to the conflict episode (what marks the flags, what key deduplicates) or to the refusal
report (how the code/category travel) had to be applied to every copy; one path could forget the episode flag.

**Fix.** Private `reportClaimConflict(target, recording, sentence)` owns the three-site claim rule and is called with
each pathway's own sentence. Private `reportContentRefusal(refusal)` owns the packet/recorder refusal report and is
called from `recordPass` and `prepareFrame`. No report text or episode boundary changed.

### 3.4 F4 (P3, structure) — `FrameHead` stated its retained-storage mechanism twice *(fixed)*

**Evidence.** `FrameHead::Packet` owned `plan_slots_` / `plan_count_` with `plans()` / `beginPlans()` / `clear()`, and
`FrameHead::Pass` owned `packet_slots_` / `packet_count_` with `packets()` / `beginPackets()` / `clear()`: four
identical span accessors, two identical grow-or-resize + clear-live-entries bodies and two identical clear loops. A
change to the retention rule (e.g. how growth is counted, how a slot is reset) had to be made twice.

**Why.** `G1` / `G6`: two levels of the same container mechanism; review 50 introduced the second carrier and the two
bodies immediately had the same shape.

**Fix.** Private nested `FrameHead::SlotStorage<T>` owns the retained slot vector, the live count, the two span
accessors and `begin(count)` / `clear()` (both calling `T::clear()` in place). `Packet` holds
`SlotStorage<DrawPlan>`, `Pass` holds `SlotStorage<Packet>`; their public verbs keep their names and their
`slot.storageGrows()` accounting, and `beginPlans` / `beginPackets` delegate. Behaviour and the pointer-stability
witness are unchanged.

### 3.5 F5 (P3, clarity / framework) — the plugin shell still described a learning backend and registered itself twice *(fixed)*

**Evidence.**

- Both `BackendFactory::info()` and the `VN_DECLARE_PLUGIN` metadata in `Plugin.cpp` carried `display_name = "vk
  (直连 Vulkan 学习后端)"` and `description = "直接调用 Vulkan 的渲染后端，用于学习与研究，不参与生产路径"` ("learning backend, not on
  the production path"), while `CMakeLists.txt`, `docs/guides/graphics-backends.md` and `vk-backend.md` state that
  this plugin is the shipped direct-Vulkan backend and the application's named backend today.
- `Plugin::load()` consumes `PluginLoadContext::ensureDataDirectory()` as the default cache directory, but
  `Plugin.hpp` documented `@param context Load context (unused: registering a factory is a pointer store)`.
- `BackendFactory.cpp` instantiated a file-scope `RenderBackendRegistry::Registrar<BackendFactory>` **and**
  `Plugin::load()` registered a second static `BackendFactory` under the same name. In a plugin module static
  initialisation therefore registered an unconfigured factory first, then `load()` replaced it with the configured one;
  the test binary relied on the first registration.
- `vk-backend.md` §4.2 said `load` / `unload` "registers / unregisters the factory", while `Plugin::unload()` tears
  nothing down.

**Why.** `G4` / `G11` / framework contract: host-visible metadata and header docs must describe the backend that ships,
and a plugin has one registration hand-over (`Plugin::load`) carrying its data directory.

**Fix.** Metadata strings in `BackendFactory.cpp` and `Plugin.cpp` now read `vk (直连 Vulkan)` / `直接调用 Vulkan 的渲染后端`.
`Plugin.hpp::load` documents the data-directory default and the ABI-checked hand-over. The static `Registrar` was
removed from the plugin's `BackendFactory.cpp`; `tests/test_vk/BackendTest.cpp` installs its own `Registrar` (the test
already declares the ABI handshake), and the design's §4.2 row now states that `load` registers and `unload` tears
nothing down. `BackendFactory.hpp`'s class note was updated to point at `Plugin::load` as the one production
registration.

### 3.6 F6 (P3, structure) — the two buffer-release overloads duplicated their body *(fixed)*

**Evidence.** `Device::releaseContent(const Buffer<float>&)` and `Device::releaseContent(const Buffer<uint32_t>&)` in
`Device.cpp` repeated the same `initialized()` check, `impl->caches.releaseStreams(&buffer)` call, `released_nodes`
increment and three-line gating/comment block; the only difference was the parameter's element type.

**Why.** `G1` / `G5`: one rule (streams key by buffer address) stated twice; a change to the release accounting had
two places to land.

**Fix.** One private `Device::releaseStreams(const void* buffer)` owns the guard, cache call and counter; both public
overloads forward their address. There is one copy of the no-body-gate rationale (`R6`) beside it.

### 3.7 F7 (P3, clarity) — dead internal method and stale statements in the module *(fixed)*

**Evidence.**

- `ContentCaches::imageProgress()` had no caller anywhere in the module or tests; `ContentCaches::numbers()` already
  returns the image unit's `Progress` under the shared lock.
- `DeviceWindows::Reports`' doc promised `rearmFrames` once a window pass acquired its image, but no such method
  exists; those episodes are re-armed at their sites (`FrameDriver` / `DeviceWindows`).
- `FrameDriver.cpp` still referred to "the reference recorder" and "the reference one" for workload counting after
  review 49 retired the comparison narrative.
- `Device::frameReport()`'s note and `FrameDriver::frameReport()`'s comment described "the three kinds" of residency
  while `DeviceCore::noteResidency()` publishes four rows (`Geometry`, `Textures`, `Materials`, `Programs`).

**Why.** `G4` / `G11`: dead symbols and comments that name a retired tree or a wrong count make the reader verify
everything around them.

**Fix.** Removed `ContentCaches::imageProgress()` (header + `.cpp`); corrected `DeviceWindows::Reports` and the two
residency descriptions; rewrote the two `FrameDriver.cpp` workload comments in terms of the SDK's shared shape rule
(`passHasEffect` / `frameCountsOf`). Also fixed the indentation of `Plugin::load`'s note and the stray extra blank line
in `DeviceWindows.hpp`'s `attachSurfaces` doc.

### 3.8 F8 (P3, conventions) — include order and continuation-column drift in the touched units *(fixed)*

**Evidence.** `FrameDriver.cpp`, `DeviceLifecycle.cpp` and `DeviceReadback.cpp` mixed `vine/backend_vk/internal/*`
headers with `vine/graphics/*` headers out of order (e.g. `DeviceClock.hpp` and `RetirementQueue.hpp` after
`Capabilities.hpp` / `ReportOnce.hpp`). Continuation columns had drifted in `ContentPlanner.hpp` (`planCommand` /
`resolveImports`), `WindowTarget.hpp` (`SurfaceSwapchain` / `surfaceSwapchain`), `FrameScratch.hpp`
(`fullscreenSetFor`), `ContentImages.hpp` (`viewFor` / `ensureFallback`), `TargetTable.cpp` (`targetDiagnostic`),
`Device.hpp`'s frame-head note and `FrameScratch.cpp`'s `create()` assignments; `BackendFactory.hpp` had a
mis-indented continuation line.

**Why.** `G6`: include lists and aligned declarations are how a reader scans one module's dependencies and one
family of overloads; the drift was introduced by earlier passes and hid real dependencies.

**Fix.** Sorted the internal/graphics include groups in the three sources, realigned the named declarations and
assignment blocks, and fixed the comment indentation. No code or symbol changed.

## 4. Checked and kept

- **`DeviceCore`'s public state block and lock table** remain the review-46/50 shape; the new `Episodes` aggregate is
  private to `TargetTable`, and `TargetTable::open()` remains the one session-reset call.
- **`Device::releaseContent(Material / MaterialInstance)`** remain two tiny overloads with different documentation
  (a material asset and a material instance are separate SDK value types); only the identical buffer pair was folded.
- **`FrameHead::passes_`** stays a separate vector from `SlotStorage<T>`: the pass level grows one slot per claimed
  pass and `beginFrame` reserves the frame's shape hint, while `SlotStorage<T>` addresses the fixed-count levels
  whose `begin(count)` contract is identical. `storageGrows()` still counts all three levels.
- **`BackendFactory`'s default-directory members** stay per factory instance: `Plugin::load` sets one factory's
  default once and tests create a factory without the plugin. Removing the duplicate registration made that state
  single-owner.
- **`Device::readColorImage` / `readDepthImage`** still share `readImage<T>`; no further duplication was found in the
  readback path.
- **The `ContentDraw` state shadow** still states only what differs; no state command was added by this pass.

## 5. Verified

- `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 error, 0 warning from the plugin).
- `test_vk`: **320 cases / 49 suites** (319 passed, 1 environment skip — the allocator-recycling skip in
  `ResidencyTest`; the new case is
  `VkContentTargetTest.ATargetRefusalEpisodeRearmsInTheNextSession`).
- 18 static gates green: `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`,
  `check_include_hygiene`, `check_comment_blocks`, `check_api_style`, `check_export_annotations`,
  `check_diagnostic_formats`, `check_vk_exposure`, `check_vk_bindings`, `check_vk_buffer_creation`,
  `check_vk_dynamic_states`, `check_vk_layout_literals`, `check_vk_limits`, `check_backend_abi`,
  `check_header_symbols`, `check_public_docs`; `check_diagnostic_formats.py` gained `reportMemoryEpisode` in its
  builder list.

## 6. References

- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{TargetTable,DeviceCore,FrameDriver,FrameHead,Device,DeviceWindows,ContentCaches,ContentPlanner,WindowTarget,FrameScratch,ContentImages}.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/{TargetTable,DeviceCore,FrameDriver,Device,ContentCaches,DeviceLifecycle,DeviceReadback,FrameScratch}.cpp`,
  `src/plugins/gfx_backend_vk/src/shell/{BackendFactory,Plugin}.cpp`,
  `src/plugins/gfx_backend_vk/include/vine/backend_vk/shell/{BackendFactory,Plugin}.hpp`.
- Tests: `tests/test_vk/ContentTargetTest.cpp`
  (`VkContentTargetTest.ATargetRefusalEpisodeRearmsInTheNextSession`), `tests/test_vk/BackendTest.cpp`
  (test-side factory `Registrar`).
- Design: `.ai/design/vk-backend.md` §2.11 / §2.18 / §4.2 / §4.3.
- Prior pass: `graphics-2026-12-22-review-50-naming-semantics-structure-performance-conventions.md`.
