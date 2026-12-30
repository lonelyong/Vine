# Review 75 — the vk backend: value-owned facts, one window state and truthful no-throw boundaries

Dated: 2026-12-30. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md`.

Status (2026-12-30): all findings in this batch are fixed. No public SDK API, type layout, plugin ABI or value layout
changed; the modified headers are the backend's `internal/` contracts.

Scope: `src/plugins/gfx_backend_vk/**` and `tests/test_vk/**`, with a main-body pass over retained device facts, the
window target's state machine, dead lifecycle branches and `noexcept` declarations on allocating helpers.

## 1. Method

1. Followed every unit that stores device facts or session limits and checked whether its lifetime rule was expressed
   by value/ownership or by a borrowed pointer plus a clear-order convention.
2. Read `WindowTarget`'s transitions (construct, attach, acquire, build, present, move, surface loss) against its state
   fields and public `presentationState()` answer.
3. Checked the frame transaction's lifecycle edges: upload-batch arming in `prepareFrame`, frame-head generation
   changes, and what `FrameDriver::destroy` releases before shared owners go away.
4. Swept `noexcept` declarations that directly allocate or call an allocating helper, keeping the audit at the
   timeline, queue, readback, image factory, target policy and window-report boundaries rather than claiming every
   destructor path can report host allocation failure.
5. Added ASan-sensitive witnesses for temporary `DeviceFacts` lifetimes and ran the full Debug and ASan suites.

## 2. What holds (kept)

- One `ContentLock` at the frame head and recording over resolved values only (§2.16, C3).
- One frame transaction (`FrameRun`) and one upload-batch settlement path (`ContentCaches::endFrame` with
  `Completed` / `Refused` / `Unproven`, §2.21).
- One full-screen source predicate (`FullscreenSource::hasPicture()` / `fitsAbi()`) shared by the frame head and the
  recorder (§2.16).
- `FrameHead`'s reused storage and its capacity-only growth witness (§2.16 / T130).

## 3. Findings fixed

### 3.1 F1 (P1, dangling pointer / ownership) — remaining units still borrowed `DeviceFacts` by raw pointer *(fixed)*

**Evidence.** Review 74 fixed `PipelineStore` after ASan caught a temporary `DeviceFacts` fixture dangling past
`create()`, but five other units still retained `const DeviceFacts*`: `MemoryAllocator` (both open overloads, alongside
an `owned_facts` field), `ContentCaches` (for three scalar limits), `ContentImages` (format support and texture
extent), `SamplerCache` (sampler limits and feature switch) and `TargetTable` (target policy facts). Each relied on
`DeviceCore` clearing borrows before `clearFacts()`, and any direct caller passing a temporary `DeviceFacts` could read
freed stack memory later.

**Why.** G14/G4: an immutable session fact is a value; a unit that keeps it past `create`/`open` should own a snapshot
of the fact it answers from, not depend on a hidden clear order. The old shape had two answers to "who owns the facts
this unit reads" and already produced one ASan finding.

**Fix.** `MemoryAllocator`, `ContentImages`/`SamplerCache` and `TargetTable` store a `DeviceFacts` value copied at
open/create; `ContentCaches` stores the three scalar limits it actually uses; none keeps a facts pointer. The
`DeviceFacts` header states the value-ownership rule. Tests open each unit with a temporary facts value and exercise a
later answer under ASan.

**Tests.** `TargetTableTest.TheTableKeepsTheFactsItWasOpenedWith`,
`VkContentImagesTest.TheCacheKeepsTheFactsItWasCreatedWith`,
`VkMemoryAllocatorTest.ThePoolKeepsTheDeviceFactsItWasOpenedWith` and
`VkContentDrawTest.ContentCachesKeepTheFactsTheyWereCreatedWith`.

### 3.2 F2 (P2, duplicated state) — `WindowTarget` mirrored window presence and device binding in redundant flags *(fixed)*

**Evidence.** `WindowTarget::Impl` held `attached`, `detached` and `PresentationState state`; `detached` duplicated
`!handle.isValid()`, and `presentationState()` had to reconcile all three each call. During the refactor `attached` and
`detached` were initially collapsed into one enum value, and `VkProbeTest.AFailedMoveDropsTheBindingAndTheSameWindowCanBeAnnouncedAgain`
exposed the missing distinction: a target stays bound to the device across a failed move / detach so re-announcing the
same window recreates its surface, while presentation state is Detached.

**Why.** G1/G12: window presence belongs to the handle, device binding to an explicit attachment fact, and the
presentation answer should derive from those without a third mirror.

**Fix.** The duplicate `detached` flag is removed; `handle.isValid()` answers presence, `attached` is the explicit
device-binding bit, and `PresentationState` records the surface/swapchain state. Transitions update the two facts
together.

**Tests.** Existing `VkProbeTest.AFailedMoveDropsTheBindingAndTheSameWindowCanBeAnnouncedAgain` and
`VkWindowPresentTest.AWindowFrameIsDrawnAndPresented` remain green.

### 3.3 F3 (P2, dead structure / edge timing) — unreachable upload-abandon branch and early prepare settlement *(fixed)*

**Evidence.** After review 74 removed `ContentCaches::abandonFrame`, `ContentUploadBatches::abandon` and
`Participants::Abandon` remained registered in `ContentCaches` but had no caller. `FrameHead::frameSerial` advanced
in both `beginFrame` and the frame-end `clear()`, so one frame changed generation twice although the design says
`beginFrame` opens the generation. `FrameDriver::prepareFrame` armed the upload-batch settlement before opening its
command buffer, so an empty/refused prepare still ran a full `endFrame(Refused)` sweep; `FrameDriver::destroy` cleared
only admissions, not the workspace claims/head/recording records; `DeviceCore::debug_object_name` was resolved, reset
and never read; `DeviceCore` still befriended the stale `WindowTarget`; and `Device::initialized()` restated
`DeviceCore::deviceUp()` directly.

**Why.** G1/G3/G8: an unreachable branch after a lifecycle merge is a second route a future edit can revive; a
generation should change once per opened frame; a settlement should arm only once the frame may actually record.

**Fix.** Deleted the `abandon` coordinator verb and callback; removed `debug_object_name` and the stale friendship;
`FrameHead::frameSerial` advances only in `beginFrame`; `prepareFrame` arms `FrameRun` inside the opened-batch branch;
`FrameDriver::destroy` releases claims, head, recording and admissions; `Device::initialized()` calls `deviceUp()`.

### 3.4 F4 (P2, false `noexcept`) — allocating helpers outside the recording path still promised no-throw *(fixed)*

**Evidence.** `FrameTimeline::begin`, `SubmissionTimeline::{addDriver, begin, noteSubmission}`,
`DeviceCore::{addFrameDriver, beginFrame, finishFrame, noteSubmission, runStaging}`,
`DeviceQueue::{submitAndWait, submitTransientAndWait, swapchainImages, ensureTransientFence, retireTransientFence}`,
`FrameDriver::{create, createScratch}`, `TargetPolicy::extractTargetRequest`, `TargetTable::drain`,
`MemoryAllocator::{acceptsBufferSize, deliverFailure}`, `ImageResource::createImage`,
`DeviceCore::openReadbackStaging` and `DeviceWindows::{pump, releaseOwnWindow, close, report*}` were declared
`noexcept` while pushing to a vector/map or constructing a report/sink callback. A host allocation failure on those
normal paths terminated instead of propagating.

**Why.** G4/G10: a no-throw promise is a contract the caller can rely on; an allocating helper that can throw must
not advertise it. The review kept destructor and teardown paths no-throw where they own cleanup obligations and only
removed the false declarations on paths whose callers are ordinary host/frame operations.

**Fix.** Removed `noexcept` from those declarations/definitions together with their inline wrappers; no behavior
change on non-throwing paths.

## 4. Checked and left as is

- **Destructor and teardown paths** (`~FrameRun`, `~FrameDriver`, `ContentCaches::destroyAll`,
  `ContentUploadBatches::destroy`, unit `destroy()` methods) remain no-throw: an allocation failure there cannot be
  usefully reported and would terminate under C++ destructor semantics anyway.
- **`ContentBatch` bookkeeping** intentionally remains `noexcept` at the coordinator boundary because frame settlement
  is a destructor-owned obligation; its contained container failures are not repaired in this batch.
- **`Swapchain::create` exception safety** beyond explicit failure returns is unchanged (review 74 recorded the same
  boundary); a host allocation failure in its local vector still propagates rather than being swallowed.
- **Existing recording-cost witnesses** (`FrameHead` growth, ring/set counts, lock counts) are unchanged by the
  value snapshots, which copy only at session start/create.

## 5. Verified

- `cmake --build build --target test_vk -j8` clean; `cmake --build build-asan --target test_vk -j8` clean.
- `build/bin/test_vk --gtest_brief=1`: **426 tests / 60 suites, 424 passed, 2 environment skips**.
- `build-asan/bin/test_vk --gtest_brief=1`: **426 tests / 60 suites, 424 passed, 2 environment skips**, no ASan finding.
- Static/doc gates: `check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`, `check_doc_symbols.py`,
  `check_public_docs.py`, `check_diagnostic_formats.py`, `scripts/check_vk_*.py`, `check_comment_blocks.py`,
  `check_include_hygiene.py`, `check_api_style.py`, `check_export_annotations.py`, `check_header_symbols.py`,
  `check_backend_abi.py` and `git diff --check`.

## 6. References

- Code: `DeviceFacts.hpp`, `ContentCaches.{hpp,cpp}`, `ContentImages.cpp`, `SamplerCache.{hpp,cpp}`,
  `MemoryAllocator.{hpp,cpp}`, `TargetTable.{hpp,cpp}`, `WindowTarget.cpp`, `ContentUploadBatches.{hpp,cpp}`,
  `FrameHead.hpp`, `FrameDriver.cpp`, `FrameTimeline.{hpp,cpp}`, `SubmissionTimeline.{hpp,cpp}`,
  `DeviceQueue.{hpp,cpp}`, `DeviceCore.{hpp,cpp}`, `DeviceWindows.{hpp,cpp}`, `TargetPolicy.{hpp,cpp}`,
  `ImageResource.hpp`.
- Tests: `TargetTableTest.cpp`, `ContentImagesTest.cpp`, `MemoryTest.cpp`, `ContentDrawTest.cpp`, `ProbeTest.cpp`,
  `WindowPresentTest.cpp`.
- Design: `.ai/design/vk-backend.md` §1.1, §2.16, §2.33, §2.34, §3.1.1, §3.1.3, §3.1.11, §4.1, T1, T133–T134.
- Memory: `.ai/memory/graphics.md` (2026-12-30 review 75 entry).
