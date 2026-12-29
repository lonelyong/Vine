# Review 69 — the vk backend: refused geometry memory, one vertex-layout recipe, failed full-screen uploads and target release

Dated: 2026-12-29. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md`.

Status (2026-12-29): all four findings are fixed in this batch. No public SDK API, type layout, backend ABI or
core-layer state changed; the modified headers are the backend's `internal/` contracts.

Scope: `src/plugins/gfx_backend_vk/**` and `tests/test_vk/**`, centred on the content refusal tables, the frame-head
resolution path, the vertex-layout recipe and target release outside a park seam.

## 1. Method

1. Traced every content refusal path (`ContentGeometry::ensureGeometry`, `FrameAdmissions`, `ContentPlanner`) across
   two frames and two commands of one head: what is stored, what sentence a later lookup receives, and whether the
   per-head memo covers the failure as well as the success.
2. Compared the planner's `PipelineLookupKey` layout construction with `ContentPrograms::ensureContentPipeline`'s
   persistent `PipelineKey` construction, checking both for one owner of the recipe.
3. Traced `FrameDriver::resolveFrameHead`'s full-screen branch for a refused recipe: which frame-level facts, texture
   uploads and imports still ran after `planFullscreen` returned false, and what `recordFullscreen` did with a null
   pipeline plan.
4. Audited `TargetTable`'s release contract against `open` / `release` / `destroyTarget`, including the no-park form
   used by tables without a submission timeline.
5. Added deterministic witnesses for each finding and ran `test_vk` plus the repository's static gates.

## 2. What holds (kept)

- **Publication is still proof-based**: textures and streams enter the resident table only in `batchCompleted`, and a
  refused fill is never retried by the same revision (`VkContentImagesTest.*`, `VkResidencyTest.*`).
- **One lock at the frame head**: the recording path still reads only `FrameHead` values and takes no cache lock.
- **Content identity is still `ContentRef` / `StreamKey`**: no address-keyed lookup guard came back; geometry refusals
  are keyed by the same `ContentRef` as their rows, and the per-head memo is cleared by `FrameAdmissions::clear`.
- **Vertex layout identity still includes every recipe input**: locations, component widths, binding order and the
  instance columns are all still in the key; the change only gives one builder to both keys.

## 3. Findings fixed

### 3.1 F1 (P1, correctness and per-command cost) — a refused geometry build lost its cause after the first frame *(fixed)*

**Evidence.** `GeometryEntry::failed` was a bool only. `failGeometry` (called by `republish`) set it and discarded the
caller's `why`. On the next frame `ensureGeometry`'s Build branch saw the failed row and returned `nullptr` with an
untouched `why`, so `ContentPlanner::planCommand` substituted its generic fallback. Within one head
`FrameAdmissions::entryOf` returned null for a refused geometry but had no place to remember the refusal, so every
command naming a broken geometry called `residency.admit`, found the failed row and repeated the refusal.

**Why.** `G4` / `G11`: a refusal is an answer of the frame head, and its sentence must not change between two frames
that name the same value for the same reason. The program and texture tables already keep their refusal sentence
(`ProgramEntry::failure`, `ContentImages::Impl::FailedUpload`); the geometry table and its frame memo were the
remaining hole. This is also the cause-retention half of backlog `T101` (the retry half remains trigger-gated).

**Fix.** `GeometryEntry` gained `vn::String failure`; `failGeometry` copies `why` into it (the caller keeps its own
copy). The Build branch on a remembered failed row writes `found->second->failure` into `why`. `FrameAdmissions`'
resolved-geometry memo now stores `GeometryAnswer{entry, failure}`; `failureOf(ref)` returns the stored sentence, and
`noteRefused(ref, why)` stores a refusal. `ensureGeometry` checks both memos at entry and stores every refusal path
(Use repair failure, Build failure, Copy failure), so a later command of the same head returns the same sentence
without a residency-table ask.

**Test.** `VkResidencyTest.AFailedRepublishDoesNotLeaveTheGeometryKeyResident` now also asserts that the next frame's
`remembered_why` equals the first frame's refusal, that a second command in that head receives the same sentence, and
that the residency claim count does not move for the repeat.

### 3.2 F2 (P2, maintainability and dependency boundary) — the vertex-layout recipe was derived twice *(fixed)*

**Evidence.** `ContentPlanner.cpp` had an anonymous `buildGeometryLayout` that walked `GeometryDescription::channels()`
and appended the four instance columns, while `ContentPrograms::Impl::ensureContentPipeline` walked the same channels
and appended the same columns again to fill its persistent `PipelineKey`. The two derivations had to agree for the
memo hit to match the cache key, and `ContentPrograms` included `Geometry.hpp` only to do this second derivation.

**Why.** `G1` / `G2` / `G6`: one recipe value should have one builder. A later change to the layout rule (a new
attribute width source, another instance attribute) applied to only one copy would make the memo key and the
persistent key name different pipelines; and the compiled-pipeline cache does not otherwise need the geometry type.

**Fix.** `fillVertexLayout(geometry, instanced, out)` is declared in `DrawState.hpp` (beside `VertexLayoutKey`) and
defined in `DrawState.cpp`. The planner fills its reusable scratch key with it. `ContentPrograms::ensureContentPipeline`
now takes `const VertexLayoutKey& vertex_layout` and `instanced` (plus the program, identity, variant, compatibility,
topology) and copies that value into its persistent key; it computes the geometry-channel prefix by subtracting the
instance columns when instanced. `ContentPrograms.hpp`/`.cpp` no longer include `Geometry.hpp`/`ShaderAbi.hpp`.

**Test.** `VkContentProgramsTest.TheVertexLayoutRecipeCarriesGeometryChannelsAndInstanceColumns` pins the channel slots,
the four instance columns and the in-place clear; `VkUniformRingTest.AlternatingVertexLayoutsResolveOnePipelineEachPerHead`
and the vertex-input cases keep the pipeline identity/declaration behavior.

### 3.3 F3 (P2, wasted uploads/diagnostics) — a refused full-screen recipe still resolved stand-ins and uploaded imports *(fixed)*

**Evidence.** `FrameDriver::resolveFrameHead` ignored `planFullscreen`'s return value and always called
`resolveFrameTextures` then `resolveImports` for a full-screen packet. With a fragment program that fails to compile,
the recipe has no pipeline, yet the head uploaded both 1x1 stand-ins and every declared imported texture (recorded
copies and pending entries) for a draw that can never record. `ContentDraw::recordFullscreen` also checked
`stand_in_view` before `plan.pipeline`, so the recording pass could re-enter the stand-in refusal path for the same
already-refused packet.

**Why.** `G3` / `G10` / `G11`: the head already knows the packet cannot record; resolving packet-specific uploads for
it is real device work and memory with no picture, and the content path already refuses before its material uploads.
A null pipeline plan is the head's refusal, not a missing stand-in.

**Fix.** The full-screen branch now `continue`s when `planFullscreen` returns false, before
`resolveFrameTextures` / `resolveImports`. `recordFullscreen` checks `plan.pipeline == VK_NULL_HANDLE` immediately
after the path guard and returns before source/stand-in validation.

**Test.** `VkContentDrawTest.AFailedFullscreenRecipeUploadsNoImportsOrStandIns` runs a full-screen packet with an
invalid fragment program and one imported texture; `frameReport().uploads.texture_uploads` and `texture_bytes` are 0,
and the compile-side diagnostic is present.

### 3.4 F4 (P2, resource leak / contract drift) — an unparked target table dropped a released record without destroying it *(fixed)*

**Evidence.** `TargetTable::open` documents `park` as "empty means destroy at release, for a table with no submission
timeline". `TargetTable::release` erased the map entry and, when `park_` was empty, let the `shared_ptr<TargetObjects>`
go out of scope without calling `destroyTarget`. `TargetObjects` is a plain record with no destructor, so every
`VkImage`, view and `MemorySlice` it owned was leaked.

**Why.** `G4` / `G6` / `G10` / `P14`: the release verb promised one outcome and implemented another, and the failure is
silent (used bytes stay reserved, validation reports leaked objects at device teardown). The cache retirement seam
already treats an empty park as immediate destroy; the table's own seam should follow the same rule.

**Fix.** `TargetTable::release` calls `destroyTarget(*device_.table, device_.device, *device_.allocator, *doomed)`
when `park_` is empty and the session handles exist; the header's `release` note states the same rule.

**Test.** `VkContentDrawTest.AnUnparkedTargetTableDestroysAReleasedRecordAtOnce` opens a `TargetTable` with no park
seam and a real device/allocator, builds a target, records `allocator.stats().used_bytes`, releases the target, and
asserts `used_bytes` returns to its pre-build value and `lookup` answers null.

## 4. Checked and left alone

- **`T101` retry half**: a memory-caused geometry refusal still does not retry when the pool's account moves, and the
  refusal sentence does not yet name `releaseContent(Geometry)`. That is the remaining trigger-gated part of `T101`
  (backlog row updated to remove the now-landed cause-retention half).
- **`T103` (partial buffer upload) and `T106` (backwards revision reports)**: remain trigger-gated; this batch does not
  change stream keying or SDK revision semantics.
- **Descriptor-set cache stale handles (T69)**: still a descriptor-indexing design decision; not changed here.
- **MemoryAllocator success-path free-run fields**: still left at their running counters on `Ok` by design (walking
  free runs on success would put a pool walk on every allocation).

## 5. Verified

- `cmake --build build --target test_vk -j8` clean.
- `build/bin/test_vk --gtest_brief=1`: **391 tests / 56 suites, 389 passed, 2 environment skips** in the last run
  (`VkBuiltinProgramTest.ARecycledAddressDoesNotInheritThePreviousInstanceBytes`,
  `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels` - allocator did not hand the withdrawn address
  back).
- Static gates green: `check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`, `check_doc_symbols.py`,
  `check_public_docs.py`, `check_api_style.py`, `check_include_hygiene.py`, `check_export_annotations.py`,
  `check_comment_blocks.py`, `check_header_symbols.py`, `check_backend_abi.py`, all `scripts/check_vk_*.py`, and
  `git diff --check`.

## 6. References

- Code: `ContentGeometry.{hpp,cpp}`, `FrameAdmissions.{hpp,cpp}`, `ContentPlanner.{hpp,cpp}`, `ContentPrograms.{hpp,cpp}`,
  `DrawState.{hpp,cpp}`, `FrameDriver.cpp`, `ContentDraw.cpp`, `TargetTable.{hpp,cpp}`.
- Tests: `StreamSharingTest.cpp`, `ContentProgramsTest.cpp`, `ContentDrawTest.cpp`.
- Design: `.ai/design/vk-backend.md` §2.5, §2.16, §3.1.4, §3.1.5, §4.3, §8 T41-T44.
- Backlog: `.ai/backlog/graphics.md` T101 (cause-retention half landed; retry half remains trigger-gated).
