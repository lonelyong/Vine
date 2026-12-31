# Mesh Studio — box selection over the shared selection model

> **Status**: current
> **Last verified**: 2026-12-31
> **Scope**: rectangular (box) selection in MeshStudio's 3D viewport: the generic screen-region query in
> `graphics`, the product-side resolution from geometry hits to the active selection domain, the selection
> application path, the viewport gesture and its HUD feedback, and the product tool actions that switch it. It excludes
> lasso or volumetric selection, hover preselection, grow/shrink, selection occlusion filtering and transforms.
> **Sources**: `Picker.hpp`, `Picker.cpp`, `Camera.hpp`, `CameraSnapshot.hpp`, `Tool.hpp`, `InputRouter.hpp`,
> `ViewInputRegion.hpp`, `SceneView.hpp`, `PassChain.hpp`, `FrameUpdate.hpp`, `RenderControl.hpp`, `Selection.hpp`,
> `MeshRegionTypes.hpp`, `MeshRegionSelection.hpp`, `MeshRegionOverlay.hpp`, `MeshRenderView.hpp`, `MeshSelection.hpp`,
> `MeshSelectionPopulation.hpp`, `MeshScene.hpp`, `MeshHighlight.hpp`, `MeshFraming.hpp`, `MeshVisibility.hpp`,
> `MeshPickTool.hpp`, `MeshSelectionTool.hpp`, `MeshShortcuts.hpp`, `MeshStudioRibbon.cpp`, `MeshAvailabilityRefresh.hpp`,
> `MeshSelectionToolStatusPresenter.hpp`, `MeshSelectionToolStatusPresenter.cpp`, `BoxSelectCommand.hpp`,
> `BoxSelectCommand.cpp`, `ClickSelectCommand.hpp`, `ClickSelectCommand.cpp`.
> **Backlog**: selection grow/shrink remains `../backlog/meshstudio.md` (`M20`); no backlog item remains for this
> feature.

## 1. Overview

### 1.1 Problem and background

MeshStudio selects in two domains, `Node` and `Triangle`, by one of three routes: a click
(`MeshRenderView::handlePick()` through `MeshPickTool`), the Structure panel's row set, or the explicit commands
`select_all`, `invert_selection` and `clear_selection`. The viewport also needs a way to select several elements by
dragging a rectangle, alongside those routes and with the same set-algebra semantics.

The pieces the feature must build on already exist, and each has a stated boundary:

- `appfw::SelectionMode` and `selectionModeFor()` are the shared set algebra and modifier mapping
  (`none = Replace`, `Shift = Add`, `Control = Toggle`, `Control+Shift = Remove`).
- `MeshSelection` owns the typed node and triangle sets and the exclusive `Node`/`Triangle` domain layout;
  `MeshRenderView` applies every change through `applySelectionChange()`, which refreshes highlights, emits the
  existing signals and updates the selection summary.
- `MeshSelectionPopulation` already answers the effectively visible population `select_all` and `invert_selection`
  act on, including hidden subtrees and entries without faces.
- `graphics::Picker` answers one ray query (`pick`) or one tolerant line query (`pickLine`) from four live facts -
  camera, scene, pixel extent and presented picture. It had no rectangle query before `pickRegion()`.
- `graphics::Tool` already supports a press capture (`Claim::OnPress`) with exactly one `onRelease` or
  `onCancel(reason)`, but the first press-capturing tool owes the product a navigation statement: its claimed button
  no longer reaches the orbit manipulator while that gesture runs.

The vocabulary is deliberately small and each noun has one owner:

| Term | Meaning | Owner |
| --- | --- | --- |
| box selection | the product gesture that drags one screen rectangle | product view/tool |
| region query | the geometry question for that rectangle (`Picker::pickRegion()`) | `graphics` |
| region rule | how geometry is matched to the rectangle: `Crossing` touches, `Enclosed` lies wholly inside | product resolver |
| selection mode | how the matched set changes the selection: the existing `SelectionMode`, derived per action from the modifiers | `appfw`/`MeshSelection` |
| selection tool | what a left press in the viewport does: `Click` (click selects, drag orbits) or `Box` (drag boxes, click selects, Alt+left orbits); per-view state | `MeshRenderView` / `MeshPickTool` |
| overlay | the HUD rectangle shown while a box gesture runs | product view |

The product words "select", "toggle" and "deselect" describe the four existing `SelectionMode` values, not stored
concepts or extra enums: replace/add select the matched population, toggle flips its membership, remove deselects
it. The existing `invert_selection` command is a different operation - the complement of the whole visible
population - and is not a box mode. The rectangle is screen-space input; the elements it selects are product
elements addressed by model node index or `(entry, triangle)`. The design therefore separates geometry, product
selection and presentation instead of teaching one layer the others' vocabulary. The selection tool is a third,
orthogonal choice beside the domain (what is selected) and the mode (how one action combines with the set): it is
persistent view state, switched by the `Select` group of the View tab, the status-bar selection-tool menu and the
`click_select`/`box_select` commands.

### 1.2 Goals

- Drag a rectangle in the viewport and select elements in the active `Node` or `Triangle` domain, with the existing
  `SelectionMode` vocabulary covering selecting, adding, toggling and negative (deselect) selection.
- Support window/crossing semantics (`Enclosed` / `Crossing`) without a second selection state or a second geometry
  rule per domain.
- Add one generic screen-region query to `graphics::Picker`, aimed at the same presented picture and visibility rules
  as `pick()`.
- Resolve the query into deterministic node or triangle candidates in one headless product module, reusing the
  visible-population rule and the `MeshScene` placement mapping.
- Apply the candidates through the existing `MeshSelection` and `applySelectionChange()` path so highlights, signals,
  status summary, command availability and hiding behave exactly as they do for clicks and selection commands.
- Keep ordinary left-drag orbit under the default `Click` tool, give the persistent `Box` tool an explicit
  navigation statement (Alt+left-drag orbits), state the gesture and cancellation rules explicitly, and draw a
  non-picking HUD rectangle only while the gesture exists.
- Give the selection tools command-bound product entries (checkable tool buttons in the View tab, a menu in the
  status bar, the `click_select`/`box_select` commands and the `B` shortcut toggle) with product policy filtering,
  rather than a second direct key path.

### 1.3 Non-goals

- No lasso, polygon, sphere, volumetric, brush or paint selection; no grow/shrink (`M20` keeps grow/shrink open).
- No hover preselection, live highlight of candidates during the drag, or candidate count readout. One query runs at
  release; a later live-preview feature is an explicit extension, not a hidden per-move query (`G8`, `G10`).
- No occlusion or depth-aware selection: the query matches the visible scene content, including geometry behind
  another surface, exactly as `pick()` and the explicit selection commands do. A surface-only filter would be a
  separate product policy.
- No outside-of-rectangle population ("select everything the rectangle does not touch") in this version: the
  existing `invert_selection` command already defines complement over the visible population, while box selection
  expresses select/toggle/deselect application over its matched population. The query and candidate resolver can
  gain an `Outside` population rule later without changing selection state.
- No selection flags on `models::Model` or `graphics::Geometry`, no document dirtying, and no undo entry; selection is
  view state, as `meshstudio-editing.md` §2.2 already requires.
- No new `SelectionMode`, no `CommandMenu`/command-specific menu type, and no framework box-selection tool. The tool
  is product-local; only the geometry query is shared in `graphics`.

### 1.4 One-paragraph conclusion

**Box selection is one new geometry query feeding the existing selection path: `Picker::pickRegion()` returns
per-geometry triangle facts for a screen rectangle, a headless MeshStudio resolver maps those facts to visible node
or triangle candidates for the requested domain and region rule, and `MeshRenderView::selectInRegion()` applies them
once through `MeshSelection` with the existing `SelectionMode`. The view's persistent `SelectionTool` decides the
left press: the default `Click` tool claims a click and lets a drag orbit; the `Box` tool claims the press, previews
and commits the rectangle, and declines an Alt press so the manipulator still orbits. A view-owned HUD overlay shows
the rectangle, and the existing command/shortcut/highlight/signal path presents the result.**

```mermaid
flowchart LR
    G["Box tool left-drag"] --> T["MeshPickTool<br/>claims the press; the tool persists"]
    T -->|release context + request| P["graphics::Picker::pickRegion()<br/>geometry + triangle facts"]
    P --> R["MeshRegionSelection<br/>visible Node / Triangle candidates"]
    R --> S["MeshSelection::selectNodes / selectTriangles(mode)"]
    S --> A["MeshRenderView::applySelectionChange()<br/>highlight + signals + summary"]
    T -.->|preview value| O["view-owned HUD overlay"]
```

## 2. Design Points

### 2.1 One pipeline, four separable owners (`G1` `G2` `G3` `G13`)

- **What**: a box selection moves through four stages, each with one owner:
  1. `MeshPickTool` records one gesture and computes its preview/request value;
  2. `graphics::Picker::pickRegion()` answers which scene triangles intersect the rectangle and which lie wholly
     inside it;
  3. the headless `MeshRegionSelection.hpp` resolver maps those geometry facts to visible node or triangle
     candidates using the model, built scene and visibility;
  4. `MeshRenderView` applies the candidate set through `MeshSelection` and `applySelectionChange()`.
  The HUD overlay observes the gesture only and never participates in the result.
- **Why**: each stage changes for its own reason - projection and scene traversal belong to `graphics`; model
  identities, domains and visibility belong to the product; set algebra belongs to `appfw`/`MeshSelection`; drawing
  belongs to the view. Composing them keeps clicks, Select All, Invert Selection, box selection and future selection
  producers on one state owner and one presentation path (`G1`).
- **Boundary**: `graphics` knows no `Node`, `Triangle`, `SelectionDomain` or `SelectionMode`; the product never walks
  raw GPU buffers to project triangles; `appfw` gains no region-selection type. A future BrepStudio box selection
  composes `Picker::pickRegion()` with its own product resolver and the same shared selection mechanics.

### 2.2 Box actions are `SelectionMode`; the region rule is geometry only (`G1` `G4` `G6`)

- **What**: box selection has two independent axes:
  - the **region rule** (`Crossing` or `Enclosed`), a product-side geometric predicate applied to the triangle facts;
  - the **selection mode** (`Replace`, `Add`, `Toggle`, `Remove`), the existing `appfw::SelectionMode` applied by
    `MeshSelection` to the resolved candidate set.

  | Box action | `SelectionMode` | Effect on the matched population | Target domain |
  | --- | --- | --- | --- |
  | replace / select | `Replace` | becomes the complete selection of the target domain | requested domain |
  | add | `Add` | is added to the current set | requested domain |
  | toggle | `Toggle` | flips membership element by element | requested domain |
  | deselect | `Remove` | is removed from the current set | unchanged |

  `SelectionMode::Remove` is a pure deletion: it never switches the active domain and never clears the other domain.
  All four modes, including `Replace` with an empty candidate set, go through `MeshSelection`'s existing
  `SelectionMode` and exclusive-group rules; box selection does not invent an empty-set clearing rule. In particular
  a `Replace` on one domain also drops the other exclusive group (for example a Node-mode triangle chord selection)
  and makes the target domain active; an empty `Remove` changes nothing.
