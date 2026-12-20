# Review 47 — today's graphics changes: semantics, framework and ownership

Dated: 2026-12-20. Non-authoritative: this page records the audit and the fix shapes;
the normative text is `.ai/design/*` and the header each finding cites.

Status (2026-12-21): all eight findings are fixed in the follow-up batch — F1 literal,
F2 hash, F3 one owner for the creation intent, F4 direct includes, F5 relaxed atomic
`presenting_`, F6 one episode and severity, F7 comments, F8 stale references. No public
API and no ABI changed. No P1 finding.

Scope: every 2026-12-20 commit that touches `src/viz/graphics`, `src/plugins/gfx_backend_vk`,
`tests/test_graphics` or `tests/test_vk`, plus the uncommitted working tree (`git diff HEAD`):

- `757a7226` material model: `MaterialValues` / `MaterialItem` replaced by `MaterialParameters`,
  `MaterialDescription`, `Material`, `MaterialInstance`, `MaterialBinding`; ABI 36u → 37u.
- `b1736116` vk backend split: `Device::Impl` → `DeviceCore`, first-class `FrameDriver`,
  `ContentCaches` → `ContentLock` / `ContentPrograms` / `ContentGeometry` / `ContentImages` /
  `ContentPlanner` / `ContentDraw`, `FrameBuilds`, `DeviceReadback`, `DeviceReport`, plus the
  resource-lifetime and 3D-practice fixes.
- `fce60db6`, `35ec2ccd` … `6100bb3f` (B1–B6), `12eadf6d` (B7 fix): `DeviceCore::submitAndWait`,
  private frame phases, `FrameDriver` encapsulation, `ContentImages`-minted batches, `DeviceWindows`,
  `DeviceCore::open()` / `close()` in `DeviceLifecycle.cpp`.
- `f4ed3a14` backend mechanisms moved out of the SDK (`FrameGate`, `DeviceClock`, `FrameTimeline`,
  `RetirementQueue`, `TargetPlan`, `DiagnosticDraft`, pipeline keys of `DrawState`); ABI 37u → 38u.
- `2972bd2e` (`Lease` removal), `5e9c970f` (plugin `Object` meta), `753a8b5c` / `308d4016` /
  `1eca2c41` (records).
- Working tree: `ShadowSource`, `ResidencyClaims::FrameDriverId`, `TargetTable::FrameDriverId`
  aliases removed.

## 1. Method

1. Read the diffs of the commits above and the design/ADR texts they landed
   (`vk-backend.md` §2.11 / §2.16 / §2.20 / §4.3, `graphics-sessions.md` §3.1.9,
   `ADR-2026-12-20-a-material-binding-is-a-value.md`,
   `ADR-2026-12-20-backend-mechanisms-belong-to-the-backend.md`).
2. Compared each ownership claim against the headers and the call sites (who writes the field,
   who reads it, which lock covers it).
3. Re-measured the tree: `vn_plugin_gfx_backend_vk` + `test_vk` + `test_graphics` build (0 error);
   `test_vk` 314 tests (312 passed, 2 skipped, 49 suites); `test_graphics` 798 / 798; 18 static
   gates green (`check_include_hygiene`, `check_backend_abi` @38u, `check_vk_exposure`,
   `check_vk_limits`, `check_ai_docs --strict`, …).

## 2. What holds (measured)

- **The material vocabulary has one name per job.** `MaterialParameters` is the only payload,
  `MaterialDescription` the immutable `ContentRef` value, `Material` the asset, `MaterialInstance`
  the sparse overlay, `MaterialBinding` the value a drawable holds. `Material` /
  `MaterialInstance` no longer derive `vn::Object`; `RenderDevice` / `RenderEngine` carry typed
  `releaseContent` overloads; `alphaModeSortsTransparent` is the one transparency rule; the
  parameter mask is a value with stable bits. `DescriptionCache` measures the revision inside its
  lock and `MaterialInstance::revision()` is composite (parent revision × own revision).
