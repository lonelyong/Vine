# Review 49 — the vk backend's structure, concepts and boundaries

Dated: 2026-12-22. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md` and the header each finding cites.

Status (2026-12-22): all seven findings are fixed in this batch. No public API and no ABI changed. No P1/P2 finding.

Scope: `src/plugins/gfx_backend_vk/**` at commit `dba46baa` (47 internal headers, 65 sources / 28k lines), plus the
living pages that name its units (`vk-backend.md`, `graphics-content-lifecycle.md`, `graphics-sessions.md`). This pass
asks whether the module's code structure, concepts and boundaries still correspond to the ones `vk-backend.md` states
after the material, mechanism and T67 stream changes — not whether each file is short.

## 1. Method

1. Measured the internal include graph (47 headers: direct includes, transitive closure, fan-in, cycles) and the
   function spans of the internal `.cpp` files.
2. Compared the ownership table in `vk-backend.md` §2.11 / §2.16 / §4.3 against the headers: what each unit declares,
   includes, and duplicates.
3. Swept for one fact with two definitions: report value types on the `Device` facade vs its units, the upload-batch
   identifier across the content units, the readback guard sequence, the host-verb gate sequence.
4. Swept the module's comments for narrative that describes a tree that is no longer there (milestone plan, the
   retired reference backend).
5. Re-measured: `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 error), `test_vk` **318 cases / 49 suites**
   (316 passed, 2 environment skips — the same as the `dba46baa` baseline), 18 static gates green.

## 2. What holds (measured)

- **The ownership axis of review 46 still holds.** Device-shared state lives in `DeviceCore`, per-frame state in
  `FrameDriver`, the three content units stay independent (none includes another; `ContentCaches` is their only
  includer), the lock proof (`ContentLock::Lock`) still types every table verb, and `Device` is still a facade.
- **The include graph is acyclic** (47 internal headers) and the widest closures are unchanged in kind:
  `DeviceCore.hpp`, `FrameDriver.hpp`, `ContentPlanner.hpp`, `ContentCaches.hpp`, `ContentDraw.hpp`.
- **The merged DAG of the content batch** (T67) was coherent in behaviour: both `ContentImages` and `ContentGeometry`
  publish a batch's copies on `batchCompleted` and park them on `batchAbandoned`, and `ContentCaches::endFrame` is
  their one meeting point. The concept only lacked one name (F4).
- **`vk-backend.md`'s §4.3 unit table names every unit the code has**, except the two value headers this pass adds
  (F3/F4).

## 3. Findings

### 3.1 F1 (P3) — `TargetTable::ensure` repeated the episode-report block ten times *(fixed)*

**Evidence.** `TargetTable.cpp`'s `ensure()` (347 lines) contained ten copies of the same shape:

```cpp
if (episode.shouldReport()) {
    if (report_) {
        report_(targetDiagnostic(target, severity, category, code, sentence, limit));
    }
}
return nullptr;
```

(eight refusals before the build decision, one in the `Repair` / `SizeUnknown` case, one more for the colour-format
loop). Every copy had to remember both gates — the episode and the empty sink — and the sentence expression was
repeated inside each copy.

**Why.** `G1` / `G6`: one rule with ten carriers; `G11`: the episode boundary is the unit's invariant and belongs to
one body a reader can point at.

**Fix.** A file-local `refuseTarget` template in `TargetTable.cpp` owns both gates and calls `targetDiagnostic` with a
lazy sentence builder (a lambda invoked only when the episode is open, so a refused target named every frame builds no
string once its episode has closed — the property the original nested `if` had). Each refusal site is one call, and
no header declaration was needed (the helper lives in the `.cpp`'s anonymous namespace). `ensure()` is **303 lines**
(was 347) and `TargetTable.cpp` **471 code lines** (was 496). `scripts/check_diagnostic_formats.py`'s builder list
gained the new builder name
(`refuseTarget`), the same step review 48's `vk_dynamic_states` gate took for a new site.

### 3.2 F2 (P3) — the two readback verbs duplicated the whole device-wait ritual *(fixed)*

**Evidence.** `readColorImage` (122 lines) and `readDepthImage` (131 lines) in `DeviceReadback.cpp` each spelled, in
the same order: the kind check, the same-thread refusal (`body_gate.heldByThisThread`), the `initialized()` check, the
null-target refusal, the pre-gate `TargetTable::peek` refusal block, the exclusive gate, the counted
`noteDeviceWait()`, the `initialized()` re-check, the authoritative `lookup` + `built()` check, the re-validation of
the format/extent, the `ReadbackStaging` open, the `copyImageToHost` call, the size check and the answer construction.
Only the image chosen, the format table and the decode differed.

**Why.** `G5` / `G6`: a change to the wait protocol (how the stop is counted, when the record is re-read, what a
failure answers) had to be made in two bodies; the two copies had already drifted in the order of their
format checks (colour checked the attachment range before `fresh`, depth checked `depthSource()` and
`hasDepthPicture()` before it).

**Fix.** One file-local `readImage<T>` template holds the ritual, with four per-verb policy callables: `peek_check`
(pre-gate refusals from the `TargetTable::Peek` snapshot), `record_pick` (post-gate refusals and the copy's facts in a
`ReadbackSource`), `decode` (bytes to the answer's value) and `copy` (the existing `copyImageToHost`). Each verb now
states only its own refusal rules and its own decode; `DeviceReadback.cpp` is 348 lines with the rationale in one
place. `readColorImage` is 67 lines and `readDepthImage` 88.

### 3.3 F3 (P3) — three report values were defined twice and copied field by field *(fixed)*

**Evidence.** `Device::RecordingNumbers` duplicated `FrameDriver::RecordingNumbers` field for field;
`Device::RetirementNumbers` duplicated `DeviceCore::RetirementSnapshot`; `Device::PipelineCacheReport` duplicated
`DeviceCore::CacheBooks`. `DeviceReport.cpp` copied every field by hand three times (the `pipelineCacheReport` copy
named all eight fields). A new field in an owner's snapshot would compile and be silently dropped by the copy.

**Why.** `G1` / `G4`: one value, two definitions, and a copy that can lose a field without a compiler error.

**Fix.** `internal/DeviceReports.hpp` defines `ContentCacheCounters`, `RetirementNumbers`, `RecordingNumbers` and
`PipelineCacheReport` once; `Device`, `FrameDriver` and `DeviceCore` name the shared types directly (`CacheBooks` and
`RetirementSnapshot` are gone, and no member alias re-exposes an old nested spelling).
`DeviceReport.cpp` returns the owner's value (or copies the one `cache_books` struct) directly: **160 → 139 lines**
(124 → 103 code lines). `vk-backend.md` P8 now names `PipelineCacheReport cache_books`.

### 3.4 F4 (P3) — one upload-batch id, two spellings *(fixed)*

**Evidence.** After T67 moved content streams to device-local memory, `ContentGeometry` keeps per-driver pending
copies and staging buffers under the same batch id `ContentImages` mints. Its five batch verbs
(`ensureGeometry`, `resolveInstanceStream`, `batchCompleted`, `batchAbandoned`, `hasPendingUploads`) spelled that
parameter `std::uint64_t batch` while `ContentImages`, `ContentPlanner`, `ContentCaches` and `FrameDriver` used
`ContentImages::BatchId` — and every `ContentGeometry` doc line had to add "(see `ContentImages::BatchId`)" to say the
two are the same value. The units must not include each other (review 46), so `ContentGeometry` could not name the type.

**Why.** `G1` / `G4`: one concept with two spellings; the reader learns the identity from a comment instead of the
signature.

**Fix.** New value header `internal/ContentBatch.hpp` declares `ContentBatchId` (the same one-alias shape as
`ContentPark.hpp`'s `ContentParkFn`). `ContentImages::BatchId` stays as an alias of it (existing doc and test
spellings resolve), `ContentGeometry`'s five verbs and its internal functions take `ContentBatchId`, and
`ContentCaches` / `ContentPlanner` / `FrameDriver` name it too. `vk-backend.md` §2.11 / §4.3,
`graphics-content-lifecycle.md` F20/F22 and `graphics-sessions.md` were updated to the shared name.

### 3.5 F5 (P3) — unused includes and quoted include drift *(fixed)*

**Evidence** (measured: each include checked against every identifier of the header it named):

- `DeviceCore.hpp` included `ImageLayout.hpp`, `ResidencyClaims.hpp`, `RenderBackend.hpp` and `Matrix4x4.hpp` without
  using any of them (the first two and `Matrix4x4` are reached through other headers it includes; `RenderBackend` is not
  used at all). `FrameReport.hpp` is kept — `ResidencyLedger` in `noteResidency()` comes from it (a first attempt to
  drop it failed the build, which is the check this finding exists for).
- `Device.hpp` included `FrameGate.hpp`; its only mention was in a comment (`DeviceCore` owns the gate).
- `WindowTarget.hpp` included `TargetPlan.hpp` while what it uses is `RenderPassCompatibility`, which lives in
  `DrawState.hpp`; it now includes `DrawState.hpp` directly (measured closure 6 → 5).
- `BarrierPlan.hpp` and `DynamicRendering.hpp` included their siblings as bare quoted names (`"ImageLayout.hpp"`,
  `"BarrierPlan.hpp"`) while every other internal header uses the full `<vine/backend_vk/internal/...>` spelling, so
  the module's include graph could not be read uniformly.

**Why.** `G4` / `G11`: an include list is the header's declared dependency; an unused one hides a real one and a
non-uniform spelling hides which layer a header is in.

**Fix.** Removed the unused includes (`DeviceCore.hpp` 33 → 30 includes, `Device.hpp` stays 15 because
`DeviceReports.hpp` replaced `FrameGate.hpp`, `WindowTarget.hpp` 11 → 11 with `DrawState.hpp` replacing
`TargetPlan.hpp`), normalised the two quoted includes to full paths.

### 3.6 F6 (P3) — the host-verb gate and its refusal were spelled at twelve call sites *(fixed)*

**Evidence.** Twelve host-verb entries repeated the same five lines: `body_gate.enterExclusive()`, then
`reportHostReentry(u8"<verb>()")` and the verb's refusal return (`Device.cpp` six times, `DeviceReport.cpp` five,
`DeviceCore::close()` once). The comment "A HOST VERB OWNS THE GATE" appeared at nine of them. A new host verb had to
copy the pattern and could omit the re-entry report.

**Why.** `G1` / `G6`: one rule with twelve carriers. The readbacks are the one deliberate exception (they take the
gate and answer `Failed` without a report — a sink calling back is a host protocol violation, not a device fact).

**Fix.** `DeviceCore::enterHostVerb(verb)` takes the exclusive lease and reports the re-entry once with the verb's
name; its doc states the readback exception. Every host verb now calls it and answers its own refusal value. The
readbacks keep their direct `body_gate.enterExclusive()` call.

### 3.7 F7 (P3) — the module still narrated the milestone plan and the retired backend *(fixed)*

**Evidence** (34 lines across 19 files): `Device.hpp`'s class note had a "WHAT IT DOES, MILESTONE BY MILESTONE"
paragraph (M4–M13), `DeviceLifecycle.cpp`'s `probeCapabilities()` claimed "M1 builds off-screen colour targets and
reads them back, and still presents nothing (M5)" (the code publishes capabilities and merges the presentation bit),
`DeviceCore.hpp` called the content path "M2's content path", `ContentDraw.hpp` / `ContentPrograms.cpp` /
`ContentGeometry.cpp` / `FrameDriver.cpp` / `ContentDraw.cpp` / `ContentPlanner.cpp` cited M1/M3/M4/M6/M7/M9, and
`ShaderCompiler.cpp`'s user-facing refusal sentence read "only vertex, fragment and compute stages are compiled (M2
uses the first two)". "The reference backend" (retired at `ADR-2026-11-23`) was cited as a comparison in twelve places
(`Device.hpp`, `DeviceCore.hpp`, `ContentAbi.hpp`, `FrameHead.hpp`, `FrameScratch.hpp/.cpp`, `ContentDraw.cpp`,
`ContentPlanner.cpp`, `DeviceCore.cpp`, `DeviceWindows.cpp`, `Device.cpp`), and `Device.cpp` cited "BC-09".

**Why.** `G4` / `G11`: a header or a diagnostic sentence describes the backend that exists; history belongs to git and
the ADRs. One sentence (the `ShaderCompiler` message) reached a host.

**Fix.** Every sentence was rewritten in current-contract terms: what the code serves now, why the rule exists, and
the fact it guards — no milestone number, no retired-backend comparison. The `ShaderCompiler` diagnostic sentence is
`vk: only vertex, fragment and compute stages are compiled`. `grep -rnE 'M[0-9]\b|reference backend|BC-09'
src/plugins/gfx_backend_vk` now returns nothing (was 34 lines).

## 4. Checked and kept

- **`DeviceCore`'s public state block** (`session`, `caches`, `windows`, `target_table`, locks, …) matches the house
  style for state values review 46 recorded (`DeviceCore`, `FrameHead`, `FrameRecording`); no move.
- **`ContentImages::BatchId`** stays as the alias of `ContentBatchId` — the existing doc and test spellings resolve and
  the unit is still the mint (`openBatch()`), only the concept's name became shared.
- **`FrameDriver::ScratchNumbers` beside `ContentCacheCounters`** are different scopes (one driver's ring/set counts
  vs the device's composed numbers), so they stay two values.
- **`readImage`'s per-verb ordering of refusals** is preserved exactly: the peek half keeps each verb's order
  (colour: built → range → fresh → format → host-visible; depth: built → borrowed → format → unread-multisampled →
  fresh → format → host-visible) and the record half keeps its own (colour: range → fresh → width; depth: borrowed →
  format → picture → fresh → width). Only the shared sequence moved.
- **`TargetTable::ensure`'s validation order and episode re-arms** are unchanged; only the report body moved into
  `refuseTarget`.
- **`ContentBatch.hpp` / `DeviceReports.hpp` are value headers, not units**: they include no Vulkan header and no
  `vine/graphics` type beyond a value, so they stay outside `VK_GRAPHICS_FREE_UNITS` (C10) like `ContentPark.hpp`.

## 5. Verified

- `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 error, 0 warning from the plugin).
- `test_vk`: **318 cases / 49 suites** (316 passed, 2 skips — unchanged from the baseline; both skips are
  environment/allocator conditions in `ResidencyTest` / `ResidencyClaimsTest`).
- 18 static gates green: `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`,
  `check_include_hygiene`, `check_comment_blocks`, `check_api_style`, `check_export_annotations`,
  `check_diagnostic_formats`, `check_vk_exposure`, `check_vk_bindings`, `check_vk_buffer_creation`,
  `check_vk_dynamic_states`, `check_vk_layout_literals`, `check_vk_limits`, `check_backend_abi`,
  `check_header_symbols`, `check_public_docs`.

## 6. References

- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{DeviceReports,ContentBatch}.hpp`,
  `{Device,DeviceCore,FrameDriver,TargetTable,ContentGeometry,ContentImages,ContentCaches,ContentPlanner,WindowTarget,BarrierPlan,DynamicRendering}.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/{TargetTable,DeviceReadback,DeviceReport,Device,DeviceCore,DeviceLifecycle,ContentGeometry,ContentImages,ContentCaches,ContentPlanner}.cpp`,
  `src/plugins/gfx_backend_vk/CMakeLists.txt`.
- Gates: `scripts/check_diagnostic_formats.py` (`refuseTarget` added to `CODE_BUILDER_NAMES`),
  `scripts/check_doc_symbols.py`, `scripts/check_comment_blocks.py`.
- Design: `.ai/design/vk-backend.md` §2.11 / §4.3 / P8, `.ai/design/graphics-content-lifecycle.md` F20/F22,
  `.ai/design/graphics-sessions.md` §2.3.
- Prior pass: `graphics-2026-12-21-review-48-publication-window-and-dynamic-state-parity.md`.