- **Why**: `G6` - the box's set operation is the same `SelectionMode` algebra the ribbon and clicks use; `G1` - a
  separate `BoxSelectionOperation { Select, Toggle, Deselect }` enum would duplicate the four modes and force every
  selection producer to translate between two algebras. `G4` - the mapping from modifier flags is already
  `selectionModeFor()`.
- **Boundary**: no box-specific mode enum is added. An outside-of-rectangle population is a different geometric
  predicate, not a fifth `SelectionMode`, and is deferred (`1.3`, `D8`). The target domain is a separate fact:
  Node-mode modified click still has its product-only triangle chord, while a box always uses the domain in its
  request and modifiers choose only the mode (`2.5`, `P6`).

### 2.3 The region query returns geometry facts, not product selections (`G1` `G2` `G4` `G13`)

- **What**: `graphics::Picker` gains one query beside `pick()` and `pickLine()`:
  `pickRegion(const vn::math::Rect2d& rect, std::uint32_t layer_mask = kAllLayers)`. The rectangle is in the events'
  own pixel coordinate unit, normalized once by the product request builder (`2.5`); `pickRegion()` does not
  re-normalize it and applies no device-pixel-ratio conversion. A point at event coordinate `x` names pixel index
  `x`; the query maps a rectangle corner through the same `(x + 0.5) / extent` sample mapping `pick()` uses, so
  `pick(x, y)` is the point case of the same picture coordinate convention. Boundaries are inclusive. A finite
  rectangle with a zero axis is a closed line: `Crossing` can hit triangles on it, while `Enclosed` cannot contain a
  non-degenerate triangle. Results are keyed by geometry leaf like `RayIntersectionResult::geometry`:
  - `RegionTriangleResult { primitiveIndex, instanceIndex, triangleIndex, contained }` for every drawn triangle
    whose projection intersects the rectangle;
  - `RegionGeometryResult { geometry, fullyContained, triangles }` for every visible geometry leaf with at least one
    such triangle. `fullyContained` is true only when at least one triangle exists and every drawn triangle of that
    leaf (across its triangle primitives and active instances) is `contained`.

  `pickRegion()` builds its projection from the same four facts as `pick()`: the live camera or the presented
  `CameraSnapshot`, the scene, the pixel extent and the caller's layer mask. It reads the same live scene rows and
  derived bounds cache as `pick()`, reuses the scene's visibility, layer and world-transform rules and its cached
  bounds for subtree pruning; it does not test back faces, depth occlusion or line primitives. Triangles crossing the near plane are clipped in homogeneous clip space before perspective
  division; a triangle not wholly in front of the near plane can never be `contained`. Pixels are area samples, not
  rays through pixel centres: the rectangle is a screen-space region, so a tiny triangle between two sampled centre
  rays is still a `Crossing` hit.
- **Why**: `G2`/`G13` - the renderer owns projection, clipping and scene traversal; `G1` - one query answers the one
  geometric question both the `Node` and `Triangle` mappings need. Returning both the triangle list and the
  containment summary avoids a second traversal for `Enclosed` and keeps a node's "all triangles inside" answer tied
  to the same triangles a triangle selection sees. `G10` - one traversal on release, with world-bound pruning, rather
  than one ray per pixel or one pick per triangle from the product.
- **Boundary**: no selection state, no domain identity, no visibility policy beyond scene visibility, no highlight
  and no policy filter. A geometry with no intersecting triangle produces no result; a geometry with no triangle
  primitive cannot be selected. A future lasso query adds another Picker verb over the same four facts, not a
  parallel projection implementation.

### 2.4 One headless resolver owns model-domain mapping (`G1` `G5` `G11` `G13`)

- **What**: the value vocabulary lives in `MeshRegionTypes.hpp` (`MeshRegionRule { Crossing, Enclosed }`,
  `MeshRegionRequest`, `MeshBoxPreview`); the product-local headless resolver lives in `MeshRegionSelection.hpp`
  (`regionselection::regionNodeCandidates`, `regionTriangleCandidates`, shared `placementForHit`) and answers one
  typed candidate set for one requested `SelectionDomain` from `Picker::pickRegion()` hits against
  `vn::models::Model`, `MeshScene` and `MeshVisibility`. It mutates nothing and returns a sorted, unique result in
  the model's own address type - `std::vector<std::uint32_t>` for `Node`, `std::vector<kit::TriangleRef>` for
  `Triangle`. Both domains are computed over the same **visible, addressable triangle-bearing placement population**,
  defined once by `MeshSelectionPopulation::placementIsBoxSelectable`:
  - **A placement is a drawn geometry leaf, not a model node.** A model node may have several placements (several
    entries, or several placements of a shared node under different parents). The built scene table must answer,
    per placement, whether the leaf and every enclosing scene node are visible and non-zero folded opacity, whether
    its geometry carries triangles, and whether it holds the single instance-free triangle-list primitive the
    MeshStudio triangle address assumes (`MeshScene::placementMappingValid`). Visibility is evaluated per placement; a shared
    node with one visible and one hidden parent contributes only its visible placement. A zero-opacity, line-only or
    face-less placement, or one whose geometry violates the single-triangle-list mapping contract, is outside the
    selectable population and never blocks `Node` membership. Availability and both resolvers ask the same predicate,
    so a malformed placement cannot enable the action and then resolve to nothing.
  - **Triangle domain**: map each `RegionGeometryResult` through `MeshScene::placementOf()` to its `(node, entry)`;
    translate each hit's `triangleIndex` to `kit::TriangleRef { entry, triangle }` under the MeshStudio placement
    contract: `SceneBuild` creates one triangle primitive without an instance stream per model placement, so the
    primitive-local `triangleIndex` is the model mesh's triangle ordinal (the same assumption `handlePick()` and
    `MeshHighlight` already use). The generic query still reports `primitiveIndex` and `instanceIndex`; the
    resolver must reject a result whose placement shape violates that mapping rather than treat a primitive-local
    ordinal as a model ordinal. `Crossing` keeps every intersecting hit; `Enclosed` keeps only hits with
    `contained == true`. Shared entries hit through several placements collapse to one `TriangleRef`; a triangle is
    a candidate when any visible placement of its entry matches, because the selection address is the entry's
    triangle (existing highlight behavior then shows every placement).
  - **Node domain**: for each effectively visible model node, consider its box-selectable placements enumerated by
    the built scene/visibility query:
    - `Crossing`: the node is a candidate when any of those placements has at least one intersecting triangle;
    - `Enclosed`: the node is a candidate only when every one of those placements has a `RegionGeometryResult` with
      `fullyContained == true` (and therefore at least one triangle).

    A node with no box-selectable placement is not selectable by a box, and a node with one placement inside and
    another outside is not enclosed. Node and Triangle results derive from the same triangle facts but address
    different subjects: a shared entry can be a Triangle candidate through one contained placement while its other
    placement's node fails `Enclosed`; the resolver does not claim identical sets for the two domains.
  - **Shared node occurrences**: a selected node is one model index, but it can own several scene-node occurrences
    (those that own or enclose a placement). `MeshScene::nodeOccurrences()` exposes them, `nodeOccurrenceBounds()`
    unions their world boxes for framing, and `isModelNode()` recognises every recorded occurrence as a model-node
    boundary so `MeshHighlight` applies the node highlight to every own leaf of every occurrence without leaking a
    shared child's leaves into its parent.
- **Why**: `G1`/`G13` - a node result is derived from the same drawn triangles as a triangle result, not from a
  second world-box projection that would disagree with the picture, while the domain address determines
  any-placement versus every-placement aggregation. `G5`/`G11` - this is the only place that knows
  `(entry, triangle)` and node placement mapping, so it is testable without a render view, Qt or a GPU.
  `MeshSelectionPopulation` keeps the box-selectable predicate in one place across availability and both resolvers;
  select-all/invert keep their own broader visible node/entry populations.
- **Boundary**: no camera, render control, scene mutation or selection mutation. The resolver relies on
  `MeshScene`'s one-geometry-leaf-per-placement settlement (`SceneBuild` shares buffers but clones leaf objects),
  and on the placement-level visibility/mapping query owned by `MeshScene`/`MeshSelectionPopulation`; it must not
  reconstruct visibility from model-node indices because a shared node has no single scene node. Box selection
  addresses the node that owns a placement, not its ancestors or descendants: a child is selected only when its
  own visible geometry matches, matching click selection.

### 2.5 One selection application path and one presentation path (`G3` `G4` `G11` `G14`)

- **What**: `MeshRenderView::selectInRegion(const vn::graphics::ToolContext& context,
  const MeshRegionRequest& request, SelectionMode mode)` resolves the candidates for `request.domain` through the
  typed resolver and feeds the resulting set to `selection_.selectNodes(candidates, mode)` or
  `selection_.selectTriangles(candidates, mode)`, then calls `applySelectionChange()`. `MeshRegionRequest` is:
  `{ math::Rect2d rect (normalized, event pixel coordinates); MeshRegionRule rule; SelectionDomain domain; }`.
  The tool passes the live `ToolContext` it received in `onRelease` and the view calls
  `context.picker().pickRegion(request.rect, mask)` exactly once, then the resolver; the view does not assemble a
  second `Picker` from camera/scene/size fields. It does not clear, add or touch sets itself. For a gesture the
  domain was captured at press; a direct call names its domain in the request. Modifiers choose only the
  `SelectionMode`. Box selection does not inherit the Node-mode modified-click triangle chord: a box in `Node` mode
  always resolves `Node` candidates, and a box in `Triangle` mode always resolves triangle candidates. Switching the
  active domain from the keyboard while a box gesture is captured is ignored by the tool so the captured domain
  stays consistent from press to release.
- **Why**: `G3`/`G4` - "what changed" stays the return value of one `MeshSelection` call; highlight refresh, node and
  triangle signals, summary text, redraw and any selection pruning run once through `applySelectionChange()`. `G14` -
  selection content remains view state, and the same box uses the same Picker/resolver/mode path whether it comes
  from a drag or a direct view call.
- **Boundary**: no document mutation, no dirty flag, no undo entry, no direct material or overlay manipulation from
  the resolver. Existing `select_all`, `invert_selection`, `clear_selection`, click picking and hiding remain the
  only other callers of the same state path. The request's explicit `domain` and the view's active domain are
  separate inputs; `SelectionMode::Remove` never changes either.

### 2.6 One pick tool owns click and box; the selection tool is persistent view state (`G1` `G3` `G4` `G8` `G14`)

