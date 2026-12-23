# Review 53 — the vk backend: class structure, the main body, and industry design discipline

Dated: 2026-12-23. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md` and the header each finding cites.

Status (2026-12-23): all eight findings are fixed in this batch. No public SDK API or ABI changed. Three P2, five P3.

Scope: `src/plugins/gfx_backend_vk/**` and the tests that pin it (`tests/test_vk/**`) on the tree after review 52
(46 internal headers, 37 sources / ~28k lines; `test_vk` 322 cases / 49 suites). This pass asks the class-design
questions the naming passes do not: does each class keep one job and one lock discipline, are callbacks called after
the lock that protects the state they observe, does the main body read as named phases with one lifetime type, and
does the module still carry classes or policies production cannot reach.

## 1. Method

1. Walked the class graph and ownership axes (`Device` -> `DeviceCore` -> `FrameDriver` -> content planner/recorder/
   caches; `TargetTable` -> `TargetObjects`/`PassTarget`; `WindowTarget`/`DeviceWindows`; the low-level units) and
   compared each class's members, responsibilities and public surface with `vk-backend.md` §2.11 / §2.16 / §2.20 / §4.3.
2. Audited every callback invoked while an internal mutex is held (`MemoryAllocator`'s failure sink, `TargetTable`'s
   report sink, `DeviceCore`'s diagnostic sink, `RetirementQueue`'s release acts) against the host-reentry contract:
   a host sink may call back into the device (a read, a release, a `peek`), and the documented report route is recursive
   for that reason.
3. Traced every success and failure return through the two frame verbs and the swap-chain build path, checking which
   obligations each exit releases and which cause each refusal carries.
4. Swept production call sites for every exported internal type (`TargetPlan`, `ContentPlanner`, `HostBuffer`,
   `MemoryAllocator`, `DeviceReport`) and measured what production can actually produce (e.g. no production setter for
   `TargetInstance::attachments_invalidated`, no caller for `depthPlan`).
5. Re-measured the affected tests and the module's static gates.

## 2. What holds (measured)

- **The partition still holds**: `DeviceCore` owns the session/shared tables, `FrameDriver` owns per-frame machinery and
  scratch, the three content units stay independent, and `ContentPlanner`/`ContentDraw` still own nothing. No split
  here was undone; `DeviceCore` and the unit boundaries are still the shape §2.11 / §2.16 describe.
- **The exposure boundary and ABI still hold**: only `support/Handles.hpp` exposes Vulkan types outside `internal/`,
  the shell names only the `RenderBackend` seam, and `backend_abi` / `check_vk_exposure` stay green.
- **The frame head and residency machinery still hold**: `FrameHead`'s retained `SlotStorage<T>`, `FrameAdmissions`'s
  Use/Build/Copy book, the target claim set and the closed `answered_books_` snapshot are unchanged in behaviour.
- **The registry and callback shape still holds**: `ReportOnce` episodes re-arm at their condition ends; the report
  sink's recursive lock is still the right shape for a callback that can report back re-entrantly.

## 3. Findings

### 3.1 F1 (P2, concurrency / callback discipline) — a report callback ran under the allocator's and the target map's locks *(fixed)*

**Evidence.** `MemoryAllocator::allocate` and `acceptsBufferSize` called `impl->sink(report)` while holding
`impl->lock`. `TargetTable::ensure` called `report_(targetDiagnostic(...))` (and `refuseTarget`'s sink) while holding
`map_mutex_` for the whole 300-line build. The sink is not a leaf: `DeviceCore::noteMemoryRefusal` forwards to the
device's diagnostic route, which calls the host sink; the host sink is documented as allowed to call back into the
device (a release, a `peek`, a `memoryStats`), and `releaseContent`/`releaseRenderTarget` deliberately do not take the
body gate. A callback that asked the pool for `stats()` or the table for `peek`/`release` therefore re-entered the same
non-recursive mutex and deadlocked; the unstat'd ordering also gave a lock-order inversion against the park queue.
The allocator header simultaneously described the pool as "not thread-safe", although `Impl` has a mutex and two
drivers share it.

**Why.** `G4` / `G11`: a callback is code, not data; a class that calls one while holding its own lock cannot keep its
lock order or its re-entry promise. An observer that runs inside the lock turns a documented read into a self-deadlock.

**Fix.** `MemoryAllocator` builds the `MemoryRefusalReport` under its lock, copies the sink under the lock and invokes
it only after the lock is released (`allocate`, `acceptsBufferSize`). `TargetTable::ensure` became a thin wrapper over
`ensureLocked(target, sink, pending)`: the locked half owns the map mutation and the episodes and returns the
diagnostic through a `std::optional`; the wrapper invokes the copied sink after `map_mutex_` is released. The allocator
class note now states the one internal lock, the thread-safety it gives, and the callback-outside-lock contract.
Tests: `VkMemoryAllocatorTest.AFailureSinkMayCallBackIntoThePoolWithoutDeadlocking` (a sink calls `allocator->stats()`;
deadline-bounded so a regression fails rather than hangs the suite) and
`TargetTableTest.AReportSinkMayReadTheTableWithoutDeadlocking` (a sink calls `peek` + `release` on the table that is
reporting).

### 3.2 F2 (P2, contract / buffer factory) — the buffer factory dropped the allocation's refusal, so a permanent ceiling read as a transient failure *(fixed)*

**Evidence.** `detail::createBuffer` (`HostBuffer.hpp`) asked `MemoryAllocator::acceptsBufferSize` with the caller's
`refusal`, then called `allocator.allocate(requirements, purpose, MemoryTiling::Linear)` **without** forwarding
`refusal`. If the first check passed but the allocation that followed refused with `BeyondAllocationLimit`, `NoType`
or `OutOfMemory`, the out-parameter stayed `Ok`. `ReadbackStaging::open` classifies its failure by that parameter
(`BeyondAllocationLimit` / `NoType` / `InvalidRequest` -> `Unsupported`, driver failure -> `Failed`): a picture larger
than the device's `maxMemoryAllocationSize` (but below `maxBufferSize`) was answered as a failure a retry might fix.

**Why.** `G4` / `G11`: one call, one classification; the factory is the one buffer-creation point, and its signature
promised "the pool's answer", but only the first of the pool's two steps was reported. A wrong classification sends a
host to retry a request the device can never serve.

**Fix.** Pass `refusal` to `allocator.allocate` (when `refusal != nullptr`), so the second pool step fills the same
answer; document both pool steps and the remaining `Ok` cases (`vkCreateBuffer` / `vkBindBufferMemory` driver
failure). Test: `VkMemoryAllocatorTest.TheFactoryCarriesAnAllocationsRefusalAndAReadbackReadsItAsUnsupported` (a real
device, a pool opened with a 1 KiB allocation ceiling and a real buffer ceiling: `createHostBuffer` refuses with
`BeyondAllocationLimit` and `ReadbackStaging::open` returns `Unsupported`).

### 3.3 F3 (P3, class structure / main body) — the two frame verbs stated the same frame-run lifetime twice *(fixed)*

**Evidence.** `FrameDriver::executeFrame` declared `Run` (a private value owning token + books snapshot + admissions
+ head/recording resets + target claims) plus the separate `FrameTokenCloser` type; `FrameDriver::prepareFrame`
re-declared the same obligations as three local guard structs (`FrameAdmissionsCloser`, `FrameHoldCloser`,
`warmup_close`) in a different order. The destructors were the only place the release order lived and the two copies
could drift; `recordFrame` also still took an unused `Run&` (the dead parameter review 50 had removed from
`presentFrame` only).

**Why.** `G1` / `G6` / `G3`: "a frame call opens these obligations and releases them in reverse on every exit" is one
rule; two guard stacks with two orders is the shape that lets a new guard be added to one verb only.

**Fix.** One private nested `FrameDriver::FrameRun` owns the token, content snapshot, admissions, head/recording and
target claims; its constructor opens them, its destructor releases them in reverse, closes `FrameBooks` only when
`publishes_books` is true (a recorded frame) and spends the frame token last through `finishFrame`. `executeFrame`
and `prepareFrame` both construct a `FrameRun` (`true` / `false`), `submitWarmupBatch(FrameRun&)` sets its `submitted`,
and `recordFrame()` no longer takes a dead `Run&`. The two `FrameTokenCloser` / local guard types are gone; §2.20 and
the header contracts name the one type. Existing `test_vk` frame / prepare / session cases are the behavioural
witness.

### 3.4 F4 (P3, dead model / class surface) — `TargetPlan` still carried a retired depth policy and unreachable state *(fixed)*

**Evidence.** `TargetPlan.hpp/.cpp` exported `DepthFacts`, `DepthPlan` and `depthPlan()`; no production code called
`depthPlan` (`grep` over `src/plugins`), while `DeviceCore::resolveShadowSource` cited `depthPlan().sampleable` and
the live answer is `RenderTarget::isDepthPromoted()` / `TargetDesc::sampled_depth` with borrow state held by
`TargetObjects`. `TargetInstance` carried `generation` (never read by `planTarget`, always zero at the one production
call) and `attachments_invalidated` (never set true by production), and the tests pinned those fictional inputs as if
the backend produced them.

**Why.** `G1` / `G4` / `G11`: a second policy type that production cannot reach is a misleading contract — it states a
revocation rule the runtime does not implement and makes a reader maintain two answers to "may this depth be sampled".
A state field no producer can set is not a capability.

**Fix.** Removed `DepthFacts`, `DepthPlan`, `depthPlan()` and `TargetInstance::{generation, attachments_invalidated}`;
`TargetInstance` is now `{ desc, built }` and `planTarget` takes its three real inputs (size, shape, built). The
`TargetPlan` file note states the actual depth ownership (`TargetDesc::sampled_depth` as a build input, borrowing in
`TargetTable`/`TargetObjects`), `DeviceCore` cites that fact, `vk-backend.md` §4.3 names the kept vocabulary, and
`CoreTargetPlanTest` keeps the action table plus the extent/never-built distinction (the retired depth test is removed).
Existing `DeferredTest` / `ContentTargetTest` / `ShadowTest` cases already pin the live `setDepthPromotion` behaviour.

### 3.5 F5 (P3, main body / window failure path) — a failed swap-chain build could leave its new chain alive, and an out-of-date rebuild's cause was overwritten *(fixed)*

**Evidence.** `WindowTarget::Impl::createSwapchain` called `destroySwapchainWhenIdle()` and then created a new
`VkSwapchainKHR`; failures while reading its image count / image list (and a short second listing) returned `false`
without destroying the new chain. `WindowTarget::acquire` on `VK_ERROR_OUT_OF_DATE_KHR` called `createSwapchain(why)`;
when that rebuild failed it fell through to the generic assignment `*why = "vk: vkAcquireNextImageKHR did not hand out
the window's next image"`, replacing the rebuild's specific cause (the pool refused the depth image, the surface was
zero-extent, ...) before `vk.window.acquire_failed` reported it. The existing rebuild-failure case only asserted the
present outcome, not the cause.

**Why.** `G4` / `G11`: the swap-chain build has many failure returns after its first resource exists; without one
cleanup rule a partially built chain outlives its failed build until the next acquire or shutdown, and a host reading
the refusal is sent to the wrong repair ("acquire timed out") when the pool or surface was the cause.

**Fix.** Every failure after `vkCreateSwapchainKHR` now calls `destroySwapchain()` (including a short second image
listing, which is also resized to the count the call wrote). `acquire` keeps the rebuild's `why` on an attempt-0
out-of-date rebuild failure and returns it; only a failed acquisition without a rebuild cause writes the generic
sentence. `VkWindowPresentTest.ARebuildThatFailsIsRetriedByTheNextFrame` now captures diagnostics and asserts the
`vk.window.acquire_failed` sentence contains the pool's "could not serve" cause, then still presents on the next frame.

### 3.6 F6 (P3, main body / class) — `SessionOpen::choosePhysicalDevice` mixed per-candidate probing with ranking and refusal reporting in one loop *(fixed)*

**Evidence.** `choosePhysicalDevice()` (221 lines) contained, inside the device loop, the queue-family scan, the
feature-chain queries, the extension scan, the `DeviceOffer` construction and `candidateRefusal`, the rank assignment,
the best/refused selection and the floor-refusal diagnostic switch. The last 40 lines were a `report_floor` lambda
whose three sentences were unreachable from any test without a real driver, and the loop body could not be read as the
two phases its own comment describes ("filter, then rate").

**Why.** `G3` / `G6` / `G11`: the bring-up's main body should state the ordered steps (`filter candidates -> rate
survivors -> choose -> read capabilities`) once, with each step's data a value. A probe packed inside the loop makes a
change to one candidate query a change to the ranking loop and the reporting switch together.

**Fix.** A file-local `Candidate` / `CandidateProbe` pair and `probeCandidate(candidate, presentation_surface)`
encapsulate the per-device queries and return `nullopt` when no serving queue family exists; `reportFloorRefusal` owns
the three floor sentences; `choosePhysicalDevice` now reads as: enumerate, loop over `probeCandidate` (count/filter/
rank), report the no-queue/no-survivor cases, then store the chosen device and read the optional feature switches.
`DeviceChoice` remains the device-free predicate tested by `VkDeviceChoiceTest`; the behaviour is unchanged (including
filtering before ranking and reporting the highest-ranked refused device).

### 3.7 F7 (P2, concurrency / facade contract) — four diagnostic readers bypassed the host-verb gate their class contract promises *(fixed)*

**Evidence.** `Device.hpp` states that diagnostic readers take the device gate exclusively and do not race frames.
`DeviceReport.cpp` gated `contentPipelines`, `contentCacheCounters`, `memoryStats`, `retirementNumbers` and
`pipelineCacheReport`, but `Device::handles`, `debugMarkers`, `recordingNumbers` and `frameHeadStorageGrows` read
`DeviceCore`/`FrameDriver` fields with no gate. `handles()` read `instance`/`device`/`queue` while `shutdown()` could
rewrite them; `recordingNumbers()` read the driver's live counters while a frame body was incrementing them;
`debugMarkers()` read the extension pointer while teardown cleared it. Called from a diagnostic sink inside a frame,
they silently returned live values instead of the documented re-entry refusal. (`frameReport()` is the one deliberate
exception: its closed `answered_books_` snapshot and the owners' locks are what let the residency case observe a
recording driver; it was left concurrent-safe and documented as such.)

**Why.** `G4` / `G11`: a class contract that says "diagnostic readers take the gate" must be true for every reader,
not the ones added last; unlocking field reads during teardown is a data race and a host callback from a frame thread
must get the same refusal answer rather than racing the record it observes.

**Fix.** `Device::handles`, `Device::debugMarkers`, `Device::recordingNumbers` and `Device::frameHeadStorageGrows`
now take `impl->enterHostVerb(...)` and return their empty/zero value when refused (reporting the one
`vk.device.reentry` episode); `Device::frameReport` keeps its concurrent read because its answer is built from closed
books plus separately locked accounts, and both `Device.hpp` and §2.11 state that exception. The in-frame re-entry
case now exercises all readers and asserts each refusal value, one re-entry report, and normal reads after the frame.
Test: extended `VkConcurrentFrameTest.AHostVerbCalledFromInsideAFrameIsRefusedInsteadOfHanging` (plus existing
`TheFrameReportIsTheFrameThatEndedWhileTheNextOneRuns` and
`VkMultiSessionTest.AFrameEndBesideARecordingDriverKeepsTheContentThatDriverNames` pinning the exception).

### 3.8 F8 (P3, class structure / API shape) — `ContentPlanner`'s four verbs repeated five frame-head arguments in every signature *(fixed)*

**Evidence.** `planCommand` took 11 parameters, `resolveTextures`/`resolveImports` 9 each and `planFullscreen` 7; the
same five per-frame values (the `ContentLock::Lock` proof, command buffer, `ContentBatchId`, `FrameAdmissions` and the
`BarrierTally*`) appeared in the same order in each, and `FrameDriver::resolveFrameHead` passed them by hand at five
call sites. A new verb or call site could pair one frame's command buffer or batch with another's admissions/bookkeeping
and still compile.

**Why.** `G1` / `G4` / `G12`: the frame head's resolution inputs are one frame-level value (what the lock protects,
where uploads are recorded, which driver they belong to, whose admissions are borrowed, where barriers are counted).
Naming that value once turns the call site's repeated tail into a single checked context and shortens the four verbs.

**Fix.** `ContentPlanner::ResolveContext` owns those five fields as one value, constructed once in
`FrameDriver::resolveFrameHead`; the four verbs take `const ResolveContext&` and `planCommand`/`planFullscreen` use
only the fields they need. Their doc blocks describe the context once; §4.3 and §2.16 name it. No behavioural change
(`test_vk` frame/head/recorder cases unchanged).

## 4. Checked and kept

- **`DeviceCore`'s one object / public state block** stays: the session state is still one owner and the two-way
  knowledge between `DeviceCore` and `FrameDriver` is the documented borrowing model (review 46/50); this pass changed
  the lock discipline at its callback boundaries rather than splitting the object.
- **`Device::frameReport`'s concurrent read** stays intentionally ungated: the closed-books publish and the per-owner
  locks are the mechanism the concurrent-frame and residency cases rely on; only the field-reading diagnostic helpers
  were brought back under the host gate.
- **`MemoryAllocator::acceptsBufferSize` stays on the pool**: the buffer-creation ceiling is checked beside the
  allocation ceiling in the one place the device facts are read, and `HostBuffer` is the one factory; moving the
  ceiling to a new limits object would add a second owner for one query.
- **`ContentImages` / `ContentGeometry` still keep separate per-driver upload batch books**: their publication rules
  differ (texture revisions and stand-ins vs geometry streams), while the shared `ContentBatchId` is the identity
  boundary; merging the tables would couple two independent units for no behavioural gain today.
- **`WindowTarget::compatibility`'s per-call shape value** stays: callers copy it into `PassTarget` as a snapshot,
  and no pipeline is rebuilt from it; the cost is small against a frame and the separation protects a later resize.
- **`TargetObjects`'s parallel attachment arrays and `PassRole`'s three spans** stay: the contiguous `VkImageView`
  span is what the full-screen descriptor write needs without allocating on the recording path.
- **Frozen diagnostic codes and public headers** are unchanged; the two test-only retiree removals are the removed
  depth-policy test and its types, not a public contract.

## 5. Verified

- `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 error, 0 warning from the plugin).
- `test_vk`: **324 cases / 49 suites** (322 passed, 2 environment skips — the two allocator address-recycling skips
  on this machine). New/updated cases: `VkMemoryAllocatorTest.AFailureSinkMayCallBackIntoThePoolWithoutDeadlocking`,
  `VkMemoryAllocatorTest.TheFactoryCarriesAnAllocationsRefusalAndAReadbackReadsItAsUnsupported`,
  `TargetTableTest.AReportSinkMayReadTheTableWithoutDeadlocking`,
  `VkWindowPresentTest.ARebuildThatFailsIsRetriedByTheNextFrame` (extended cause assertion) and
  `VkConcurrentFrameTest.AHostVerbCalledFromInsideAFrameIsRefusedInsteadOfHanging` (all readers refused).
- 18 static gates green: `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`,
  `check_include_hygiene`, `check_comment_blocks`, `check_api_style`, `check_export_annotations`,
  `check_diagnostic_formats`, `check_vk_exposure`, `check_vk_bindings`, `check_vk_buffer_creation`,
  `check_vk_dynamic_states`, `check_vk_layout_literals`, `check_vk_limits`, `check_backend_abi`,
  `check_header_symbols`, `check_public_docs`. The wider ctest gate selection ran 22 tests with 21 green;
  `check_translations` is red on pre-existing app catalog drift in untouched `appfw`/`robotstudio`/`meshstudio` files.

## 6. References

- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{MemoryAllocator,HostBuffer,TargetTable,TargetPlan,FrameDriver,ContentPlanner,Device}.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/{MemoryAllocator,TargetTable,TargetPlan,FrameDriver,ContentPlanner,DeviceReport,DeviceLifecycle,WindowTarget,DeviceCore}.cpp`.
- Tests: `tests/test_vk/{MemoryTest,TargetTableTest,BackendMechanismTest,WindowPresentTest,ConcurrentFrameTest}.cpp`.
- Design: `.ai/design/vk-backend.md` §2.11 / §2.12 / §2.18 / §2.20 / §3.1.3 / §4.3; `.ai/design/graphics-sessions.md`
  §2.6 / §3.1.9.
- Prior passes: `graphics-2026-12-23-review-51-code-structure-main-body-clarity-framework.md`,
  `graphics-2026-12-23-review-52-naming-concepts-code-structure-3d-conventions.md`.
