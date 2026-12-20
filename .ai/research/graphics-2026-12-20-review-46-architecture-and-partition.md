# Review 46 — the vk backend's architecture: is the split reasonable?

Dated: 2026-12-20. Non-authoritative: this page records the review and the fix shapes; the
normative text is `.ai/design/vk-backend.md` and the header each finding cites.

Status (2026-12-20): F2, F3 and F4 are fixed in this batch; F1 is recorded as backlog `T117`.
No public API and no ABI changed. Follow-up (approved 2026-12-20): the refactor plan for F1 and
for the boundaries §4 kept is `graphics-2026-12-20-vk-backend-refactor-plan.md` (batches B1-B7).

Status (2026-12-20, after the follow-up): F1 is fixed by the follow-up refactor (`35ec2ccd` B1 ..
`85a84a2f` B7), recorded in `vk-backend.md` §2.11 / §2.20 and `graphics-sessions.md` §3.1.9; backlog
`T117` and the plan page are deleted (git keeps both).

Scope: `src/plugins/gfx_backend_vk/**` at commit `b1736116` (the Stage A/B split), plus
`.ai/design/vk-backend.md` and `scripts/check_vk_exposure.py`. This pass asks whether the parts
the split created have one owner, one dependency direction and a boundary a reader can see — not
whether each file is short.

## 1. Method

1. Measured the internal include graph (36 headers: direct includes, transitive closure, fan-in,
   cycle check) and the function spans of the 26 internal `.cpp` files.
2. Read every ownership claim in `vk-backend.md` §2.11 / §2.16 / §2.20 / §2.25 and the §4.3 unit
   table, then compared each header's actual includes and members against the claim.
3. Walked the cross-unit call sites — `Device` → `DeviceCore` → `FrameDriver` → the content
   coordinator / units / `ContentPlanner` / `ContentDraw`, the target family, and the low-level
   half — checking direction, field access and where the cache lock is held.
4. Checked the exposure gate (`scripts/check_vk_exposure.py`) against the criterion `C10`
   states, including which transitively seam-free headers the gate actually scans.

## 2. What holds (measured)

- **One ownership axis, followed.** State that outlives a frame driver is `DeviceCore`'s: the
  Vulkan instance/device/queue, the memory pool, `ContentCaches`, `TargetTable`, the window
  system and `WindowTarget`s, `DeviceClock` + `RetirementQueue`, the report episodes and the two
  gates. State written per frame is the driver's: command pool / command buffer / fence / query
  pool, `FrameScratch`, `ContentDraw`, `ContentPlanner`, `FrameHead`, `FrameRecording`,
  `FrameBuilds`, `FrameBooks`, the per-driver gate and episodes. `Device` is a facade
  (`std::unique_ptr<DeviceCore> impl` plus the `RenderBackend` overrides) — it owns no cache,
  target or frame value.
- **The three content units are independent.** `ContentPrograms`, `ContentGeometry` and
  `ContentImages` include none of each other; `ContentCaches` is the only includer of all three.
  Their verbs take `ContentLock::Lock&`, so "the caller holds the cache lock" is a type-level
  proof; the lock is taken once at the frame head (`FrameDriver::resolveFrameHead`) and the
  recording path takes none because everything is resolved by value into `FrameHead::DrawPlan`.
  Sharing one lock across three units costs one acquisition per frame head and does not make the
  units depend on each other.
- **Resolution and recording are two units, not two halves of one.** `ContentPlanner` writes
  plans and owns no table or object; `ContentDraw` reads plans and owns only the per-frame
  `RecordedState` shadow and its two bind lists; both borrow `ContentCaches` / `FrameScratch` and
  hold no share of what they resolve.
- **Targets have one face and two owners.** `TargetTable` (map, shape, claims, release/park,
  value snapshot), `TargetObjects` (attachment set and layout records), `WindowTarget`
  (surface/swapchain and per-image records), `PassTarget` (a pass' handle on either, keeping an
  off-screen record alive), `DynamicRendering` + `BarrierPlan` (the transitions and the rendering
  instance). `TargetObjects::beginPass` and `WindowTarget::beginPass` state only the rules that
  genuinely differ (resolve roles and borrowed-depth override vs forced `Store` on a presented
  image and per-image records); neither restates the other's rule.
- **The low-level half is a real set.** `MemoryAllocator`, `PipelineCacheFile`, `WindowSystem`,
  `ReadbackStaging`, `HostBuffer` and `Handles` are transitively free of `vine/graphics`; the
  measured seam-free header set has 11 headers (the rest — `ContentLock`, `ContentPark`,
  `DeviceChoice`, `ImageLayout`, `StreamKey` — are value/helper headers, not units a tool could
  use beside the plugin). `check_vk_exposure.py` is green and, after F3, E2 scans 10 files.
- **The internal include graph is acyclic** (36 headers, no cycle). After F2 the widest closures
  are `FrameDriver.hpp` 23 of 35 (was 26), `DeviceCore.hpp` 21 (was 22), `ContentPlanner.hpp` 11
  (was 16), `ContentCaches.hpp` 9, `ContentDraw.hpp` 8 (was 18), `FrameHead.hpp` 6 (was 8).