- **What**: the view keeps one tool instance in the router's single tool slot. `MeshPickTool` reads the view's active
  `SelectionTool` through a callback on every left press and decides the press claim from it; its name stays
  `MeshPickTool` because it reports gestures and still owns no selection state (`graphics-interaction.md` §9.1).
  `SelectionTool` (`Click`, `Box`) is per-view interaction state owned by `MeshRenderView` (`selectionTool()`,
  `setSelectionTool()`, `selectionToolChanged`; default `Click`) beside the active `SelectionDomain`: it survives
  gestures, selection/domain/visibility changes, deactivation and scene rebuilds, changes no selection, never dirties
  the document and records no history. One ordered option table `kSelectionToolOptions` (id, tool, icon, label) feeds
  the View tab's checkable buttons and the status-bar menu; a future tool (for example Lasso) adds one enum value,
  its gesture branch and its table row.
- **Gesture value**: one pure predicate `resolveBoxPreview(press, current, modifiers)` returns
  `MeshBoxPreview { rect, rule, mode }`: the normalized rectangle, the rule (`current.x > press.x`: `Enclosed`;
  otherwise, including a vertical drag: `Crossing`) and `selectionModeFor(modifiers)`. `onMove` and modifier-key
  updates recompute the preview; `onRelease` recomputes the identical value from the release point and modifiers,
  so the overlay preview and the committed result cannot disagree. Preview is hidden until the click slop is
  exceeded; after that the tool sends the preview value to the view's overlay.
- **Transitions**:
  - `Click` (default): left press is the existing `Claim::OnRelease` click; a release within
    `InputRouter::kClickSlopPixels` picks, and travel beyond the slop cancels the click and replays the drag to the
    orbit manipulator.
  - `Box`: left press returns `Claim::OnPress` and captures the pointer, recording the press point and the target
    domain. Movement updates only the preview; no scene query runs. A release within the click slop runs ordinary
    click selection; a release beyond the slop calls `selectInRegion(context, request, mode)` once. The tool stays
    `Box` after every terminal, so a second drag needs no re-arm. `onCancel(reason)` drops the preview, changes no
    selection and leaves the tool unchanged.
  - `Box` + Alt: a left press carrying Alt returns `Claim::None`, so the camera manipulator receives the press and
    its left-drag rotate (`graphics-navigation.md` F1) orbits; no box opens. Middle/right-drag pan and the wheel zoom
    are unchanged in both tools. The Alt press is the navigation statement the persistent tool owes: the bare left
    button belongs to the tool, the modifier hands it back for one gesture, and no graphics change is needed.
  - Escape while the router holds a gesture - a captured box drag or a click press armed with `Claim::OnRelease`
    (the router holds that as `GesturePending` and reports it running too) - is not consumed by the tool; the router
    terminates it through `onCancel(Escape)`, so the release that follows commits nothing and the selection is not
    cleared. With no gesture running, Escape reaches the view's clear-selection rule; there is no armed tool state to
    disarm. While either press is in flight the tool consumes every other key, so the view chords (`1`/`2`, `Ctrl+A`,
    `Ctrl+I`) cannot mutate the selection or the target domain underneath it. Changing the tool while a gesture runs
    (from a command, the status bar or a view API) leaves that gesture finishing under the tool that started it.
  - A running gesture is invalidated (cancelled through `ContentChanged`, no selection change) when a view API
    mutates selection, domain, visibility or scene outside the box commit, on deactivation and on content
    replacement. Product window shortcuts that call view methods therefore cancel the gesture before changing view
    state. The host may end a running gesture through `cancelRegionGesture()` (focus loss); no idle state exists to
    clear.
  - While a box gesture is captured, a press of another button belongs to nobody, but a navigation drag already in
    flight on another button continues by the router's per-button rule. The box gesture itself never moves the
    camera; if the other button does, the release query uses the live `ToolContext` picture at release (the
    presented snapshot still wins), so it selects what the screen shows then.
- **Why**: `G3`/`G4` - one tool and one gesture state machine keep click and rectangle from disagreeing about the
  slop, cancellation and the target domain; `G8` - the user needs a switchable, persistent selection mode, and the
  cost the one-shot armed gesture avoided (no left-drag orbit while Box owns it) is paid once by an explicit
  navigation statement instead of by a re-arm on every box. `G14` - the tool value lives on the per-view selection
  owner; the ribbon and the status bar read it. The rule-by-direction policy and modifier mapping live only in the
  tool; the query, resolver and selection layers receive values and do not know how they were chosen.
- **Boundary**: no second tool slot, no framework box-selection tool (`Tool` stays domain-agnostic), no host-side
  event filter, and no direct `B` key handling in `MeshRenderView::handleKey()`. `SelectionMode` stays the per-action
  set algebra derived from modifiers, not a stored mode (`D14`). The one-shot armed gesture this page first used is
  retired (`D13`); the gesture, query and selection path around the press claim are unchanged.

### 2.7 The HUD overlay consumes a preview value, publishes its content and holds no selection (`G4` `G8` `G10` `G13` `G14`)

- **What**: `MeshRegionOverlay` is a product-local HUD content object owned by `MeshRenderView`; the view owns the
  overlay declaration but not the render chain. `Viewer` owns the `PassChain` and rebuilds it from its recipe;
  `MeshRenderView` is the only `RenderControl::setRecipe` caller in MeshStudio and re-declares its overlay row on the
  live chain after every chain install/rebuild it causes (initial activation and scene rebuilds): `PassChain::addOverlay`
  with a leaf `PassStage::Overlay` pass, draw-over attachments and depth disabled, then `apply()`. Because a generic
  viewer recipe rebuild (path, shadows, anti-aliasing) replaces the view's pass scope, `ensureRegionOverlay()` checks
  the live chain's role/content before the Box tool is chosen, before a preview value, on activation and after a
  scene rebuild, and re-declares the row only when it is absent; an already-declared row never commits a pass-table
  change per gesture.
  Its stacking order `kRegionOverlayOrder` is the top of the HUD band, above the built-in gizmo/ViewCube/readout
  rows and below `PassStage::Preview`, so the gesture feedback is never hidden by a corner HUD overlay. The row stays
  enabled for the chain's lifetime; inactive state is an empty outline (no pixels), not `setPassEnabled`/apply per
  gesture. The frame draws a scene's publication and never its live tree (`graphics-frame-pipeline.md` F1), so the
  overlay is a `FrameUpdate` beside `Object` and `onFrame()` posts its content scene's publication - the same
  content-writer rule the built-in HUD overlays follow (`AxisGizmo`, `FpsOverlay`, `ViewCube`): `SceneView::update`
  runs the chain's `onFrame()` once per frame before the frame is built, so a preview edit reaches the picture
  through that one hook rather than a publish call in each setter. The overlay content is a view member borrowed by
  the chain; the view clears the row's content before destroying or replacing it (callback-lifetime rule). If a host
  takes the chain over through `setChain`/`release` (not used by MeshStudio), the product overlay is dropped with the
  product picture and belongs to the new picture's owner; it is not silently preserved.
- **Preview contract**: `MeshRegionOverlay::setPreview(const MeshBoxPreview&)` and `clearPreview()` receive the
  tool's preview value (not callbacks and not tool pointers). The overlay draws the normalized rectangle in logical
  surface pixels through the `PassChain` layout's single logical-to-device pixel conversion, clipped to the view;
  solid border means `Enclosed`, dashed border means `Crossing`; tint distinguishes select/add, toggle and deselect,
  and a degenerate point preview hides the preview and clears the previous outline instead of leaving stale geometry
  visible.
  `MeshRenderView` forwards preview changes to the overlay and calls `RenderControl::requestFrame()`; the overlay
  does no scene query and never feeds the resolver or `MeshSelection`. `MeshRenderView` clears the preview on every
  terminal/cancel and destruction; a preview that arrives after a viewer recipe rebuild restores the overlay row
  first, so the rectangle is not silently invisible. The next frame's `onFrame()` publishes the outline the edit
  wrote; the view, the chain's `publishContent()` (it covers the view's own scene and chain-owned scenes only) and
  the frame never publish the overlay scene.
- **Why**: `G13`/`G4` - the rectangle is feedback about a running gesture, not selectable scene content; a HUD pass
  keeps it out of depth, lighting and pick queries and lets it follow the surface's logical coordinates. `G14` - the
  content scene and its publication stay on the object that writes them: the overlay posts its own publication in
  the per-frame hook the graphics HUD overlays use, so no second publisher has to be kept in step. `G10` - it
  redraws only one outline and does no scene query; keeping the pass declared and drawing nothing when idle avoids a
  pass-table commit per gesture (an unchanged frame answers `Unchanged`). `G8` - it has no candidate preview or label
  until a consumer asks for live preview.
- **Boundary**: overlay state never feeds the resolver or `MeshSelection`; closing or cancelling the gesture clears
  its preview immediately. The overlay scene is not an `addOwnedScene()` scene and no publish call sits in the
  preview setters: its one writer is the overlay, through `FrameUpdate::onFrame()`. If a future host exposes a
  generic view-owned overlay slot, this object can move onto it without changing the selection pipeline.

### 2.8 The product entry is command-bound tool actions and a checked presentation (`G4` `G6` `G12` `G14`)

- **What**: two selection-tool commands, each `mesh` document type, `needs_view`, no undo, view-only: `click_select`
  selects the default `Click` tool; `box_select` toggles - it selects `Box`, and executing it while `Box` is already
  active returns to `Click`, so one command and the `B` shortcut enter and leave the tool. Both require only a mesh
  view: the tool is view state, so a command's availability never depends on what the scene currently shows (a
  checked tool must not grey out while its content is momentarily empty, `P11`). The commands never select anything
  themselves; they call `setSelectionTool()` and return.
- **Ribbon**: the View tab leads with a `Select` group holding the two checkable, mutually exclusive buttons
  (`Click`, `Box Select`) whose checked state is read from the current view's `selectionTool()` through
  `CommandItem.checked`; the `Selection` group keeps the set commands (Select All, Invert Selection, Clear
  Selection). `MeshAvailabilityRefresh` announces `selectionToolChanged` beside selection, domain and visibility, so
  a tool switch from any source (button, `B`, status bar, view API) re-reads both buttons' checked state.
