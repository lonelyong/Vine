# Review 42 — the compiler is the named enforcement point of every closed set, and the build switches it off

Dated: 2026-12-03. Non-authoritative: this page records the review and the batch plan (`R42-1`..`R42-4`);
the normative text is the design page, header or gate each finding cites.

Scope: the public SDK (`src/viz/graphics/sdk`), the shipped backend (`src/plugins/gfx_backend_vk`), the
`.ai/design/` corpus that states their contracts, and the build's own gate/enforcement wiring. The review asked
the five questions of the round (framework/G1-G13, concepts, 3D conventions and the industry, complexity, and
rules that exist only in prose). Not in scope: no sanitizer run, no benchmark, no full `ctest`; the round rests on
reading code at the revision plus the numbers the repository's own commands produce.

Verified at **`522812fd`** (`git log --oneline -1`), working tree clean (`git status --short` empty before the
first read). Rounds 21 / 23 / 24 / 25 / 29 / 33 / 39 / 40 / 41 were read first; nothing those rounds closed is
re-reported, and the round's own first draft contained one false claim that §4.4 withdraws after verification.

## 1. Method

1. Read the reviews newer than 2026-11-25 (21, 23, 24, 25, 29, 33, 39, 40, 41), the `.ai/README.md` index,
   `.ai/backlog/graphics.md`, the newest ADRs (2026-12-02 recipe; 2026-12-01 MeshStudio set) and the latest
   `.ai/memory/graphics.md` batches (R41-2, R41-3, T74).
2. Measured, rather than remembered:
   - `python3 scripts/measure_graphics_claims.py` → **104 SDK headers**, **740 `test_graphics` cases / 86
     suites**, **292 `test_vk` cases / 49 suites**, **53 ctest suites** (the script prints the scope with each
     number).
   - `grep -rho 'VN_GRAPHICS_API' src/viz/graphics/sdk --include='*.hpp' | wc -l` → **199** occurrences.
   - `grep -rn 'detail::' src/viz/graphics/sdk --include='*.hpp' | wc -l` → **45** mentions;
     `grep -rho 'detail::[A-Za-z_][A-Za-z0-9_]*' src/viz/graphics/sdk --include='*.hpp' | sort -u | wc -l`
     → **14** distinct `detail::` types, all pimpl members of public classes.
   - `check_include_hygiene.py`'s seam lists → **8** `SEAM_HEADERS`, **39** `SEAM_SHARED_HEADERS` (parsed from
     the script, not counted by eye); the shipped backend includes **0** headers under `backend_vk/internal`
     from the SDK (`grep -rn 'backend_vk/internal' src/viz/graphics/sdk | wc -l` → 0).
3. Ran every static gate to know its state before judging it: `check_include_hygiene` 0/1253,
   `check_api_style` 0 new, `check_public_docs` 0 new/0 stale, `check_export_annotations` 0,
   `check_diagnostic_formats` 0, `check_geom_layering` 0/83, `check_doc_symbols` OK, `check_header_symbols` 0/480,
   `check_comment_blocks` 0/1253, `check_backend_abi` 0 (revision 7u, 761 declarations / 57 headers),
   `check_ai_docs --strict` 0 (346 notes before this page, 347 after), `check_design_docs` 0/0 (64 docs),
   `check_cross_refs` clean.
4. Then asked, of each rule the corpus states: **where is it enforced, what does the enforcement read, and would
   a test notice if it stopped** — and checked the answer against the build the repository actually ships.

## 2. Findings

### 2.1 What the review verified as sound

Recorded so a later round re-opens these on purpose rather than by accident:

- **Dependency direction and the seam.** The graphics module includes no `vine/backend_vk/` header and the SDK
  names no Vulkan type (`check_include_hygiene`'s two graphics rules, 0 findings, 39 shared SDK headers listed
  explicitly). The backend includes **zero** `internal/` headers from the SDK side, and the SDK includes zero
  from `backend_vk/internal`. `G2` holds at both edges.
- **One mapping table for render state.** `StateMapping.hpp` is the single spelling of compare / blend / cull /
  polygon / topology / sample count / viewport depth for the whole backend; no call site re-derives a row, and
  the reverse-Z and folded-winding rows are argued in the file note and pinned by
  `VkContentDrawTest.TheFragmentStageSeesTheSdksFrontFace` (review 17).
- **`writesTarget()` is one predicate with four readers.** `EngineCompile.cpp:198`, `:248`, `:274`, `:935` and
  `Device.cpp:1658` all ask it; nothing re-spells "does this pass produce its target" (the ADR-2026-11-27 fix).
- **Transient identity includes the depth declaration.** `TransientIdentity.hpp:27` compares
  `colors / depth / depth_promotion`, `TargetPlan.cpp:10` compares `sampled_depth` too, and
  `TargetTable.cpp:205` fills it from `isDepthPromoted()`. The 2026-12-02 fix did not leave a second key.
- **The T74 stream rule is one shape.** `Impl::upload` / `withdrawStream` / `dropUploads` are the only three
  verbs for an uploaded copy, and `hostHoldsLiveCopy` is the only place the revision half of the identity is
  tested (`ContentCaches.cpp`).
- **R41-1's four fixes are present at HEAD**: `resolvesSampleBuffers(multisampled, last_writer)`
  (`DynamicRendering.hpp:162`), `restate` committing before writing the row (`PassChain.cpp:436-455`), the
  transient extent in device pixels (`FrameResources.cpp`), and the shape key above.
