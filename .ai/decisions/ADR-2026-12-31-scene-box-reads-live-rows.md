# ADR-2026-12-31: The scene box reads live rows and the node layer cache is deleted

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-scene.md` 2.6 / F17 / F19 / N11 / 4.1, `../design/graphics-geometry.md` 9.3,
  `ADR-2026-12-31-graphics-live-rows-and-explicit-edit-contracts.md`;
  `src/viz/graphics/src/Scene.cpp`, `SceneRows.hpp`, `Node.hpp`, `Node.cpp`, `Group.cpp`, `LayerEpoch.hpp`.

## Background

Collection, picking and region selection already read the scene publisher's live baked rows
(`SceneRows::liveRows()`), but `Scene::boundingBox(layer_mask)` still ran its own `visibleWorldBox()` recursion over
the node graph. That recursion folded visibility, inherited layers, the layer mask, Geometry bounds and AutoTransform's
conservative box a second time, and it consulted `Node::subtreeLayerUnion()`, a per-node cache kept valid by a
process-wide layer epoch (`LayerEpoch.hpp`) bumped by every layer or structure edit in every scene. Two folds of the same
facts drift; the per-node cache existed only for that recursion.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep `visibleWorldBox()` beside rows | No change | A second visibility/layer/bounds fold over the graph; scene box does not share row refreshes; Node keeps a derived cache and a process-wide clock for one caller (`G1` / `G5`) |
| B. Move `Scene::boundingBox()` to rows, keep `subtreeLayerUnion` as public vocabulary | One fold, no API removal | A cache with zero callers remains in every `Node`, plus its epoch machinery and layout cost (`G8` / `G10`) |
| C. **Move `Scene::boundingBox()` to rows and delete the node layer cache + layer epoch** | One derived table and one fold rule for collection, picking, region selection and scene box; smaller Node layout; layer changes announce through the existing content epoch | Public `Node::subtreeLayerUnion()` / witness and `LayerEpoch.hpp` disappear; backend ABI moves once |

## Decision

Chose **C**.

1. `Scene::boundingBox()` reads `SceneRows::liveRows()` and unions the selected leaves' row boxes in walk order:
   - `row.resolved.layers_union & layer_mask == 0` skips the whole subtree;
   - a row with a per-view placement contributes its conservative `row.resolved.world_box` and its subtree is not
     descended into (a child's static world box does not include the view placement);
   - a container descends (invisible children have no rows); a drawn leaf is selected by `row.resolved.layers`;
   - an exact `Geometry` leaf contributes its row's shared-cache `world_box`; any other leaf contributes its own
     `Node::boundingBox()` (the legacy custom-leaf escape hatch).
   The scene stays hidden/root-based checked before asking for rows: `liveRows()` already answers an empty table for a
   hidden scene, absent root, hidden root or non-root root.
2. `Node::subtreeLayerUnion()`, `Node::layerUnionRecomputeCount()`, the `cached_*layer*` fields, `LayerEpoch.hpp` and
   all `announceLayerChange()` calls are deleted. `Node::setLayers()` / `clearLayers()` and `Group` child edits already
   call `announceContentChange()`, which is what now makes rows re-read the layer fold. No per-node derived layer state
   remains.
3. The row fold (`ResolvedRow::layers`, `layers_union`, `world_box`) is the one owner of derived layer and bounds facts;
   collection, picking, region selection and the scene box all read it.
4. `VN_RENDER_BACKEND_ABI_VERSION` moves to 46u (Node layout and declarations shrink; Geometry's private cache keys
   also move to the shared stream identity values in the same batch).

## Consequences

- `Scene::boundingBox()` shares the row table's change feed, buffer watches and shared geometry bounds cache; a
  `Buffer::edit()` that was not re-announced reaches the box through the same path as picking.
- A hidden subtree, a layer re-declaration, a cleared declaration and a structural child add all update through one
  content epoch and one row refresh; there is no second process-wide layer epoch to bump or recompute.
- Custom world-only leaves still answer through their own `Node::boundingBox()`, and view-dependent placements use
  their conservative row box rather than a last-camera answer.
- `Node` loses its layer-cache witness and 25 bytes of cache fields; callers that only need a node's own declaration
  keep `layers()` / `setLayers()` / `clearLayers()`.

## Evidence

- `SceneTest.BoundingBoxAggregates`, `SceneTest.HiddenSubtreeContributesNothingToTheSceneBox`,
  `SceneTest.TheSceneBoxFollowsTheLayerMask`, `SceneTest.TheSceneBoxFollowsLayerDeclarationAndStructureChanges`,
  `SceneTest.TheSceneBoxIsUnaffectedByNonLayerEditsButTracksVisibility`,
  `PrimitiveInstancingTest.ABufferEditReachesSceneBoundsAndPickingWithoutAnEditCall`,
  `PickerTest.ABufferEditMovesThePickWithoutANodeEdit`, `GraphicsDerivedCacheTest.*`.
- Suites: `test_graphics`, `test_vk`, `test_gui`; ABI gate at 46u.

## Amendment 2026-12-31: row-path regression witnesses

The live-row box path is pinned by four more `SceneTest` cases:
`TheSceneBoxUsesTheConservativeBoxOfAViewDependentPlacement` (a billboard's conservative row box stays independent of the
last collected camera and still prunes by layer mask), `TheSceneBoxUsesAWorldOnlyLeafsOwnBox` (a non-`Geometry` leaf's
world-space answer is used as-is, never re-transformed), `TheSceneBoxReadsLiveRowsInsideAnEditBatch` (the box follows an
edit inside `beginEdit()` while publication and collection keep the batch-start picture) and
`APositionBufferEditMovesTheSceneBoxWithoutAnEditCall` (a `Buffer::edit()` refreshes the box through the watched buffer
revision). They live in `tests/test_graphics/GraphicsTest.cpp`.