- **The vk backend has one owner per state.** `Device` is the `RenderBackend` facade; `DeviceCore`
  owns the shared device state and the session lifecycle (`open()` / `close()` in
  `DeviceLifecycle.cpp`, one ordered `SessionOpen`); `DeviceWindows` owns the window half;
  `FrameDriver` owns the per-frame machinery and runs its frame through one RAII `Run` (claims →
  head/recording → builds → books → token). `DeviceCore::submitAndWait()` is the one submit/wait
  protocol and `queue_submit` is private; `FrameDriver::destroyScratch()` is the stage that goes
  before the caches.
- **The content path has one lock and one proof.** All three units take `const ContentLock::Lock&`
  on every table verb; only `ContentLock::lock()` can mint a `Lock`. `ContentPlanner` owns no table
  and no Vulkan object; `ContentDraw` owns only its `RecordedState` shadow and bind lists;
  `FrameBuilds` is a top-level unit holding claims and shares, not cache pointers. The batch id is
  minted by `ContentImages::openBatch()` (`next_batch_` starts at 1 and is never reset) and closed
  before the scratch goes.
- **The SDK is the contract again.** The seven mechanism units moved into
  `gfx_backend_vk/internal`; `LoadOp` / `StoreOp` / `AttachmentOps` stayed in the SDK
  (`AttachmentPolicy.hpp`), `Readback` and the shader ABI headers stayed; `SEAM_SHARED_HEADERS`
  is the measured 39-header contract surface the backend includes; `check_backend_abi` freezes
  60 headers / 698 declarations at 38u; the limits gate is anchored on `DeviceCore::open()` in
  `DeviceLifecycle.cpp` (15 fields) and scans no other TU.
- **The resource-lifetime fixes read correctly**: shader-read barrier states both graphics stages,
  upload copy offsets align to `bytesPerPixel`, borrowed-depth rewind restores the lender's record
  in reverse, completion evidence is `submission != 0 && (completed || !submitted)`, the fence is
  reset only when completed, and a failed bring-up clears surfaces while the instance is valid.

## 3. Findings

### F1 (P3) — the frame-failure sentence carries a stray underscore

