# Review 62 — graphics rendering at large-model scale: draw-list sorting and face extraction

Dated: 2026-12-28. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/graphics-scene.md`, `.ai/design/brep-operations.md` and the headers each finding cites.

Status (2026-12-28): both findings are fixed in this batch. No public SDK API, type layout, backend ABI or core-layer
state changed.

Scope: the graphics selection path (`src/viz/graphics/src/DrawListBake.cpp`) and B-rep face chunk extraction
(`src/base/brep/src/Tessellation.cpp`). The target workload is a large STEP-style B-rep model with many scene
objects and hundreds of thousands of faces and edges: face/edge draws are already bounded by the chunk budgets, so
the remaining per-frame and open-time costs must stay local and proportional to the work that actually changed.

## 1. Method

1. Traced the moving-camera selection path (`selectSnapshot` -> `selectRows` -> `sortCollected`) for allocations and
   copies proportional to the draw count.
2. Read the large-body extraction path (`tessellateShapeBody` -> `fillFaceChunkRange`) for per-element allocation and
   repeated passes over positions.
3. Considered a steady-publication skip for `refreshBoxes` / `refreshValues` and rejected it: the two live-value facts
   have no owner-level change clock, and giving them one would either add process-wide mutable state to `core` /
   `graphics` or duplicate each row's dependency list in a second index that could drift. The chunked model keeps the
   row count bounded by chunk placements, and the row scans are kept as the one simple source of truth.
4. Added witnesses for the in-place permutation; ran `test_graphics`, `test_brep`, `test_vk` and the module's static
   gates.

## 2. What holds (kept)

- **No global state or core change**: `Buffer.hpp`, `Material`, `MaterialInstance`, `ShaderProgram` and `ScenePublisher`
  keep their existing contracts; every live edit is still picked up by the same publication scan.
- **Every edit still reaches the next publication**: a `Buffer::Edit` scope / `setRevision`, a material or program edit,
  a placement edit and `Scene::invalidateContent()` behave exactly as before.
- **The chunk budgets and the projection contract are unchanged**: face/edge chunk grouping, Morton order, topology
  map spans and edge/face boundary coincidence are untouched; only the extraction scratch and bounds source moved.

## 3. Findings fixed

### 3.1 F1 (P2, performance) — every selection allocated and moved a second command vector *(fixed)*

**Evidence.** `detail::sortCollected` sorted an index array by the per-command `SortKey`, then allocated a second
`std::vector<DrawItem>` with `reserve(commands.size())` and moved every command into it, replacing the input vector.
A moving camera misses the draw-list memo every frame, so a large draw list paid that extra allocation and a full
`DrawItem` move pass on every camera move, on top of the selection itself.

**Why.** `G10`: the permutation is already known as `order[destination] = source`; applying it in place needs one held
command and one move per command, not a second full-size vector. `DrawItem` holds six handles and matrices, so the
extra vector was both an allocation and a traffic cost proportional to the draw count.

**Fix.** `sortCollected` walks the permutation cycle by cycle with one `DrawItem held` and moves each command once into
its destination; `order` itself marks visited positions. The total order, the `std::sort` on keys and the caller's
signature are unchanged.

**Test.** `SelectTest.SortCollectedAppliesItsPermutationInPlace` drives fixed points, short cycles and long cycles and
asserts the command order matches a sort of the indices.

### 3.2 F2 (P2, performance / large STEP open) — face chunk extraction allocated per face and rescanned bounds *(fixed)*

**Evidence.** `fillFaceChunkRange` called `extractFace()` once per face; each call constructed a fresh
`FaceTriangulation` with three reserved vectors, and `appendFaceNormals` allocated a fresh `incident` vector of one
`gp_XYZ` per node. For a body with hundreds of thousands of faces that is millions of heap allocations and frees, plus
a second full positions scan to compute each `ElementSpan::bounds` that the planning pass (`sizes`) had already
computed for the same face.

**Why.** `G10` / `G11`: the extraction runs in bounded parallel tasks over a chunk; each task needs one scratch, not
one scratch per element. The planning pass's face bounds already are the exact bounds of the extracted positions.

**Fix.** `FaceExtractionScratch` (the block plus the normal-accumulation vector) is constructed once per extraction task
and reused by `extractFaceInto` (which clears and refills the block's vectors without freeing their capacity).
`appendFaceNormals` takes the scratch vector. `fillFaceChunkRange` copies `face_bounds[face_index]` into the span
instead of rescanning the block. `extractFace()` stays as the owning wrapper for the direct-mesh path.

**Test.** Existing `test_brep` tessellation cases cover chunk spans, bounds, normals and edge/face consistency; the
suite is green.

## 4. Verified

- `test_graphics`: **901 cases / 92 suites**, 901 passed.
- `test_brep`: **46 cases / 4 suites**, 44 passed, 2 backend-build skips.
- `test_vk`: **371 cases / 56 suites**, 369 passed, 2 environment skips.
- Static gates green: `check_api_style`, `check_include_hygiene`, `check_export_annotations`, `check_comment_blocks`,
  `check_header_symbols`, `check_public_docs`, `check_diagnostic_formats`, `check_vk_exposure`, `check_ai_docs --strict`,
  `check_design_docs`, `check_cross_refs`, `check_doc_symbols`.

## 5. References

- Code: `src/viz/graphics/src/DrawListBake.cpp`, `src/base/brep/src/Tessellation.cpp`.
- Tests: `tests/test_graphics/SelectTest.cpp`, `tests/test_brep/TessellationTest.cpp`.
- Design: `.ai/design/graphics-scene.md` F16, `.ai/design/brep-operations.md` §2.12.
- Prior pass: `graphics-2026-12-24-review-61-lifetime-routes-and-callback-boundaries.md`.