## 3. Findings

### 3.1 F1 (P2) — The two central flows are still single functions

**Evidence (measured by function-span scan).**

- `Device::initialize()` is one function of **801 lines** (`Device.cpp:140-940`) with **19**
  `shutdown(); return false;` exits. It rolls the loader probe (layers / instance extensions /
  platform surface APIs), the presentation-intent window/surface bring-up, the physical-device
  filter-then-rank scan (a `Candidate` struct, a floor-refusal switch, per-candidate extension
  scan and feature query), logical-device and queue creation, memory-pool open and failure sink,
  surface attach, depth-resolve and clock probing, the whole capability/limit fill, pipeline
  cache file read, `ContentCaches::create`, the cache limits, per-driver `createScratch`, the
  retirement queue slots and park seam, and `TargetTable::open` into one body.
- `FrameDriver::executeFrame()` is one function of **642 lines** (`FrameDriver.cpp:653-1294`):
  frame gate lease, body gate, frame token and books, pass claims, command-buffer begin, debug
  labels, timestamp pool and boundaries, read-set resolution, frame-head resolution, the pass
  loop (begin, plans, record / recordFullscreen, lights report, end, pass boundary), the present
  transition, command-buffer end, submission + fence wait + timing read, rewind, batch close,
  publish, present, answer. `prepareFrame()` (256 lines) and `claimPasses()` (272 lines) sit
  beside it.
- The unit split named the owners but did not name these phases: a change to one bring-up step
  lands in a wall of statements, and the eye cannot tell which of the 19 exits belongs to which
  phase (`G3` "create → configure → run in one pass", `G11` "a failure can be located").

**Why it was not fixed in this batch.** Extracting phases is behaviour-neutral but moves
hundreds of lines across capture scope; it is a separate batch with the full `test_vk` suite as
the witness. Closing it opportunistically inside an audit would trade one kind of risk for
another.

**Fix shape.** File-local / private helpers returning small values — `probeLoader()`,
`choosePhysicalDevice()`, `createLogicalDevice()`, `fillCapabilities()`, `bringUpDrivers()`;
`recordPasses()`, `submitAndWait()`, `presentFrame()` — with `initialize()` keeping the ordered
list and ONE failure exit (`G3`), and `executeFrame()` keeping its guards where they are. No new
public unit and no change to `vk-backend.md`'s contracts. Recorded as backlog `T117`.

### 3.2 F2 (P3) — The include graph lied about the split *(fixed)*

**Evidence.** The headers named dependencies the code does not use, while one `.cpp` relied on a
transitive include:

- `ContentAbi.hpp` included `HostBuffer.hpp` and `MemoryAllocator.hpp` but uses neither;
  `FrameScratch.cpp` calls `detail::createHostBuffer` / `detail::destroyBuffer` without
  including `HostBuffer.hpp` (it reached it only through `ContentAbi.hpp`). Every includer of
  `ContentAbi.hpp` — `FrameHead.hpp` among them — pulled the memory pool and the buffer factory.
- `ContentDraw.hpp` included `ContentCaches.hpp` beside its own forward declaration
  `class ContentCaches;`, while only holding `ContentCaches&`; `ContentDraw.cpp` already
  includes it directly.
- `FrameHead.hpp` included `vine/graphics/ContentId.hpp` with no use.
- `ContentPlanner.hpp` included `ContentGeometry.hpp` and `ContentPrograms.hpp` only for
  reference members (`ContentGeometry& geometry_; ContentPrograms& programs_;`).

**Fix.** Removed the unused includes from `ContentAbi.hpp`, `ContentDraw.hpp` and
`FrameHead.hpp`; added the direct `HostBuffer.hpp` include to `FrameScratch.cpp`; replaced the
two unit includes in `ContentPlanner.hpp` with forward declarations. Measured closures:
`FrameDriver.hpp` 26 → 23 of 35, `ContentDraw.hpp` 18 → 8, `ContentPlanner.hpp` 16 → 11,
`ContentCaches.hpp` 10 → 9, `FrameHead.hpp` 8 → 6. `vn_plugin_gfx_backend_vk` + `test_vk` build
clean, `ctest -R test_vk` green.

**Residual.** `kDefaultUniformAlignment` is shared by `ContentCaches` and `FrameScratch` and
stays in `ContentAbi.hpp`; it is a Vulkan floor, not an ABI number, but it has two readers and
no better single owner today.

### 3.3 F3 (P3) — C10's E2 gate did not name `HostBuffer` *(fixed)*

**Evidence.** `scripts/check_vk_exposure.py`'s `VK_GRAPHICS_FREE_UNITS` listed
`MemoryAllocator`, `PipelineCacheFile`, `ReadbackStaging`, `WindowSystem` and `Handles`.
`HostBuffer.hpp` — the one buffer factory unit added in review 33, part of the same low-level
half and transitively free of `vine/graphics` — was not in the list. Per `C10`, adding a new unit
to that list is "exactly the step that decides which half it belongs to", so the unit was never
classified; a convenience `#include <vine/graphics/...>` in `HostBuffer.hpp` would have kept E2
green while ending the "low-level half" property the gate exists for.