- **Status bar**: MeshStudio's `MeshSelectionToolStatusPresenter` registers `meshstudio.statusbar.selection_tool`
  (right side, role `Document`, title `Selection tool`, provider `meshstudio`, overflow priority
  `kOverflowPriorityAction`, after the shell's selection-mode item): an icon-only menu of `kSelectionToolOptions`
  with a check mark on the active tool. A pick calls `setSelectionTool()`, the button icon and check follow
  `selectionToolChanged`, and the presenter follows the current mesh view like the shell's selection-mode presenter
  (hidden without a current mesh view, rebuilt on view switch, withdrawn by `removeItems("meshstudio")` on unload).
  The status bar shows the **tool** only; the per-action `SelectionMode` is not a stored mode and gets no item
  (`D14`).
- **Shortcut**: `installMeshStudioShortcuts()` adds a product `MeshShortcut` for `B` on `box_select` through the same
  `MeshShortcut`/`RibbonAction`/`CommandBinding` mechanism, so policy withholding, live availability and the user's
  disabled-command preference gate the button, the status item and the key identically. Translations follow the
  existing `translate("meshstudio", ...)` pattern; tooltips state the drag, modifier and Alt+orbit meanings.
- **Why**: `G6`/`G12` - view-state actions have the same policy, availability and presentation contract as every
  other View tab action; `G4` - a shortcut that can be disabled or hidden by product policy cannot be a direct key
  branch in `MeshRenderView::handleKey()`. `G1`/`G14` - the view owns the one `SelectionTool` value; the checked
  buttons and the status item read it when asked and cache nothing, so no presentation can disagree with the view.
  `G8` - no new command category or menu type is needed.
- **Boundary**: the commands never create a second selection path; they call `setSelectionTool()` and return. The
  tool is presented as the View tab `Select` group, the status-bar `Selection tool` menu and the `B` shortcut;
  right-click menu entries remain the selection follow-up actions in `MeshSelectionMenu.hpp`. The command is only an
  optional `RibbonAction` binding: no command-specific menu or shortcut type is added to `appfw`. The existing
  direct view chords (`Ctrl+A`, `Ctrl+I`, `Escape`, `1`/`2`) remain where they are; while a box gesture is captured
  the tool owns those keys as stated in §2.6, and `B` is never added there.

### 2.9 Future point-cloud and batch selection plug into the four extension seams (`G1` `G5` `G9` `G13`)

- **What**: the pipeline is already split at the four places a new selectable element type needs, without changing
  the gesture or the selection algebra:
  1. **Selection domain and typed state**: a point-cloud domain is a product domain beside `Node` and `Triangle` in
     the product's `SelectionDomain` layout and typed selection state (and its `SelectionDomains` option table),
     with the same `SelectionMode` and `SelectionChange` mechanics - not a new box mode and not a per-element-type
     toggle rule.
  2. **Visible placement population**: the same placement-level visibility and "has selectable geometry" queries
     extend to point-bearing placements (a point cloud is a placement whose geometry draws points rather than
     triangles). The resolver derives from that population, so a point-cloud-only model is box-selectable once
     such a domain exists.
  3. **Resolver**: a typed product resolver maps `Picker::pickRegion()` geometry facts to the new domain's
     addresses; `MeshRegionRequest` already carries the target `SelectionDomain` and `MeshRegionRule`, and
     `MeshRenderView::selectInRegion()` dispatches to the typed resolver and the existing batch selection method
     for that domain.
  4. **Picker geometry facts**: the region query's result is geometry-indexed (`RegionGeometryResult` with
     per-geometry triangle facts today). A point-cloud query uses the same camera/snapshot, extent, layer,
     visibility and instance rules to answer which points or point-bearing leaves fall in the rectangle, returning
     geometry facts - never the domain or selection state.
  Modifiers stay `selectionModeFor()` (Replace/Add/Toggle/Remove), the preview value keeps `{rect, rule, mode}`, the
  tool stays one `Select` group choice and one status-bar menu entry, and a batch selection remains one candidate
  set applied once through the domain's batch selection method.
- **Why**: `G9`/`G5` - a new element type should change its own domain, population query, resolver and geometry
  fact without rewriting the gesture, modifier mapping, command availability or selection presentation;
  `G1`/`G13` - geometry facts stay in `graphics`, model identities and domains stay in the product, and set algebra
  stays in `appfw`/`MeshSelection`. Keeping the resolver typed per domain also avoids a universal element type or
  `std::any` selection key.
- **Boundary**: no point-cloud domain, point-region Picker verb, point geometry or point-selection UI is added now
  (`G8`: there is no consumer yet). The extension is a seam stated by the current ownership, not an abstraction built
  ahead of a consumer; lasso, volumetric, outside-of-rectangle and occlusion-aware rules remain deferred for the
  same reason (`1.3`).

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Region pick query | `Picker::pickRegion()` returns intersecting triangles, per-triangle containment and per-geometry full containment for a screen rectangle | in place |
| F2 | Domain candidate resolution | `MeshRegionSelection.hpp` maps hit geometry to sorted unique visible `Node` or `Triangle` candidates for `Crossing` / `Enclosed` | in place |
| F3 | Selection application | `MeshRenderView::selectInRegion()` applies candidates through `MeshSelection` and `applySelectionChange()` for all four `SelectionMode`s | in place |
| F4 | Pick tool box gesture | One `MeshPickTool` owns click and box gestures from the view's persistent `SelectionTool`: preview value, capture, slop, modifiers, Alt+left navigation and cancellation | in place |
| F5 | Region selection overlay | View-owned HUD rectangle receives the preview value, publishes its content scene through `FrameUpdate::onFrame()`, shows rule and mode, hides on every terminal, restores its row after a viewer recipe rebuild and never picks | in place |
| F6 | Selection tools and actions | `click_select`/`box_select` commands, the checkable View tab `Select` group, the `B` toggle and the status-bar `Selection tool` menu switch the view's persistent selection tool; a checkable value follows the view and never greys with content | in place |

### 3.1.1 F1 Region pick query

- **Behaviour**: `Picker::pickRegion(rect, mask)` projects and clips every visible triangle primitive and active
  instance under the mask, returning one `RegionGeometryResult` per geometry leaf with any intersecting triangle.
  Each `RegionTriangleResult` carries the same primitive/instance/triangle identity as `pick()` and a `contained`
  flag; `fullyContained` is true only when the leaf has at least one triangle and all are contained. The query uses
  the presented camera snapshot when present and the live camera otherwise; it handles perspective and orthographic
  projections and clips against the near plane before dividing by `w`.
- **Constraints**: `C2`, `C6`.
- **Requirements**: `R1`, `R2`.
- **Acceptance**: `T1`, `T2`.
- **Caveats**: `P1`, `P2`.

### 3.1.2 F2 Domain candidate resolution

- **Behaviour**: the typed resolver functions in `MeshRegionSelection.hpp` read `Model`, `MeshScene`,
  `MeshVisibility` and the query hits, restrict to the visible triangle-bearing placement population, and return a sorted unique result
  for the requested domain and `MeshRegionRule`. `Triangle` maps hits under the MeshStudio placement contract and
  filters `contained` for `Enclosed`; `Node` returns nodes with any intersecting box-selectable placement for
  `Crossing` and nodes whose every box-selectable placement is `fullyContained` for `Enclosed`. Shared entries,
  multiple placements, hidden subtrees, zero-opacity/face-less/line-only entries, contract-violating placements and
  model-address mapping follow the single population predicate shared with availability.
- **Constraints**: `C1`, `C3`, `C4`.
- **Requirements**: `R2`, `R3`, `R7`.
- **Acceptance**: `T3`, `T4`, `T5`.
- **Caveats**: `P3`, `P4`, `P5`.

### 3.1.3 F3 Selection application

- **Behaviour**: `MeshRenderView::selectInRegion(context, request, mode)` computes the candidate set for
  `request.domain` using `context.picker().pickRegion(request.rect, mask)` once and the typed resolver, then applies
  the requested `SelectionMode` through `MeshSelection`'s existing batch methods and calls
  `applySelectionChange()`. Replace/add select, toggle flips, remove deselects; `Remove` keeps the active domain and
  the other domain; all four modes use `MeshSelection`'s exclusive-group rule, including `Replace` with an empty
  candidate set. The call changes view state only and refreshes highlights, signals, summary and one frame through
  the existing path. A selected shared node highlights every own leaf of every scene-node occurrence, and framing it
  covers the union of those occurrences; triangulated quad/mixed placements use the model mesh's triangle ordinals.
- **Constraints**: `C1`, `C4`, `C7`.
- **Requirements**: `R3`, `R4`.
- **Acceptance**: `T6`, `T7`.
- **Caveats**: `P6`.

### 3.1.4 F4 Pick tool box gesture

- **Behaviour**: the view's single `MeshPickTool` reads the view's persistent `SelectionTool` on every left press. The
  default `Click` tool handles unchanged click selection (a drag past the slop orbits). The `Box` tool claims the
  press, records the press point and target domain, and a release beyond `InputRouter::kClickSlopPixels` commits one
  `MeshRegionRequest`; it stays active after every terminal, so a second drag needs no re-arm, and an Alt+left press
  is declined to navigation so the camera still orbits. One pure predicate resolves `(rect, rule, mode)` from press,
  current pointer and modifiers, so the overlay preview and release commit use the same value; the rule is `Enclosed`
  when `release.x > press.x`, otherwise `Crossing`, and the mode is `selectionModeFor(release modifiers)`. A release
  inside the slop performs click selection instead. Escape/focus loss/content replacement/deactivation cancel the
  running gesture with no selection change, clear the preview and leave the tool unchanged; external selection,
  domain or visibility mutations through view APIs cancel a running gesture before applying; the tool consumes
  non-Escape key events while captured.
- **Constraints**: `C5`, `C7`, `C8`.
- **Requirements**: `R4`, `R5`, `R8`.
- **Acceptance**: `T8`, `T9`, `T10`.
- **Caveats**: `P5`, `P7`, `P8`.

### 3.1.5 F5 Region selection overlay

- **Behaviour**: a view-owned `MeshRegionOverlay` is declared as a leaf HUD overlay on the view's live chain after
  every chain install/rebuild the view causes, is re-declared lazily by `ensureRegionOverlay()` when a generic viewer
  recipe rebuild replaced the pass scope, and stays declared with empty geometry when idle. It receives
  `MeshBoxPreview` values through `setPreview()`/`clearPreview()`, draws the normalized rectangle in logical pixels
  via the chain layout's pixel-ratio conversion, clipped to the view; solid border means `Enclosed`, dashed means
  `Crossing`, and tint distinguishes select/add, toggle and deselect. It is cleared on every terminal/cancel and view
  destruction; if a host takes the chain over, the overlay drops with the product picture. Preview changes request a
  frame through the view; the overlay never queries or mutates selection. The overlay is a `FrameUpdate`: its
  `onFrame()` posts the content scene's publication, which is what the frame draws, so the outline the last preview
  edit wrote is the picture of the next frame built after it (an unchanged frame answers `Unchanged`).
- **Constraints**: `C8`, `C9`, `C12`.
- **Requirements**: `R6`, `R9`.
- **Acceptance**: `T11`, `T12`.
- **Caveats**: `P9`, `P10`, `P12`.

### 3.1.6 F6 Selection tools and actions

- **Behaviour**: `click_select` sets the active `MeshRenderView`'s selection tool to `Click`; `box_select` toggles it
  (selects `Box`, or returns to `Click` when `Box` is already active). Both require the `mesh` document type and a
  view, never dirty the document or record history, and are available whenever a mesh view is current - the tool is
  view state, not gated by what the scene shows. The View tab's `Select` group holds the two checkable buttons whose
  checked state mirrors the current view's `selectionTool()`, the status-bar `Selection tool` menu lists the same
  tools with a check on the active one, and `B` runs `box_select` through `MeshShortcuts`; all follow product
  policy, command disabled state and live availability, and no shortcut falls through to a view key handler when
  unavailable.