**Evidence.** `src/plugins/gfx_backend_vk/src/internal/FrameDriver.cpp:1026`:
`u8"vk: the frame's command buffer did not run to completion_"`. `git blame` attributes the line to
`52ce0b24` (today's `FrameDriver` encapsulation), whose field-rename sweep appended `_` to the
literal after `completion`. Swept for `u8"…_"`: this is the only literal hit.

**Why.** The sentence is what a host reads on a failed frame (`G4`); the code and its witness are
right, the message is not.

**Fix shape.** Drop the `_`.

### F2 (P3) — review 46 cites a commit that is not in the branch

**Evidence.** `.ai/research/graphics-2026-12-20-review-46-architecture-and-partition.md:11` names
`85a84a2f` as B7. `git branch --contains 85a84a2f` is empty (reflog only); its subject matches
`753a8b5c`, which is the commit in `dev`. `308d4016` (22:20 today) added the line.

**Why.** A reader following the record lands on an unreachable object (`git` keeps it only until
gc), and the B1–B7 chain cited beside it (`35ec2ccd` …) is reachable.

**Fix shape.** Replace `85a84a2f` with `753a8b5c`.

### F3 (P3) — `DeviceWindows` owns the creation intent twice

**Evidence.** `DeviceWindows.hpp:30` / `:301` name `mode_` as the creation intent, set by
`setMode()` (`:125`). Yet `prepare(DevicePresentation mode, …)` (`DeviceWindows.cpp:109`) and
`createTarget(DevicePresentation mode, …)` (`:203`) take the same value again; the two callers pass
`desc.presentation` (`DeviceLifecycle.cpp:261`, `Device.cpp:266`). Inside the unit, `ensureOwnWindow()`
(`:39`) and `close()` (`:335`) compare `mode_`, while `prepare` / `createTarget` compare the
parameter.

**Why.** `G1` / `G4`: one fact with two carriers. A caller passing a different value produces a
window half whose paths disagree (`createTarget(None, …)` with `mode_ == Probe`), and a third caller
would add a third copy.

**Fix shape.** Drop the `mode` parameter from `prepare` / `createTarget` and read `mode_`; or delete
`mode_` / `setMode` and take the creation intent once at the one entry point. Pick one owner.

### F4 (P3) — the uncommitted alias removal re-introduces a transitive include

**Evidence.** `FrameBuilds.hpp` (working tree) names `FrameDriverId` at `:67`, `:69`, `:94`, `:106`,
`:157`; the name is declared in `DeviceClock.hpp:56`, but the header includes only
`ContentGeometry.hpp` and `ResidencyClaims.hpp`. It compiles because `ResidencyClaims.hpp:10`
includes `DeviceClock.hpp`. `FrameDriver.hpp:591` uses `FrameDriverId` the same way (no direct
`DeviceClock.hpp` include).

**Why.** This is the defect class review 46 F2 fixed: a header's name usage no longer matches its
includes, so a change to `ResidencyClaims.hpp`'s includes breaks `FrameBuilds.hpp` with no
compile-time warning at the include site.

**Fix shape.** Include `DeviceClock.hpp` directly in both headers. (The old
`ResidencyClaims::FrameDriverId` alias was what made the old include correct.)

### F5 (P2) — the one presentation state is an unlocked bool read from any thread

**Evidence.** `DeviceWindows::presenting()` returns `presenting_` (`DeviceWindows.hpp:139-142`,
plain `bool` at `:303`); `Device::capabilities()` copies and assigns it with no gate (`Device.cpp:274`);
`pump()` writes it on the frame thread (`DeviceWindows.cpp:87`), `createTarget()` / `stopPresenting()` /
`close()` from host verbs. `graphics-sessions.md` N6 says capabilities are "askable from any session
at any time"; `RenderEngine::capabilities()` forwards from the host (`RenderEngine.cpp:169-179`).

**Why.** A host calling `capabilities()` while a presenting frame pumps is a data race on a
non-atomic bool (`G10`, UB). The old `caps.presentation` had the same access pattern, so this is
carried over and already listed as open in the post-B7 closure audit; B5 makes `presenting_` the
declared single source, so it is now the one place to fix.

**Fix shape.** `std::atomic<bool>` with relaxed load/store (the value is an observation, not a
synchronization point), or state the gate on the header and take it in `capabilities()`.

### F6 (P3) — one code, two severities, and the bring-up report bypasses its episode

**Evidence.** `vk.window.handle_missing` is reported by `prepare()` as `DiagnosticSeverity::Error`
through a direct `owner.report(...)` (`DeviceWindows.cpp:147-152`), not via the episode;
`createTarget()` reports the same code as `Warning` via `reports_.handle_missing` (`:216-222`).

**Why.** One contract code must have one severity (`G4` / `G6`); a Handle device whose creation
input is invalid keeps its session (which `createTarget` describes as a warning), yet the bring-up
says Error; and the bring-up report does not consume the episode, so the first later
`createSurfaceTarget()` reports the same thing again. Pre-existing in the old `Device.cpp`; the B5
extraction is where the window half's episode rule should have become one.

**Fix shape.** Route `prepare()` through `reports_.handle_missing` and choose one severity.

### F7 (P3) — M0-era comments contradict the units they moved into

**Evidence.**

- `Device.hpp:100-101` (`Device(const DeviceDesc&)`): "M0 remembers it and answers
  `presentation == false` whatever it says" — the constructor calls `windows.setMode(desc.presentation)`
  (`Device.cpp:55`) and `capabilities()` answers the creation intent.
- `DeviceCore.cpp:176`: "M0 has no frame, so every driver message it can produce is about coming
  up" — validation messages arrive on every frame and `reportDriverMessage` still files every one
  under `InitFailed`.
- `DeviceLifecycle.cpp:359`: "M0 creates no surface, so no present support is asked for there" —
  the next lines ask `presentationSurface()`.
- `DeviceLifecycle.cpp:73`: "(unused: M0 keeps one channel)".

**Why.** Two of these moved today into the new units (`DeviceLifecycle.cpp` is new;
`reportDriverMessage` moved to `DeviceCore.cpp` in B6); the new owner text describes a device that
does not exist, and the second also states a category rule that a frame-time validation error makes
false.

**Fix shape.** Rewrite the four sentences; in `DeviceCore.cpp`, name what the category really is
(or split it by session / frame).

### F8 (P3) — references left behind by today's removals

**Evidence.** `scripts/check_backend_abi.py:20` still lists "`DrawState`'s keys" among the frozen
contract types — `DrawState` left the SDK in `f4ed3a14` (the gate does not scan its own docstring);
`src/viz/graphics/shaders/vine_params.glsl:58` still points at `MaterialValues.hpp`, deleted in
`757a7226` (the `AlphaMode` enum now lives in `MaterialParameters.hpp`); `.ai/design/vk-backend.md:321`
says "`releaseContent` (three overloads)" — today's material split makes it five (Object, Material,
MaterialInstance, two Buffers).

