# Bug: a viewport-less collection with auto-scaled content is cached as viewport-insensitive, and a later view with a viewport reuses it

- **Status**: Fixed (2026-12-03, review 41 `V8` / batch `R41-2`). `selectRows` answers `Selection::viewport_used` from
  each placement's DECLARATION (`ViewPlacement::declaredDependence() == ViewAndViewport`, true whenever auto-scale is on),
  not from what one view resolved - so a viewport-less collection is stored `viewport_sensitive = true` and a later view
  with the same camera and a viewport cannot reuse it. The declaration gains its first caller; no key, type or ABI
  changed. Witness: `SelectTest.AViewportlessCollectionIsNotReusedForAViewportView` (an auto-scaled billboard: the
  viewport-less collect then the same camera with 640x480 is a MISS and the height differs; a rotation-only billboard
  still shares one list across two rectangles - a HIT).
- **Found**: 2026-12-02
- **Module**: `src/viz/graphics`
- **Files**: `src/viz/graphics/src/AutoTransform.cpp` (`dependence`), `src/viz/graphics/src/DrawListBake.hpp`
  (`Selection::viewport_used`), `src/viz/graphics/src/ScenePublisher.cpp` (the memo store),
  `src/viz/graphics/src/DrawListMemo.cpp` (the key), `sdk/vine/graphics/ViewPlacement.hpp`
  (`declaredDependence`)

## Symptom and impact

`AutoTransform` with `setAutoScale(true)` scales a billboard by the device-pixel viewport. Its
`dependence(view)` asks `view.hasViewport()` and, when the view has none, answers `View` (or `None` for a
scale-only transform) instead of `ViewAndViewport`. `DrawListBake` then leaves
`Selection::viewport_used` false, and `ScenePublisher` / `SnapshotSource` store the list with
`viewport_sensitive = false`. The memo's key therefore omits the rectangle.

A collection made for a viewport-less view - a shadow pass, an off-screen bake, or any `View` a host
constructed without a viewport - is cached under a key that a later main view with the same camera hits.
The main view gets the billboards at their authored scale: a marker stops growing with the screen and a
HUD-icon node renders at the wrong size, with no diagnostic and no repaint that corrects it.

## Root cause

The memo key is built from what the collection HAPPENED to resolve for one view, not from what the
placement SAYS it reads. `ViewPlacement::declaredDependence()` already states the conservative truth
(`ViewAndViewport` whenever `auto_scale_` is on, the comment says "a view without a viewport resolves like
None, but a bake has no view to ask"), and nothing calls it: the declaration exists, the key ignores it.

## Suggested fix

Derive `viewport_sensitive` from the declaration, not from the resolved dependence: walk the collected
rows (or the scene's published placement flags) and set it when any placement's `declaredDependence()` is
`ViewAndViewport`. That gives the method its first caller and makes a new view-dependent node unable to
omit an item from the key. The alternative - refusing `auto_scale` when the view has no viewport - is
defensible, but it changes what a bake can do; the key change does not.

## Verification plan

- `tests/test_graphics/SelectTest.cpp`: one `AutoTransform` billboard with `auto_scale` and a scene
  camera; collect with a `View` without a viewport, then with the same camera plus a 640x480 viewport;
  assert the second collection is a memo MISS and the billboard's scale differs. With the current key the
  second collection hits and the matrices are equal.
- A second case with `RotateToScreen` only (no scale) pins that the viewport still need not be part of
  that key.

## Design constraints

Touches **G4** (the memo's premise - "the key covers the inputs" - is stated but not implemented),
**G11** (the error is a wrong picture, not a report) and **G12** (the dependence is declared in one place
and the cache key is derived in another without reading it).