- **The sampling path maps every `Sampler` field** (`ContentImages.cpp:903-930`): min/mag filter, mip mode,
  three address modes, border colour, anisotropy (clamped to the device answer), LOD bias and the LOD range.
  The one exception is F2 below.
- **The 8 nouns / 3 verbs page is a table of eight rows**, not eight type names — the grouped
  `Geometry / Material / Program / Texture` row is a stated grouping (`graphics-frame-pipeline.md 2.2`), not a
  miscount.

### 2.2 Findings

| # | One sentence | Severity | Evidence (file:line + the quoted clause) | G# / spec | Class | Batch |
|---|---|---|---|---|---|---|
| F1 | The enforcement point every closed-set rule names is the compiler, and every build in the tree compiles with **no warning flags**, so an unhandled enumerator is silent. | P1 | `cmake/VineCompileOptions.cmake:19-27` is the only compile-option helper for the repo's own targets and it is MSVC-only (the other `target_compile_options` calls are per-target exceptions: assimp's `-Wno-error`, math's `-Rpass`); `build/CMakeCache.txt:215` `CMAKE_CXX_FLAGS:STRING=` (same in `build-rel`; asan/tsan add only their sanitizer); a `compile_commands.json` entry carries `-std=gnu++20 -fPIC -finput-charset=… -fexec-charset=…` and nothing else. Against that: `StateMapping.hpp:41` "the switches name every SDK value, so adding one makes the compiler point at this file"; `graphics-rendering.md 2.12` "the two switches report an omission". | `G9` / `G4`; Vulkan-free, but the SDK's closed enums are the seam | rule the framework owns (the gate is named and not wired) | `R42-1` |
| F2 | Two `VkPhysicalDeviceLimits` fields the backend consumes are never read, under a design point that claims "every field this backend consumes is read in `Device::initialize`". | P1 | `ContentImages.cpp:929` `info.mipLodBias = sampler.lod_bias;` with no clamp; `grep -rn maxSamplerLodBias src` → 0 hits; `ContentImages.cpp:936` grows `samplers` by one entry per distinct value with no cap; `vk-backend.md 2.27` "every `VkPhysicalDeviceLimits` field this backend consumes is read in `Device::initialize` … `properties.limits.` appears in that function and nowhere else". | `G10` / `G1`; VUID-VkSamplerCreateInfo-mipLodBias-01069, VUID-VkSamplerCreateInfo-maxLod-01973 (unguarded sibling), and the sampler-count note "exceeding this limit will result in undefined behavior" | rule the framework owns (review 40's rule, one field short) | `R42-2` |
| F3 | A destructor calls a verb that can refuse it: `~RenderEngine` → `shutdown()`, which returns without tearing anything down when called from the engine's own frame, and the destructor then destroys a pump whose runner cannot join itself. | P1 | `RenderEngine.cpp:58-60` `~RenderEngine() { shutdown(); … }`; `RenderEngine.cpp:247-267` the refusal (`engine.shutdown.refused_from_frame`, "nothing was torn down, shut the engine down after the frame returns"); the body continues at `:68` / `:73` / `:80` (lease cleared, frame driver released, route removed); `RenderEngine.cpp:433` the job captures raw `this`; `FrameRunner.cpp:134-137` "Destroying the runner here would leave a joinable thread for its own destructor, which is a terminate; that is a defect of the caller". | `G4` / `G10`; the contract the copilot-instructions state for callback capture ("a callback may capture the registrant itself") | rule the framework owns (teardown is an interval entry, and a destructor cannot retry) | `R42-3` |
| F4 | A `noexcept` teardown verb allocates: `deferTakeBack` pushes into a `std::vector`, so a take-back asked by a destructor under memory pressure calls `std::terminate`. | P2 | `SessionShape.hpp:203` `void deferTakeBack(const void* owner) noexcept;`; `SessionShape.cpp:308-309` `lock_guard` then `deferred_take_backs_.push_back(…)`; `SessionShape.hpp:353` the member is `std::vector<DeferredTakeBack>`; reached from `RenderEngine.hpp:1257` `removePassesOwnedBy(...) noexcept`, which is reached from `~PassChain` and `~SceneView`. | `G10`; the repo's own "`noexcept` when correctness allows" | defect of one implementation (the exception specification is false) | `R42-3` |
| F5 | Two closed lists cannot report their own omission: `kColorFormats` is a literal 9-element array beside a 9-value enum, and the full-screen set writes `kTextureSlots` descriptors into a layout sized by a different constant. | P2 | `TargetObjects.hpp:472` `std::array<…ColorFormat, 9> kColorFormats{…}` (no `static_assert` against the enum, and `TargetObjects.cpp:162` is the only consumer of the list); `ContentAbi.hpp:66` `kTextureSlots = kTextureSlotCount` versus `:94` `kFullscreenSamplerBindings = 5U`; `FrameScratch.cpp:337` `writes[0].descriptorCount = detail::kTextureSlots` against a layout built from `kFullscreenSamplerBindings` (`ContentCaches.cpp:2029-2033`); `ContentCaches.cpp:1979-2001` hard-codes array indices 6/7/8 beside a loop over `kTextureSlots`. | `G1` / `G6` / `G9`; `graphics-rendering.md 2.12`'s own "the two switches report an omission" | gap with a trigger (a tenth colour format; a sixth material slot) | `R42-1` |
| F6 | `Camera::setPerspective` states `zNear > 0` and validates nothing, while `0`, `180` and `zNear == zFar` all produce an infinite/NaN projection and a black frame with no report. | P2 | `Camera.hpp:100` "`zNear` Near clipping plane distance (> 0)"; `Camera.cpp:42-48` assigns all three fields unchanged; `Transform3.hpp:283` `f = 1 / tan(fovy / 2)`; `:292-294` divides by `(z_near - z_far)`. | `G4`; the `Texture` precedent (`std::invalid_argument` on invalid input) | gap with a trigger (a host that lets a user type a field of view) | `R42-4` |
| F7 | The `.ai` index's own counts are stale: it says 62 design pages and 130 ADRs where the tree holds 64 and 131, and only membership — not the count — is machine-checked. | P2 | `.ai/README.md:24` `## design/ — the living design (62)`; `:100` `## decisions/ — decision records (ADRs) (130)`; `ls .ai/design/*.md | wc -l` → 64; `ls .ai/decisions/*.md | wc -l` → 131; `check_design_docs.py` itself reports "64 design doc(s)". | `G11` (a report that is wrong) | documentation drift (no gate owns the number) | `R42-4` |
| F8 | `DepthFormat::D32` says "32-bit unsigned depth" but silently becomes a 32-bit float depth on the only backend, and no SDK or design sentence states the substitution. | P2 | `RenderTarget.hpp:78` `D32, // 32-bit unsigned depth.`; `TargetObjects.cpp:178` `case DepthFormat::D32: return VK_FORMAT_D32_SFLOAT; // Vulkan has no unsigned-integer depth format`; `graphics-rendering.md` F2 lists `D32` with no caveat; `Readback.cpp:31` treats it as a readable 4-byte depth. | `G4` (a public value means what it says) | stated choice that is not written down (the reasoning exists only in a code comment) | `R42-4` |
| F9 | A trigger-gated gap lives only in a design page's "Known gaps": no importer reports a source's stated up axis, and MeshStudio is the product that would meet the trigger — but no backlog row owns it. | P2 | `graphics-navigation.md 9.2` "No importer reports a source's stated up axis … Trigger: the first such asset in a Z-up scene"; `meshstudio.md` line 32 says `MeshLoader` reads glTF/GLB; `ModelRenderView.hpp:690` calls `sceneFromModel(*source)` and applies no rotation; `grep -rn 'up axis' .ai/backlog` → no row. | `G11` / the backlog rule ("trigger-gated items live in the backlog") | documentation placement (a gap with no owner) | `R42-4` |
| F10 | Nine of the gate scripts the corpus and the design pages rely on are not registered with `ctest`, so a green `ctest` says nothing about the seam, the layering, the export boundary or the docs. | P1 | `ctest -N` in `build/` lists 53 tests; the `check_*` entries are `check_translations`, `check_product_ids`, `check_header_symbols`, `check_comment_blocks` only (`tests/CMakeLists.txt:75-112`); `check_include_hygiene`, `check_geom_layering`, `check_api_style`, `check_public_docs`, `check_export_annotations`, `check_diagnostic_formats`, `check_doc_symbols`, `check_ai_docs`, `check_design_docs`, `check_cross_refs` appear in no `add_test` (`grep -rn 'check_include_hygiene\|check_geom_layering' --include='CMakeLists.txt' .` → comments only); there is no CI directory (`.github/` holds `copilot-instructions.md`, `instructions/`, `skills/`), while `check_include_hygiene.py`'s own docstring says its exit status is 1 "so it can gate a build" and `check_geom_layering.py` says "This gate is that refusal". | `G2` / `G6` / `G11`; the repo's own "a disabled gate is worse than no gate" | rule the framework owns (the gates exist and nothing runs them) | `R42-1` |

F1 and F5 are one class (a closed set whose omission is not observable); F10 is the same class one layer up
(the enforcement exists as a script and nothing runs it); F2 is one field short of a rule review 40 declared
closed; F3 and F4 are the teardown path; F6–F9 are P2 statements.

## 3. Deep dives

### 3.1 F1 — the compiler is the named gate, and it is off

Multiple rules are stated as compiler-enforced:

- `StateMapping.hpp:41`: "the switches name every SDK value, so adding one makes the compiler point at this file";
- `graphics-rendering.md 2.12`: "A value added to the enum is added to the backend's 'every value' list
  (`kColorFormats`) and to `colorBytesPerTexel`; the two switches report an omission";
- `ContentRefusal.cpp:14`, `MemoryAllocator.cpp:113-115`, `ResidencyClaims.cpp:141-144` all carry a default-less
  switch with the same reasoning ("kept so the switch is exhaustive without a `default`");
- review 25 §4 records "`ContentRefusalCause` as an enum with a `default`-less switch: a new cause cannot miss
  its code".

A default-less switch only reports through `-Wswitch`, which Clang/GCC enable under `-Wall` and MSVC enables at
`/W4` (C4061/C4062). The tree enables none of them:

- `cmake/VineCompileOptions.cmake` is 27 lines and its only compile-option helper for the repo's own targets
  (`vn_msvc_compile_options`, its `target_compile_options` at line 26) is the MSVC
  `/utf-8 /EHsc /Zc:preprocessor /Zc:__cplusplus` set; the tree's other calls are per-target exceptions
  (`-Wno-error` on assimp, `-Rpass` on math);
- `CMakeLists.txt:69-71` adds `/MP` on MSVC and `-finput-charset/-fexec-charset` otherwise;
- `build/CMakeCache.txt:215` `CMAKE_CXX_FLAGS:STRING=` (empty); the asan/tsan trees add only
  `-fsanitize=…`; a `compile_commands.json` entry carries `-std=gnu++20 -fPIC -finput-charset=UTF-8
  -fexec-charset=UTF-8`.

So the claim "0 errors / 0 warnings" in several reviews is vacuous, and every rule that leans on the compiler
has no enforcement point today: `Topology`, `ColorFormat`, `DepthFormat`, `BlendFactor`, `CompareOp`,
`AddressMode`, `BorderColor`, `ShaderStageType`, `ImageInput::Kind`, `ContentRefusalCause`,
`MemoryRefusal`, `ResidencyClaims::State`, `ReadbackStatus`. This is the defect class the repository says it
cares about most — a new member compiles silently — and it is a single, cheap fix.

**Class**: a rule the framework owns. The policy belongs in one helper (`vn_compile_options(target)`, the sibling
`vn_msvc_compile_options` already exists), not at call sites.

**Verify**: `grep -rn 'Wall\|Wextra\|Werror\|Wswitch' cmake CMakeLists.txt` → no hits (today). Mutation: add an
enumerator to `vn::graphics::Topology` and rebuild → no diagnostic today; after `R42-1` the build fails with
"enumeration value not handled in switch".

**What collapses first if the objection holds**: if any configured tree (including the packaging CI) sets
`-Wall`/`/W4`, the "silent" half falls; the `kColorFormats` half of F5 survives regardless, because a literal
array has no compiler relationship to the enum at any warning level.

F10 is the same shape one layer up: the scripts exist and are named as gates, but only five of them are
`add_test` entries. `ctest` therefore cannot answer "is the seam intact" or "does the geometry module still hold
its layering", and each of those answers depends on an author remembering to run a script — the state the
repository already rejected for `check_header_symbols` and `check_comment_blocks` (both registered in the same
file, `tests/CMakeLists.txt:86-101`). Registering the remaining scripts is a few lines per gate and needs no
code change; the alternative that a later round would have to defend is why a rule is worth writing down and not
worth running.

**Class**: a rule the framework owns (the enforcement artefact is correct, its trigger is missing).

**Verify**: `ctest -N` (53 tests, the `check_*` names above) and
`grep -rn 'check_geom_layering\|check_include_hygiene' --include='CMakeLists.txt' .` (comments only). Mutation:
break one seam include and run `ctest` → green today; after `R42-1` → red.

### 3.2 F2 — two device limits are consumed without being read

`vk-backend.md 2.27` is a census: "every `VkPhysicalDeviceLimits` field this backend consumes is read in
`Device::initialize` … `properties.limits.` appears in that function and nowhere else". Review 40 used it to fix
a texture's extent. The census is still incomplete:

- **`maxSamplerLodBias`**. `ContentImages.cpp:929` copies `Sampler::lod_bias` into
  `VkSamplerCreateInfo::mipLodBias` unchanged. The SDK documents the field as "bias added to the computed level
  of detail" with no ceiling (`Sampler.hpp:75`), and `Sampler.hpp:25` says only that "the backend clamps
  `anisotropy` to what the device reports". Vulkan requires `|mipLodBias| <= maxSamplerLodBias`
  (VUID-VkSamplerCreateInfo-mipLodBias-01069, floor 2.0), so a legal host value such as a streaming-bias ramp of
  3.0 is a spec-invalid call on a floor device, and the failure reads as "a material's sampler could not be
  created". `grep -rn maxSamplerLodBias src` → 0.
- **`maxSamplerAllocationCount`**. `samplerFor` appends one sampler per distinct `Sampler` VALUE and never ends
  an entry (`ContentImages.cpp:936`, the table recorded as `Z26`). The spec's own note on this limit says
  "Exceeding this limit will result in undefined behavior". Z26 recorded the growth as a cost; the limit turns it
  into a correctness bound.
- The sibling rule `minLod <= maxLod` (VUID-VkSamplerCreateInfo-maxLod-01973) is also unguarded, so
  `Sampler{min_lod = 2, max_lod = 1}` reaches the driver.

The anisotropy row ten lines above is the positive control: it is clamped with the rule stated
(`ContentImages.cpp:919-924`), which is why this is a defect of coverage, not of intention.

**Class**: a rule the framework owns — and the fix is to make the census enforceable, not to add two more
sentences. A gate in the shape of `check_vk_exposure.py` (a list of consumed `properties.limits.*` fields; the
field name must appear in `Device::initialize`) turns "remember to read it" into a build failure, which is the
same conclusion F1 reaches from the other side.

**Verify**: `grep -rn 'maxSamplerLodBias\|maxSamplerAllocationCount' src` → 0. Test: read
`capabilities().limits` (or the physical device property in the backend test) and build a sampler with
`lod_bias = limit + 1`; today one validation error (`VUID-…-01069`) and a sampler that draws; after the fix a
clamped sampler and no validation error.

**What collapses first**: if `Sampler`'s contract gains a stated ceiling and a host cannot exceed it, the
"spec-invalid call from a legal value" half falls; the "§2.27's census is false" half does not.

### 3.3 F3 — a destructor calls a verb that can refuse

`RenderEngine::shutdown()` is deliberately refusable: from the engine's own frame thread it reports
`engine.shutdown.refused_from_frame` and tears nothing down (`RenderEngine.cpp:247-267`), because a frame is
using what the teardown would release and the thread cannot join itself. `~RenderEngine` calls it
(`RenderEngine.cpp:58-60`) and then continues: the frame driver is released (`:73`), the diagnostics route is
removed (`:80`), the lease is cleared (`:68`), and the members — `resources_`, `pump_` — are destroyed.

The frame job captures raw `this` (`RenderEngine.cpp:433`
`pump_->submit([this, submitted]() { answerEngineHalf(*submitted); })`), so nothing keeps the engine alive
during the frame. A host whose diagnostics sink destroys the engine (the sink runs on the frame thread — the
comment at `:239-241` names that exact sink, the vk backend's lost-device report) therefore reaches
`~FramePump` → `~FrameRunner` → `stop()`, which sees `onRunnerThread()` and returns; `std::thread`'s destructor
then sees a joinable thread and calls `std::terminate`
(`FrameRunner.cpp:134-137` says exactly that: "Destroying the runner here would leave a joinable thread for its
own destructor, which is a terminate; that is a defect of the caller, not a state to paper over").

The problem is not that the framework refuses; it is that **the refusal is invisible to the caller who cannot
retry** and the process dies with a message about a joinable thread rather than about the engine being destroyed
from its own frame. `appfw-eventbus.md` §6.3 states the identical shape for `~EventBus()` and concludes "this
stays a contract violation to avoid rather than one the bus can absorb" — the graphics page and `~RenderEngine`'s
note do not state it.

**Class**: a rule the framework owns (C25's "a teardown is an interval entry") with no destructor spelling. A
destructor cannot be refused, so the only faithful answers are (a) state the constraint in `~RenderEngine`'s
contract and make the failure name itself (detect `onEngineThread()` in the destructor and report a dedicated
sentence before aborting), or (b) make the frame job hold a strong reference so the destructor cannot run there —
but (b) alone only moves the problem, because the last reference would then be released by the runner's own
thread, inside the job, and the runner would still be destroyed from itself.

**Verify**: a death test (`EXPECT_DEATH`) that starts a threaded engine, destroys it from a `FrameUpdate` hook or
a diagnostics sink, and asserts the process message names `engine.shutdown.refused_from_frame` rather than
"joinable". Today the message is the `std::thread` one.

**What collapses first**: if `pump_->submit` captured an owning handle (it does not: `[this, submitted]`), the
destructor could not run inside the frame and F3 becomes a non-issue; that single line is the evidence to read
first.

### 3.4 F4 — the teardown path allocates under `noexcept`

`SessionShape::deferTakeBack` is declared `noexcept` and its body is a `lock_guard` plus
`deferred_take_backs_.push_back(...)` (a `std::vector`). Its callers are the destructor chain —
`~PassChain` and `~SceneView` → `RenderEngine::removePassesOwnedBy` (also `noexcept`, `RenderEngine.hpp:1257`)
→ `deferTakeBack`. On allocation failure the `bad_alloc` crosses a `noexcept` boundary and the program calls
`std::terminate` during a teardown that the design says must never fail.

The repo's own rule is "`noexcept` when correctness allows"; here it does not. The fix is a choice between a
fixed-capacity/member record list and a `catch (const std::bad_alloc&)` that reports once and lets the rows die
with the engine (which `shutdown()` already drains). Either way the declaration must stop promising something the
body cannot keep.

**Class**: a defect of one implementation (a false exception specification), not a platform rule.

**Verify**: `grep -n 'noexcept' src/viz/graphics/src/SessionShape.cpp src/viz/graphics/src/SessionShape.hpp`
beside `grep -n push_back`; the evidence collapses if the storage is a fixed-capacity array with a bounded
insert — it is not (`SessionShape.hpp:353`).

### 3.5 F5 — two closed lists that cannot report

`graphics-rendering.md 2.12` says the format's mapping is complete because "a value added to the enum is added
to the backend's 'every value' list (`kColorFormats`) and to `colorBytesPerTexel`; the two switches report an
omission". There are four consumers, not two:

1. `TargetObjects.cpp:107` `colorFormatOf` — default-less switch (reports with `-Wswitch`, off per F1);
2. `TargetObjects.cpp:124` `colorFormatName` — default-less switch (same);
3. `Readback.cpp:7` `colorBytesPerTexel` — default-less switch (same);
4. `TargetObjects.hpp:472` `kColorFormats` — a literal `std::array<…, 9>` with no relation to the enum.

A tenth value therefore compiles at any warning level and is **never queried** by `buildableColorFormats`, so a
target asking for it is refused as "this device does not back the format" even on a device that does. That is a
wrong refusal produced by a list, not by the device.

The same shape is in the descriptor sets, where review 40 §5 named it and scheduled nothing:
`buildFullscreenSet` writes `kTextureSlots` combined image samplers at binding 0 (`FrameScratch.cpp:337`) into a
layout built with `kFullscreenSamplerBindings` bindings (`ContentCaches.cpp:2029-2033`), and the content layout
hard-codes indices 6/7/8 beside a loop over `kTextureSlots` (`ContentCaches.cpp:1979-2001`). The two constants
are equal today (5) and nothing keeps them equal; a sixth material slot (`kTextureSlotCount` is public SDK
vocabulary) would overwrite the lights binding with a sampler and trip
VUID-VkWriteDescriptorSet-descriptorCount.

**Class**: gaps with a trigger (a tenth colour format; a sixth texture slot), made cheap by F1's static-assert
pattern: one `kColorFormatCount` sentinel + `static_assert(kColorFormats.size() == …)`, and
`static_assert(kTextureSlots == kFullscreenSamplerBindings)`. Both are one line each and make the defect
unexpressible.

**As built (2026-12-03)**: the list carries no copy to forget - `kColorFormats` is derived at compile time from the
enum's contiguous `0..RG32F` range, so a value inserted before the last one is covered without editing the file; a
value appended after it still needs the bound extended, and the `-Wswitch` error at the three mapping switches is the
moment that edit is forced. The descriptor count is guarded by `static_assert(kTextureSlots <= kFullscreenSamplerBindings)`
(a spare binding is legal, a write past the last one is not).

## 4. What is not a defect

### 4.1 The `ColorFormat` / `PixelFormat` split is stated

`RenderTarget::ColorFormat` (an attachment's cross product) and `imaging::PixelFormat` (an upload layout) are two
vocabularies with two mappings (`colorFormatOf`, `formatOf`), and `RenderTarget.hpp:49-51` states why ("NOT A
PIXEL-FORMAT MIRROR AND NOT AN UPLOAD FORMAT"). Not a duplicate concept.

### 4.2 The `ImageInput` fat value is a stated cost

Four owning handles per entry, mirroring `ImageSource`'s tagged shape; `graphics-rendering.md 2.13` states the
`std::variant` alternative and rejects it with the cost named. No batch.

### 4.3 `presentRecord()` and `frameResult()` remain two reads

`FramePump::publishAnswer` stores `present_` then `result_` under one lock, so a host straddling both can see
two publications. Review 41 §4.6 recorded it as a trap with `FrameResult` carrying its own `frame`/`present`; the
code is unchanged and the trap is still stated. No batch.

### 4.4 Withdrawn: "`setBackgroundMap` has no consumer"

The first draft read `grep -rn 'setBackgroundMap' src tests | head -5`, which stopped before the demo, and
concluded the public verb had no caller. It has two: `DemoScene.cpp:1883` and `:1885`, and a graphics case
(`GraphicsTest.cpp:9168-9183`, including the refusal for a chain built without a backdrop). The claim is
withdrawn in full; the lesson is the round's own method rule — a truncated grep is not a census.

### 4.5 The `kTextureSlots` pair is *not* in this section

It is F5, not a non-defect: review 40 §5 examined it and left it "for its own batch" without a backlog row, so
this round gives it one. That is not a re-report of a closed finding; it is a finding with no owner.

## 5. Industry gaps recorded, with triggers

These are decisions, not defects; only the ones with a *new* trigger or a missing owner are marked.

- **Up-axis import (new owner needed).** glTF 2.0 states `+Y` up; the engine is `+Z` up and converts nothing
  (`graphics-navigation.md 2.9`, `D5`/`D6`). The gap is recorded in §9.2 of that page only. MeshStudio reads
  glTF/GLB (`meshio`'s table) and calls `sceneFromModel` with no rotation, so the documented trigger ("the first
  such asset in a Z-up scene") is reachable by a shipped product; no in-tree asset exercises it yet. `R42-4`
  moves the row into `.ai/backlog/graphics.md` or states the product's deliberate behaviour.
- **`DepthFormat::D32` versus the industry.** D3D12, Metal and WebGPU expose only a 32-bit float depth; Vulkan
  has no `D32_UNORM`. The value is a legacy of a CPU-side family, and F8 asks for its substitution to be written
  down.
- **Sampler limits** (F2): `maxSamplerLodBias` and `maxSamplerAllocationCount`; the peers' sampler descriptions
  (wgpu's `SamplerDescriptor` validation, Filament's `SamplerParams`) both carry the clamp/limit.
- **Already recorded, unchanged**: no IBL (`T86`), unitless light intensity vs KHR_lights_punctual (`T87`),
  no stencil/clip plane (`T88`), one 2D shadow map with a 3×3 hard compare and a whole-content fit (`S6`,
  `S10`, `S11`), no tone mapping (ADR), world precision in `float` (recorded in review 41 §5), point-size
  ceiling (`T78`), `VK_SUBOPTIMAL_KHR` with no witness (`T72`), pass-timing witness (`T79`).
- **Not scheduled, no trigger hit**: a compare sampler (hardware depth comparison) is absent by
  `graphics-rendering.md`'s own note; `alphaToCoverage` is `T58`.

## 6. Batch plan

| Batch | Contents | Why this order | Done when |
|---|---|---|---|
| `R42-1` | F1, F5, F10 | F1 is the only fix that closes the *class* the other findings instantiate, and it is a build policy, not a behaviour change; F5's two `static_assert`s are the first things the new warnings would catch anyway; F10 registers the gates that already exist, which is the same "make the named enforcement run" fix at the process layer | one shared helper states the warning policy for every repo target (`-Wswitch -Werror=switch` at minimum; `-Wall -Wextra` as a follow-up if the tree is clean), the `kColorFormats` sentinel and the `kTextureSlots == kFullscreenSamplerBindings` assert are in, the ten unregistered `check_*` scripts are `add_test` entries, and two mutations redden the build/`ctest`: one deletes a `switch` case, one breaks a seam include |
| `R42-2` | F2 | Independent of `R42-1`; a correctness bound on a legal input | `maxSamplerLodBias` read beside `maxSamplerAnisotropy`, `mipLodBias` clamped with the rule stated in `Sampler`'s note, the `minLod <= maxLod` pair validated, and a gate (new `check_vk_limits.py` or a rule in `check_vk_exposure.py`) that fails when a consumed `properties.limits.*` is not read; one `test_vk` case for the clamp and one for the sampler cap. No ABI change unless `Capabilities::Limits` reports the ceiling — if it does, `VN_RENDER_BACKEND_ABI_VERSION` moves with its baseline line |
| `R42-3` | F3, F4 | The teardown path is one theme; F3 needs a decision (state + named failure), F4 is a one-line correctness fix | `~RenderEngine`'s note states the constraint, the reentrant destruction reports its own sentence before aborting (or the frame job holds the engine alive *and* the join is handed to a safe thread), `deferTakeBack` no longer claims `noexcept` over an allocating body, and a death test pins the named message |
| `R42-4` | F6, F7, F8, F9 | Four statement/placement fixes; none depends on code behaviour | `setPerspective` validates and states its range (the `Texture` throw precedent), the README counts are derived or dropped, `D32`'s substitution is written where the value is declared and in `graphics-rendering.md` F2, and the up-axis gap has a backlog row (or `meshstudio.md` states the product's behaviour) |

Migration and rollback, as the round requires:

- `R42-1` moves no ABI and no runtime behaviour; the rollback boundary is the helper (revert one file). If
  `-Wall -Wextra` is enabled in the same batch, expect a large warning sweep — that is why the *enforced* set is
  `-Wswitch -Werror=switch` first.
- `R42-2` is ABI-neutral if the ceiling is clamped internally; if `Capabilities::Limits` gains a field, the
  backend ABI revision moves and `check_backend_abi.py`'s baseline line lands in the same commit. Tests that
  could go red: any case that builds a `Sampler` with a large `lod_bias` (none today), and the sampler-count case
  the cache cap adds.
- `R42-3` changes no ABI; the only red test is the new death test. The rollback is the destructor note and the
  named report.
- `R42-4` is statement-only except F6; a test that asserts the current no-validation behaviour does not exist.

## 7. References

- Code: `src/viz/graphics/sdk/vine/graphics/{Sampler,Camera,RenderTarget,RenderEngine,PassChain,RenderArea}.hpp`;
  `src/viz/graphics/src/{SessionShape,FrameRunner,RenderEngine,Camera,Readback,FullscreenPass}.cpp`;
  `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{ContentAbi,TargetObjects,StateMapping}.hpp`;
  `src/plugins/gfx_backend_vk/src/internal/{ContentImages,ContentCaches,FrameScratch,TargetObjects}.cpp`;
  `cmake/VineCompileOptions.cmake`, `CMakeLists.txt`.
- Gates: `scripts/check_include_hygiene.py` (SEAM lists), `check_vk_exposure.py`, `check_backend_abi.py`,
  `check_ai_docs.py`, `check_design_docs.py`, `check_cross_refs.py`, `check_header_symbols.py`,
  `check_comment_blocks.py`.
- Design: `graphics-threading.md 2.19` / `2.20`, `graphics-rendering.md 2.12`, `vk-backend.md 2.27`,
  `graphics-navigation.md 2.9` / `9.2`, `graphics-frame-pipeline.md 2.2`, `graphics-architecture.md 2.9`.
- Records: `../research/graphics-2026-11-29-review-40.md` (the same rule's earlier application and §5's
  full-screen slot note), `../research/graphics-2026-12-02-review-41.md` (§4.6 the two reads),
  `../backlog/graphics.md` (`T72`, `T78`, `T79`, `S10`, `S11`, `Z26` in the memory record).
- Specification: `VkSamplerCreateInfo` valid usage — VUID-VkSamplerCreateInfo-mipLodBias-01069,
  VUID-VkSamplerCreateInfo-maxLod-01973, and the `maxSamplerAllocationCount` note ("Exceeding this limit will
  result in undefined behavior"), read from the Khronos reference page on 2026-12-03; glTF 2.0's `+Y` up axis.

## 8. What happened afterwards

- **2026-12-03 — `R42-2` landed.** `Capabilities::Limits` gained `max_sampler_lod_bias` (a quality value the backend
  CLAMPS) and `max_sampler_count` (a ceiling it REFUSES past), and `VN_RENDER_BACKEND_ABI_VERSION` moved to `8u` for the
  by-value struct. `ContentImages::samplerFor` is the one mapping point: a non-finite field, an inverted LOD range
  (`min_lod > max_lod`) and a state past the count are refused (`vk.content.sampler_skipped`) and the slot keeps the
  default sampler, while `lod_bias` is clamped to the device's answer. The census half is now executable:
  `scripts/check_vk_limits.py` (ctest `check_vk_limits`) fails when `properties.limits.` appears outside
  `Device::initialize`. The three witnesses are `T27`-`T29` in `vk-backend.md` §8, each mutation-verified. The residual
  cost is recorded in §2.27: samplers are never evicted, so the count is a session-long budget.
- **2026-12-03 — `R42-3` landed.** `F4` first: the take-back chain (`SessionShape::deferTakeBack`,
  `removePassesOwnedBy`, `removeOwnedRows`) records its ask in a list that grows with the host's dead owners, so none of
  them claims `noexcept` any more; two `static_assert`s in `ChainRegistrationTest` pin the declarations (a dropped
  take-back would leave a dead owner's rows and skip the backend release, review 19 `Z22`, so the allocation is the
  stated cost, not a fixed cap).
  `F3` was fixed as the CAUSE and not by aborting on the symptom: the frame interval now HOLDS the engine
  (`intrusive_ptr` in `frame()` / `prepare()`, taken before the build guard, and in the job handed to the frame thread),
  `~RenderEngine` calls the teardown body directly instead of the refusable `shutdown()`, and `FrameRunner`'s handshake
  moved into a block the loop and the handle share so a handle released ON the frame thread detaches instead of
  terminating. Design points 2.21 / C26, `T47`. Three witnesses, each mutation-verified: removing the interval's
  reference segfaults (the UAF this finding described), removing the self-detach gives "terminate called without an
  active exception", and the inline half of the reference is what keeps a frame's own failure answer alive after the
  sink that released the engine returned. `test_graphics` 743/743, `test_vk` 295/295, ASan and TSan runs of the new
  cases clean, 20 gate entries green. The review's death-test requirement is replaced by three positive cases: with the
  declined abort, no message is what a host sees - the frame completes.
- **2026-12-03 — `R42-4` landed for F7 / F8 / F9; F6 waits for a decision.** The index carries no counts any more
  (`.ai/README.md` said 62 design pages and 130 ADRs where the tree holds 64 and 131): all eight numbers of that class
  went, and the page now states why - membership is what the gate checks, and `check_design_docs.py` prints the totals.
  `RenderTarget::DepthFormat` gained the doc block it never had: `D24` is depth+stencil on the shipped backend (so
  `readDepthImage` answers `Unsupported`), and `D32` states its substitution - Vulkan has no unsigned 32-bit depth
  format, so it renders as the float one, which is why `decodeDepth`'s 4-byte path reads float bits - with the same
  sentence at `graphics-rendering.md` F2. The up-axis gap is backlog `T90` and 2.21's boundary gap is `T91`, so each
  design page states the gap and the backlog owns the item. `F6` landed separately, on an explicit go, and covers the
  camera's whole DOMAIN rather than the one setter the finding named: `setPerspective` refuses a field of view outside
  (0, 180) degrees and a plane range that is not `0 < zNear < zFar`; `setOrthographic` refuses a window with no width
  or height and a depth range whose planes meet (a mirrored window and a zero near plane stay legal); `lookAt` refuses
  non-finite vectors, an eye equal to its target (the maths answered a ZERO view matrix) and an up of zero length. All
  three throw `std::invalid_argument` (the `Texture` precedent) and store NOTHING, and each test is the exact boundary of
  the operation that fails rather than a magnitude threshold - a direction is scale-invariant, so `(0, 1e-12, 0)` is
  `(0, 1, 0)`. That evaluation also found a real scale dependence in the maths' "up parallel to the view" test: it reads
  `isZero((up x f).length2(), 1e-8)`, so with the RAW up a short vector was misread as parallel and the picture came out
  rolled; `lookAt` now hands it the NORMALISED up, which makes the test the angle between the two (~0.006 degrees).
  `graphics-navigation.md` C7 / T12 pin it, the three `CameraTest` cases are the witnesses, and each guard (plus that
  one-line normalisation) turns its case red when removed. `ChainPresets`' shadow matrix gained a 1e-3 floor on the
  fitted radius, because a degenerate box otherwise asks for a zero-width window the camera now refuses.

- **2026-12-03 — the last gap closed: every entry that can run host code holds the engine (backlog `T91`, retired).** The
  teardown batches fixed the FRAME interval; the same undefined behaviour remained on the verbs outside it, because host
  code arrives from two places - a report to the host's sink, and a device call whose backend reports through this
  engine's own route. `initialize()` (a device that is not up), `setDevice()` (a driver that reports as it is borrowed),
  `applyPlan` / `bindPassContent` (a refusal), `shutdown`, `setFrameThreading`, `publish`, `removePassesOwnedBy` and
  `setDefaultContentProgram` now take `const intrusive_ptr<RenderEngine> keep(this);` as their first statement, so a sink
  that releases the host's last reference destroys the engine when the verb RETURNS - not underneath the member writes
  that follow the report. The value getters take none (they answer a stored value and run no host code), and `teardown()`
  / `~RenderEngine` take none because the count is already zero there. Witnesses:
  `RenderEngineTest.AnEngineReleasedFromASinkDuringInitializeIsTornDownWhenTheCallReturns` (the ordering) and
  `...DuringSetDeviceIsTornDownWhenTheCallReturns` (the verb that keeps writing after the report), with the ASan run as
  the proof of the absence of UB: guards in place -> PASS, `setDevice`'s guard removed -> heap-use-after-free at the
  `session_` assignment.