**Why.** A reader lands on a symbol or a number that is not in the tree (`G11`).

**Fix shape.** Three one-line edits.

## 4. Checked and kept

- **`ContentCaches` + `ContentLock::Lock`**: the unit getters are public but no table verb can run
  without the proof; the proof type has a private constructor so only `lock()` mints one; the
  `(void)held` bodies are the type-level proof doing its job, not dead parameters.
- **`FrameDriver::Run`**: opens token → books → builds → head/recording → claims and its destructor
  releases them in the reverse order; `token_closer.submitted` is set in the body before the member
  destructors run, so every early return reaches `finishFrame`.
- **`DeviceCore::submitAndWait()`**: one submit form, one evidence rule, one loss classifier, the
  queue lock held for the driver call only, fence reset only on completion.
- **`ContentImages` batch id**: minted by `openBatch`, closed by `destroyScratch` before the scratch
  goes, because `next_batch_` is never reset no id is reused across sessions.
- **Material binding/description**: `DrawItem::isTransparent()` and `applyMaterialSides()` prefer
  the published description and fall back to `MaterialBinding::resolved()`; the optional
  `double_sided` statement only fills an unstated cull mode.
- **The mechanism move**: the SDK keeps the contract values and interfaces (`AttachmentPolicy`,
  `Readback`, shader ABI, `StateResolution`); the backend keeps the device state machines; the
  `VK_GRAPHICS_FREE_UNITS` list gained `HostBuffer` (E2 scans 10 files).

## 5. References

- Commits: `757a7226`, `b1736116`, `fce60db6`, `35ec2ccd` … `6100bb3f`, `753a8b5c`, `308d4016`,
  `f4ed3a14`, `12eadf6d`, `2972bd2e`, `5e9c970f`.
- Design: `.ai/design/vk-backend.md` §2.11 / §2.16 / §2.20 / §4.3, `.ai/design/graphics-sessions.md`
  §3.1.9 / N6, `.ai/design/graphics-material.md`, `.ai/design/graphics-threading.md`.
- ADRs: `ADR-2026-12-20-a-material-binding-is-a-value.md`,
  `ADR-2026-12-20-backend-mechanisms-belong-to-the-backend.md`.
- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{Device,DeviceCore,DeviceWindows,FrameDriver,FrameBuilds,ContentLock,ContentCaches,ContentPlanner}.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/{Device,DeviceCore,DeviceLifecycle,DeviceWindows,FrameDriver,ContentCaches,ContentImages}.cpp`,
  `src/viz/graphics/sdk/vine/graphics/{Material,MaterialInstance,MaterialBinding,MaterialParameters,MaterialDescription}.hpp`,
  `src/viz/graphics/src/{Material,MaterialInstance,MaterialBinding,DrawItem}.cpp`.
- Gates: `scripts/check_backend_abi.py`, `scripts/check_include_hygiene.py`,
  `scripts/check_vk_limits.py`, `scripts/check_vk_exposure.py`.