- **Constraints**: `C10`, `C11`, `C13`.
- **Requirements**: `R6`, `R10`.
- **Acceptance**: `T13`, `T14`.
- **Caveats**: `P11`.

## 4. Public Interface

### 4.1 Existing contracts this design builds on

| Interface | Contract | Notes |
| --- | --- | --- |
| `Picker` | `pick` / `pickLine` from camera, scene, extent and presented snapshot | `Picker.hpp`; extended with the region verb in §4.2 |
| `SelectionMode` / `selectionModeFor` | four set-algebra verbs and the shared modifier chord mapping | `Selection.hpp`; unchanged |
| `MeshSelection` | typed node/triangle sets and exclusive domain layout, returning `SelectionChange` | `MeshSelection.hpp`; unchanged |
| `MeshSelectionPopulation` | effectively visible node/entry/triangle population and hidden-selection pruning | `MeshSelectionPopulation.hpp`; extended with the box-selectable placement queries in §4.2 |
| `MeshScene` / `MeshPlacement` | built scene tables and leaf-to-`(node, entry)` mapping | `MeshScene.hpp`; extended with placement-level scene-node identity and visibility in §4.2 |
| `MeshPickTool` | view click/key tool | `MeshPickTool.hpp`; extended with the persistent selection tool read, the box gesture, Alt+left navigation and cancellation |
| `MeshRenderView` | view selection state, signals, highlight refresh and `applySelectionChange()` | `MeshRenderView.hpp`; additive methods and `selectionToolChanged` in §4.2 |
| `MeshShortcuts` | product-installed window shortcut over a command-bound `RibbonAction` | `MeshShortcuts.hpp`; gains the `B` entry |

### 4.2 Interfaces added by this design

| Interface | Contract | Notes |
| --- | --- | --- |
| `RegionTriangleResult` / `RegionGeometryResult` / `Picker::pickRegion` | returns intersecting triangle hits and full-containment fact for one normalized `math::Rect2d` and layer mask; same four facts and visibility rules as `pick()` | `Picker.hpp`; geometry facts only, deterministic order (`2.3`, `F1`) |
| `MeshRegionRule` / `MeshRegionRequest` / `MeshBoxPreview` | value vocabulary: geometric rule (`Crossing` / `Enclosed`), normalized request `{ rect, rule, domain }`, preview `{ rect, rule, mode }` | `MeshRegionTypes.hpp`; no resolver or model dependency; `MeshRegionOverlay.hpp` consumes the values and graphics only |
| `regionNodeCandidates` / `regionTriangleCandidates` | typed headless resolvers from `Picker::pickRegion()` hits plus `Model`/`MeshScene`/`MeshVisibility` to sorted unique visible node or triangle candidates; `placementForHit` is the shared placement-contract gate | `MeshRegionSelection.hpp`, `namespace meshstudio::regionselection` (`2.4`, `F2`) |
| `SelectionTool` / `SelectionToolOption` / `kSelectionToolOptions` | per-view tool value (`Click`, `Box`) and the one ordered option table (stable id, tool, icon, label) the ribbon and the status bar read | `MeshSelectionTool.hpp`; no Qt or graphics dependency (`2.6`, `F6`) |
| `MeshPickTool::Callbacks` / `resolveBoxPreview` / `isRegionGestureActive` | one pure predicate produces `{ rect, rule, mode }`; the active-tool callback decides each left press, the preview callback sends the value to the view, the commit callback sends the live `ToolContext`, `MeshRegionRequest` and mode; cancellation | `MeshPickTool.hpp`; existing tool evolves, no second tool type (`2.6`, `F4`) |
| `MeshRenderView::selectionTool` / `setSelectionTool` / `selectionToolChanged` / `cancelRegionGesture` / `selectInRegion` / `hasBoxSelectablePlacement` | persistent per-view tool state (default `Click`, view-only, no selection mutation); ends a running box gesture; applies one region request with an existing `SelectionMode` using the context's one `picker()` | `MeshRenderView.hpp`; selection still flows through `applySelectionChange()` (`2.5`, `2.6`, `2.8`, `F3`, `F6`) |
| `MeshRegionOverlay` / `setPreview` / `clearPreview` / `onFrame` / `kRegionOverlayRole` / `kRegionOverlayOrder` | view-owned HUD content for the gesture preview; display only, no selection or picking; owns its content scene, camera and outline geometry; as a `FrameUpdate`, `onFrame()` publishes the content scene and is its only writer | `MeshRegionOverlay.hpp`; declared on the live chain with `PassChain::addOverlay()` at the top HUD order (`2.7`, `F5`) |
| `MeshScene::setNodeVisible` / `isPlacementVisible` / `placementHasTriangles` / `placementMappingValid` / `nodeOccurrences` / `nodeOccurrenceBounds` / `MeshPlacement::scene_node` | placement-level scene-node identity, effective visibility (including folded opacity), triangle-bearing and single-triangle mapping queries; model-node occurrences and their union bounds; `setNodeVisible` applies to every scene-node occurrence of a shared model node | `MeshScene.hpp`; visibility/mapping used by both Node resolver and box availability, occurrences used by highlight/framing (`2.4`) |
| `MeshSelectionPopulation::placementIsBoxSelectable` / `boxSelectablePlacements` / `hasBoxSelectablePlacement` | visible, addressable triangle-bearing placement population (opacity, scene/model visibility, triangle presence and single-triangle mapping) used by the resolver | `MeshSelectionPopulation.hpp`; same population definition (`2.4`) |
| `BoxSelectCommand` / `ClickSelectCommand` | view-only `box_select` toggle (Box, or back to Click when Box is active) and `click_select` (default Click tool); product policy is the command binding | `commands/BoxSelectCommand.{hpp,cpp}`, `commands/ClickSelectCommand.{hpp,cpp}`; View tab `Select` group buttons and the `B` shortcut through existing command/shortcut machinery (`2.8`, `F6`) |
| `MeshSelectionToolStatusPresenter` / `kMeshSelectionToolStatusItemId` / `kMeshStudioStatusProvider` | product-owned status-bar item `meshstudio.statusbar.selection_tool` (right side, role `Document`, title `Selection tool`, overflow `kOverflowPriorityAction`): an icon-only menu of `kSelectionToolOptions` whose check and icon follow the current mesh view's `selectionTool()`; hidden without a current mesh view; withdrawn by `removeItems("meshstudio")` on unload | `MeshSelectionToolStatusPresenter.{hpp,cpp}`; presentation only, no cached tool state (`2.8`, `F6`) |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- `C1` Selection remains view state addressed by model node index or `(entry, triangle)`; box selection never mutates
  the document, dirty state or undo history.
- `C2` `graphics::Picker` and `graphics::Tool` know no product selection domain, element identity, `SelectionMode` or
  highlight; the region query returns geometry/triangle facts only.
- `C3` Candidate resolution is restricted to the effectively visible, addressable triangle-bearing placement
  population owned by `MeshSelectionPopulation`/`MeshScene`: scene-node and model visibility plus non-zero folded
  opacity, at least one drawn triangle, and the single instance-free triangle-list mapping contract. Hidden placements,
  hidden subtrees, zero-opacity placements, face-less or line-only entries and contract-violating placements cannot
  be selected and never block `Node` `Enclosed`.
- `C4` `MeshSelection` is the only selection state owner; `MeshRenderView::applySelectionChange()` is the only
  presentation/signal path, and `MeshSelection`'s existing batch methods are the only mutation path.
- `C5` The pick tool is the single `graphics::Tool` in the view's router slot; one gesture has one owner and exactly
  one terminal (`onRelease` or `onCancel(reason)`), and a cancel mutates no selection.
- `C6` Region coordinates use the events' own pixel unit and the same camera snapshot, pixel extent, visibility and
  layer mask as `pick()`; the request is normalized once at the product boundary, boundaries are inclusive, and the
  projection clips the near plane before perspective division.
- `C7` The target selection domain is captured at press and an explicit field of `MeshRegionRequest`; modifiers
  select only `SelectionMode`, box selection never applies the Node-mode modified-click triangle chord, and digit
  domain chords do not change the captured domain.
- `C8` The overlay is display-only HUD content outside the content scene, excluded from picking, receives only a
  preview value, is cleared on every terminal/cancel/destruction, and is dropped with the product picture on host
  chain takeover.
- `C9` The default `Click` tool keeps the left-drag orbit route unchanged; the `Box` tool owns the bare left press and
  declines an Alt press to navigation, and while a box gesture is captured it owns the left pointer until its
  terminal call but does not own other buttons' already-running navigation drags (router per-button rule).
- `C10` A box gesture never adds a selection mode, command category, menu type or framework shortcut type; the
  product actions are ordinary view-state `Command`s and a `MeshShortcut`.
- `C11` The selection-tool commands require a mesh view, follow product command policy and user disabled state, and
  are not duplicated as a direct view key handler.
- `C12` The overlay owns its content scene and its publication: the scene is drawn only as a publication, so the
  overlay is a `FrameUpdate` whose `onFrame()` publishes it before the frame is built; the preview setters write the
  live outline only, and the view, the chain and the frame never publish the overlay scene.
- `C13` `SelectionTool` is per-view state with one value (default `Click`), retained across gestures, selection,
  domain and visibility changes, deactivation and scene rebuilds; it is never stored in the document, never dirties
  it and never enters history. The ribbon's checked buttons and the status-bar menu read the view's value and cache
  no copy.

### 5.2 Requirements (R#)

- `R1` A region query classifies intersecting and contained triangles for perspective and orthographic cameras,
  clips triangles crossing the near plane, and never emits a contained triangle from behind the camera.
- `R2` The region query gives the same answer for the picture the user saw when a presented snapshot exists, uses
  the event extent and respects scene visibility and the layer mask (including excluding the highlight layer).
- `R3` The typed resolvers in `MeshRegionSelection.hpp` produce uniquely sorted node or triangle candidates for both rules
  and both domains from the shared box-selectable population (including folded-opacity and placement-mapping gates),
  with shared entries deduplicated, multiple placements handled per the node rule, and no scene or model mutation.
- `R4` All four `SelectionMode` values apply with the existing semantics and exclusive-group rules; `Remove`
  preserves the active domain and does not clear another domain; `Replace` with an empty set leaves the target
  domain empty through the existing rule.
- `R5` Application through `applySelectionChange()` once refreshes highlights, emits the existing selection/domain
  signals, updates the summary, leaves the document clean and produces no undo entry; a selected shared node
  highlights every own leaf of every scene-node occurrence, and its framing bounds cover all occurrences.
