# Review 58 — graphics module: SDK contracts, cache keys and frame-lifetime audit

Dated: 2026-12-23. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/graphics-*.md` and each public header.

Status (2026-12-23): every accepted finding is fixed in this batch. No public SDK API or ABI changed, no
`gfx_backend_vk` file changed, and `test_graphics` grew from 804 to 826 cases (826 pass).

Scope: `src/viz/graphics/sdk/vine/graphics/**` and `src/viz/graphics/src/**` (excluding the Vulkan backend),
plus `tests/test_graphics/**`. Three read-only audits covered the SDK headers, scene/content, and frame/engine
paths; each finding was re-checked against the implementation and tests before editing.

## 1. Defects fixed

### 1.1 Frame lifetime and session shape

- **Engine expansion order** (`EngineFrame::OrderedPass`): the content half's `engine_order` carried only a pass
  slot index while the engine half indexed the dense `description.passes` by a counter. A silent pass before a
  drawing pass (an enabled pass that issues nothing, which still has a description entry) misaligned every later
  entry and left drawing passes unexpanded. `OrderedPass { slot, entry }` carries both indices; test
  `RenderEngineTest.ADrawingPassAfterAPassThatIssuesNothingStillExpands` (in `GraphicsTest`).
- **Publication lifetime** (`FrameResources::FramePublication`): a publication row kept a borrowed
  `RenderPass*` and was not cleared when a shape change removed/re-pointed the pass, so a later host `resolve()`
  read through a freed node. The row now stores the output name (`String`) and `clearPublications()` runs on every
  shape change and owner take-back. Test: `PlanTest.ARemovedPassStopsResolvingItsPublicationBeforeTheNextFrame`.
- **Scoped plan inputs**: a sibling's PASS name was added to `external` names even though runtime inputs resolve
  only through publication/output names, accepting a plan that could never resolve. Only sibling output names are
  external now. Test: `PlanTest.AScopedPlanReadsASiblingsOutputNameNotItsPassName`. The stale header sentence that
  claimed a scoped plan refuses another owner's same name was corrected: the table's identity is `(owner, name)`
  and two views may each state their own `"main"`.
- **Device swap** (`RenderEngine::setDevice`): replacing a device now applies deferred take-backs, releases
  transients to the old device, detaches the borrowed surface target and clears `initialized_`, so a new device
  never receives the old target and `frame()` answers `NotInitialized` until `initialize()` attaches again.
  Test: `RenderEngineTest.ADeviceChangeDetachesTheOldSurfaceAndNeedsAnotherInitialize`.
- **Dropped view chain** (`SceneView::setChain(nullptr)`): a chain built with the view as owner does not clear its
  rows in its destructor, so dropping it now calls `clearOwnedBy(this)` at once. `RenderArea::hasPresentation()`
  resolves the live presenting pass instead of returning true for any view pointer. Tests:
  `SceneViewTest.AViewDrawsThePipelineItAdopted`, `RenderAreaTest.ADroppedChainStopsPresentingAndTakesItsRowsBack`.
- **Surface size cache** (`SurfaceLedger`): the applied-size key was only width/height, so binding a new target of
  the same extent never received a resize. It is keyed by target identity as well; `RenderArea::bindTarget` clears
  the applied cache when the target changes; repeated `initialize()` with no area no longer re-requests the device
  target. Tests: `RenderAreaTest.ANewlyBoundTargetAtTheSameSizeReceivesTheFramesSize`,
  `RenderAreaTest.ARepeatedInitializeKeepsTheDeviceTargetItWasGiven`,
  `RenderEngineTest.ARepeatedInitializeKeepsTheDeviceTargetItWasGiven`.
- **Transient depth edges** (`SessionShape::resolveTransientTarget`): an explicit target received `depth_view` at
  adoption, while a transient target (created only by compile) ignored it and its conflict check. Compile now
  applies a valid/invalid engaged view to the resolved transient and refuses a second, different declaration once
  per pair (first stands). Test:
  `DepthViewTest.ATransientTargetReceivesAndRefusesDepthEdgesAtCompile`.
- **Runner wait** (`FrameRunner::run`): the documented "returns when the job ran" contract used the bounded
  `wait()` (5 s default) and ignored the answer; it now calls `waitIdle()`.

### 1.2 Commit order and layout

- **Resize atomicity** (`PassChain::resize`): named targets were resized before the restated shape was committed,
  so a refused plan left targets at the new size while the rows kept the old rectangle. The commit now runs first
  and targets are resized only on `Applied`. Test:
  `ChainRegistrationTest.ARefusedResizeLeavesEveryNamedTargetAtItsSize`.
- **Background switch atomicity** (`BuiltinPipeline::setBackgroundMap`): the material map was installed before
  `setPassEnabled`; a refused switch left the map changed while the flag stayed off. The enable commit now runs
  first and the material changes only on success. Test:
  `PassChainTest.ARefusedBackgroundSwitchLeavesTheMaterialUntouched`.
- **Small surfaces** (`AxisGizmo::onSurfaceResized`, `FpsOverlay::onSurfaceResized`): AxisGizmo clamped only by
  height and could push a square box outside a narrow surface; both now clamp by both axes / clear to a zero-area
  viewport when margins cannot fit or the surface is degenerate. Tests:
  `AxisGizmoTest.ASurfaceTooSmallForTheBoxNeverYieldsANegativeViewport`,
  `FpsOverlayTest.TheReadoutCameraIsShapedForTheBoxItDrawsInto`.

### 1.3 Routing and content caches

- **Router terminal/ownership** (`InputRouter`): a `ToolPending` release beyond slop without any move now cancels
  the armed tool once (`Abandoned`) before replaying navigation; `onMove` now routes a captured tool gesture and a
  navigation drag on different buttons independently and does not hand motion to navigation for a button owned by
  nobody. Tests: `InputRouterTest.AReleaseBeyondSlopWithoutMotionCancelsTheArmedClick`,
  `InputRouterTest.AToolGestureAndANavigationDragEachSeeTheMotion`,
  `InputRouterTest.AButtonOwnedByNobodyIsNeitherHoverNorANavigationMove`.
- **Hidden root publication** (`ScenePublisher`): collect and row building now treat a hidden root like a hidden
  scene, so the empty publication is steady (`Unchanged`) instead of rebuilding every frame. Test:
  `RenderEngineTest.AHiddenRootPublishesAnEmptyPictureAndStaysSteady`.
- **Scene opacity** (`ScenePublisher::ensureRows`): the baked `parent_opacity` is now part of the rebuild
  predicate, so a scene-level opacity edit re-folds rows through their transforms instead of using the baked old
  factor. Test: `SceneContentCacheTest.ASceneOpacityEditRefoldsThroughTheContentTransforms`.
- **Root identity and picking** (`Scene::setRoot`, `RayIntersection`): re-stating the same node as root now detaches
  it when it has been parented elsewhere; picking requires a parentless root as well. Test:
  `RayIntersectionTest.ASceneWhoseRootMovedUnderAnotherTreeHasNoPictureToPick`.
- **Memo/cache keys**: `DrawListMemo` keys the full `Viewport` (origin as well as extent) for viewport-sensitive
  lists (`SelectTest.AViewportSensitivePlacementDistinguishesTheViewportOrigin`); `Geometry::LocalBoundsCache`
  includes the position channel's component count (`SceneTest.TheLocalDataBoxCacheKeysOnTheChannelStride`);
  `DrawListDiff` compares `program_description` (`SelectTest.TheDrawListDiffSeesAChangedProgramDescription`);
  `SnapshotSource` returns the shared empty list for an empty snapshot.
- **Same-value setters**: `Node`, `StateNode` state setters and `AutoTransform` fact setters return without
  announcing/rebuilding when the value is unchanged, preserving publication epochs and placement identity. Tests:
  `NodeTest.ReStatingTheSameValueIsNotAContentChange`,
  `StateNodeTest.ReStatingTheSameValueIsNotAContentChange`,
  `AutoTransformTest.ThePlacementKeepsItsIdentityUntilItsOwnFactsChange`.
- **Orthographic rays** (`CameraSnapshot::screenRay`): perspective vs orthographic is decided from the projection
  matrix (bottom row) instead of an "is the eye on the ray" geometric guess; an orthographic centre pixel now starts
  on the near plane like every other pixel, not at the eye. Test:
  `CameraSnapshotTest.TheSnapshotsRayIsTheCamerasOwnRay`.
- **Plans and validation details** (`Plan.cpp`): `InvalidTarget` now says whether the missing payload is an
  explicit null target or an empty transient name, and `Plan.hpp` lists all validation codes. Test:
  `PlanTest.AnExplicitTargetThatNamesNothingIsRefused`.

## 2. Documentation and clarity corrections

- `FrameContext::renderWidth()/renderHeight()` now truncate (`static_cast<int>(logical * ratio)`), matching
  `detail::toDeviceSize` / `EngineCompile`; design page and test updated (fractional 201x101 @1.5 -> 301x151).
- Corrected SDK contracts: `RenderFrameExecutor.hpp` (executor keeps the scheduler's order; `light_values` is owned,
  no dependency reordering), `FrameTable.hpp` (one schedule, not reorderable), `RenderDevice.hpp` (diagnostics are
  per-route, own route vs borrowed engine routes), `BuiltinShaders.hpp` (shading modes are program overrides over
  many built-in programs), `Texture.hpp` / `ImageInput.hpp` / `Sampler.hpp` (imported textures are pass inputs; an
  absent sampler equals `Sampler{}`), `RenderPass.hpp` (adopted depth view/invalid form and clear scope over the
  whole attachment), `AxisGizmo.hpp` (depthOnly clears the attachment, not the box), `Plan.hpp` (live checks and
  `InvalidTarget` semantics), `Readback.hpp` / `RenderDevice.hpp` (covered device invariants vs public value
  fields), `Topology.hpp` (built-in point size comes from `vn_draw.params.y`).
- Corrected stale internal/public prose: removed the undefined `buildContentHalf()` declaration and old comment,
  fixed `unpublish()` to say host binding only, frame-context frame id, area-size attach path, `RenderEngine.hpp`
  duplicate/unused comments, `OutputRegistry.hpp`, `Material.hpp`/`AxisGizmo.hpp`/`FpsOverlay.hpp` stale method
  names, `ScenePublisher`/`SceneRows`/`SnapshotSource`/`DrawListBake` descriptions, and the `SceneRows` design note.

## 3. Verified

- `test_graphics`: 826 cases / 85 suites, 826 pass (the baseline's flaky timing case was green on repeated runs).
- Static gates green: `check_include_hygiene`, `check_api_style`, `check_export_annotations`, `check_ai_docs`,
  `check_design_docs`, `check_doc_symbols`, `check_cross_refs`, `check_comment_blocks`, `check_header_symbols`,
  `check_public_docs`, `check_diagnostic_formats`, `check_vk_exposure`.