**Fix.** Added `HostBuffer.hpp` to `VK_GRAPHICS_FREE_UNITS`, updated the script's E2 paragraph
and `vk-backend.md` §2.1 and C10. Mutation verified: adding
`#include <vine/graphics/DrawState.hpp>` to `HostBuffer.hpp` turns E2 red (exit 1, one finding);
restored, E2 is green and scans 10 files (`E2 vk-graphics-free=10`). The other transitively
seam-free headers (`ContentLock`, `ContentPark`, `DeviceChoice`, `ImageLayout`, `StreamKey`) are
value/helper headers, not units, and stay outside the list by design; the design text names the
units.

### 3.4 F4 (P3) — `FrameScratch`'s policy constants lived in the ABI header *(fixed)*

**Evidence.** `ContentAbi.hpp` declared `kMaxCachedSets`, `kInitialRingBytes`,
`kSetRetentionFrames` and `kSetSweepIntervalFrames`. `ContentAbi.hpp`'s contract is "the numbers
the set layouts, descriptor writes, dynamic offsets and the engine's GLSL must agree on"; those
four are only read by `FrameScratch.cpp` (measured: no other reader in `src` or `tests`) and no
shader, layout or set-layout party agrees on them — they are the descriptor pool ceiling and the
uniform ring's growth/eviction policy, i.e. `FrameScratch`'s own numbers (`G1`: one definition,
one owner; `G12`: a unit's policy sits with the unit).

**Fix.** Moved the four constants into `FrameScratch.hpp`'s `detail` namespace with the same
names (so backlog `T69`'s reference stays valid). `ContentAbi.hpp` now holds only the binding
table and ABI sizes/guards.

## 4. Boundaries examined and kept

These were checked against the temptation to split further and found coherent as they are:

- **`ContentCaches` facade beside the units.** The coordinator's real work is one lock, the
  create/destroy order, the park seam, the frame-end sweep order and the device settings; the
  unit getters exist for the two borrowers that already hold a `ContentLock::Lock` proof
  (`ContentPlanner`, `FrameBuilds` path) and the locking forwarders serve the host verbs. The two
  surfaces are distinguished by the lock proof, not two answers to one question (`G4`).
- **`FrameScratch` hosts both the uniform ring and the descriptor-set pool/cache.** The coupling
  is real: every cached set binds the ring buffer at offset 0, and rebuilding the ring drops the
  set cache; a split would need an invalidation seam for one mechanism that is already per-driver
  scratch. Kept.
- **`ContentImages` owns the per-driver pending upload batches** (`BatchId = clock_window + 1`,
  minted by the driver). Per-driver state sits in a device-level unit, but promotion of an image
  must be atomic with the image table and the batch is closed on every frame-path exit (the
  `endFrame` call is on all returns after the batch opens; `destroy()` runs only with no frame in
  flight). Kept; noted that the driver mints the cache's batch identity.
- **`DeviceCore`'s window cluster** (`window_system`, `own_window`, `own_window_close*`,
  `surfaces`, `presentation_wanted`, `WindowReports`, `ensureOwnWindow`/`pumpOwnWindow`/
  `releaseOwnWindow`) is a coherent ~150-line window chair inside the shared state. A separate
  `DeviceWindows` value would only add an indirection today (`G8`); it becomes worth doing when a
  second platform path (Wayland) adds state or policy there.
- **`FrameDriver`'s public state** matches the house style for state values (`DeviceCore`,
  `FrameHead`, `FrameRecording` are the same); `DeviceReport` reads the witnesses directly. Kept.
- **`TargetObjects::beginPass` vs `WindowTarget::beginPass`**: different rules, both dispatched
  through `PassTarget` into `DynamicRendering`; not duplicated.
- **Dependency directions**: `Device` → `DeviceCore` → `FrameDriver`; `FrameDriver` borrows
  `DeviceCore&` (non-owning parent reference) and owns the frame values; `ContentPlanner` and
  `ContentDraw` own nothing; low-level units depend on none of the seam. No cycle among the 36
  internal headers.

## 5. Backlog

Added `T117` (the two single-function flows of F1) to `../backlog/graphics.md` §2.2.

## 6. References

- Design: `../design/vk-backend.md` §2.1, §2.11, §2.16, §2.20, §2.25, §4.3, C10.
- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{ContentAbi,ContentCaches,ContentDraw,ContentPlanner,ContentGeometry,ContentPrograms,ContentImages,DeviceCore,FrameDriver,FrameScratch,FrameHead,FrameRecording,PassTarget,TargetTable,TargetObjects,WindowTarget}.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/{Device,DeviceCore,DeviceReport,FrameDriver,FrameScratch,ContentCaches,ContentDraw,ContentPlanner}.cpp`.
- Gates: `scripts/check_vk_exposure.py` (E2), `scripts/check_vk_layout_literals.py`, `scripts/check_vk_bindings.py`,
  `scripts/check_vk_buffer_creation.py`, `scripts/check_vk_limits.py`.
- Prior pass: `graphics-2026-12-15-review-45-3d-semantics-and-api.md`.
