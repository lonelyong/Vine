# Review 63 — B-rep display and pick path: scenes, bounds and extraction

Dated: 2026-12-28. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/brep-display.md`, `.ai/design/brep-operations.md`, `.ai/design/brepstudio.md` and
`.ai/design/graphics-scene.md`.

Status (2026-12-28): all findings are fixed in this batch. No public SDK API, type layout, backend ABI or core-layer
state changed; the removed `BrepScene::modelNodes()` and `BrepHighlightContext::model_nodes` were plugin-private
headers.

Scope: the B-rep triangle/line ECS view path (`BrepRenderView`, `BrepScene`, `BrepDisplayMap`, `BrepHighlight`),
edge extraction in `src/base/brep/src/Tessellation.cpp`, and the generic triangle picker in
`src/viz/graphics/src/RayIntersection.cpp`.

## 1. Method

1. Traced a click through every selection domain (Occurrence, Body, Face, Edge) across all three display modes
   (`Edge`, `Face`, `EdgeAndFace`) and both scene roots (opaque face scene, forward-only edge scene).
2. Traced highlight planning/application for occurrence, body and element selections, including shared part and
   assembly occurrences.
3. Read the large-model open path (`tessellateShapeBody` face and edge branches) for per-element allocations and
   repeated vertex passes.
4. Read the triangle and line picker walks for work done before bounds rejection and for repeated scans of immutable
   geometry data.
5. Added witnesses for each fixed behaviour and ran the affected suites plus the static gates.

## 2. What holds (kept)

- **One display map, one address path**: occurrence/body/element selection still resolves through
  `BrepDisplayMap` and source `ElementAddress`; no selection state entered `models`, `graphics` or the document.
- **Generic picker stays product-free**: the triangle bounds precheck uses only `Geometry::localBounds()` (already
  cached by the graphics layer); no B-rep vocabulary entered `graphics`.
- **No per-element draws or overlays**: highlight still switches material for complete placements and creates at most
  one overlay per partially selected placement; complete-body selection keeps its count shortcut.
- **Chunking, Morton order and span identity unchanged**: edge extraction changed storage only; face/edge ordinals,
  spans, bounds and face-mesh boundary coincidence are identical.

## 3. Findings fixed

### 3.1 F1 (P1, correctness) — occurrence and body picking could not see the edge scene *(fixed)*

**Evidence.** `BrepRenderView::handlePick` queried only `context.picker()` (the main scene, whose root is the face
root in split mode) for `Occurrence` and `Body`. In `Edge` display mode the face root is hidden, so the triangle
query returned no hit and clicking an edge selected nothing; an edge silhouette outside the faces likewise missed.

**Why.** `G1`, `G4`: the display mode already gates face and edge scene roots, and element edge picking already used
the edge scene; occurrence/body picking read one hard-coded scene instead of the same visible placement set.

**Fix.** `pickVisiblePlacement()` queries the face scene and the edge scene (`edgePickScene()`, the split edge scene or
the main scene for an edge-only projection), resolves both through `BrepDisplayMap`, and keeps the nearer placement
(a face wins ties). The edge line query and its 6 px tolerance moved into `pickEdgeLine()`, shared by element edge
picking and placement picking. `bodyHasVisiblePlacement()` now asks the display map for the body's own placements
instead of scanning every placement in the scene.

**Test.** `BrepStudioTest.OccurrenceAndBodyPickingUseTheVisibleEdgeSceneInEdgeMode` clicks an edge pixel in `Edge`
mode and receives both the occurrence and the placed body.

### 3.2 F2 (P2, performance) — triangle picking prepared lazy BVHs before bounds rejection, and rescanned positions *(fixed)*

**Evidence.** `forEachTriangleHit` called `Geometry::prepareBvh()` for every draw with at least 512 triangles as
soon as the scene walk reached it, before any world-space bounds test. On the first pick in a large B-rep scene every
chunk placement's tree was built even when the ray missed its bounds. In addition, `traverseMesh` recomputed
`boundsOfPositions(stream.positions())` on every linear-walk pick, although `Geometry::localBounds()` already caches
the same box.

**Why.** `G10`: the tree is a lazily cached derivation, and a pick should pay only for draws whose cached box the
ray can reach; the data box is already cached and should not be O(vertices) per pick.

**Fix.** `forEachTriangleHit` computes the placement's local bounds once from `Geometry::localBounds()`, tests the
transformed bounds against the ray before preparing any tree (per instance placement when the primitive carries an
instance stream), and the linear walk reuses that cached box. The tree is still built on the first ray that reaches a
large draw.

**Test.** `PickerTest.APickBoundsRejectsALargeDrawBeforeBuildingItsTree` puts a 578-triangle grid beside a small
quad; a pick at the quad leaves the grid's `hasBvh(0)` false and test count zero, and the first pick at the grid
prepares its tree.

### 3.3 F3 (P2, correctness/consistency) — selecting an assembly occurrence highlighted nothing *(fixed)*

**Evidence.** `BrepHighlight::collectOwnLeaves` skipped child nodes in `BrepScene::modelNodes()`, so a selected
assembly occurrence (which owns no leaf geometry directly; its parts are child model nodes) highlighted no leaves,
while `frameOccurrences` and `export_mesh` treat the selected occurrence as its subtree. Selecting a subassembly row
in the structure panel showed a selected row and no picture change.

**Why.** `G1`, `G11`: one selection meaning should cover the same subtree across highlight, framing and export.

**Fix.** `collectSubtreeLeaves` walks the selected scene node subtree and collects every non-overlay leaf; the
model-node stop set and its `BrepScene` index were removed. Shared leaves are still recorded once through
`highlighted_leaves_`.

**Test.** `BrepStudioTest.AssemblyOccurrenceHighlightCoversDescendantPlacements` selects the root assembly
occurrence in a two-part scene and requires both descendant face placements to be highlighted.

### 3.4 F4 (P2, performance/open) — edge extraction allocated one vector per edge *(fixed)*

**Evidence.** `extractEdgePolylines` returned `std::vector<EdgePolyline>` where every edge owned a
`std::vector<Vec3f>`; a STEP assembly with hundreds of thousands of edges paid one heap allocation per edge and then
copied the points again into chunk buffers.

**Why.** `G10`: edge polylines are transient per-chunk input; one flat point pool per extraction task and a per-edge
range records the same data without per-element allocation.

**Fix.** `extractEdgePolylines` appends each edge's points into a task-local `std::vector<Vec3f>` pool and records
an `EdgeRange { first, count, bounds }`; chunk packing copies each range once into its line chunk. A failed face-mesh
or curve extraction truncates the pool to the edge's entry offset.

**Test.** Existing edge tessellation cases (`Tessellation.anEdgeRequestProducesLineChunksAndEdgeSpans`,
`Tessellation.anEdgeOnlyRequestProducesLineGeometryAndKeepsAllElementRecords`,
`Tessellation.edgesCoincideWithTessellatedFaceBoundaries`, `Tessellation.aBoxProjectsIntoBoundedFaceChunksAndATopologyMap`)
remain green.

## 4. Verified

- `test_graphics`: **902 cases / 92 suites**, 902 passed.
- `test_brep`: **46 cases / 4 suites**, 44 passed, 2 backend-build skips.
- `test_brepstudio`: **22 cases / 1 suite**, 22 passed.
- `test_gui`: **733 cases / 57 suites**, 731 passed, 2 environment skips (after rebuilding the changed plugin targets).
- `test_vk`: **371 cases / 56 suites**, 369 passed, 2 environment skips.
- Static gates green: `check_api_style`, `check_include_hygiene`, `check_export_annotations`, `check_comment_blocks`,
  `check_header_symbols`, `check_public_docs`, `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`,
  `check_doc_symbols`.

## 5. Deferred and recorded

Two costs were observed during this pass and deliberately left unchanged because the code fixes would change a public
contract or the conversion boundary ahead of a measurement:

1. **`SceneBuild` validates a shared mesh once per placement** *(resolved 2026-12-28: it converts the entry once
   and clones the placements' streams; the remaining per-placement derived bounds/pick caches are recorded as
   `.ai/backlog/graphics.md` `T123`)*. `sceneFromModel()` called `geometryFromShape(*entry.mesh)` for every
   placement of an entry, and `TriangleMesh::isValid()` / `LineMesh::isValid()` scan all indices; a shared part
   placed N times paid N scans of the same buffer.
2. **`TessellationCache` copies per-body `TopologyMap` records on cache hits under its mutex, and the projection
   copies them again to rebase entry indices.** Removing the copy requires relative spans (a `TopologyMap` contract
   change) or a shared immutable projection (a cache API change). Recorded as `.ai/backlog/brep.md` item 4, whose
   trigger is the same large-assembly benchmark as item 3.

## 6. References

- Code: `src/apps/brepstudio/plugins/brepstudio/src/BrepRenderView.hpp`, `BrepScene.hpp`, `BrepHighlight.hpp`,
  `src/base/brep/src/Tessellation.cpp`, `src/viz/graphics/src/RayIntersection.cpp`.
- Tests: `tests/test_gui/BrepStudioTest.cpp`, `tests/test_graphics/PickerTest.cpp`.
- Design: `.ai/design/brep-display.md` 2.7–2.8 / R4 / T6–T7, `.ai/design/brep-operations.md` 2.12,
  `.ai/design/brepstudio.md` 3.5 / T14, `.ai/design/graphics-scene.md` F25 / T1.
- Backlog: `.ai/backlog/brep.md` items 3–4, `.ai/backlog/graphics.md` `T123`.
