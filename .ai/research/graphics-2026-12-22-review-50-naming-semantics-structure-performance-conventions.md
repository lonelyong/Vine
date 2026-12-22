# Review 50 — the vk backend: naming, semantics, structure, performance, conventions

Dated: 2026-12-22. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md` and the header each finding cites.

Status (2026-12-22): all six findings are fixed in this batch. No public API and no ABI changed. One P2 (F1), five P3.

Scope: `src/plugins/gfx_backend_vk/**` and the tests that pin it (`tests/test_vk/**`) in the working tree on top of
`dba46baa` (47 internal headers, 65 sources / 28k lines). This pass asks the next five questions in order: is one
concept spelled one way, does each contract mean what it says, is a mechanism stated once, does the recording path pay
only for what changed, and does the code follow the house style.

## 1. Method

1. Measured the steady-frame heap allocations of `FrameHead` with a standalone probe (a global `operator new`
   counter) and read the reuse promises in `FrameHead.hpp` / `vk-backend.md` against what `Pass::clear()` and
   `Packet::clear()` actually do to the vectors.
2. Walked `ContentDraw::record` and `recordCallState` for packet-invariant work and repeated resolution inside the
   per-command loop.
3. Counted the duplicated rule shapes in the headers (`FrameGate`'s two nested lease classes and its neighbours).
4. Swept the module, its tests and the living design pages for spelling drift of the residency concept against the
   SDK's vocabulary (`ResidencyLedger`, `ResidencyKind`, `ResidencyRow`).
5. Checked the house style mechanically: private member names (trailing `_`), `[[nodiscard]]` placement against the
   misuse-guard rule, documentation line shape, and `@param` lists against the signatures they document.
6. Re-measured: `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 error, 0 warning from the plugin), `test_vk`
   **319 cases / 49 suites** (317 passed, 2 environment skips — one new case), 18 static gates green.

## 2. What holds (measured)

- **The frame-head split still holds**: `resolveFrameHead` takes the cache lock once, the recording path takes none,
  and the plans live in `FrameHead` as values.
- **`ContentDraw`'s state shadow is sound**: `recordCallState` still states only what differs and a pipeline bind
  keeps the shadow.
- **`FrameGate`'s lease model is sound**: move-only leases, refusal on re-entry, per-thread stack; only the two nested
  classes' duplicated bodies moved (F3).
- **The SDK vocabulary is consistent**: `ResidencyLedger` / `ResidencyKind` / `ResidencyRow` / "GPU residency"
  everywhere; the drift was only in this module (F4).
- **Review 49's mechanisms are unchanged** (`DeviceCore::enterHostVerb`, `readImage<T>`, `refuseTarget`,
  `DeviceReports.hpp`, `ContentBatchId`) and still coherent.

## 3. Findings

### 3.1 F1 (P2, performance / semantics) — FrameHead destroyed its packet and plan storage every frame *(fixed)*

**Evidence (measured).** `FrameHead`'s file note promised "`beginFrame` / `beginPass` clear the slots and keep their
capacity, so a steady frame resolves without growing the vectors", and `vk-backend.md`'s I-02 paragraph said the pass /
packet slots are `clear()`ed rather than rebuilt. But `Pass::clear()` called `packets.clear()` and `Packet::clear()`
called `plans.clear()`: `std::vector::clear()` destroys the elements — the `Packet` objects, and inside each the
`DrawPlan`s with their own `vertex_streams` vector. On the next frame:

- `FrameHead::beginPass`'s `slot.packets.resize(packet_count)` default-constructed fresh `Packet`s whose `plans`
  vectors had capacity 0;
- `resolveFrameHead`'s `plans.resize(command_count)` allocated the plan array again;
- `planCommand`'s `vertex_streams.reserve(...)` allocated each command's stream-binding array again.

A standalone probe (one pass, one packet, two plans, one `vertex_streams.reserve(3)`) counted **2 heap allocations per
steady frame** with a global `operator new` counter, and `plans()[0].vertex_streams.capacity()` was 3 before
`clear()` and 0 after. `storageGrows()` did not move, because it counted only `passes_.reserve` /
`passes_.emplace_back` / `slot.packets.capacity()` — the witness could not see the allocation it exists to prevent.
The design text's own caveat ("what it does not count: the plan storage's other growth") named the gap, but the class
note, `Packet::clear()`'s doc and the review-49 comment in `planCommand` ("the plan's stream vector lives in the frame
head's reused storage") all assumed the storage survived.

**Why.** `G10` / `G11`: the witness exists to make a cost promise checkable; a witness that counts only the outer
vector's capacity while `clear()` destroys the elements it measured is a second answer disagreeing with the mechanism.

**Fix.** The pass, packet and plan slots now follow the pattern `FrameHead::passes_` already had (a retained storage
vector + a live count + span accessors):

- `Packet` owns `plan_slots_` + `plan_count_`, with `plans()` (mutable and const spans), `beginPlans(count)` (clears
  the live entries in place, grows only when short, answers whether it grew) and `clear()` (clears the live entries,
  resets the count, keeps the storage).
- `Pass` owns `packet_slots_` + `packet_count_` with the same `packets()` / `beginPackets(count)` / `clear()` shape.
- `FrameHead::beginPlans(Packet&, count)` opens one packet's plan slots and counts a growth in `storage_grows_`;
  `beginPass` delegates the packet slots to `Pass::beginPackets` and counts its growth the same way. `storageGrows()`
  now covers all three slot levels; only `DrawPlan::vertex_streams` (reserved by the planner) and the pipeline key's
  channel list stay outside its scope, as before.
- `FrameDriver.cpp`'s plan/packet call sites read the span accessors; `resolveFrameHead` obtains a packet's plans
  through `head.beginPlans(...)`.

Measured after the fix with the same probe: **0 heap allocations** in the steady frame (was 2), and the
`vertex_streams` capacity 3 survives `clear()`. The new case
`VkFrameHeadTest.AFrameHeadKeepsItsPacketAndPlanStorageAcrossFrames` pins it directly: the plan-array pointer and the
stream-binding pointer survive cleared frames, and `storageGrows()` stays flat after the warm-up frame.

### 3.2 F2 (P3, performance) — ContentDraw recomputed a packet invariant and a resolved state per command *(fixed)*

**Evidence.** Inside `ContentDraw::record`'s per-command loop:

- `pushConstantsOf(draw.view.camera, model_view)` called `foldToDeviceClip(camera.projection)` — a 4x4 double matrix
  product (`fold * projection`) — for every command, although `draw.view.camera` is a field of the draw PACKET and
  the folded projection is the same value for all of the packet's commands. The comment above the loop already stated
  "the packet facts are resolved once for every command it records".
- `resolveDynamicState(resolved)` ran twice per command: once in `record()` to pass `dynamic.polygon_offset.units` and
  `.factor` to `recordCallState`, and again inside `recordCallState` for `line_width`; `recordFullscreen` did the same
  double resolve before calling it.

**Why.** `G10` (a per-draw item actually paid 64 multiply-adds per command), `G1` / `G6` (the packet facts rule the
same function already states).

**Fix.** `pushConstantsOf` now takes the folded projection; `record()` folds `draw.view.camera.projection` once per
packet before the loop and copies the bytes per command. `recordCallState` takes the caller's `DynamicState` by const
reference (documented as a `@param`) and no longer calls `resolveDynamicState`; both callers (`record`,
`recordFullscreen`) resolve it once and pass it, and the full-screen path still states zero depth bias as before.

### 3.3 F3 (P3, structure) — FrameGate stated the lease mechanism twice *(fixed)*

**Evidence.** `FrameGate::Shared` and `FrameGate::Exclusive` were two nearly identical nested classes (~55 lines
each): the same default constructor, the same move constructor, the same deleted copy and move-assignment, the same
`operator bool()`, the same private `explicit (FrameGate*)` constructor, the same `gate_` field; the only differences
were `leave(true)` vs `leave(false)` in the destructor and the comments. A change to the lease rule (destructor order,
move semantics, an assertion) had to be made in both bodies.

**Why.** `G1` / `G6`: the two SIDES are two concepts (the right to share, the right to own), but the lease MECHANISM is
one rule; stating it twice is how the two sides drift.

**Fix.** One private nested template `FrameGate::Lease<bool shared_side>` owns the mechanism (`leave(shared_side)` in
its destructor), and the public names remain as aliases (`using Shared = Lease<true>; using Exclusive = Lease<false>;`).
Call sites, diagnostics and the refusal contract are unchanged; `FrameGate.hpp` is **374 → 339 lines**.

### 3.4 F4 (P3, naming) — one concept, two spellings: `residence` vs `residency` *(fixed)*

**Evidence.** The SDK's word for the concept is `residency` (`ResidencyLedger`, `ResidencyKind`, `ResidencyRow`,
`RenderDevice`'s "GPU residency"), and this module's type is `ResidencyClaims` (`FrameBuilds`: "one frame's residency
admissions"). Yet the accessor handing the table out was spelled `residence()` on `Device`, `ContentCaches` and
`ContentGeometry`, and the module's prose called it "the residence table" 38 times (headers and `.cpp` alike); two
living design pages repeated the spelling (`vk-backend.md` §4.3, `graphics-sessions.md` §3.1.3 and §4.3).

**Why.** `G1` / `G6`: one concept, one word; `ResidencyClaims` beside `residence()` made a reader check whether they
were the same table.

**Fix.** Renamed the three `residence()` accessors (and `ContentGeometry::Impl`'s field) to `residency()`, and the
prose to "the residency table" across the module (70 occurrences in headers, sources and tests) and the two living
design pages. The test call sites (`ResidenceWireTest.cpp`, 28) were updated; the test file and suite name
(`ResidenceWireTest`) keep their historical name, which is not API. No behaviour changed.

### 3.5 F5 (P3, conventions) — private members without `_`, and `[[nodiscard]]` on pure queries *(fixed)*

**Evidence.**

- Six `private:` members in four classes lacked the trailing underscore the house style gives private/protected
  fields: `ContentDraw::{caches, scratch, recorded}`, `DeviceWindows::owner`, `FrameDriver::owner`, and
  `DeviceCore::queue_submit` (the last sits in a `private:` block; the rest of `DeviceCore`'s state is its public
  state block).
- Four declarations carried `[[nodiscard]]` where the marker is not a misuse guard: three pure read-only queries
  (`DeviceCore::retirementNumbers`, `DeviceWindows::presenter`, `FrameDriver::resolvePresenter`) and one of four
  sibling release verbs (`ContentCaches::releaseTexture` — `releaseGeometry`, `releaseProgram` and `releaseStreams`
  carry no marker and return the same kind of diagnostic count).

**Why.** `G6` (house style is uniform) and the `[[nodiscard]]` rule: a marker on a pure query teaches the reader to
silence it, and one of four siblings marked differently is a coin flip for the next author.

**Fix.** Renamed the six members (`caches_`, `scratch_`, `recorded_`, `owner_` twice, `queue_submit_`) across the
headers and their `.cpp` files (the same-named non-member uses in `DeviceWindows.cpp`'s comments were left alone);
removed the four `[[nodiscard]]` markers while keeping the ones that guard handles, leases, locks, failures and
take-once results (`open`, `takeSubmitRefusal`, `allocate`, `lock`, `reserveSlice`, `ensure*`, `claim`, `retire`, …).

### 3.6 F6 (P3, semantics) — signatures and documents that no longer described what they did *(fixed)*

**Evidence.**

- `FrameDriver::recordFrame(const FrameDescription&, Run&)` and `FrameDriver::presentFrame(Run&, bool)` declared
  parameters their definitions never read (the definitions spelled `const FrameDescription&` and `Run&` unnamed; the
  header's `@param frame` / `@param run` promised a fact the body never used — `Run`'s constructor is what sizes the
  head from `frame.passes.size()`).
- `FrameScratch::uniformSize()`'s header doc said "Size of one draw's slice", but a slice is `sliceSize()` =
  `alignedUp(uniformSize(), alignment)`: at the 256-byte alignment the four uniform blocks span 1232 bytes while a
  slice occupies 1280 — the accessor returned the former and named the latter.
- `Device.hpp`'s `frameHeadStorageGrows()` brief carried a stray `*` at the end of the `@brief` line, and
  `contentCacheCounters()`'s doc still said "these three numbers" when the value carries five.

**Why.** `G4` / `G11`: a signature or a document that names a value it does not return makes the reader verify
everything around it.

**Fix.** Removed the two dead parameters from the header, the definitions and the two call sites in `executeFrame`;
corrected the `uniformSize()` doc to "bytes the four uniform blocks span; a slice is this rounded up to the uniform
offset alignment (see reserveSlice)"; fixed the malformed brief line and "three numbers" → "numbers" in `Device.hpp`.

## 4. Checked and kept

- **`ContentDraw::RecordedState`'s shadow** states what the command buffer already holds; no redundant state command
  was found.
- **`FrameScratch`'s set cache (`std::map<SetKey, SetEntry>`)** remains the simplest structure for a small, stable key
  set; `SetKey` still names everything the cached value depends on (samplers included).
- **`DeviceCore`'s public state block** (no trailing underscore) is the review-46 house style for state values; only
  its `private:` `queue_submit_` was in scope of F5.
- **`FrameDriver::ScratchNumbers` / `ContentCacheCounters` / `RecordingNumbers`** remain separate scopes; review 49
  established the value homes.
- **`ContentDraw::record`'s per-command `slots` array and `FrameScratch::cachedSet` lookup** — the map lookup is over
  the cached key set (a handful of entries) and builds nothing on a hit; left as is.

## 5. Verified

- `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 error, 0 warning from the plugin).
- `test_vk`: **319 cases / 49 suites** (317 passed, 2 skips — the two environment skips of `ResidencyTest` /
  `ResidencyClaimsTest` unchanged; the new `VkFrameHeadTest.AFrameHeadKeepsItsPacketAndPlanStorageAcrossFrames` is the
  one new case).
- 18 static gates green: `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`,
  `check_include_hygiene`, `check_comment_blocks`, `check_api_style`, `check_export_annotations`,
  `check_diagnostic_formats`, `check_vk_exposure`, `check_vk_bindings`, `check_vk_buffer_creation`,
  `check_vk_dynamic_states`, `check_vk_layout_literals`, `check_vk_limits`, `check_backend_abi`,
  `check_header_symbols`, `check_public_docs`.
- Standalone `FrameHead` probe: steady-frame heap allocations **2 → 0**; `vertex_streams` capacity survives `clear()`.

## 6. References

- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{FrameHead,ContentDraw,FrameDriver,DeviceCore,DeviceWindows,FrameGate,ContentCaches,ContentGeometry,Device,FrameScratch}.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/{ContentDraw,FrameDriver,ContentGeometry,ContentCaches,DeviceReport,DeviceCore,DeviceWindows,FrameScratch}.cpp`.
- Tests: `tests/test_vk/RingTest.cpp` (`VkFrameHeadTest.AFrameHeadKeepsItsPacketAndPlanStorageAcrossFrames`),
  `tests/test_vk/ResidenceWireTest.cpp`.
- Design: `.ai/design/vk-backend.md` (§2.4, §4.3), `.ai/design/graphics-sessions.md` (§3.1.3, §4.3).
- Prior pass: `graphics-2026-12-22-review-49-structure-concepts-and-boundaries.md`.