- `R6` Switching the selection tool exposes the gesture and its result through the same command policy and live
  availability as other View tab actions; a policy-withheld action gets no ribbon button, status entry or shortcut
  and never falls through to a view key.
- `R7` Scene traversal returns deterministic geometry order and the product resolver returns deterministic
  candidates independent of traversal order, so repeated box selections yield identical sets.
- `R8` A click inside the slop of a `Box` press performs ordinary click selection; a drag beyond the slop selects a
  region once at release; no selection changes on press or on cancel; the box gesture itself does not move the
  camera (concurrent navigation on another button follows the router's per-button rule); the tool stays `Box` after
  every terminal and the default `Click` tool's left-drag orbit is unchanged; an Alt+left press in the `Box` tool
  reaches navigation and orbits without opening a box.
- `R9` Overlay state changes only with the gesture preview value: hidden before slop, visible during the drag with
  the current rectangle/rule/mode, hidden on release/cancel and for a degenerate point preview without stale
  geometry, restored/declared again after a chain rebuild the view causes, and lazily restored on choosing the Box
  tool or on a preview after a generic viewer recipe rebuild without a pass commit per gesture. The published
  content follows the live outline through the overlay's `onFrame()`: the first frame built after a preview edit
  draws the new outline, and a frame with no edit keeps the previous publication.
- `R10` `box_select` toggles the view's Box tool (executing it while Box is active returns to Click), `click_select`
  selects Click, the ribbon tool buttons' checked state and the status-bar `Selection tool` menu mirror the view's
  `selectionTool()`, all obey policy filtering, and no direct `B` handling is added in the view's key tool.

### 5.3 Invariants (N#)

- `N1` One box selection is one candidate set filtered by one requested domain, applied once with one `SelectionMode`;
  there is no second per-element mutation loop.
- `N2` A node's box membership is derived from the same projected triangle facts as a triangle's membership, not from
  a separate bounding-box projection; the domain address determines aggregation (Triangle any matching visible
  placement of an entry, Node every visible triangle-bearing placement for `Enclosed` / any for `Crossing`).
- `N3` A cancelled or abandoned gesture changes no selection and leaves no visible overlay preview behind;
  cancelling a gesture, deactivating, replacing content or an external view mutation never changes the selection
  tool.
- `N4` `Picker::pickRegion()` uses the presented snapshot when one is present; it never mixes a live camera with a
  previously presented extent.
- `N5` The overlay never enters the content scene, pick mask, model or selection state; it is invisible outside a
  running box gesture.
- `N6` `SelectionMode::Remove` never changes the active domain or clears another domain, on a click or a box; all
  other modes keep `MeshSelection`'s existing exclusive-group semantics.

## 6. Caveats and Traps

### 6.1 P1 Triangles behind the camera project mirrored

- **How it fails**: projecting vertices with a perspective divide without clipping against the near plane produces
  false screen positions for geometry behind the eye and can select unrelated triangles or mark a backward triangle
  as contained.
- **How to detect it**: place the camera inside or just behind a mesh and drag a rectangle; compare query hits with
  the rendered picture. A triangle with a vertex at or behind the near plane shows the defect.
- **How to prevent it**: clip the triangle polygon against clip-space near (`z + w >= 0`) before the divide, reject
  non-positive `w`, and define `contained` only when all original vertices are in front of the near plane and inside
  the rectangle; cover both perspective and orthographic cases in `T2`.

### 6.2 P2 The query aims at a different frame than the picture

- **How it fails**: using the live camera while the picture shows a presented snapshot selects geometry shifted
  from where the rectangle was drawn, just as a ray pick aimed with a stale camera does.
- **How to detect it**: run a query in a test whose live camera differs from the presented snapshot and compare
  which triangle is hit under the rectangle.
- **How to prevent it**: build the region projection from `ToolContext::picker()`'s same snapshot source and reuse
  the `CameraSnapshot` present/live rule; `PickerTest.APickUsesThePresentedPicture` is the precedent, `T2` repeats
  it for regions.

### 6.3 P3 Node containment computed from a bounding box or only one placement

- **How it fails**: a node with a mesh entry referenced twice, or several entries, is reported enclosed when one
  visible placement is outside the rectangle, or placements under hidden and visible parents are conflated by model
  node index; the node result then disagrees with a triangle box over the same rectangle without an address reason.
- **How to detect it**: build a fixture with a node that has two entries or two placements, one inside and one
  outside (or one hidden and one visible), and compare Node `Enclosed` with the per-placement triangle hits.
- **How to prevent it**: resolve Node `Enclosed` only when every box-selectable placement has a
  `RegionGeometryResult` with `fullyContained == true` and at least one triangle; never project a node box
  separately and never derive placement visibility from a model-node index; test multi-placement, multi-entry,
  shared-node and parent/child fixtures in `T4`.

### 6.4 P4 Shared entries duplicate candidates or miss a hidden node

- **How it fails**: two nodes draw the same mesh entry; a naive loop pushes the same `TriangleRef` twice, a node's
  placement visibility is misread from the first scene node, or a hidden subtree contributes a candidate; a shared
  model node selected by index highlights or frames only its first scene-node occurrence, or `isModelNode` misses
  second occurrences and leaks a shared child's leaves into its parent's highlight.
- **How to detect it**: box-select a shared entry drawn by two nodes and assert the triangle set has one
  `(entry, triangle)` row; hide one parent and assert the hidden placement contributes nothing and cannot be
  confused with an outside-rectangle placement; select a shared model node and assert every recorded occurrence's
  own leaves are highlighted and all occurrence bounds are framed, and select a parent with a shared child and assert
  the child's non-first occurrence stays unhighlighted.
- **How to prevent it**: map geometry through `MeshScene::placementOf()`, use the placement-level visibility query
  shared with `MeshSelectionPopulation`, then sort and unique in the typed resolver; use
  `MeshScene::nodeOccurrences()`/`nodeOccurrenceBounds()` and include every recorded occurrence in `isModelNode()`;
  test both in `T3`, `T4` and `T7`.

### 6.5 P5 The gesture rectangle leaks into selection state or the overlay outlives cancels

- **How it fails**: updating selection during `onPress`/`onMove`, or leaving the overlay preview visible after
  Escape, focus loss, content replacement, deactivation or a tool swap, makes a cancelled gesture look committed
  and can leave a stale rectangle over a rebuilt scene.
- **How to detect it**: start a drag, cancel through each `Tool::CancelReason`, assert selection is unchanged and
  the overlay is hidden; replace the document during a drag and assert no selection change or overlay remains.
- **How to prevent it**: press changes nothing, `onMove` changes only the preview value, only `onRelease` beyond
  the slop calls `selectInRegion()` once, and every cancel path clears the preview and leaves the tool unchanged; a
  running gesture is cancelled before any other view mutation; test `T9` and `T10`.

### 6.6 P6 Box selection accidentally inherits the Node-mode triangle chord

- **How it fails**: a Ctrl-drag in `Node` domain is routed through the click chord path and selects triangles while
  the UI says Node, or pressing `1`/`2` during the drag changes the domain between press and release.
- **How to detect it**: in Node domain, Ctrl-drag a rectangle over triangles and assert node selection changes, not
  triangle selection; send a domain digit while captured and assert the captured target remains.
- **How to prevent it**: the tool captures the target domain at press and the request carries it explicitly;
  modifiers map only through `selectionModeFor()`, the tool consumes all non-Escape keys while captured, and the
  resolver never runs the click chord; test `T8`.

### 6.7 P7 The persistent Box tool leaves no way to orbit

- **How it fails**: the Box tool owns the bare left button for as long as it is active, so a user who reaches for
  left-drag orbit gets a rectangle instead and cannot turn the model without leaving the tool; a click can also be
  swallowed if the tool claims a press it later cancels without falling through to the click.
- **How to detect it**: with the Box tool active, Alt+left-drag and assert the camera moved and no preview opened;
  with the Click tool active, drag with no modifier and assert the camera orbits as before; in the Box tool, press
  and release inside the slop and assert ordinary click selection.
- **How to prevent it**: the tool declines a left press carrying Alt (`Claim::None`), so the camera manipulator's
  left-drag rotate (`graphics-navigation.md` F1) receives it unchanged; middle/right-drag pan and the wheel zoom are
  unchanged in both tools; the Click tool keeps the default left-drag orbit; a Box release inside the slop runs the
  click path; test `T9`. A navigation statement without a modifier (making left-drag always box selection) stays
  rejected (`D5`). Concurrent navigation on another button is governed by the router's per-button rule (`R8`), not
  by this gesture.

### 6.8 P8 The overlay becomes pickable or is lost when the chain is rebuilt

- **How it fails**: drawing the rectangle in the content scene lets `pick()` hit it or the highlight layer mask miss
  it; adding it to a viewer chain outside the product's rebuild path leaves it stale or drops it when the viewer
  replaces the chain; calling `setPassEnabled`/apply per gesture costs frame-interval commits; or destroying the
  overlay content leaves the borrowed chain row dangling.
- **How to detect it**: pick through the rectangle region while a gesture runs; rebuild the viewer chain (document
  reload/edit) and start another box gesture, then inspect overlay visibility and pass row lifetime.
- **How to prevent it**: keep the overlay on a `PassStage::Overlay` pass at the top HUD order with draw-over
  attachments and depth disabled, outside the content scene and pick mask; have the view re-declare it after every
  chain install/rebuild it causes and lazily restore it when choosing the Box tool or a preview sees a viewer-rebuilt
  chain, keep the pass
  declared with empty geometry when idle, clear the row's borrowed content before destroying/replacing the overlay,
  and treat host chain takeover as dropping the product overlay; test `T11` and `T12`.

### 6.9 P9 Querying every move makes a drag scale with scene size

- **How it fails**: calling `pickRegion()` in `onMove` to paint live candidate highlights makes a large mesh's drag
  cost O(triangles) per pointer event, freezing the UI on a frame the user did not release.
- **How to detect it**: measure move-event frame time with a large mesh and a visible drag; any query calls during
  move are visible in a counter/perf trace.
- **How to prevent it**: run the query only in `onRelease` after the slop; the overlay reads the preview value only.
  Live preview is deferred (`D7`) and would need throttling and a separate cost decision.

### 6.10 P10 Pixel-unit drift or a degenerate rectangle selects wrong elements

- **How it fails**: converting the rectangle with a device-pixel ratio twice, using window coordinates while the
  picker expects the event extent, or passing an inverted or non-finite rectangle produces a shifted or accidental
  selection; a vertical drag can silently become an empty selection.
- **How to detect it**: drag in both directions and at a non-unit DPI; a vertical/horizontal drag must not silently
  become an empty selection, and a tiny drag inside the slop must behave as a click.
- **How to prevent it**: construct and normalize the rectangle once from `MouseEvent` event-unit coordinates at the
  product request boundary, reject non-finite rectangles, keep the query free of DPR conversion, define a zero-axis
  rectangle as a closed line for `Crossing` (never `Enclosed`), draw the overlay from the same normalized value
  through the chain's one logical-to-device layout conversion, clear the outline when a preview has no drawable
  extent, and share `kClickSlopPixels` for click/drag separation; test `T1`, `T8`, `T10` and `T11`.

### 6.11 P11 A mode switch greys out with the content, leaving a checked tool disabled

- **How it fails**: gating the tool commands on what the scene currently shows greys the Box Select button while it
  is the checked tool (for example with every node hidden), so the radio group shows a disabled active tool and the
  user cannot reach a tool that would work again as soon as content returns.
- **How to detect it**: with the Box tool active, hide every visible placement and query both tool commands'
  availability; both stay available and the Box button stays checked.
- **How to prevent it**: the tool is view state, so `box_select`/`click_select` refuse only without a mesh view;
  what the box can actually address stays the box-selectable placement population the resolver reads (§2.4); test
  `T13`.

### 6.12 P12 A declared overlay row draws nothing while its content scene is unpublished

- **How it fails**: a frame draws a scene's publication and never its live tree, so an overlay row whose content
  scene was never published draws nothing and reports `engine.compile.unpublished_scene` once. The outline geometry,
  the pass row and the material can all be correct while the rectangle stays invisible: the row is declared but no
  publication exists for it.
- **How to detect it**: render a frame after a preview edit and compare the overlay content's `publishedSnapshot()`
  with the live outline, or look for the `engine.compile.unpublished_scene` diagnostic naming the
  `meshstudio.region_overlay` pass. A test that inspects only the live outline stays green while nothing is drawn.
- **How to prevent it**: the overlay implements `FrameUpdate` and `onFrame()` posts `content_->publish()`, the same
  shape as the built-in HUD overlays; the chain's `update()` - run by `SceneView::update` and
  `SurfaceWindow::renderFrame` before the frame is built - is the one place the publication is posted. Do not add a
  publish call to each preview setter, and do not hand the scene to `addOwnedScene()`.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Add `BoxSelectionOperation { Select, Toggle, Deselect }` or new `SelectionMode` values | Duplicates the four-verb set algebra and splits click/box semantics (`G1`, `G6`); box application must be the existing mode | this page §2.2 |
| D2 | Let `graphics::Picker::pickRegion()` return model nodes/triangles or accept `SelectionDomain` | Gives the renderer product identity and selection vocabulary, inverting the layering (`G2`, `G13`); return geometry facts and map in the product | this page §2.3 |
| D3 | Sample a grid of rays or call `pick()` per element | Cost scales with pixels or elements, can miss triangles between samples, and duplicates projection/clipping logic (`G10`, `G1`); use one region query | this page §2.3 |
| D4 | Select nodes by projecting their world bounding boxes | Bounding boxes include empty space and disagree with triangle selection, creating two geometric answers (`G4`, `N2`); derive nodes from the same triangle facts | this page §2.4 |
| D5 | Make left-drag always box selection | Removes the established left-drag orbit for every user and forces a second navigation binding (`G3`, `G6`); the persistent Box tool keeps the orbit reachable through the explicit Alt+left statement (§2.6) | this page §2.6 |
| D6 | Intercept mouse events in a Qt widget/filter and paint a child widget overlay | Creates a second input route and projection owner, and native surface stacking is not a reliable child-widget canvas (`G1`, `G2`, `G7`); use the tool router and a HUD overlay pass | this page §2.6, §2.7 |
| D7 | Query and preview candidates on every move | Per-move scene cost with no current consumer (`G8`, `G10`); release-only query, overlay shows geometry only | this page §2.7, §6.9 |
| D8 | Add an outside-of-rectangle complement population now | No consumer yet (`G8`); existing `invert_selection` covers whole-selection complement, and an `Outside` population can be added to the resolver later without changing selection state | this page §1.3 |
| D9 | Store box-selected flags on the model or record box selection in undo | Selection is view state by the product boundary; model flags would dirty content and duplicate selection ownership (`G13`, `G14`) | this page §2.5 |
| D10 | Declare the product overlay as a `PipelineRecipe`/`ViewStyle` field | Makes the generic viewer know a product selection feature (`G2`, `G13`); keep the recipe generic and let the product view declare its overlay row on the chain it owns in MeshStudio | this page §2.7 |
| D11 | Rename `MeshPickTool` to `MeshSelectionTool` | Reverses the recorded "tool is named for what it does (reports a pick); selection stays the view's word" decision and creates a second selection owner (`G1`, `G4`, `G12`); keep the tool and let it report the gesture | this page §2.6 |
| D12 | Publish the overlay scene from `setPreview()`/`clearPreview()`, from the view, or through `addOwnedScene()` | Hand-placed publish calls repeat the one frame hook the graphics HUD overlays use, a publish inside an edit batch answers `InsideBatch` and nothing else would post the edit, `addOwnedScene()` claims an ownership the overlay already holds, and a view-side publish invents a second writer (`G1`, `G4`, `G14`) | this page §2.7, §6.12 |
| D13 | Keep the one-shot armed gesture (arm, drag once, disarm) | Each box needs a re-arm and the button can never show a checked state, while the user's need is a mode; the persistent tool pays the held orbit off with one modifier rule (Alt+left) and no graphics change (`G3`, `G4`, `G8`) | this page §2.6 |
| D14 | Make the set operation (`SelectionMode`) a persistent status-bar mode | It is the per-action algebra of the modifiers (`selectionModeFor()`); a sticky default would need a precedence rule against Shift/Ctrl and has no consumer, and the status bar already shows the domain (`Selection mode`) and the tool (`Selection tool`) (`G4`, `G6`, `G8`) | this page §2.8 |

## 8. Tests and Acceptance

All criteria are covered by the cases below.

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | Region query returns intersecting triangles with correct `contained` flags for a pixel rectangle, treats boundary contact and zero-axis lines consistently, and rejects non-finite rectangles. | `RegionPickerTest.ReportsIntersectingAndContainedTrianglesInDeterministicOrder` |
| T2 | Perspective, orthographic, near-plane crossing, behind-camera, presented-snapshot, logical-extent, hidden-node and layer-mask cases agree with `pick()`. | `RegionPickerTest.ClipsTheNearPlaneAndNeverContainsABehindCameraTriangle`, `RegionPickerTest.SupportsOrthographicAndPerspectiveContainedTriangles`, `RegionPickerTest.UsesPresentedSnapshotExtentLayersVisibilityAndInstances` |
| T3 | Triangle candidates match Crossing/Enclosed hits, shared-entry deduplication, placement-contract triangle ordinals and visible-population filtering; hidden subtrees, zero-opacity leaves and contract-violating placements contribute nothing; availability uses the same population predicate. | `MeshRegionSelectionTest.TriangleCandidatesFilterRuleDeduplicateSharedEntriesAndRespectThePlacementContract`, `MeshRegionSelectionTest.ZeroOpacityPlacementsLeaveTheBoxSelectablePopulation`, `MeshRegionSelectionTest.PlacementMappingGateIsSharedWithAvailabilityAndResolution` |
| T4 | Node candidates follow any/all box-selectable placements, hidden/visible shared-node placements, multi-entry nodes, parent/child independence, zero-opacity and empty/line-only nodes; all results sorted/unique. | `MeshRegionSelectionTest.NodeCandidatesAggregateAnyOrAllVisibleTriangleBearingPlacements`, `MeshRegionSelectionTest.ZeroOpacityPlacementsLeaveTheBoxSelectablePopulation` |
| T5 | Resolver returns identical sets for reordered/duplicate scene traversal inputs and never mutates model, scene or visibility. | `MeshRegionSelectionTest.ResolutionIsDeterministicAndNeverMutatesItsInputs` |
| T6 | Replace/Add/Toggle/Remove on Node and Triangle domains follow the shared semantics including exclusive-group clearing and Node-mode chord state; Remove keeps the domain, empty Replace leaves the target empty. | `MeshBoxSelectionTest.SelectInRegionAppliesAllModesAndTheSharedExclusiveDomainRules` |
| T7 | `selectInRegion()` routes through one `context.picker()` query and `applySelectionChange()`: highlights, signals, summary, frame request, clean document and no undo entry; shared node selection highlights every recorded occurrence without leaking a shared child into its parent, quad placements map their triangulated ordinals, and framing (including `frameNode()`) covers every occurrence of a shared node. | `MeshBoxSelectionTest.SelectInRegionRefreshesHighlightsSignalsAndLeavesTheDocumentClean`, `MeshBoxSelectionTest.SharedNodeBoxSelectionHighlightsEveryOccurrence`, `MeshBoxSelectionTest.ParentBoxSelectionDoesNotLeakSharedChildHighlights`, `MeshBoxSelectionTest.BoxSelectionUsesTriangulatedQuadOrdinalsAndEnclosesTheNode`, `MeshFramingTest.SharedNodeSelectionFramesEverySceneOccurrence` |
| T8 | A Box-tool click within slop behaves as click; drag beyond slop selects once; the tool stays Box after click and drag; modifiers map to modes; Node mode Ctrl-drag selects nodes; digits do not switch the captured domain; preview value matches commit and `resolveBoxPreview()` is the shared pure predicate. | `MeshBoxSelectionTest.GestureClaimsReleaseSlopModifiersDomainAndPreviewAgree` |
| T9 | Click-tool left-drag orbits; a Box-tool box drag itself does not move the camera and stays active for a second drag; an Alt+left press in the Box tool reaches navigation and orbits without opening a box; a concurrent right/middle navigation drag follows router per-button rules and the release query uses the picture at release. | `MeshBoxSelectionTest.NavigationStaysTheDefaultAndACapturedBoxDragDoesNotMoveTheCamera`, `MeshBoxSelectionTest.ABoxGestureRunsBesideAnInFlightNavigationDrag` |
| T10 | Escape, focus loss, content change, external selection/domain/visibility mutation and deactivation cancel without selection mutation, clear the overlay and leave the selection tool unchanged; Escape with no gesture clears a non-empty selection in one press; Escape cancels an armed Click-tool press (the router's running gesture) without clearing the selection and the cancelled press's release commits nothing, while a digit pressed during the armed press does not switch the target domain. | `MeshBoxSelectionTest.EveryCancelPathClearsThePreviewKeepsTheToolAndChangesNoSelection`, `MeshBoxSelectionTest.EscapeCancelsAnArmedClickPressAndViewChordsWaitForTheRelease` |
| T11 | Overlay shows the normalized rectangle only beyond slop, encodes rule by border style and mode by tint at the top HUD order, is hidden after every terminal and for a degenerate point preview without stale geometry, is not pickable and does not need a pass commit per gesture; its `FrameUpdate::onFrame()` publishes the content scene - an idle publication on the first update, a new revision after each preview edit and clear, and the previous revision when nothing moved. | `MeshBoxSelectionTest.OverlayTracksRuleModeAndSurfaceLifetime` |
| T12 | Overlay is declared again after the viewer chain is rebuilt by the view, is restored lazily after a generic viewer recipe rebuild on choosing the Box tool or the next preview, is cleared before content destruction and is dropped with the product picture on host chain takeover without a dangling borrowed row. | `MeshBoxSelectionTest.OverlaySurvivesContentRebuildAndDropsWithTheProductPicture`, `MeshBoxSelectionTest.OverlayIsRestoredAfterAViewerRecipeRebuild` |
| T13 | `box_select`/`click_select` stay available as view state when nothing is box-selectable (all hidden, structural or line-only models), are withheld by product policy with no button or shortcut, and the `B` shortcut never falls through when withheld. | `MeshBoxSelectionTest.SelectToolCommandsToggleAndStayAvailableAsViewState`, `MeshBoxSelectionTest.ShortcutsAndRibbonBindTheOneBoxSelectAction`, `MeshStudioRibbonTest.ACommandTheProductHidesGetsNoButtonAndAnEmptyGroupDropsTheTab` |
| T14 | The View tab `Select` group's Click and Box Select buttons are checkable, mirror the current view's `selectionTool()` and move with it; the status-bar `Selection tool` menu lists both tools, a pick switches the view's tool and external changes move its check; `B` toggles Box and `click_select` selects Click with no document mutation. | `MeshBoxSelectionTest.SelectToolRibbonButtonsReflectAndSwitchTheViewTool`, `MeshBoxSelectionTest.SelectToolStatusItemFollowsTheViewToolAndMenuPicksSetIt`, `MeshBoxSelectionTest.ShortcutsAndRibbonBindTheOneBoxSelectAction`, `MeshStudioRibbonTest.AddsTheEditAndViewTabsAfterTheShellsRenderTab`, `MeshShortcutTest.MeshStudioInstallsTheProductShortcutsOnTheWindow` |

Commands used for verification:

- `./build/bin/test_graphics --gtest_filter='RegionPickerTest.*:PickerTest.*'`
- `QT_QPA_PLATFORM=offscreen ./build/bin/test_gui --gtest_filter='MeshBoxSelectionTest.*:MeshRegionSelectionTest.*:MeshSceneTest.*:MeshShortcutTest.*:MeshStudioRibbonTest.*'`

## 9. Status and Evolution

### 9.1 Current status

Implemented. F1-F6 are in the tree: `Picker::pickRegion()` and its geometry facts; the headless
`MeshRegionSelection.hpp` resolvers over the visible triangle-bearing placement population; `MeshRenderView`'s
selection application, cancellation paths and persistent `SelectionTool` view state; `MeshPickTool`'s click and box
gestures from that tool (Alt+left press declined to navigation); the `MeshRegionOverlay` HUD row on the product chain
(a `FrameUpdate` publishing its content scene in `onFrame()`); and the command-bound selection-tool actions:
`click_select`/`box_select`, the checkable View tab `Select` group, the `B` toggle, and the status-bar `Selection
tool` menu (`MeshSelectionToolStatusPresenter`) with icons and translations. Shared-node selection
highlights/frames every scene-node occurrence, and the box-selectable population predicate includes folded opacity
and the single-triangle placement contract. The click, navigation, selection commands, highlights and context menus
keep their existing paths and tests.

### 9.2 Known gaps and backlog

- `M20` remains open only for selection grow/shrink (which needs derived adjacency `M10`); box selection has no
  open backlog item.
- No backlog item remains for this feature: `MeshPickTool` is the first press-claiming tool, `Picker::pickRegion()`
  is the region query, and the navigation statement is the persistent selection tool's Alt+left rule (the default
  `Click` tool keeps left-drag orbit; the Box tool owns the bare left button and declines an Alt press to the
  manipulator; another button's navigation drag continues per the router's per-button rule).
  `graphics-interaction.md` records the same settled facts.
- Deferred extensions named above: live candidate preview, lasso/volume selection, outside-of-rectangle population,
  occlusion-aware selection and the point-cloud/batch seams in §2.9. None gets an API or a command before its
  trigger; a sticky per-action `SelectionMode` is rejected (`D14`).

### 9.3 Compatibility and migration

- All additions are additive for callers: `Picker::pickRegion()` is a new query with new result types;
  `MeshRegionTypes.hpp`, `MeshRegionSelection.hpp` and `MeshRegionOverlay.hpp` are new product-local headers;
  `MeshRenderView` gains new methods and one signal without changing existing selection methods or signals;
  `MeshScene`/`MeshSelectionPopulation` gain placement-level visibility, mapping and population queries plus
  occurrence accessors for shared-node highlight/framing (occurrences that own or enclose a placement); the
  first-occurrence-only framing accessor is removed, and `MeshRenderView::frameNode()` / `selectionFrameBox()` use
  `nodeOccurrenceBounds()`.
- `MeshPickTool` keeps its name and file; its original two-argument constructor remains, callbacks are additive, and
  it gains the persistent-tool press decision (Alt+left navigation) and the box gesture without changing the tool
  protocol or becoming a selection owner. `MeshRenderView` replaces the one-shot arming facade
  (`armRegionSelection`/`cancelRegionSelection`/`isRegionSelectionArmed`/`regionSelectionArmedChanged`) with
  `selectionTool()`/`setSelectionTool()`/`selectionToolChanged` and `cancelRegionGesture()`, and the product adds
  `SelectionTool`, `MeshSelectionTool.hpp`, `click_select` and `MeshSelectionToolStatusPresenter`. Existing click
  tests remain the compatibility net.
- No document format, undo, serialization or selection-address change is involved. Existing selection commands,
  their availability and their bindings remain unchanged; `click_select` is additive, `box_select` now toggles the
  view's tool, and `B` stays the product shortcut for it.
- A future host with a different 3D view can reuse `Picker::pickRegion()` directly; it does not need MeshStudio's
  tool, resolver or overlay because those are product policy.

## 10. References

### 10.1 Code

- `src/viz/graphics/sdk/vine/graphics/Picker.hpp`, `src/viz/graphics/src/Picker.cpp` - ray and line pointer queries
  and the region query (`RegionTriangleResult`, `RegionGeometryResult`, `pickRegion()`).
- `src/viz/graphics/sdk/vine/graphics/CameraSnapshot.hpp` - presented picture and `screenRay()`.
- `src/viz/graphics/sdk/vine/graphics/Tool.hpp` and `InputRouter.hpp` - press claims, per-button ownership, slop,
  capture and cancel reasons.
- `src/viz/graphics/sdk/vine/graphics/SceneView.hpp` - active tool slot and live `ToolContext`.
- `src/viz/graphics/sdk/vine/graphics/PassChain.hpp`, `FrameUpdate.hpp` - `addOverlay()`, HUD pass declarations and the
  overlay's per-frame publishing hook.
- `src/fw/appfw/sdk/vine/appfw/Selection.hpp` - `SelectionMode`, `selectionModeFor()` and change values.
- `src/apps/meshstudio/plugins/meshstudio/src/MeshRenderView.hpp` - view selection state, `handlePick()`,
  `applySelectionChange()` and signals.
- `src/apps/meshstudio/plugins/meshstudio/src/MeshSelection.hpp` - domain sets and batch selection methods.
- `src/apps/meshstudio/plugins/meshstudio/src/MeshSelectionPopulation.hpp` - visible population and hidden pruning.
- `src/apps/meshstudio/plugins/meshstudio/src/MeshScene.hpp`, `MeshHighlight.hpp`, `MeshFraming.hpp` - placed geometry
  and leaf mapping, all-occurrence highlight and selection framing.
- `src/apps/meshstudio/plugins/meshstudio/src/MeshVisibility.hpp` - hidden-node state and visible traversal.
- `src/apps/meshstudio/plugins/meshstudio/src/MeshPickTool.hpp`, `MeshSelectionTool.hpp`, `MeshShortcuts.hpp` - pick
  tool with the persistent selection-tool press decision and box gesture, the `SelectionTool` value/table and the
  product shortcut mechanism.
- `src/apps/meshstudio/plugins/meshstudio/src/MeshRegionTypes.hpp`, `MeshRegionSelection.hpp`,
  `MeshRegionOverlay.hpp` - value vocabulary, typed resolver and HUD overlay.
- `src/apps/meshstudio/plugins/meshstudio/src/commands/BoxSelectCommand.{hpp,cpp}`,
  `commands/ClickSelectCommand.{hpp,cpp}`, `MeshStudioRibbon.cpp`, `MeshSelectionToolStatusPresenter.{hpp,cpp}`,
  `res/icons/click_select.svg`, `res/icons/box_select.svg` - the tool actions, the View tab `Select` group's checkable
  buttons and the status-bar `Selection tool` menu.
- `tests/test_graphics/RegionPickerTest.cpp`, `tests/test_gui/MeshRegionSelectionTest.cpp`,
  `tests/test_gui/MeshBoxSelectionTest.cpp` - the feature's headless and view acceptance cases.

### 10.2 Documents and ADRs

- `graphics-interaction.md` §2.3 / §2.5 / §3.1.3 / §9.4 - press claims, per-button routing, the `Picker` queries,
  tool-owned presentation and the first press-capturing tool.
- `appfw-selection.md` §2.1-§2.5 - selection mechanics, visible population and the framework/product boundary.
- `appfw-render-view.md` §2.4 / §2.5 / §2.8 / §3.1.5 / §3.1.11 - input route, chain/recipe lifetime, overlays and
  business selection.
- `appfw-command-binding.md` §2.13 - generic GUI menu entries and command-bound actions.
- `meshstudio-workbench.md` §2.4 / §2.5 / F5 / F12 / F13 / F17 - View tab selection commands, availability,
  selection menus and window shortcuts.
- `meshstudio-editing.md` §2.2 - element selection, box selection and the Node-mode triangle chord.
- `appfw-selection.md` §1.3 / §9.2 - selection mechanics and the picking boundary.
- `appfw-status-bar.md` §2.1-§2.3 / §2.8 and `appfw-selection.md` §2.11 - status-bar zones/items and the shell's
  selection presenter the product selection-tool presenter mirrors.
- `appfw-render-view.md` §2.4 / §3.1.5 - input routing and the product-owned HUD overlay path.
- `../backlog/meshstudio.md` `M20` (remaining grow/shrink only).

### 10.3 External Sources

- AutoCAD window/crossing selection convention: drag direction distinguishes enclosed (window) and touching
  (crossing) selection, with solid versus dashed visual feedback.
- Blender box select: a modal rectangle gesture with confirm/cancel and modifier variants; the product gesture
  follows the same capture-and-cancel shape and the Box tool is a persistent mode like Blender's Box Select tool.
- Maya and MeshLab marquee selection: rectangle selection over a 3D viewport is a screen-space query plus product
  element mapping, not a renderer selection state; Maya's Alt+left-drag orbit is the convention behind the Box
  tool's Alt navigation statement.
