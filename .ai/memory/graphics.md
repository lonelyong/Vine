# graphics — current-state notes

> **Working notes** (§1–§6): mechanisms, criteria, traps and evidence, plus “why it was decided that way” — some of them measured against the retired backend, whose own record is
> `.ai/design/vsg-backend.md`; the dated sections below them are the build record. The design docs are in `.ai/design/`, and **the only to-do list** is `.ai/backlog/graphics.md`.
> The shipped backend's contract is `.ai/design/vk-backend.md`; the retired backend's record is `.ai/design/vsg-backend.md` with its trap catalogue in `vsg-pitfalls.md`.

## 1. Layering and one frame

- **Shared ownership uses `sptr` / `wptr` (2026-12-19, `.ai/design/base-shared-ownership.md`)**: `intrusive_ptr` / `RefCounted` / `weakRef` are gone; `vn::make_shared<T>` creates objects and keep-alive is the caller's `const sptr<T>& self` parameter when an object must survive a handler; `RenderEngine` is the host-owned root, its public verbs take no `self` guard, and only its weak-handle factories (`passes(self)` / `outputs(self)` / `diagnostics(self)` / `createArea(self)`) take the caller's handle to mint a `wptr` (`graphics-threading.md` 2.21 / 2.23). `Lease.hpp` is deleted too: a cache entry that needs liveness without ownership holds a `wptr` and asks `expired()` / `lock()`. `VN_RENDER_BACKEND_ABI_VERSION` is 47u; appfw plugin ABI is 51u.
- **No per-type pointer aliases (2026-12-19)**: every `XxxPtr` alias in the graphics SDK headers and appfw `UserIOPtr` is removed, as is the dead `VN_DEFINE_PTR` macro in `core_global.hpp`; public signatures spell `sptr<T>` / `sptr<const T>` / `rptr<T>` directly. `scripts/check_api_style.py` rule E refuses a new `XxxPtr` alias.
- SDK: `src/viz/graphics/sdk/vine/graphics`; shipped backend: `src/plugins/gfx_backend_vk` (`include/vine/backend_vk/{internal,shell,support}` + `src/internal`).
- **The SDK defines the contract; the backend owns its device state (2026-12-20; `ADR-2026-12-20-backend-mechanisms-belong-to-the-backend.md`)**: the frame gate, device clock / frame timeline, retirement queue, target plan, refusal draft and the pipeline-key half of `DrawState` live in `include/vine/backend_vk/internal/` + `src/internal/` (namespace `vn::backend_vk`, `VN_BACKEND_VK_API`); the SDK keeps interfaces, values, the host model, `Readback` and the shader ABI packers, with `LoadOp` / `StoreOp` / `AttachmentOps` in `AttachmentPolicy.hpp`. `tests/BackendSeamTest.cpp` keeps the readback contract values and `tests/test_vk/BackendMechanismTest.cpp` holds the mechanism cases; `SEAM_SHARED_HEADERS` is the measured SDK contract headers the shipped backend includes.
- `RenderEngine`: lifetime / `frame()` / device borrowing / size / capabilities and reports; the three facades are `PassRegistry`, `OutputRegistry`, `DiagnosticsRoute`.
- **The host reads memory through two values (2026-11-23)**: `Features::MemoryUsage` says the device reports what its pool holds, and `FrameReport::memory`
  (`DeviceMemory`: `used_bytes` / `reserved_bytes` / `peak_used_bytes` / `free_bytes` / `largest_free_run`) answers it; it is the pool's own account - not the
  whole VRAM, not the frame's traffic (`FrameUploads`) - and the ledger's rows total no bytes (`ResidencyLedger::live`), so this is the public surface's only byte figure.
- `frame()` returns `FrameCallOutcome` (`Ran` / `Submitted`; `NotReady` + `EngineNotReady`), `applyPlan` returns the three-state `PlanResult`; a pass's content lives in `PassDesc::content`, and `bindPassContent` answers the three-state `ContentBindOutcome` (`Bound` / `NotRegistered` / `Refused` - a content bind is a pass-table change, gated like a plan). The output table (`publish` / `resolve` / `unpublish` / `transientTarget`) may be used from any thread, including during a frame (C23).
- **A pass states its attachments and its content state as ONE value each (2026-12-14, `graphics-architecture.md`
  2.22 / 2.23)**: `PassDesc::attachments` is `std::optional<AttachmentPolicy>` (its three named policies say the
  dimensions: `depthOnly()` / `colorOnly(color)` / `drawOver()`), and `PassDesc::state` is one `PassRenderState` -
  `depth` is a POLICY for content that authored none, `polygonMode` / `pointSize` / `lineWidth` / `topology` are
  OVERRIDES. Both are the very values `PassDraw` carries, so nothing is translated: `RenderPass::state()` answers the
  declaration's own member (the narrow accessors read it), and `stateOverrides()` is gone. `topology` is refused on a
  Fullscreen pass (`FieldUnusedByKind`) - its one triangle assembles nothing, and the effective assembly enters the
  pipeline key. `VN_RENDER_BACKEND_ABI_VERSION` was 14u after this batch (the program batch below moved it to 15u),
  and this bump DID move `PassDesc`'s layout (12u / 13u did not).
- **A pass states its draw program as ONE field (2026-12-15, `graphics-architecture.md` 2.22)**: `PassDesc::program`
  is one field with two readings by kind - a Scene pass's program OVERRIDES every command's own program (null leaves
  each geometry's program), while a Fullscreen pass draws its one triangle through it (null draws nothing).
  `PassDesc::program_override`, `RenderPass::programOverride()` and the two `FieldUnusedByKind` program arms are gone;
  `RenderPass::program()` reads the declaration's own member. `PassDraw::program_override` (Scene, frame-side) and
  `DrawPacket::program` (Fullscreen) remain the kind-specific frame facts. `VN_RENDER_BACKEND_ABI_VERSION` is 15u, and
  this bump moved `PassDesc`'s layout (two `intrusive_ptr` members collapsed into one).
- **The sort key is `detail::SortKey`** (`DrawListBake.hpp`): drawOrder → layer (smallest layer number) → opaque/transparent → quantised camera-space depth (1/4096 units) → row/primitive index. The representative point is the **world box centre** (no box falls back to the matrix origin), and `sortCollected` uses `std::sort` (`tie` guarantees no equal keys); it is the last step of `selectRows`, so a caller receives a sorted `Selection`.
- **A row is three parts** (`DrawListBake.hpp`): `RowLinks` (parent / subtree end / child count in walk order), `RowOwn` (`Fold`: placement, opacity, layers, draw order, view placement; `Body`: state, material, program, own bounds, geometry, draws) and `ResolvedRow` (the fold's one value, with `resolved_serial` moved only by `storeResolved`). `refreshRow` classifies an edit from the groups: `Body` equal → `RefoldSubtree`, otherwise `RebuildTable`; a chunk-share test compares `RowLinks` + `resolved_serial`.
- **Chunk sharing and the publication cache are the publisher's**: `ScenePublisher::publication_cache_` holds the last snapshot; `SceneBake` is only the row table (+ `nodes` / `node_epochs` / `next_serial`).
- **A layout step is a creator callback** (`SceneView::addSurfaceLayout`): the view runs one only while it is alive and only from a geometry event (a resize, the adoption of a chain, presentation on a sized area). Dropping a chain applies nothing and `~SceneView` runs none - a view is destroyed inside its creator's teardown, so a step that named that creator would be called on a half-destroyed object (`.ai/bugs/graphics-layout-step-runs-in-view-destruction.md`).
- **The frame result is a value**: `RenderEngine::frameResult()` → `FrameResult{frame, present, query{snapshot, view}, passes, draws, diagnostics}`, written once when the frame is answered (`frame_result_mutex_`); `query.view` is a `View` value (camera snapshot + device pixel area + layer mask), and `presentedCamera()` is its camera half. The `poses` half waits for F10.
- Type tests on the `Object`-derived types (`Node` family, `MaterialValues`, `Texture`, `ShaderProgram`, `Geometry`, `AxisGizmo` / `FpsOverlay`, and `Scene`) use `obj_cast<T>` (core's meta-type chain), never `dynamic_cast`; closed authoring types (`Camera`, `Light`, `RenderPass`, `RenderTarget`, `RenderEngine`, `PassChain`, `ImageRef`, `RenderBackend`) do not derive `Object` (`graphics-architecture.md` 2.24), and `CameraManipulator` / `PresentTarget` / `RenderFrameExecutor` stay plain polymorphic classes.
- `PassChain`: the chain a host composes - its passes, named targets, overlays and the scenes it publishes; the
  destructor hands its passes back to the engine (or to the scope its constructor named), and `SceneView::setChain`
  adopts it. The built-in pictures are `BuiltinPipeline::build(engine, BuiltinPipelineDesc[, owner])`.
- **Implemented 2026-12-02 (C1, `../decisions/ADR-2026-12-02-builtin-pipeline-is-a-recipe.md`)**: `PassChain` is the
  general handle (`addPass` / `apply` / `setWindowPass` / `setPicturePass` + `picturePass` / `addTarget` + `target` /
  `addOwnedScene` / `rebindContent` / `passByRole(role)` / generic `setOverlayVisible(role, on)`), and the recipe is
  `BuiltinPipeline` + `BuiltinPipelineDesc` + public role/target constants + `setBackgroundMap(chain, map)`.
  `shadingPath()` / `setGizmoVisible` / `setStatsVisible` / `offscreenTarget` / `compositeTarget` / `setBackgroundMap`
  on the chain are gone, and `SceneView::setScene` rebinds EVERY pass that names the scene (`rebindContent`).
  Two things differ from the plan, both for the same reason: the intrusive count is a per-concrete-type mixin, so
  `intrusive_ptr<Object>` cannot exist - `addOverlay` keeps BORROWING its content (the registrant keeps it alive), and
  the background is a `Backdrop` **Scene** the chain owns via `addOwnedScene`, reached through
  `pass(kBackgroundRole)->content()`. "Can this picture express a mode" is the generic
  `picturePass()->declaration().kind == DrawKind::Scene` rule. Items `S8` / `S9` land on this shape.
- **Implemented 2026-12-02 (C1 second pass - framework review of the landed chain; `graphics-architecture.md` 2.21)**:
  the chain keeps ONE row table (`StatedPass`: declaration + role + overlay half) instead of three parallel vectors,
  and `apply()` is its only commit - `addOverlay` DECLARES like `addPass` (it used to apply on the spot just to answer a
  node, which meant an overlay could not read a name a later pass publishes); `addPass` answers whether the row was
  taken, and a role that already names another pass is refused and reported once. `setOverlayVisible` /
  `isOverlayVisible` became `setPassEnabled` / `isPassEnabled` (the background goes through the same verb and is not an
  overlay); `overlayPass(role)` was a verbatim alias of `passByRole(role)` and is gone; `presentingPass()` resolves its name on
  read like `picturePass()` (the old cached `intrusive_ptr` kept one node alive past its engine, so `isValid()` could
  answer false while `presentingPass()` still answered a pass); `resize` lays every overlay out in ONE apply. The recipe
  builder no longer copies the request into six members (the recipe functions take `BuiltinPipelineDesc`), and
  `BuiltinPipeline::build` skips the no-op `Lit` restate and answers null instead of a picture it could not express.
  Witnesses: `ChainRegistrationTest.ARoleNamesOnePassAndASecondDeclarationUnderItIsRefused`,
  `ChainRegistrationTest.AnOverlayMayReadANameAPassDeclaredAfterItPublishes`.
- **Implemented 2026-12-02 (S8 / S9 - the picture's two switches)**: `BuiltinPipelineDesc::shadows` is the PICTURE's show
  flag while the light keeps the request (`Light::setCastShadow` + `ShadowSettings`): `false` builds no shadow pass,
  nominates no caster, and reports none of the three gaps (`reportRequestedShadows` returns early) - a suppressed
  picture is an answer, not a hole. `LightRig::castsShadow()` marks the rig's FIRST directional entry
  (`Entry::casts_shadow`), no preset casts on its own, and MeshStudio's view opts in (`studio().castsShadow()`). The
  shadow term now averages a 3 x 3 tap grid whose spacing is `textureSize(vn_shadow_map, 0)`, so `VineShadowBlock` is
  unchanged - a computed edge is never resolved by MSAA (`graphics-rendering.md` 2.7 / N16).
  `BuiltinPipelineDesc::samples` (forward only, 1 = off) bakes an off-screen picture (RGBA8 + D24) and shows it through a
  `present` copy, stating the DRAWN pass as `picturePass`; the Deferred path refuses it (`engine.recipe.msaa_refused`)
  and a count above the device's limit is refused at build time (`engine.recipe.samples_above_limit`, carrying the
  requested / supported pair). The baked picture is the named target `BuiltinPipeline::kPictureTarget` (`"picture"`).
  **Trap**: a bare `RenderEngine` answers `Capabilities{}` (`max_samples` = 1), and a chain is often built BEFORE a
  device exists - so the recipe's limit pre-check only runs when `engine->device() != nullptr`, and the device's own
  refusal is the answer otherwise.
  Witnesses: `PassChainTest.APictureThatShowsNoShadowsBuildsNoneAndSaysNothing` /
  `ADeferredPictureRefusesToBeDrawnMultisampled` / `AMultisampledForwardPictureIsBakedAndPresented` /
  `ASampleCountAboveTheDeviceLimitRefusesTheBuild`, `LightRigTest.CastingIsStatedByTheRigAndNoPresetCastsOnItsOwn`,
  `EmbeddedShadersTest.TheShadowTermAveragesATapGridBecauseMultisamplingCannotSmoothIt`, and on a device
  `VkMsaaTest.AMultisampledPictureIsWhatTheFullScreenCopyShows`.
- **One mesh-append vocabulary (private)**: `detail::appendTriangulation` / `detail::appendBox` (`src/MeshAppend.hpp`) copy a `vn::geom::spatial::Triangulationf` into authoring arrays, re-basing the indices and applying a rotation plus offset; `FpsOverlay` (bars) and the axes marker (arrows) therefore read geom's one definition of each solid.
- **A box, quad, triangle or B-rep needs no hand-written vertex**: `geometryFromShape()` takes `models::Box` / `QuadMesh` / `TriangleMesh`, tessellates, and states the indexed draw itself; a structured B-rep projection (`brep::tessellateToAssembly()`, used by BrepStudio) yields a generic `models::Model` over bounded face/edge chunk entries that `sceneFromModel()` renders as ordinary `Geometry` leaves sharing each chunk mesh's buffers (nothing merged) - `vn::Graphics` links no `vn::Brep`. The raw `packAttribute` path is for a custom channel (e.g. a vec3 cube-map texcoord) or an in-place rewrite only.
- **A coordinate frame is `makeAxesMarker(AxesStyle)`** (`AxesMarker.hpp`): ONE geometry, ONE primitive, arrows told apart by vertex colour (white diffuse material), and a bounded prototype cache keyed on the exact style - every marker of a style reads the same vertex/index/colour buffers, so N markers cost N draws and ONE upload. `axis_mask` is a build parameter; `AxisGizmo` is its first caller (one node, one draw) and adds the shading itself: an ambient floor (0.45) plus a camera-locked key light (0.75) in its own scene, because a HUD scene otherwise gets only the backends' 0.15 ambient fallback and the arrows read as flat silhouettes.
- **A HUD owns the depth inside its box (2026-11-20, respelled 2026-12-14)**: a pass states its clear as ONE value
  (`AttachmentPolicy`: the colour and depth dimensions, the colour value and the per-attachment ops) and the state it
  imposes on its content as ONE value (`PassDesc::state`, a `PassRenderState`), so a pass that clears no colour clears
  depth only by stating it and every pre-existing "no clear" declaration means the same thing. The chain declares the
  gizmo `AttachmentPolicy::depthOnly()` + `state.depth = TestAndWrite`: the
  arrows occlude each other like the solids they are and the scene underneath is never touched (declaring only the
  depth policy would test them against the SCENE's depth, which has nothing to do with their own). What a target can
  honour: an off-screen target every combination (the attachment info states each attachment's load op); the WINDOW's first pass both, a LATER
  window pass depth only, and a later COLOUR clear is reported as `UnsupportedRequest` rather than dropped.
- One frame: `beginFrame` → every pass (`beginPass` / `setPassOrder` / `setPassInputs` / `execute` / `endPass`) → `endFrame` → present.
- Scheduling happens only in the engine (`detail::FrameScheduler`: iterative Tarjan + a heap ready queue, zero allocation in steady state); the backend materialises the `FrameDescription.passes` it is handed and never reorders or reports a cycle.
- Backend contract: `RenderBackend.hpp` + `ShaderAbi.hpp` (four zero-dependency L1 blocks) + `LightAbi.hpp` (the light block and packing); the types of the `backend/` half live in `core/`, `api/`.
- **One frame has two halves**: the content half (hooks / publish / describe) on the calling thread and the engine half (drain / bind / expand / execute /
  present) on the engine thread; one frame value is reused (`detail::FramePump::frame_`, the frame number travels in `detail::EngineFrame`), and the next
  build waits for the previous answer first - with one frame in flight, the content thread only edits/publishes while the engine answers. **The host is threaded by default**
  (`SurfaceWindow` starts with `setFrameThreading(EngineThread)`); `RenderControl::setFrameThreading(Inline)` is the fallback.
- The perceptible cost of threading (do not report it as a bug): the picture is **one frame behind** the content (N15); `frame()` waits for at most **one engine half** (including
  acquire/present), so the UI is throttled by the render cadence — "does not block" means it does not pay the expansion and the whole frame, not that it is not throttled.
- **`waitForFrame(n)` is the pump's answer condition** (`detail::FramePump::answer_cv_`): a number handed out by `beginFrame` is pending through its content half as well as
  its engine half, and `publishAnswer` stores `completed_` with the answer under the same lock; a call from the building/answering thread answers false at once, and an
  unknown number above `lastNumber()` answers false without waiting. `FrameRunner::stop()` is safe for concurrent callers: one owns the join, the rest wait for `Stopped`.
- **Edit batches**: `Scene::beginEdit()` / `endEdit()` (or a `Scene::Edit` scope) hold back the mirror-compared version — frames inside the batch do not publish and
  draw the state from when the batch began, and the whole batch lands at once in the frame after it (C18/R17, a hard requirement of robot joint state). Queries (picking, `boundingBox`,
  direct collection) still see the current content inside the batch; `version()` returns `published_epoch_/published_boxes_`, not `bake_epoch_`.
- **Pointer queries are answered against "the frame the user saw"** (N17): `RenderEngine::presentedCamera()` publishes the camera snapshot of the frame that was answered,
  `SceneView::setPresentedCamera` hands it to the manipulator, and `OrbitCameraManipulator::makeScreenRay` prefers it; with no published value it falls back to
  the current camera (static picture / inline). One pixel → a world ray is `CameraSnapshot::screenRay` (back-project both ends; perspective and orthographic use the same path).
- **A pixel ray is unprojected in view space, never through the inverse of `projection * view` (2026-12-27).**
  `CameraSnapshot::screenRay` used `(projection * view).inverted()`; the last column of `projection * view` is the
  camera's world translation, so with a model far from the world origin (`brepstudio` crash dump: target ~1e18,
  distance ~1e3) that column both quantizes the projection's depth term away in the product and drives the Hadamard
  ratio to `6.1e-17` (floor `16 epsilon = 3.55e-15`), so `invert()` refuses, `inverted()` returns the product
  unchanged, `screenRay` answers nullopt and `Camera::screenToWorldRay` throws `bad_optional_access` out of
  `OrbitCameraManipulator::onScroll`. It now unprojects the two clip ends through `projection`'s inverse into VIEW
  space, builds the unit direction there, and maps only that direction (linear part of the view inverse) and the
  origin (`eye` for perspective, the inverse-view near point for orthographic) to the world - no world-point
  subtraction, so the direction is accurate to machine precision at 1e18. Guarded by
  `CameraSnapshotTest.AFarFromOriginPerspectiveStillAnswersItsRay` (direction matches an origin twin) and
  `CameraManipulatorTest.TheWheelStillZoomsWhenTheContentSitsFarFromTheOrigin`.
- **The wheel zoom is about the picked point, and the perspective clip range follows the orbit distance (2026-12-29).**
  `OrbitCameraManipulator::dolly` keeps the picked point's pixel and scales its depth by the notch factor
  (`eye' = A + f (eye - A)`; the orbit centre keeps its depth gap behind the point's plane, or scales about the point when the
  point lies beyond the centre), and a zoom-in that would carry the point into the near plane drops the pin and dollies
  through the surface. `apply()` writes the perspective clip range (`near = max(0.01 d, 1e-4)`, `far = max(old far, 100 d)`), so
  deep zoom is open until an explicit `setMinOrbitDistance` or the 1e-4 near floor; a parallel window and its clip range stay
  the camera's. Do not reintroduce a step refused for the anchor: that dead-ended the wheel (`T21`).
- The present outcome is a value: `PresentOutcome{Presented, Skipped, Lost, Refused, Failed}` + `RenderEngine::presentRecord()` (frame number + outcome, one atomic word).
  `publishAnswer` stores that word under the answer lock AFTER `FrameResult` and the costs and BEFORE `completed_`, so a poller that sees frame N's word then reads `frameResult()` / `presentedCamera()` sees N's answer.
  `Refused` means “the device did not record this frame at all”: the calling thread is already inside a frame (next bullet); it is neither `Skipped` (nothing to present) nor `Lost` (there is a surface but the picture did not arrive).
  `Failed` (2026-11-19) means the frame's engine half threw: the frame is still ANSWERED (`engine.frame.failed` at Error comes with it), and the host's move is the diagnostic, not a re-attach.
  `Lost` is repaired by the **engine** (forget the announced size → report it again next frame → the backend rebuilds the swap chain); the host only logs one line, does not tear down the session and does not hide the area
  (hiding the area would stop the repair frame). Device verbs (`createSurfaceTarget` / `setWindowHandle` / `initialize`) are **between-frame** operations; `RenderEngine::setDevice` waits for the frame in flight itself (2026-11-19).
- **One frame at a time is a “checked fact”, not a comment (2026-11-15, T47)**: `backend/FrameGate.hpp` — `executeFrame` /
  `prepareFrame` takes a **lease** on entry: another thread **waits**, the same thread re-entering is **refused** (`PresentOutcome::Refused` /
  `PrepareReport::Status::Refused`, one `*.session.frame_reentry` diagnostic). The SDK ships one implementation, so the answer cannot differ per backend. Why a lease rather than `enter/leave`: a frame has several early returns, and forgetting `leave` wedges the next frame,
  while a lease makes “forgetting” inexpressible. It guards only the **frame machine** (command pool / fence / ring / descriptor pool); host verbs (`setRenderTarget` /
  `releaseContent`) are still between-frame calls.
- Collection memo: `detail::DrawListMemo` is shared by `Scene` and `RenderWorldSource` (key = view projection / eye point / viewport / layer mask, state =
  table revision, token = frame number, one frame of grace; token 0 = do not record). The witness is on the engine side: `RenderEngine::contentCollectCount/ReuseCount`.
- **`sortCollected` permutes in place (2026-12-28)**: the selection sort walks the index permutation cycle by cycle with one held
  `DrawItem` and one move per command instead of allocating and filling a second full command vector on every camera move.
  Witness: `SelectTest.SortCollectedAppliesItsPermutationInPlace`.
- **Face chunk extraction reuses its scratch (2026-12-28)**: `fillFaceChunkRange` keeps one `FaceExtractionScratch` per task
  (block vectors plus the per-node normal accumulation) and uses the planning pass's face bounds for `ElementSpan::bounds`,
  so a body with hundreds of thousands of faces does not allocate four vectors per face or rescan positions for bounds.
- **Edge chunk extraction pools points per task (2026-12-28)**: `extractEdgePolylines` appends into one flat `Vec3f` pool
  per parallel task and records a per-edge `EdgeRange`; chunk packing copies each range once, with no per-edge vector.
- **Triangle pick bounds gate the lazy tree (2026-12-28)**: `RayIntersection` checks `Geometry::localBounds()` transformed
  by each placement before `prepareBvh()`, so a pick builds only the draw trees its ray can reach, and the non-tree walk
  reuses the cached box instead of rescanning positions. Witness: `PickerTest.APickBoundsRejectsALargeDrawBeforeBuildingItsTree`.
- **Scene-derived geometry is shared per validated stream (2026-12-29, F11; key refined 2026-12-31)**: `detail::DerivedStreamCache` (owned behind
  `ScenePublisher`) keys local bounds and lazy triangle/segment BVHs by a live `wptr` source lease + buffer revision +
  slice/offset/count/components + primitive topology/index slice (no geometry revision: leaf edit count is not stream
  identity and blocked sharing between cloned placements); recycled buffer addresses with
  restarted revisions miss and drop the stale entry. Scene bounds bake (`buildRows`/`refreshBoxes`), `Scene::boundingBox`,
  the scene's baked rows consult it (collection, bounds and picking all read those rows), while direct `Geometry::localBounds()` /
  `prepareBvh()` / `bvh()` stay per-object and the public Geometry/Scene headers are unchanged. Line primitives at or above 512 segments use a
  lazy segment BVH: the conformal node test converts the world tolerance at the node's farthest ray distance into
  local units, non-conformal placements use the conservative world-space transformed-node test, candidates are visited
  in ordinal order and the exact segment test decides (invalid corners and odd strip corners keep their ordinals).
  Witnesses: `PickerTest.cpp` `GraphicsDerivedCacheTest.*` (bounds scan once across model placements, lazy builds,
  linear-vs-tree placement parity, recycled-buffer miss, segment-test count drop).
- **BrepStudio part/body picking sees both scenes (2026-12-28)**: `BrepRenderView::pickVisiblePlacement` picks the nearest
  visible face or edge placement; Edge mode and edge silhouettes stay selectable for occurrence/body domains. A selected
  assembly occurrence's highlight walks the descendant model nodes (the old model-node skip was only meaningful for a
  part-owned-leaf tree). Witnesses: `BrepStudioTest.OccurrenceAndBodyPickingUseTheVisibleEdgeSceneInEdgeMode`,
  `BrepStudioTest.AssemblyOccurrenceHighlightCoversDescendantPlacements`.
- Race / lifetime gate: `scripts/tsan_check.sh` (`build-tsan`, `-fsanitize=thread`; only **0 warnings** passes). It has caught
  the use-after-free in `removePass` and "`*collectRenderCommands(...)` straight into a range-for" (the temporary `shared_ptr` dies when the range
  initialisation ends).

## 2. Content model

- `Geometry` = a set of channels; `Primitive` = one draw (topology + index span + material / program + instance stream).
- Indices and the instance stream are written only on `Primitive`; `Geometry::material` / `program` are **geometry-level defaults** (the primitive's own value wins, otherwise the nearest `StateNode`).
- A channel = `BufferSlice<float>` + components. `setPositions` / `setNormals` / `setTexcoords2` / `setTexcoords3` share a buffer; an arena uses slices.
- Instance stream: 16 floats per instance (column-major mat4); `instance_count` is a draw parameter and is not re-uploaded; `instanceCapacity()` is the slice's capacity; `VN_INSTANCED` decides binding 4 and the vertex layout.
- Per-primitive mutators share the private `Geometry::updatePrimitive` (range check, copy, `setPrimitive`); out-of-range indexes throw `std::out_of_range` and malformed instance slices throw `std::invalid_argument`. There is no ignored-edit counter; re-stating an unchanged slice is a true no-op.
- revision: **shape belongs to geometry** (`Geometry::revision()`: the shape setters bump it themselves once per accepted change; `setRevision()` / `bumpRevision()` are the explicit out-of-band report, with a backwards `setRevision` throwing `std::invalid_argument`), **bytes belong to the buffer** (`Buffer::Edit`; `Buffer::setRevision()` only for external writes and it also refuses backwards reports), and **model shapes follow the same rule** (`models::Shape`: primitive dimensions, `Mesh`/`PointCloud` arrays and `MixedMesh` offsets bump once when the value changes, equal arrays keep the buffer; `BrepShape` is the producer-reported immutable-body exception; cache writes and `setName()` never move it). Geometry-level `setMaterial` / `setProgram` defaults and Node properties move only `contentEpoch()`. The upload cache keys on the buffer revision only; the geometry revision only drives fact-row rebuilds; `ContentRef{id, revision}` keys `GeometryDescription`.
- Identity: `vn::graphics::Handle` (gen24/domain8/index32) + `ContentRef{id, revision}`, public header `sdk/vine/graphics/ContentId.hpp`. `Node::id()` / `MaterialBase::id()` are allocated at construction and released at destruction; `Row::identity`, `RenderWorld::RowId`, delta, `RenderCommand::node`, `CompiledCommand::geometry`, `GeometryFacts::geometry` and the material table all key on it. **A table builds rows by `(id, revision)`**, and a row of an old revision keeps answering inside the parking window. An address is no longer an identity (`ADR-2026-11-11-content-identity-is-a-handle`); `Buffer`/stream upload still is an address + `ADR-2026-11-09`'s “holding is identity” (content objects, plans and compiled halves have all moved to `ContentRef`).
- Picking tree: `Geometry::prepareBvh(draw, builder)` defaults to `pickTreeBuilder()` (`kPickTreeLeafSize = 64`), and the built tree is **sealed** (`Bvh::seal()`) — a 14M-triangle tree with a self-chosen leaf capacity of 4 went from 1.36 GB down to 88 MB. A sealed tree's query callback gets the leaf box as its second argument, which picking never uses anyway.
- Collection: `Scene::collectRenderCommands` emits one command per primitive, snapshotting world / state / material / program / instance; sorted by `drawOrder`, opaque front-to-back and transparent back-to-front.
- Bounding boxes: the `Geometry::localBounds` cache key = positions buffer + its revision + segment + stride (exact stream identity, no geometry revision); `Node::subtreeBounds()` computes the current union on demand (no node container-box cache or layer-union cache); the scene's baked rows own subtree boxes and layer folds and refresh them from announcements and watched position/instance buffer revisions; scene picks, region picks and `Scene::boundingBox` read those live rows. `Geometry`'s per-object keys and `DerivedStreamCache` use the same `detail::ChannelStreamIdentity` / `detail::DrawStreamIdentity` values. `Scene::boundingBox` counts only content that is visible and matches the layer mask.
- Box/line/plane types live in `vn::geometry`: `Aabb<T>` (`Aabbf/Aabbd/Aabbi`), `Obb<T>`, `Line<T>`, `Plane<T>`; `math` has numbers and transforms only — no `Rect3`, no `math::Aabb*`. See `.ai/design/geometry-primitives.md`.
- OBB fitting: `Obb::computePca` / `computeFixedOrientation`; the eigendecomposition is `math::symmetricEigen` (ascending spectrum, upper triangle only), and matrix → quaternion is `math::toQuaternion`. The minimum-volume OBB and `merge` are not done.

## 3. Targets, layers, colour, image sources

- `RenderTarget` is a **description**; the backend creates images from it. `RenderTarget::setSamples` is the only MSAA entry, and the sample count goes into `RenderPassCompatibility` ⇒ pipeline key ⇒ attachment/image. Colour and depth each resolve to one single-sample image (depth `sample0`, no averaging).
- **A pass's target, publication and attachments are values** (B14 + 2026-12-14): `PassDesc::target` is the
  closed `Target` (`window()` / `explicitTarget(target)` / `transient(identity, shape, extent)`), `PassDesc::output`
  is the closed `Output` (`wholeTarget(name)` / `wholeTarget()` / `oneImage(...)` / `nameOnly(name)`), and
  `PassDesc::attachments` is `std::optional<AttachmentPolicy>` (absence = the kind's policy; `depthOnly()` /
  `colorOnly(color)` / `drawOver()` name the dimensions). `Target::isValid()` reports only a missing payload;
  `Output::isValid()` and `InvalidOutput` are deleted. A transient resolved by the compile goes into the engine's
  resolved target (`PassNode::resolveTarget`) and **does not** rewrite the declaration.
- **The seam no longer spells Vulkan formats and subpasses** (B8, 2026-11-17): the attachment formats in `RenderPassCompatibility` are `DeviceFormat` (an opaque code, 0 = `kUndefined` = “no such attachment / not learned”), and the render-pass structure is a backend-computed `RenderPassKey` (0 = `kNotStated`; both backends emitted `kSingleSubpassRenderPass` then). Both ends only compare, never decode; `RenderPassKey` is the **structure half** and takes part in equality **beside** format/depth/sample count, not as their hash. `ImageLayout` was still the SDK's Vulkan semantics then (it left in `T15`, see the bullet below).
- **T15 closed (2026-11-23)**: `ImageLayout` and `LoadOpVariantKey` LEFT the SDK. Each backend owns its own
  (`gfx_backend_vk/internal/ImageLayout.hpp`; the load-op variant key left the tree with its only producer, the retired backend). The seam now carries the neutral vocabulary (`LoadOp` / `StoreOp`,
  `DrawKind`, ...) and no Vulkan SEMANTICS at all; `check_vk_exposure.py` V2 says so. The B8 sentence above is the
  state before this move, kept as history; `keyAuditTable()` has six rows (the variant key cannot enter `PipelineKey`
  because it is no longer an SDK type). Review: `.ai/research/graphics-2026-11-23-review-8.md` 4.7/4.8.
- Layers: `Node::setLayers` + `PassDesc::layer_mask`; the nearest declaration wins; the baked rows carry `resolved.layers` and `layers_union`, and collection / picking / scene box prune a subtree when `(layers_union & mask) == 0`. There is no per-node layer cache or layer epoch.
- Colour: `Colorf` is linear light, `Color` is sRGB-encoded bytes; `toLinear()` / `toColor()` are the pair of conversions; clear colour and pass colour use linear values.
- Image sources: `ImageInput` / `ImageSource`; produced (`ImageRef`: target + attachment) and imported (`Texture`) lifetimes are not merged. `MaterialImages` uploads by key `(Texture*, revision)`, and samplers are cached by value.

## 4. Platform facts (hard constraints)

- Vulkan 1.3 floor with `synchronization2` + `dynamicRendering` + EDS1 / EDS3; a device without EDS3 is refused (`vk.init.dynamic_state_missing`).
- Pipelines are keyed by the attachment SHAPE (formats + sample count) and state no extent: a resize recompiles nothing.
- push constant 128 B; reverse-Z (far = 0); the SDK's picture-CCW front face is `VK_FRONT_FACE_COUNTER_CLOCKWISE`
  (`StateMapping::kFrontFace`; measured by `VkContentDrawTest.TheFragmentStageSeesTheSdksFrontFace`, and the old
  `CLOCKWISE` value was inverted - see the review-17 follow-up below).
- X11 / Win32 are measured on hardware; **Wayland is not served at all** - there is no Wayland branch
  (`instanceExtensions()` answers `VK_KHR_xcb_surface` + `VK_KHR_xlib_surface` on Linux), so a Wayland-only host answers `UnsupportedSurface`
  from every window target and runs off-screen. Measured 2026-11-28 (`DISPLAY` unset, `WAYLAND_DISPLAY=wayland-0` on
  WSLg): `open()` says "no X display is reachable" and all eight `test_vk` window/probe cases SKIP, because
  `TestHostWindow`'s `TestDisplay` connects with `xcb_connect` - the suite cannot see a Wayland session at all (T13).
- One frame in flight per driver (`Impl::kFramesInFlight = 1`), and a driver registers one `DeviceClock` window with that slot count.
- Retirement window = `slots + 1`; `RetirementQueue::setSlots()` updates in place — do not assign a new queue (that zeroes the counters).

## 5. Traps (do not step in again)

> Entries that name the retired backend are its record (`../design/vsg-pitfalls.md` has the catalogue); a rule that still binds is written against the shipped backend.

- `vn::String` wraps `std::u8string`; write literals as `u8"..."`, and printf/gtest use `reinterpret_cast<const char*>(s.data()), s.size()`.
- `PassDesc::camera` is an **owning** `sptr<Camera>`; it must come from `vn::make_shared`, never the address of a stack camera.
- Under dynamic rendering the implicit `initialLayout` a render pass used to give is the RECORDER's job: an attachment that is not transitioned into the layout
  its `VkRenderingAttachmentInfo` states fails `VUID-vkCmdBeginRendering-pRenderingInfo-09592` (seventeen `test_vk` cases cite it).
- A borrowed depth is always LOADed, never cleared (`TargetObjects::beginPass`): another target's image may not be wiped by its borrower.
- Device extensions must be truly enabled (EDS3's polygon mode / color blend); setting the feature bit alone is not enough, and only the validation layer sees it.
- Vulkan NDC z is the depth (there is no OpenGL `z*0.5+0.5`); reverse-Z far = 0.0, so a depth clear must not clear to 1.0.
- Dynamic `vkCmdSetPrimitiveTopology` may only stay inside the pipeline's topology class; `Topology` goes into `PipelineKey`.
- `POINT_LIST` requires the vertex stage to write `gl_PointSize` statically; the built-in programs write 1.0.
- **A normal is not a position**: `mat3(model_view) * n` is the normal transform only for a rigid or uniformly scaled
  placement, and a non-uniform one is legal (scale vector / shear / instance matrix). Both content vertex stages call
  `vnTransformNormal` (`shaders/vine_normal.glsl` - inverse transpose of the COMBINED model-view); the depth stage reads
  no normal. `VineDrawBlock::model` is the host-readable world model and no built-in stage reads it (2026-11-28, `V2`/`Y8`).
- **MSBuild's incremental build is not trustworthy after a large tree move**: after the 2026-11-23 fast-forward over 403
  commits, objects built against the old headers survived and this suite's binary mixed two vtables
  (`0xc0000005` at 0 ms in a case that passes alone). Delete `build/src`, `build/tests`, `build/tools` objects and rebuild,
  or a stale-object crash gets blamed on the new code.
- Vertex/index upload is an **alias, not a copy**: `StreamUploads` uses `VsgBufferView` + a real `vsg::floatArray` / `vsg::uintArray` to read the model bytes
  (a vertex channel aliases its segment, the indices alias the **whole buffer** — the span is stated by the draw). The model may die first: array → view → buffer is one owning chain.
  Binding a `vsg::Data` subclass **directly** as the array **does not work** (the validation layer is clean but nothing draws); it must be wrapped in a real array first.
  Only with no buffer handle, or a span that does not belong to that buffer, does it fall back to a copy (the copy path must stay — the tests call it that way).
- After a vsg upload **the process carries an extra host-memory allocation the size of the data** (for a 14M-triangle model: 1.23 GB
  `SharedUsage` beyond the model's 1.16 GB, plus a same-sized `DedicatedUsage`). **The ownership is settled**: in `TransferTask::transferData()`,
  `staging = vsg::createBufferAndMemory(device, totalSize, TRANSFER_SRC, EXCLUSIVE, HOST_VISIBLE|HOST_COHERENT)`
  — one host-visible buffer for the whole transfer, kept in `TransferBlock::staging`, which grows but never shrinks while `staging->size < totalSize`
  and is not returned after the transfer; it does **not** go through `stagingMemoryBufferPools`, so `releaseUnusedPools()` cannot reach it (the measured application numbers did not change by a digit).
  It is freed when the session (viewport/document) is destroyed; vsg has no getenv/config that turns this path off (the source only reads getenv in FileSystem).
  **Solved (F16.2, settled 2026-11-10)**: **staging is not retained**. `detail::StagingTask` (derived from `vsg::TransferTask`, installed by
  `installStagingTask()` when the session comes up) clears `staging` + `buffer_data` of every block whose `fence->status() == VK_SUCCESS` at **every frame boundary**
  (the top of `VsgBackend::executeFrame()`) — exactly vsg's own “rebuild when too small” starting point, so the next upload into that block reallocates.
  The evidence is that block's own fence, so there is **zero wait, zero park, zero `deviceWaitIdle`**; an unfinished copy is left to the next frame.
  **Do not add extra conditions**: the sweep once asked `to_copy->containsDataToTransfer()` first (“skip while data is still to be copied”),
  while vsg's `_transferData()` returns early when `requiresCopy()` is false and **does not clean up** `dataMap` → that condition can stay true forever, the sweep skips forever,
  and the 1.2 GB comes back resident (the flaky case caught exactly this).
  **Each block is independent**: `TransferTask` has `2 × numBuffers` blocks and uploads rotate by `frameIndex`, so two blocks may each hold one model
  (measured: a 704 MB body → `SharedUsage` 1,228 MB = `2 × 614 MB`).
  **Observable**: `VsgBackend::uploadStagingBytes()` / `api::Session::stagedBytes()` / `api::OffscreenSession::stagedBytes()`;
  steady state is constantly 0, and `RetentionStats::device_waits` never rises on this path.
  **The cost**: a host that uploads every frame reallocates a block every frame (16 MB minimum) — no such host exists in the repository today; the trigger condition is in the backlog.
  **Swapping the task** (`installStagingTask`) is now only for “install a task that can clear blocks”; the four hand-offs are still all required (see P42.1).
  **How to read the numbers**: `Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory` instance names are `pid_<id>_luid_...`
  (filtering by `*Vine*` yields 0 rows); `DedicatedUsage` = video memory (counts as private, **not** in ws), `SharedUsage` = system memory
  (in ws). Lowering it means uploading fewer bytes (fewer faces / an indexed format) or letting the staging be reclaimed.
- Shader naming: files keep the `builtin_*` / `vine_*` prefixes; functions are `vnXxx`, and variables, block instances, stage outputs and samplers all carry the `vn_` prefix.
- A sampler name **is** an ABI key (`ContentImages::imageOriginOf` / `MaterialSlotCheck`): renaming it in the shader must change the table in the same commit;
  changing one side does not error, it just swaps the drawable's image for a pass input (`vn_shadow_map`, the five material slots, `vn_skyMap`).
- Transparency: magnitude = drawable opacity × material alpha × base-map alpha, meaning = the material's AlphaMode (`graphics-material.md` 2.7); blend is per-draw dynamic state (baked false, EDS3 enable), not a pipeline constant.
- Device readback pixels are in BGR byte order; assert a single channel with `isRed()` and friends, never by reading `pixel[0]`.
- Changing a public signature or a name requires a full build; an old plugin `.so` reports `undefined symbol`.
- **A hidden / culled upload is not dropped — leaving the tree or a release drops it**: residency is asked by the frame's identities (each draw's buffer + revision + segment), so a
  hidden or culled object is simply absent from the frame and asks nothing; an unchanged revision uploads nothing (`VkResidencyTest.TheSecondFrameOfTheSameContentBuildsNothing`).
  The upload leaves when the host releases the buffer / content (`releaseContent` forgets the key and the object parks) — no time window and no row scan.
  Each frame walks only the resident entries, never the content rows (walking rows makes a “nothing drawn” frame the most expensive one). See `.ai/design/graphics-content-lifecycle.md` §2.5 / §2.9.
- **Two build traps in non-Debug configurations (measured 2026-11-10)**:
  - vcpkg's glslang exports only the `DEBUG` / `RELEASE` configurations; RelWithDebInfo / MinSizeRel have no exact match, so CMake falls back to the **first** (DEBUG)
    ⇒ the plugin links the `/MDd` glslang targets into the `/MD` DLL: `LNK2038` (`_ITERATOR_DEBUG_LEVEL`, `RuntimeLibrary`) + unresolved `__imp__CrtDbgReport`.
    `cmake/VineGlslang.cmake` sets `MAP_IMPORTED_CONFIG_RELWITHDEBINFO|MINSIZEREL = RELEASE` on `glslang::glslang` / `::SPIRV` / `::glslang-default-resource-limits`;
    a future vcpkg package that ships only two configurations needs the same mapping on the consumer side.
  - `tests/test_graphics/GraphicsTest.cpp` is about 650 KB, and in optimised configurations its section count exceeds 65535 (`C1128`) ⇒ the MSVC options in `tests/CMakeLists.txt` all carry `/bigobj`.

- **The three landing points of a material change (measured 2026-11-11, do not step in again)**: a material is the last content fact that “crosses a frame by value” (C19). After
  `Material::setXxx` the value must land through **two read points**: `SceneRows::publish` (the publication boundary, the version the mirror/engine side sees)
  and `detail::refreshMaterials` at the top of `Scene::collectRenderCommands` (clears the memo and raises `Version::materials` only when the version moved).
  **Changing only one lags the picture**: publish only ⇒ direct/mirror collection hits the old memo; collect only ⇒ the mirror never republishes. Inside a batch (`edit_depth_ != 0`)
  neither reads, and that is how C18 takes effect for materials.
  Also: `RenderCommand::materialDescription()` falls back to `material->description()` for hand-built commands (the same shape as
  `geometryDescription()`), so a hand-built command still “lands next frame”, but that path belongs to the host (do not change it while recording).

- **Allocation-failure classification lives in `Device` alone (2026-11-15, audit A1/A8)**: `MemoryAllocator` only reports facts
  (`MemoryRefusal` + the driver's raw `VkResult` + requested bytes/type/pool numbers, packed into `MemoryRefusalReport`), and **every allocation
  including successful ones** goes to the sink `Device` installed in `initialize()`; `Device::noteMemoryRefusal` is the only classification point (`DeviceLost`
  → `noteDeviceLost`, the session ends). Stop letting call sites attribute it themselves: five of the six allocation sites only look at “did it work”, and handing them the reason means
  it gets dropped — **device loss was once read all the way down as “out of video memory”**. The failure path is injected through `Device::setMemoryBlockCreator`
  (`vkAllocateMemory` is the only block-creation point, and it does not fail on a healthy machine); the three mutations are each killed by
  `VkMemoryAllocatorTest.ARefusedBlockSaysWhichKindOfFailureItIs` /
  `VkMemoryFailureTest.ALostDeviceDuringAnAllocationEndsTheSession` /
  `VkMemoryFailureTest.AnExhaustedHeapIsOneReportWithItsNumbersAndTheSessionSurvives`.
  When writing such a case, first ask “will the request really create a new block”: on an integrated device device-local and host-visible may be the **same**
  memory type, so a small target slices into an existing block and the injection point never triggers (the case uses 4096×4096 RGBA8 = 64 MiB to get past it).

- **"No chain" is not "no window", and a rebuild destroys before it builds (2026-11-28, review 20 `Z23` / `Z24`)**: `WindowTarget::createSwapchain` waits
  the device idle and destroys the OLD chain first, so every failure it can answer (a zero extent, a refused `vkCreateSwapchainKHR`, a refused depth image)
  leaves an ATTACHED target with NO chain. Two guards made that one failure permanent by asking `ready()` ("a chain exists") where the question was "may this
  run": `WindowTarget::acquire`'s guard and `claimPasses`'s window branch - so the only call that could repair the target was the call both guards stopped.
  The rule now: `destroySwapchain` raises `needs_recreate` (the one function that removes a chain), `acquire`'s guard asks `attached && !detached` and BUILDS
  what is owed, a RECORDED frame asks for its IMAGE (the acquire repairs), and a WARM-UP still asks for the CHAIN because it acquires nothing (`P11`).
  Witness: `VkWindowPresentTest.ARebuildThatFailsIsRetriedByTheNextFrame`, red with either guard restored. **Writing that case has its own trap**: a rebuild of
  the SAME extent re-uses the depth slice it has just released (the pool fills the hole, granularity page and all), so a refusal is only reachable when the
  request grows past the pool's largest first-fill block - 64 MiB, i.e. a 4096×4096 D24S8 depth, hence the resized host window. Related: `VK_SUBOPTIMAL_KHR`
  from an ACQUIRE is a success with a rebuild owed to the next call (the meaning `present` gives the same code); no driver on this machine produces it, so
  `../backlog/graphics.md` `T72` holds the case.

## 6. Evidence and gates

- **The frame report can answer "which pass is expensive" (2026-11-15, A5)**: in `FrameReport::timing`, `FrameTiming::passes` is `{pass name, gpu_micros}` in execution order,
  one boundary per pass (written before its uploads, so the transitions/copies it demands count against it), and the segments sum to
  ≤ the whole frame; the query pool grows **between frames** to "the largest pass count seen". Sampling happens every 30 frames, and an unsampled frame's `timing` **is absent**.
  Do not charge the whole frame to every pass — that is exactly the wrong method `VkPassTimingTest` pins down.
- **S6c-2b landed (2026-11-16, R6/T6: release no longer waits for a frame)**: `releaseContent` (three overloads) and `releaseRenderTarget` left the body gate — they wait for
  **one cache operation** (the lock frame-head resolution holds), not a whole frame. Safety comes from existing mechanisms: the cache lock (frame-head resolution and release exclude each other) + park (a handle a frame resolved lives to
  the watermark) + an open frame holding the watermark. For this, the `targets` entries became `shared_ptr<TargetImages>`: **the old `releaseRenderTarget` moved the value out of the map node
  and then erased it, so the `TargetImages*` a frame held dangled on the spot**; shared ownership gives “a frame that already resolved it” a valid object after the release, and the park reference
  presses it down to the watermark. `released_nodes` became atomic (two host threads may release at once); the queue's readers (`retirementNumbers()`, `deviceWaits()` in
  `frameReport()`) also take `clock_mutex` — now that release no longer takes the body gate, they run concurrently with park. Evidence: `VkMultiSessionTest.AReleaseDoesNotWait…`
  (with a frame stopped by the sink, the host releases content that frame resolved + one built target and must return within 2 s; the frame then still finishes, `device_waits` does not rise and park is not released);
  mutation (adding the body gate back to `releaseContent`) ⇒ a 2 s timeout goes red. Lesson: **an R6 case must be written with “another thread + a deadline”** — a direct call would wedge the whole suite on a regression,
  while a timeout turns the regression into one red assertion; the failure path must also unlock first and then join both threads.
- **An environment fact (re-confirmed 2026-11-16)**: `HostWindowReadTest.AReadOfWhatTheWindowShowsComesBackAndReportsNoError` fails in the **full**
  `test_vk` (the server does not report viewable for 10 s, `readError=8 BadMatch`) and **passes in 1 ms when run alone**; an A/B with `git stash` on the previous commit
  **fails the same way** ⇒ unrelated to this change, it is X-server timing/environment (the same class was recorded earlier in this file). Do not change code for it; run it alone + A/B first.
- **S6c-2a landed (2026-11-16, frame bodies truly parallel)**: the device's big lock became a `std::shared_mutex body_gate` — **frame bodies SHARED** (two drivers
  recording/submitting at once), **a frame leaving the window and host verbs EXCLUSIVE** (may wait for frames, does not compete), and `shutdown` EXCLUSIVE too. To make that work: `FrameTimeline`
  **opens frames multiply** (`begin()` mints a new number each time, `submitted`/`abandoned` close by token — the old single slot let the second driver take the first one's token,
  collapsing two frames into one in the watermark comparison); `DeviceClock`/`RetirementQueue` are serialised by the device's `clock_mutex` (**the lock lives on the device, not on the SDK value types**:
  a single-session device supplies none, `G8`; both must still state "the caller serialises"); the allocator / target map / report sink / per-session default program /
  surface list each got a small lock; sampled targets (screen sources, pass inputs) also take a lease; texture staging and replaced images are owned per driver by `ContentImages::BatchId`,
  and a **replaced image is parked to the watermark** (another driver's in-flight frame may still hold the old view). Deterministic evidence:
  `VkMultiSessionTest.AFrameBodyDoesNotWaitForAnotherDriversFrame` — a diagnostic sink stops one frame body, and another driver's frame must complete as a whole;
  mutation back to an exclusive gate ⇒ red after 5 s. Three lessons: ① **after adding a lock, check for self-calls**: `MemoryAllocator::allocate` called `opened()`/`stats()`
  (both taking the same non-recursive lock) and self-deadlocked; the fix is "implementation inside the lock + public verbs only wrap the lock"; ② **do not use "was entered at some point" as overlap evidence**: the first witness read
  `sink_entered` after the second frame returned, but a serialised device would also make it true after 5 s — the criterion must be set by **the stopped frame inside its critical section**
  ("another frame finished while I had not left yet"); ③ **open frames multiply only after the timeline is changed**: changing the body gate without the token let two drivers share a frame number, and the watermark and park all
  lost their meaning.
- **S8b landed (2026-11-16, T48 step eight, middle: vsg's executor frame state + driver seam)**: the target registry was split out of the executor into
  `VsgTargetRegistry` (one per device, borrowed entries), and each driver's executor borrows it; `createSession()` hands out `VsgDriver`
  (a `RenderFrameExecutor` implementation owning one `VsgExecutor` and its own default content program), owned by the device, destroyed by `releaseSession` and
  taken away by `shutdown`. `VsgBackend::executeFrame` / `prepareFrame` became two forwarding lines, with the truth in `executeFrameFor(executor, ...)` /
  `prepareFrameFor(executor, ...)`; `Data::driving_executor` is set when a frame opens and cleared at every exit like `Data::scratch`, and
  `presentWindow` gets this frame's driver back from it. **The default program belongs to the driver (C8)**: the value lives in `VsgExecutor` and is handed to the driving session's recorder when a frame opens;
  device-level `setDefaultContentProgram` only sets the device's own driver, while store registration stays the device's. **Evidence**:
  `VsgBackendTest.TwoDriversKeepTheirOwnDefaultProgram` — the two defaults do not overwrite each other, the same target is red for A and green for B, and B carries on after A is released;
  `test_vsg` 558/558, parity 13/13. **Remaining S8c**: the device cache lock / frame-head snapshot + unblocking the frame gate (truly parallel frame bodies); until then the frame gate stays serial.
- **S8a landed (2026-11-16, T48 step eight, first half: vsg's collection scratch moves into the session)**: the new `internal/FrameScratch.hpp` gathers vsg's
  arena / recorder / compiler / `facts` / `light_scratch` / `input_*` / `packets` / `frame`; **the window session and the offscreen session each hold one**
  (`SessionOptions` / `OffscreenSessionOptions` gained `observe`, null = the session makes its own, and tests that create sessions themselves behave as before). The device keeps only
  `Data::scratch`, the "handle of the driving session": set when a frame opens, cleared at every exit by `ScratchCloser`; `commitFrameThrough` gets the same one back from the session arguments.
  Device-level settings (`setDefaultContentProgram` / `releaseRenderTarget`) apply to **every** session's scratch, and the default program is re-applied when a frame opens.
  **The trap it caught**: the default program used to be written only into the device's single recorder — when a session came up after the setting (or after another initialize), its recorder had never heard of it and
  the picture reported "the content layer was never told about this identity". The fix = one pointer copy when the frame picks its scratch
  (`Data::default_program_text` caches the text, avoiding a description rebuild every frame). `VsgExecutor.hpp` no longer includes `Session.hpp` <!-- drift-ok -->
  (the executor needs a reference only; this breaks the FrameScratch→Executor→Session cycle). Verification: `test_vsg` 557/557, `BackendParityTest` 13/13,
  `test_graphics` 587, `test_vk` 133; TSan subset 0 reports; the ASan full run's 736 B / 10 leaks **A/B-proven to exist on the old commit too** (the tests' own
  `Buffer` leak, unrelated to this change). **Remaining S8b**: where `VsgExecutor`'s frame state (`window_` / `window_recorded_` / `recorded_` /
  `profile_entries_` / `skipped_`) and `driving` go, the device cache lock / frame-head snapshot, and unblocking the open-frame handle (truly parallel frame bodies).
- **S9 landed (2026-11-16, T48 close-out: F10 + TSan + docs)**: three contract texts were rewritten to **what the code guarantees now** — `C21` / `R18` / `N18` went from
  "frames do not run concurrently / one device-level slot / the record path locks" to "**frames run concurrently per session** (the same session is still serialised by `FrameGate`) / the default program belongs to the session / the record path takes no lock",
  and the threading sections of `RenderDevice.hpp` and `RenderFrameExecutor.hpp` were brought in step (vk `Device.hpp`'s `@warning` was written in S7). The ADR gained an “implementation status”, and
  audit items A6 (partial: the `Targets`/`Report` units are still not moved), A7 (not triggered, waiting for a second API family), A9 (TSan, landed), A11 (retirement points moved up, landed)
  were each marked. **TSan evidence (three runs, 0 reports)**: `test_vk` 133/133, `test_graphics` 587/587, `test_vsg` (window/probe/plugin suites excluded,
  see `tsan_check.sh` usage) each with 0 race reports. **The tool caught one real race**: `Geometry::description()`'s lazy cache was unprotected — two engines'
  content threads describing the same geometry at once (exactly what the T10 case does) would read `description_` concurrently and each build it. The fix is **a shared lock for readers + an exclusive lock for the single builder**
  (`description_mutex_`, one shared_lock on the hit path); shape edits remain a content-thread action. Two more TSan-tree compatibility fixes: the allocation-count case
  `ADeliberateAllocationIsCaught` also needs `GTEST_SKIP` when `!countsAvailable()` (one was missed, and it goes red under TSan); `VsgBackendPluginTest`
  does not enter the TSan tree (no deployed plugin .so; the filter is written into the script's comments). Backlog `T34` therefore closed (deleted from the backlog). **Lesson**: the value of a sanitizer
  gate is "running the path nobody ran" — this time it caught only one defect, but that defect was exactly the ADR's core promise (two engines sharing content).
- **S7 landed (2026-11-16, T48 step seven: readback becomes independent)**: `ReadbackStaging` now owns **its own command pool and fence** (one set per copy; against
  one GPU round trip, creation/destruction is noise), and readback no longer borrows `Session`'s command pool/fence (C7). The wait is still the device's "between frames" (body gate EXCLUSIVE),
  but **every readback counts once** in `deviceWaits()` (the same reading as the reference backend's `waitDeviceIdle`, G6); **a refusal answerable before the wait** (unknown/unbuilt
  target, out-of-range attachment, unsupported format, borrowed depth) is answered in phase one and does not stop the device; phase two re-resolves inside the gate (a frame may rebuild a target while waiting).
  A read called inside a frame body (sink/hook) answers `Failed`: `s_frame_depth` (`thread_local` frame-body depth, `FrameBodyDepth` RAII) turns "waiting for myself"
  into an answerable refusal. **It also fixed S6c-2a's external-synchronisation gap**: `vkQueueSubmit` and `vkDeviceWaitIdle` now go through `Impl::queue_submit`
  (the ADR's hard-constraint table had stated the submit lock all along, but the code lacked it — two drivers submitting at once is a Vulkan external-synchronisation violation; readback is the third submitter, so it had to be fixed first).
  Evidence: `VkMultiSessionTest` gained 3 cases (two drivers draw interleaved with readbacks and each gets its own last frame; a readback must wait while a frame is stopped by the sink,
  then reads that frame's pixels and the count goes +1; a read inside a frame body answers `Failed` and does not touch the host vector); mutations 2/2 red (body gate to SHARED ⇒ the wait case goes red; removing
  `noteDeviceWait` ⇒ the count assertion goes red). `test_vk` **133/133** (Debug). Three lessons: ① **`retirementNumbers()` is itself a host verb**
  (takes the body gate EXCLUSIVE) — a test that reads the counters after a stopped frame waits for the frame to end first; take the snapshot before stopping the frame; ② **phase one's field reads are safe**
  because the whole `ensureTarget` body holds `targets_mutex` (`built()`/`colorCount()`/format change only on build/resize); confirm that before
  reading `TargetImages` outside the gate; ③ **adding a submitter means adding the submit lock first**: `vkQueueSubmit`'s object-level external synchronisation does not vanish because "each has its own fence".
- **S6c-1 landed (2026-11-15, T48 step six c, first half: the frame-head snapshot)**: the device cache got **one single lock** (`ContentCaches::Lock`,
  non-reentrant; a `Lock&` parameter turns "I hold the lock" into compile-time evidence), and a frame takes it once at the **frame head**: `planCommand`/`planFullscreen`/`resolveTextures`/`resolveImports`
  write pipeline, vertex/index/instance buffer handles, material, texture view/sampler **by value** into `CommandPlan`/`ResolvedTextures`,
  and texture uploads are recorded into the frame command buffer at the frame head too; `record`/`recordFullscreen` only read those values. Observation point: `contentCacheCounters().cache_lock_acquisitions`
  — a fixed **4** for the whole frame (frame head 1 + books 2 + `endFrame` 1), **not growing with the draw count**; `VkFrameHeadTest` gives the same number for 1 and 6 commands,
  and the mutation (taking the lock per draw on the record path) ⇒ 6 → 10 red. Three lessons: ① **the plan must be a value** — storing cache-entry pointers in the plan is a lifetime defect the moment "a release can
  slip into the frame"; ② **texture uploads can only happen at the frame head** (recording copy/barrier inside a render pass is illegal), so `preparePass` is left to warm-up only;
  ③ **a non-reentrant lock demands a clear split between "take a `Lock&`" and "take it yourself"** — `progress()` and `imageProgress()` each take the lock, so the frame's
  books use a `numbers()` that reads both halves in one go; otherwise calling them on a path that holds the lock is a deadlock.
- **S6b follow-up (2026-11-15): host verbs take the same device lock too**. With several drivers, "between frames" is no longer a moment the host can name, so
  `readColorBuffer` / `readDepthBuffer` / `releaseContent` ×3 / `releaseRenderTarget` / `setDefaultContentProgram` /
  `setRenderTarget` / `createSurfaceTarget` / `setMemoryBlockCreator` / diagnostic reads all take `Impl::frame_mutex`: they may wait for
  an in-flight frame body but do not compete with it. `device_lost` became `std::atomic<bool>` (one thread writes, another reads). The contract text was brought in step: the vk header says "one
  device body at a time, host verbs serialise", and the SDK says "a host verb is the device's promise (it may wait, or explicitly says between-frame), not something the host has to guess".
  Criteria: `VkMultiSessionTest` 6 cases (new: while another driver runs 30 frames the main thread does 10 readbacks + 5 releases without failing and the picture stays right;
  switching this driver's default program while another driver runs frames takes effect on the next frame), `test_vk` 127/127, ASan gate PASS. **Stated honestly**: the lock's correctness rests on
  structure and ASan; a mutation would be timing-dependent (not a deterministic red), and this class of guard is "defence in depth" — say so in the report instead of pretending there is a red mutation.
- **S6b landed (2026-11-15, T48 step six b, serial version)**: vk really supports multiple drivers — `Device::createSession()` creates a `Session`
  (one created before `initialize()` is brought up by it; on an already initialised device it is created on the spot with its scratch); `releaseSession()` destroys and forgets it, and the device's own
  driver cannot be returned. The device holds one `frame_mutex`: sessions each have their command pool/fence/timestamp pool/frame gate/scratch/default program, but the cache/allocator/queue do not yet hold
  between two running frames ⇒ **frame bodies are serial** (C10: write it serial first). `VkMultiSessionTest` 4 cases (T8 two drivers with different default programs each draw their own,
  T10 two threads with 6 frames each get their own correct picture, R1 borrow early use late, release and re-borrow), mutations 2/2 red; `test_vk` 125/125, ASan gate PASS.
  **Trap**: calling `createSession()` after the device is initialised must **build the machine on the spot** (otherwise `vkAllocateCommandBuffers` uses an empty pool and segfaults;
  the first version blew up exactly that way). **Still not done (S6c)**: the frame-head snapshot, resident entries living to the watermark, R6 non-blocking release, and `ensureGeometry` wired to `ResidenceTable`.
- **S6a landed (2026-11-15, T48 step six a)**: the SDK's session seam — `RenderDevice::createSession()` defaults to `&executor()`,
  `releaseSession()` defaults to a no-op; `setDefaultContentProgram` **moved** from `RenderDevice` to `RenderFrameExecutor` (default no-op;
  `RenderBackend` is no longer ambiguous). `RenderEngine` holds `session_`: `setDevice` borrows it, changing device / destruction returns it, and frames and the default program both go through it. vk's default
  program moved from `Impl` to `Session` (one per driver, and `Device` overrides it to forward to its own). Criteria: `test_graphics` 587 (+1 borrow/return),
  `test_vk` 121 (+1 default shape), `test_vsg` 556, mutation 1/1 red (destructor does not return). **Trap (must remember)**: after changing the SDK's **vtable**,
  **the dynamic plugin must be rebuilt** — the old `gfx_backend_vsgd.so` segfaults in `VsgBackendPluginTest` (vtable layout mismatch);
  `ninja -C build gfx_backend_vsg gfx_backend_vk` makes it all green again. **Still not done (S6b)**: vk still answers a single default driver; a second driver waits for
  the cache/allocation/submit locks (or the frame-head snapshot), `ensureGeometry` wired to `ResidenceTable`, and the replacement path moving to park.
- **S5 landed (2026-11-15, T48 step five)**: `internal/TargetClaims.hpp` — the device holds `RenderTarget* → SessionId`;
  `begin(session)` issues a frame-scoped `Lease` (its destructor is the only release point, `P3`), and `executeFrame` / `prepareFrame` claim **before `ensure_target`**
  (a rebuild belongs to the holder only, `R5`); a conflict skips just that pass and reports `vk.target.claim_conflict` (one per (target, episode):
  the episode ends after a conflict-free frame or warm-up). Device-level observation point `Device::targetClaims()`. Criteria: `TargetClaimsTest` 7 cases +
  `TargetClaimFrameTest` 2 cases (a lease posing as “another driver” makes the pass be skipped, two attempts report one line, a new conflict reports again after a clean frame), mutations
  **2/2 red** (lease not released / episode not ended), `test_vk` 120/120. **Trap**: the claim in `Session` must come before `ensure_target`;
  one step later and two sessions can rebuild the same target's attachments interleaved.
- **S4 landed (2026-11-15, T48 step four)**: `internal/ResidenceTable.hpp` is the state machine for “who may build this key” (no Vulkan types): <!-- drift-ok -->
  `admit(key, session)` → `Use` / `Build` (a move-only `Claim`) / `Copy(owner)`; `Claim::publish()` is the owner's completion statement, and a destructor without a decision
  ⇒ the entry falls back to `Absent` (rule 3 is enforced by the type); tokens are monotonic and never reused, so after `forget` an old claim's `publish` must fail and counts as
  `Numbers::stale`. Observation points: `numbers()`'s `claims` / `published` / `withdrawn` / `copies` / `stale` / `uploading`
  (the last must be constantly 0). Criteria: `ResidenceTableTest` **8 cases** (including 8 threads racing one key and exactly one `Build`), mutations **2/2 red** (removing the destructor withdrawal /
  removing the token comparison), `test_vk` 111/111. **Not wired up**: `ensureGeometry` still takes the old path; it is wired only when S6 passes the session id (half-wired is worse than unwired).
  It is **not** the SDK's `ResourceTable`: that one answers “may this resident value be placed” per pin, this one answers “who may build it”.
- **S3 landed (2026-11-15, T48 step three)**: the content path was split into three — `ContentCaches` (**device**: programs /
  geometries / instance streams / pipelines / layouts / `ContentImages` / the pipeline cache / `Progress` / `release*`),
  `FrameScratch` (**driver**: constant ring + descriptor pool + set table + `frame_index` + `ring_builds` / `set_builds`),
  `ContentDraw` (**recorder**: holds borrowed references to both, keeping only `prepare` / `prepareScreen` / `record` / `recordFullscreen`).
  `Session` owns `scratch` + `recorder`, and `Impl` keeps only `caches`; `createScratch()` is called after the layout is built, and on teardown
  **scratch goes before caches** (a set's layout is borrowed). Criteria: `test_vk` 103/103 (Debug + ASan), forced rebuild 0 warnings;
  mutation (`FrameScratch::create` not building the ring) ⇒ `ATriangleIsDrawnIntoTheTargetAndProbed` red, green again once restored.
  **Trap**: inside `Session`, `owner` is the **device** — `owner.scratch` / `owner.recorder` are wrong; the ring/recorder are `Session`'s own members;
  only `owner.caches` crosses that line. **T3's lock counting** was not done: a single session has no second reader, so locking would be a dead mechanism (`G8`); it lands with S4's owner/competitor.
- **S2b landed (2026-11-15)**: `executor()` answers `Device::Session`, the frame body lives in it too, and `Device` keeps only three forwards.
  The frame body does not call `Device` members directly: reporting (protected, which the nested class cannot reach) / building a target / declaring loss go through the three faces
  `report` / `ensure_target` / `note_device_lost` on `Impl` (assembled when the device is destroyed). `initialized()` inside the frame body became
  `owner.device != VK_NULL_HANDLE && !owner.device_lost`.
- **S2a landed (2026-11-15)**: the frame machine lives in `Device::Session` (command pool / fence / timestamp pool / `FrameBooks` /
  `FrameGate` / clock window); the device owns it and `destroy()`s it in `shutdown()` (**without resetting the pointer**: after shutdown a report must answer
  “nothing was measured” rather than crash). The frame body (`executeFrame` / `prepareFrame` / `frameReport`) is still in `Device` — S2b;
  its two obstacles were located: the ~25 `reportDiagnostic` calls in the frame body are protected members of `RenderDevice` (the nested class cannot reach them,
  so an assembled sink on `Impl` is needed), and `initialized()` must become `owner.device != VK_NULL_HANDLE`.
- **S1 landed (2026-11-15, T48 step one)**: vk adopted `backend/DeviceClock.hpp` + `RetirementQueue` (a session = a clock window,
  `slots = 1`). `releaseContent` / `releaseRenderTarget` are **two things**: the cache entry is **forgotten on the spot** (the resident count drops at once, re-upload next frame),
  and the Vulkan object **goes to the queue** to wait for the watermark (one slot ⇒ `submitted + 2`, destroyed at most two frames later). Observation point `Device::retirementNumbers()`
  (`pending` / `released` / `device_waits`, the last of which must be constantly 0). `shutdown()` idles first, then clears the seam and calls `releaseAll()`
  (the teardown verb added to the SDK) — skip it and parked objects leak with the session (verified by mutation).
  **Still not done**: the replacement path (the old buffer on re-upload, ring rebuilds) still destroys immediately; S6 must park it too.
- **T48's implementation design is in `.ai/design/graphics-sessions.md` (landed; the shape and the lock table are §2–§4 there)**: a session = a **frame driver** (not a window); the frame-head snapshot makes the record path lock-free; residency is three-state “publish or withdraw”;
  a target claim conflict skips only that pass; retirement **reuses** `DeviceClock` + `RetirementQueue`.
  The correction that decided the division of work: the retired backend's `api::Session` was a **window session**, and its collection / compile scratch was a **device-level singleton**
  — so “a session is closer to a window” was only half right, and what moves into a session is the frame scratch, not the swap chain.
- **Diagnostics carry a stable code (2026-11-15, audit A3)**: `RenderDiagnostic`'s `code` (`vk.<class>.<cause>`) is what the host and the tests
  match on; `message` may be reworded, the code may not; `subject` says “which target this report is about”, and `limit` is the
  `requested` / `supported` pair. The vocabulary is registered in `scripts/diagnostic_codes.txt` (checked both ways: what is used must be registered,
  what is registered must be used), and `check_diagnostic_formats.py` uses `scripts/diagnostic_code_baseline.txt` to set a **cap** on call sites not yet converted
  — a newly written report without a code goes red. **Criterion**: **constructing** a diagnostic (≥3 arguments) must write a code; **forwarding** a `RenderDiagnostic` (`reportDiagnostic(diagnostic)`) does not count — the value already carries the code.
  The registry holds **125 codes** (2026-11-23): `vk.*` for the shipped backend and `engine.*` for the engine's own reports; the retired backend's `vsg.*` family left with it.
  **The reason is named at the layer that knows it**: the content refusal is `ContentRefusal` (category + code + sentence, first one wins) and the device only forwards it; a readback refusal
  is one `ReadbackResult`, mapped in the device where the wait's outcome is known.

- `test_graphics` (model-independent), `test_vk` (the backend, including real-device cases), `test_gui`, `test_core`.
- A backend run is clean when the validation layer reports 0 VUID / 0 SYNC-HAZARD (`VkMsaaTest` / `VkWindowPresentTest` assert the count) and the demo's picture percentage is unchanged.
- Static gates: `check_ai_docs.py`, `check_doc_symbols.py`, `check_include_hygiene.py`, `check_export_annotations.py`, `check_diagnostic_formats.py`, `check_public_docs.py`,
  `check_api_style.py` (API style: no setters/callbacks in values, no `getXxx` accessors, `bool` + out-parameter may not coexist, an `XxxBuilder` must have `build()`;
  4 existing findings are registered in the script's `BASELINE` and are deleted as they are fixed),
  `check_vk_exposure.py` (also CTest `vk_exposure`: V2 no render-API include, V4 shell types, V5 **the SDK's prose
  names no backend** - `\bvsg\b|\bVsg|\bvk\b` except a `vk.<category>.<cause>` code, V6 **the SDK names no
  plugin-internal unit** (`ResidencyClaims`, `TargetTable`) - the set is derived from every plugin `internal/` stem;
  `graphics-architecture.md` C4).
- `scripts/asan_check.sh` / `VN_ASAN_*`; only `skipped == 0` counts as having run the device battery.
- Measuring a backend's per-frame cost: `test_vk`'s measurement cases (`--gtest_filter='*Measure*'`) print µs/frame plus `builds` / `uploads` / `created`, and per-frame host allocations are counted in `../design/vk-backend.md` §9.1; the cost model is that page's §2.4 / §2.16.

## 2026-11-11 — graphics-next proposal set (not adopted; continue here next time)

- Six documents, the outline plus five expansions: `-requirements` (`R1–R30`,
  `N1–N18`, `C1–C12`, `T1–T16`), `-design` (type drafts + hot/cold partitioning + seven algorithms + 7 open questions),
  `-benefits` (benefits/costs `P1–P7` / three migration batches), `-api` (`P1–P32` + `M1–M10` + the three style tiers + where 49 methods go),
  `-hot-paths` (performance budget, animation pose, post-processing dependency graph, extensions, `N11–N18`). Backlog `T32`; **the current design is unchanged**.
- Three judgements settled in the discussion and worth reusing directly next time:
  1. **Three style tiers**: cross-thread / enters a plan / compared ⇒ value (no setters, `withXxx`); has identity / single-threaded / incrementally edited ⇒ object (Qt accessors);
     exists only at creation ⇒ builder (`build()` produces a value). `RenderPass` / `PassChain` / `ShaderProgram` / `RenderControl`
     **cross tiers** today (value semantics, builder, value, adapter respectively).
  2. **Animation does not go through publication**: `Instance::setMatrix` is an edit (hot block CoW + publish); per-frame animation goes through the in-frame `PoseSet`
     (snapshot untouched, one matrix multiply per row). This keeps “half a configuration on screen” out of the animation path and removes backlog `T6` along the way.
  3. **hot/cold partitioning** is the premise that lets “folding stays in the snapshot” and “publish O(change)” hold at once: animation copies only the hot block (~10 KB per block),
     while cold blocks (identity/state/references) are shared zero-copy.
- New gate: `scripts/check_api_style.py` (four rules; 0 new / 4 baseline today).
- The only **production-code** change this session: `af2de738` pulled `sessionChangeAllowed` back to private (I had made it public by mistake).
- The first command next time: `-hot-paths` §8 step 1 — turn the `Measure*` cases from printing into threshold assertions (no architecture change, make performance regressions visible).

## 2026-11-11 — graphics-next second-round audit (action order rewritten)

- Added the second-round audit: `X1–X10` cross-document contradictions, `A1–A13` design gaps,
  `R31–R39` / `T17–T31` / `K7–K11` additions. **The proposal is still “not adopted”; the current design is unchanged.**
- The most critical one, A1: the new design's `DrawItem` carries only `id` and loses the revision; when content changes, an in-flight old frame looks up the new value by id,
  directly violating `R9`/`I1`. Today's `RenderCommand` instead carries `GeometryDescriptionPtr`/`MaterialDescriptionPtr`
  (`ContentStore` also keeps rows for old revisions until the frame completes). Fix: `ContentRef{id,rev}` or store value pointers in the cold block;
  the engine table keys on `(id, generation, revision)`. **Fix this before talking about a snapshot prototype.**
- The rest that must be fixed first: A2 picking identity is `InstanceId` + `FrameResult` lacks View/pose; A3 the shared prototype needs “one writer domain +
  comparing the prototype revision at publish”; A4 `Instance` must keep its prototype alive; A5 prototype instantiation's “10 matrix multiplies” does not hold (5000×10 is 50,000,
  and memory multiplies per instance); A6 `DrawItem ≤64 B` is already exceeded by its fields and `sort_key` is 32 bits short; A7 copying the publication metadata wholesale is not O(change);
  A8 culling `chain[0]` blocks does not hold and the `local_box_union` field does not exist.
- Evidence discipline: 2519 = the proposal baseline (8 files .hpp+.cpp, cpp only 1212; the current prototype is 2702 after adding select/facts, K5 still uses 2519 as the denominator); ContentStore 1016 lines, lifetime tokens 75 (six tokens) / 100 (with parked);
  RenderEngine 1309 lines; test_graphics 548 (at proposal time; 559 now) / test_vsg 537 / ctest 30 suites; 2000 drawables re-measured about 2074–2128 µs (204 µs for 200);
  “47 includes” is only 23 files today, “126 bools” is 110/152 by scope — numbers must carry their command, or they drift.
- Action order (replacing “the first command next time” above): ① fix the X/A1–A4 documents + add K7–K11; ② `-hot-paths` §8 step 1 (Measure thresholds)
  + the evidence script; ③ `detail::` snapshot + pure select (**without prototype instantiation**, content references carry a revision); ④ lifetime/registry; ⑤ plan values +
  `prepare` + one Session with several Surfaces; ⑥ prototype instantiation as a separate experiment (first settle A5's shared local rows + per-instance transform).
- One-sentence conclusion: an immutable value that crosses layers must land on a reference — **a reference carrying only an id is not an immutable value**, it just pushes the version problem into the engine table.

### Landing (same session, 2026-11-11)

- **Step 0 done**: `X1–X10` / `A1–A13` in the six proposals were revised per the audit — `ContentRef{id,rev}`,
  `DrawItem` 24 B + a 64-bit `sort_key`, `world_bound` block culling, `PoseEntry` subtree propagation, `FrameQuery`/`PickResult`,
  `prepare`, one Session with several Surfaces, the `Result<void>` specialisation, `C2b` writer domain, `R31–R39`/`T17–T31`/`K7–K11`.
  The proposal is still “not adopted”; `.ai/design` was not touched.
- **Step 1 done**: `SceneTest.MeasureWhatOneCollectionCostsWithAMovingCamera` now has a threshold
  `drawables*3+1000` µs (sanitizers only print); measured 200→204 µs / 2000→2128 µs, both pass. Added
  `scripts/measure_graphics_claims.py`: bridge 2519 (at proposal time; 2700 now), ContentStore 1016/75/100,
  RenderEngine 1309/50 public/22 includes, SDK 75/99, bools 110/152, tests 548/537/30 (at proposal time; 559/537/30 now).
- Next time start at step 2: `detail::Snapshot` + a pure `select`, **content references carry a revision, no prototype instantiation yet**;
  run `K1–K3` + `K7` first. Do not skip `ContentRef` — that was the core correction of this audit round.

### Step 2: chunked snapshot + incremental publication (2026-11-11, Debug results)

- `SceneSnapshot` is now an immutable snapshot of 32-row chunks: `makeSceneSnapshot` reuses unchanged chunks from the previous version;
  the `SceneRows::snapshot` cache hangs off the internal `SceneBake` (moved over on a full rebuild), and `Scene`'s public layout is unchanged.
- **What a shareable chunk means (2026-11-19, review 6)**: a row is unchanged only when BOTH its node content epoch and its fold serial
  (`Row::resolved_serial`, moved by the fold's one writer `storeResolved`) are unchanged. The epoch alone could not see an edit's effect on the
  subtree BELOW the edited node (an announcement climbs to the ancestors only), so a chunk of pure descendants was served from the previous
  publication. The fold now stores the inherited state / material / program on EVERY row, containers included, because that is the seed a re-fold
  below it reads back. A full rebuild reports every row as moved (a fresh row cannot claim the same fold answer): the edit path shares, a rebuild copies.
- `Scene::ensureRows` gained an incremental path: find edited rows by each row's `Node::contentEpoch`; check structure/visibility/parent order
  fully; only the hot fields local / opacity / layers / draw order / view placement may refresh in place,
  everything else (state / geometry / material / primitive / box) falls back to a full `buildRows`.
- Five `SnapshotTest` cases pass: pure-select equivalence, old revision, transform increment, 2000-row timing, resident memory; `test_graphics` 559 pass (plus 6 in `ContentRegistryTest` / `ResidencyTableTest`).
- **1 changed row out of 2000**: Debug publish ≈ 2.2 ms / select ≈ 1.3 ms; **RelWithDebInfo publish ≈ 154–203 µs /
  select ≈ 293–307 µs**, both K1 (≤500 µs) and K3 (≤×1.2) pass; shared 62/63 chunks.
- **K2/N3 pass**: `MeasureWhatASnapshotKeepsResident` measures the snapshot resident at about **1.03× the row table** (K2 ≤3×, N3 ≤2×).
- **N2 was adjusted to ≤250 µs** (2026-11-11): 50 µs needs content-side dirty notification, which conflicts with “Node has no back pointer to Scene”;
  203 µs is inside 250 µs, and the RelWithDebInfo timing test now asserts N2. Next: step 3
  (the engine table of `ContentRegistry` + `ContentRef{id,rev}`). Do not take Debug's 2.2 ms as the final number.
  **Superseded 2026-11-23**: the case now asserts the shared-chunk shape instead of a wall-clock limit - see the
  dated entry at the end of this file.

### Step 3a (identity/residency prototype; 2026-11-11)

- New internal `ContentRegistry.{hpp,cpp}`: `Handle` (gen24|domain8|index32), typed `Id<Tag>`,
  `allocate<Tag>()`, generation/domain checks, 24-bit wraparound retirement slots; `ContentRef{id,rev}`;
  `ResidencyTable` (collectable/reclaim when `last_epoch < oldest_live`, revision is part of the key).
  **Retired 2026-11-28**: the class and its three cases are deleted - the shipped backend keys by identity and ends
  entries nobody holds (`graphics-content-lifecycle.md` 2.10, `vk-backend.md` 2.25); do not revive the epoch table.
- Added 6 cases in `ContentRegistryTest` / `ResidencyTableTest` (stale handle, cross domain, duplicate release,
  collectable enumerable, revision key, touch extends life); `test_graphics` 559 pass.
- **3b settled on B by design (public identity = `Handle`), first segment landed** (2026-11-11): new public
  `sdk/vine/graphics/ContentId.hpp` (`Handle`/`Id<Tag>`/`ContentRef`/`ContentRegistry::instance()` + `std::hash`),
  and `Node` holds a `NodeId` (allocated in the ctor / released in the dtor, `Node::id()`). Row identity moved to `NodeId` everywhere: `Row::identity`,
  `RenderWorld::RowId`, `Delta`, the mirror delta, `SceneSnapshot::identities`; public `RenderCommand::row`
  (`const void*`) → `RenderCommand::node` (`NodeId`), and `Collected/CompiledCommand`, `GeometryFacts`,
  `ContentStore`'s geometry table key on `NodeId` accordingly. A hand-written command with no node uses `geometry->id()`.
  Evidence: `test_graphics` 559 / `test_vsg` 537 / ctest 30/30. After the change **clean the old objects before building** (the `Node`/`RenderCommand` layout changed).
  Still not done: ① `Geometry`/`MaterialBase`/`ShaderProgram`'s own ids, so `ContentRef` becomes the only key (the geometry table is
  `(NodeId, rev)` and the material table still keys on the address = A1's residue in the backend); ② merging the plan row's geometry into `ContentRef geometry`;
  ③ replacing `markUsed`/parking/`kept` with an epoch table (done for the reference backend, whose table is now retired:
  the shipped backend sweeps by share count). Do not half-migrate `ContentStore` between those three steps.

### Step 4 (material identity; 2026-11-11)

- `MaterialBase::id()` (allocated in the ctor / released in the dtor). `MaterialFacts::material` became a `ContentRef` (revision in the key,
  the separate `revision` field deleted); `CompiledCommand`/`CollectedCommand::material` are `ContentRef` too.
- `ContentStore::ensureMaterial` now **appends a row per revision** and deletes old rows after parking (no more in-place replacement + `RetiredMaterial`/`kept`);
  `materialEntries()` is “one row per revision”. `MaterialArena`/`BlockStorage`/`ContentSweep`/`released_materials` key on `MaterialId`.
- The material revision rule in `FrameRecorder::snapshotCommands`: a published value uses its value revision, otherwise the object's current revision —
  it must agree with `ensureMaterial`'s rule, or hand-written commands and the table miss each other forever (measured).
- **`ContentRef::revision` is `std::uint64_t`** (the design draft said uint32): every `revision()` in the SDK is 64-bit.
- Test helper: `tests/test_vsg/TestMaterialFacts.hpp` (`materialId()`/`materialRef()`/object → `ContentRef`).
- Next: `ShaderProgram::id()` + `ProgramRef` → `ContentRef` (the program table also keys on `(id,rev,variant,kind)`);
  merge the plan row's `geometry`+`geometry_revision` into `ContentRef geometry`; then epoch reclaim.
- This step changed only the internal `SceneBake` / `SceneSnapshot` / `Scene::ensureRows` / `DrawListBake`; the public API is unchanged.
  All of `Scene`'s caches/epochs live in the internal `SceneBake`, to avoid changing the public class layout (temporarily adding a field once crashed test_vsg's ABI; reverted).

### Step 5 (program identity; 2026-11-12)

- `ShaderProgram::id()` (allocated in the ctor / released in the dtor). The `ProgramRef` type is deleted: plans/records (`CollectedCommand`,
  `CollectedDraw`, `CollectedFrame::default_program`, `CompiledCommand`, `CompiledDraw`, `CompiledFrame`),
  `PipelineKey::program`, `Scope::Entry::program`, `ContentHalves::Key::program`, `ContentSets::Key::program`
  are all `ContentRef`.
- `ProgramFacts::program` is a `ContentRef` (the separate `revision` and `generation` fields are deleted); the program table builds rows by
  `(ProgramId, revision, variant, kind)`. `ContentStore`'s live table keys on `ProgramId`; `ensureProgram`
  takes the revision from the tracked object (the plan's revision does not take part in building a row; the rule is still “a row describes what the object is now”).
- Diagnostics: `ContentFacts::program_names` (one `ProgramNameFacts` per identity) + `programName()`. Reason: a plan carries only
  a handle, and a program whose “text was rejected” has no `ProgramFacts` row, yet `describeMissingContentHalf` must still say which program it was.
- Tests: `test_graphics` 559 / `test_vsg` 538 all green; `ContentHalvesTest.AnotherProgramIdentityIsAnotherHalf`
  pins “two program objects with the same text and the same revision do not share a half” (it used `generation` before, the handle now).
- Next: merge the plan row's `geometry` + `geometry_revision` into `ContentRef geometry`; then replace `markUsed`/parking with
  `ResidencyTable` epoch reclaim. After `ProgramFacts::generation` is deleted, `ADR-2026-11-09`'s “holding is identity” is left only in the upload table
  (`Buffer`).

### Geometry rows merged into `ContentRef` (landed 2026-11-12)

- Plan row: `CollectedCommand` / `CompiledCommand`'s `geometry` (`NodeId`) + `geometry_revision` merged into one
  `vn::graphics::ContentRef geometry`. The only producer is still `FrameRecorder::snapshotCommands` (identity from
  `RenderCommand::node`, falling back to `geometry->id()`; revision from `description->revision()`),
  and `FrameCompiler::resolveCommands` only copies.
- Facts and tables: `GeometryFacts`'s `geometry` + `revision` merged into the same ref; `GeometryKey` / `compareGeometry` /
  `orderGeometryRows` and `findGeometry(facts, ContentRef)` use one key; `ContentStore`'s `eraseGeometryRows`,
  `liveGeometry`, `ensureGeometry` and the geometry table all use one ref. `ensureGeometry` still builds rows from `live.shape->revision()`
  (the plan's revision does not take part; the rule matches program/material).
- **Types**: geometry's identity is the `NodeId` that `Geometry` inherits from `Node` (`Geometry::id()` = `Node::id()`),
  and `ContentRef::revision` is the geometry revision. **Do not invent a `GeometryId` for this** (`ContentId.hpp` has the tag, but nothing
  allocates it today); for a typed view use `ref.as<vn::graphics::NodeTag>()`.
- Consumers only changed their parameters: `ContentHalves::halvesFor`, `ContentPass` (two `findGeometry` calls), `ContentSets::setsFor`.
  `ContentHalves::Key` / `ContentSets::Key` carry no geometry identity (only layout / set / source), so those keys did not move;
  `RenderWorld` / `SceneSnapshot` / `Scene` row identity did not move either (they were already `NodeId` keys).
- Test helpers (`TestGeometryFacts.hpp`, the hand-built plans in `ContentStoreTest` / `ContentSweepTest` / `ContentHalvesTest`) keep the “object + revision” entry
  but build one ref internally — the plan-row API has one ref only.
- Verification: `test_graphics` / `test_vsg` / ctest 30/30 all green.
- Next (landed, see the next section): `ResidencyTable`'s epoch reclaim replaces `ContentStore`'s `markUsed`/parking/`kept`.

### Row lifetime moved to epoch reclaim (landed 2026-11-12)

- `ContentStore`'s `markUsed` / `release_token` / `release_requested` / `retained` / park are all deleted. Every
  geometry / program / material row carries `last_epoch` (the last frame a plan hit it, stamped per row by `tablesFor`);
  `Data::reclaim()` runs once at the top of each frame's `tablesFor`: rows with `last_epoch < completedFrame() + 1` **and no longer the entry's
  current answer** (`isCurrent`) leave. `RetirementQueue` is still only for GPU objects (uploads, halves, descriptor sets).
- **The “current answer” half cannot be omitted**: culled / hidden content is not hit by the plan this frame, but it is still the live entry's current answer, so the row (and the upload
  it declares) stays; otherwise `ACulledGeometryKeepsItsUploadsForAHundredFrames` and design F27/F28 would break.
  Released entries and superseded revisions are no longer the current answer and go by epoch (no time window).
- Entries (`Live*`) outlive one more step: a `released` mark (`release*` / `releaseAbandoned`) + no rows ⇒ `dropReleased()`
  drops the entry; “no rows” is answered by the table's per-identity row count (`Table::rowsOf`). A material arena slot goes into
  `material_slots_pending` when its entry is dropped, and the next `releaseAbandoned` hands it to `BlockStorage::releaseMaterial` (one frame later than the old park).
- `Table<Row, Storage, MakeOrder, KeyOf>`: `append(row, storage, epoch)` / `stamp(row, epoch)` /
  `reclaimBefore(oldest_live, keep, onErase)` / `rowsOf(key)`; `epochs_` moves together with `rows_`/`storage_`.
- API: `tablesFor(frame, timeline)`, `releaseGeometry/Program/Material` no longer take a timeline/retirement,
  `releaseAbandoned(released_materials)`, `releaseAbandonedContent(store, images, released_materials)`;
  `ContentStore::retained()` is deleted.
- Tests: the `Frames` helper (`ContentStoreTest`) drives begin/submit/`completeUpTo(frame - slots)`; old park cases were renamed
  to "...OnceNoPlanNamesThem", `AReleaseThatCannotBeParked...` was deleted, and
  `AReleaseWithoutCompletionEvidenceKeepsTheRows` and `AnAbandonedEntryKeepsItsObjectUntilItsRowsLeave` were added.
- Evidence: `measure_graphics_claims.py`'s lifetime tokens 75 → **1**; `test_vsg` 537 / `test_graphics` 559 / ctest 30/30.
- Trap: `tablesFor` returns a reference to the store's `d->facts`, which several records rewrite; read assertions immediately after each record.

## 2026-11-12 — `releaseContent` entries completed (MaterialBase + one stream)

- **`Material` → `MaterialBase`**: `RenderCommand::material` is a `MaterialBasePtr`, and `MaterialInstance : MaterialBase`
  is **not** a `Material`; the old concrete-class `obj_cast` made every instance fall through to the end of the dispatch and return false (rows and arena slots never released).
  `VsgBackendTest.ReleasingAMaterialInstanceDropsItsResidency` verifies it the other way: changing it back to `Material` goes red.
- **buffer dispatch**: `Buffer<T>` is not an `Object` (design 2.6 deliberately keeps it outside the content-object system), so
  `releaseContent(rptr<const Object>)` cannot receive it at all — what was added is **two reference-parameter overloads**
  (`const vn::Buffer<float>&` / `const vn::Buffer<std::uint32_t>&`), one layer each through `RenderDevice` → `RenderEngine` →
  `VsgBackend`. **References**, not pointers: `releaseContent(nullptr)` still resolves to the Object overload (three pointer overloads would make
  that null assertion in `HeadlessBackendTest` ambiguous outright), and “a buffer that does not exist has no residency to drop” is not an input in the first place.
- Implementation: `backend/ResourceTable::retireIf(drop, timeline, retirement)` (`retireUnpinned` is now just its negation) +
  `StreamUploads::releaseBuffer(address, timeline, retirement)` (both tables look up by `key.buffer`, parking rather than destroying;
  before the parking window is learned it is kept and counted as retained). `VsgBackend::releaseStreamBuffer` uses the **device's** clock/queue, not a window's.
- Semantics: only this one stream's GPU copy is dropped; the geometry's rows and tables stay, and the next frame that draws it re-uploads. To drop all streams of a geometry → drop the geometry.
- Evidence: `VsgBackendTest.ReleasingAStreamBufferDropsTheUploadButNotTheGeometry` (`uploads().live()` 2 → 1 →
  2, `geometryEntries()` stays 1, `uploads()` rises again); `test_vsg` 539 all green, `test_graphics` / the gates 0.

## 2026-11-12 — ADR-2026-11-10 step 3: textures move into the pin model

- **There are two declaration indices now**: `ContentDeclarations` borrows the buffers / textures tables at once (`declaresBuffer` /
  `declaresTexture`); in `ContentStore` both share one `Declarations` class (address → reference count: append adds, erase subtracts,
  zero deletes), and `GeometryTable` and the new `MaterialTable` each hold one. A material row declares / withdraws
  `slots[].texture` on append / reclaim.
- **`MaterialImages::beginFrame(declarations, imported)`**: the declaration = a material row slot **or the frame's pass-imported input**
  (the address of an `ImportedTexture` in `CompiledPass::inputs`; `ContentAssembly::beginFrame` collects them into a reused vector),
  and the other half is the entry's own `owner->revision()`. **No parking**: the entry holds only a lookup share, and the descriptor set holds the view / sampler itself.
  `releaseAbandoned()` is deleted and a cumulative `released()` count added; `VsgBackend::releasedTextures()` reads it.
- **`ContentSweep.{hpp,cpp}` and `ContentSweepTest.cpp` are deleted**: what was left was a wrapper over half of the store, and the name did not match the behaviour. <!-- drift-ok -->
  `VsgBackend::sweepAbandonedContent()` calls `store->releaseAbandoned(...)` directly and the documentation moved into the comments there;
  the default-material assertion moved to `ContentStoreTest.TheDefaultMaterialIsNeverAbandoned`.
- **Trap (a real defect the tests found)**: a frame with empty `passes` takes `commitFrameThrough`'s early-return branch, which did not run
  `recordContent` ⇒ the image sweep did not run ⇒ when "the host stops drawing anything" a texture was never released. The early-return branch now calls
  `assembly->beginFrame(...)` too.
- **Trap**: `std::span<const Texture*>` cannot be constructed from a `const std::vector<const Texture*>` (libstdc++'s range
  constraints), so a local vector must be writable.
- **Semantic change (the ADR's cost, T27)**: a texture is pinned only by live content — a texture the host holds but no material/import references leaves on the next frame.
  `VsgBackendTest.AWorkingSetLargerThanTheOldTextureBoundStaysResident` assumed exactly the old holding rule and was deleted;
  “no capacity cap” is still pinned by `MaterialImagesTest.EveryLiveTextureKeepsItsImages` (300 entries, no frames run).
- Mutation check: making `declared` constantly true ⇒ 3 new cases all red. `test_vsg` / full ctest 30/30, gates 0.

## 2026-11-12 — ADR-2026-11-10 step 4: material blocks move into the pin model

- **A pin is a material identity** (not `(identity, revision)`): the arena has one slot per identity, and the “still alive” half is the material table's
  per-identity row count — so `ContentDeclarations` borrows `Table::rows_of_` directly
  (`declaresMaterial(id)` = `find(bits)`), with **no second bookkeeping**. As long as a row still answers (including a superseded revision), the slot stays pinned.
- **builder / destroyer**: writes are still `MaterialArena::note` (the same memo as before while recording: 0 writes in steady state, one block per edit, a second write in the same frame is
  `Unchanged`); releasing a slot became `MaterialArena::retireUnpinned(is_live)`, asked once per frame by `BlockStorage::retireUnpinnedMaterials(
  declarations)` in `ContentAssembly::beginFrame` (after the tables are published): O(slots), not following the content.
- **No parking, release at once**: the arena's copy rotation is that window — “dropping the right to reuse the slot”, not bytes an in-flight frame reads.
  Parking would even have a hole: if content came back and rebuilt the entry inside the window, the parked slot would still be returned on expiry, and the entry's offset would then be written dirty by another material.
- **`ContentStore`'s three release loops → one `retireOwner`**: marking (`Live::isAbandoned()`: geometry asks the object or the
  shape, program/material ask the object) and dropping (`released && rowsOf == 0`) happen in one pass; `dropReleased()` is just
  `retire(false)`. `material_slots_pending`, the exit of `releaseAbandoned(released_materials)`,
  `BlockStorage::releaseMaterial` (the last production call site) and `VsgBackend::abandoned_materials` are all deleted.
- **Header trap**: `BlockStorage.hpp` cannot include `ContentFacts.hpp` — `ContentFacts.hpp` includes
  `ContentPipeline.hpp`, which requires `BlockDescriptors` to be included first, and `BlockDescriptors.hpp` is exactly what includes
  this file ⇒ a cycle. Use the forward declaration `class ContentDeclarations;` (references only) and put the implementation in the `.cpp`.
- **Counters**: `ResidencyKind::MaterialBlocks`'s `retired` went from “absent” to the arena's `retired()` (the residue of a3's old line
  “no release path - eviction only” is now measured at 0); `BlockStorage::materialResidency()` is filled in too.
- Cases: `CoreMaterialArenaTest.ThePinSweepReturnsTheSlotsNoLiveContentNames`,
  `BlockStorageTest.AMaterialSlotIsReturnedOnceNoLiveRowDeclaresIt` (real device),
  `ContentStoreTest.AMaterialDeclaresItsIdentityForAsLongAsARowAnswersIt`; a3's residual assertion became
  `liveMaterials() <= base_slots` (measured back to 0 every cycle). `test_vsg` all green.

## 2026-11-12 — graphics-next step 1: the plan is a value (`Plan` + diff by name + stable codes)

- **New public values**: `Plan` (an ordered `PassDesc` list; a pass's **name** is its identity), `PlanProblem { code, pass, detail }`,
  `PlanProblemCode` (`EmptyPassName` / `DuplicatePassName` / `UnknownInput` / `DependencyCycle` /
  `TooManyPasses` / `SessionBusy`), `kMaxPlanPasses = 64`, the pure function `validatePlan(plan, external_outputs)` and
  `planCodeText(code)`. Header `Plan.hpp`, implementation `src/Plan.cpp`.
- **Engine entry**: `RenderEngine::applyPlan(plan) -> vector<PlanProblem>` (empty = applied) and `RenderEngine::plan()`.
  Diff by name: a new name `makePassNode` + `insertEntry`; same name and same kind ⇒ `setDesc` **in place** (the node and backend state survive,
  P7); same name but the kind changed ⇒ delete and rebuild (keeping owner/role); a pass the plan does not name ⇒ `removePass`. The whole plan must validate
  before anything is applied, **all or nothing**.
- **`plan()` writes the effective order into `desc.order`**, so `applyPlan(engine.plan())` is idempotent (a pass that only declares a stage
  is not reordered by reading it back).
- **Naming**: `RenderEngine`'s old private `PlanProblem` (sentence identity) was renamed `CompileProblem` — the public `PlanProblem`
  is “a shape defect + a stable code”, and the two are not the same thing; `FramePlan` is still the **compiled** view and `Plan` is the declaration.
- **Trap**: `validatePlan` must use **two** maps — pass names (the diff identity, which must be unique) and `output.name` (the producer a consumer
  resolves). The first version merged them into one map and the cycle and feedback cases went red on the spot.
- **Tests**: `PlanTest` (12) — T7 (a pass exists and really runs with no add call), read-back idempotence, rename, in-place update, the four code classes +
  feedback is not a cycle, shape unchanged after a refusal, code spelling, `describe`. `test_graphics` 571 / `test_vsg` 540 (one
  existing window case red on the first run, green alone: the host window reports the known occasional `4294967295x4294967295`) / full ctest 30/30.
- **Docs**: `graphics-frame-pipeline.md` §3.1/§3.6/§8/§9.1/§9.3/§10 updated; `K1–K11` land in §8.1 as the in-repository
  authoritative copy (`K4`'s denominator became “the case count when that step started”); §9.3 corrected to “the `addPass` family is deleted in step 5” (the old table contradicted `C11`).
  `-audit` was **not deleted**: it is the source of `R31–R39` / `K7–K11` and is cited as evidence by two ADRs.

## 2026-11-12 — graphics-next step 2: `publish` returns four states (internal half)

- **Why**: `ContentMirror::publish` / `FrameWorker::publish` returned `bool`, and the same `false` meant three different things
  — “nothing changed”, “frozen inside a batch”, “the channel is full, retry later”. A caller could not decide between retrying and reporting, and `T31`'s “explicitly unpublished inside a batch” had nowhere to be expressed.
- **New values**: `src/viz/graphics/src/PublishOutcome.hpp` (deleted in 5b-2b)<!-- drift-ok --> — `PublishStatus{Posted, Unchanged, InsideBatch, Refused}`
  + `PublishOutcome{status, held}` (`held` = the version the mirror holds after the call, empty before the first publish) + `explicit operator bool`
  (keeping the old “was it published” reading, so not one existing `EXPECT_TRUE(publish(...))` changed) + `posted()`.
- **How “inside a batch” is told apart**: `SceneRows::editing(scene)` (a friend, reads `edit_depth_ > 0`). **Ask it first**, then compare versions: a batch's version is
  deliberately frozen and cannot be compared; asking first also stops a long batch from paying one row build every frame.
- **Not done**: a public `Scene::publish()`. No public snapshot type carries “the previous snapshot” today, so publishing it now could only answer a version number nobody can use
  and would create two truths with the mirror's bookkeeping. It belongs with “implicit publishing inside a frame disappears” in step 5 (§9.3 row 2 was rewritten).
- **Assertions**: three existing cases were upgraded from `EXPECT_FALSE/TRUE` to state assertions (`Unchanged` / `InsideBatch` / `Refused` / `Posted`),
  with no duplicated new cases. `test_graphics` 571.

## 2026-11-12 — graphics-next step 3, settling the seam first: warm-up cannot be “run a frame without submitting”

- **The obvious implementation the code ruled out**: `VsgBackend::executeFrame`'s loop
  (`openFrameBooks` → each pass → `closeFrameBooks` → submit) looks like it could “run to the end without submitting”, but
  `Session::beginFrame()` calls `viewer->advanceToNextFrame()`, which **acquires** a swap-chain image:
  no submit ⇒ the next frame has no image to acquire (starvation); submit ⇒ it is no longer warm-up. And a pass that draws to the window can only draw into that image,
  so that approach cannot even cover it. **Recorded in §7 rejected option D11 / §6.11 P11.**
- **The chosen seam**: warm-up only does the **value** side — halves / descriptor sets / uploads. The key is computed by
  `drawNeeds(compiled pass, draw)`, built by `prepare` and read by `ContentPass::record` (one builder, two consumers,
  `G1`). The window target's format is answered by `WindowTarget::facts()` (const, no acquire).
- **Entry**: `RenderEngine::prepare()` compiles to a `FrameDescription` first, and the backend receives **the same value** as `executeFrame()`
  (one line, two verbs, no new noun); the snapshot entering that input is step 5.
- **§9.3 step 3 therefore splits into 3a / 3b**: 3a = the answer (`T32`: the reported key set = the key set this frame actually builds),
  3b = pre-building (`T7`/`T10`: `builds` delta 0 after warm-up). One revertible commit per row.
- **Next**: 3a — locate the key-construction point in `ContentPass::record` (around line 1235, with the comments on `PipelineKey::variant`
  and topology), extract it into a pure function, and let `prepare` go through the same function.

## 2026-11-12 — graphics-next step 3a landed: `drawNeeds` is the only key builder

- **New files**: `src/plugins/gfx_backend_vsg/include/vine/backend_vsg/internal/DrawNeeds.hpp` + `src/internal/DrawNeeds.cpp`.
  The `DrawNeeds` value + `Miss{None,Geometry,Material,Program}` + `keyFor(compatibility)`; two `drawNeeds` overloads:
  `(pass, CompiledCommand, facts)` = a content draw, `(pass, CompiledDraw, inputs)` = a full-screen packet (**no facts needed**:
  its identity is all in the plan + the caller's offer). `sampledColorCount` / `sampledDepthCount` moved from `ContentPass.cpp`'s
  anonymous namespace into the header (`record`'s set construction and `serveHalf` use the same spelling).
- **Two pairs of counts, one rule**: `set_colors/set_depths` = how many the frame's input set binds (a pass fact); `key_colors/key_depths`
  = how many the pipeline key writes (a program that does not sample set 1 ⇒ 0, with `programSamplesInputSet` left in the .cpp anonymous namespace). Both pairs
  are written in one place, so they cannot diverge.
- **Duplication deleted**: the variant/layout/program/Key construction in `ContentHalves::halvesFor`; `recordCommand`'s
  four-way geometry/material/variant/findProgram/half match (→ `halfFor(needs)`); `recordFullscreenDraw`'s source
  search and six hand-filled key fields; the third lookup in `describeMissingContentHalf`. `recordCommand` lost two parameters
  (`sampled_color_count/depth_count`) and reads `needs.set_*` instead.
- **T32 (device-independent)**: `ContentHalvesTest.TheReportedNeedsAreWhatTheFrameBuilds` — the identity is **hand-written** by the case
  (expectations are not fed from `drawNeeds`), then compares (a) the answer, (b) `halvesFor`'s half, (c) the pool's key set after recording (`keyOf(1..N)`,
  ids monotonic from 1 and never reused). `ContentPassTest.AMultiLayoutScopeServesEveryHalfItWasBuiltFor` got the same
  key-set assertion (on the recording side).
- **Mutations 3/3 red**: `keyFor` dropping topology / dropping variant, and `recordCommand` overwriting
  `record.key.compatibility` again.
- **Trap**: do **not** clang-format large files like `ContentPassTest.cpp` / `ContentHalvesTest.cpp` wholesale (it reorders existing <!-- drift-ok -->
  `Scope::Entry{...}` and `using` order); format only the new files and `ContentPass.*` / `ContentHalves.cpp`. <!-- drift-ok -->
- `test_vsg` = 541 cases / 78 suites all green. Next = 3b: the `RenderEngine::prepare()` entry +
  pre-building from the answer (criterion: `builds` delta 0 after warm-up).

## 2026-11-12 — graphics-next 5a: the shadow snapshot seam (`T34`)

- **New files**: `SnapshotSource` (`SceneSnapshot` → `DrawListSource`, memoised by `SceneSnapshot::revision`),
  `DrawListDiff` (field-level comparison).
- **Switch**: `ContentMirror::setSnapshotShadow` / `FrameWorker::setSnapshotShadow`, off by default; the shadow only compares, never replaces.
  `publish` takes the shadow with `SceneRows::snapshot(scene)` **after a successful post**; the frame protocol guarantees the engine half starts only after the content half
  completes, so “new rows, old shadow” cannot happen.
- **Trap**: do not build a snapshot from a COPY of the rows — it clears `nodes` / `node_epochs`, so `makeSceneSnapshot` loses chunk sharing; the publication cache
  lives on `ScenePublisher` (`publication_cache_`) and survives a table rebuild (moved out of `SceneBake` on 2026-11-19).
- **What the diff compares**: `DrawListDiff` compares row identity / geometry + description / material + program / world / opacity / order /
  authored_state / instance slice; the order is the select's draw order (commands do not store a sort key).
- **Tests**: `SnapshotShadowTest` 600 frames (transform / opacity / material / placement edits) + an old picture inside a batch + an old snapshot's
  material/geometry/program + the empty-snapshot mutation; `FrameWorkerTest.TheSnapshotShadow...` for the frame-level seam. `test_graphics` 577 / `test_vsg` 542 /
  ctest 30/30 / TSan 0.

## 2026-11-12 — graphics-next 5b-1: Published mode binds the snapshot

- **Source flipped**: `FrameWorker::runPass(Published)` now binds every draw to `ContentMirror::snapshotSource()`; the old
  `RenderWorldSource` is only reachable through `legacySource()` as a shadow, and `setLegacyShadow` is off by default. `FrameMode::Mirrored` was renamed
  `Published`.
- **Publication**: `ContentMirror::publish` always takes `SceneRows::snapshot`; it calls `SceneRows::publish` + post only when LEGACY is on.
  The snapshot is built first and legacy posts after; when legacy is refused neither advances (the old tests' Refused semantics).
- **Trap (a test caught it)**: `SnapshotSource::beginFrame` must call `DrawListMemo::beginFrame` with the **previous frame's** token
  like `RenderWorldSource`/`Scene` do, or every frame deletes the previous frame's memo entirely; `PassesSharingSceneAndCameraCollectOnce...` went red on the spot.
- **Tests**: `test_graphics` 577 / `test_vsg` 542 / ctest 30/30 / TSan 0.

## 2026-11-12 — graphics-next 5b-2a: public `Scene::publish()`, `FrameWorker` holds `SnapshotSource` directly

- **Public entry**: `ScenePublishStatus` / `ScenePublishResult` (`Posted` / `Unchanged` / `InsideBatch`, no
  `Refused` any more); `Scene::publish()` uses `SceneRows::snapshot` + `published_snapshot_revision_` to decide `Unchanged`, and does not advance inside a batch.
  `ScenePublishResult` has `posted()` and an explicit `operator bool`.
- **Source ownership settled**: `FrameWorker` no longer goes through `ContentMirror`; each content has a `{content, unique_ptr<SnapshotSource>}`,
  `publish(Scene&)` calls `scene.publish()` and then hands the snapshot to the source; `drain`/`applied`/the LEGACY shadow are all deleted; `run` became void.
- **Trap**: a second `FrameWorker` calling `publish` on the same scene gets `Unchanged` (not `Posted`), so the old tests'
  `ASSERT_TRUE(publish(...))` had to accept `Posted|Unchanged`.
- **Tests**: `FrameWorkerTest.PublishAnswersPostedUnchangedAndInsideBatch`; `test_graphics` 577 / `test_vsg` 542 /
  ctest 30/30 / TSan 0.

## 2026-11-12 — graphics-next 5b-2b: delete the old mirror / delta / version

- **Deleted**: `ContentMirror` / `DeltaChannel` / `RenderWorld` / `RenderWorldSource` / `PublishOutcome` are all gone;
  `SceneRows` keeps only `snapshot` (`version` / `editing` / `publish` deleted with them). `DrawListMemo` stays as `SnapshotSource`'s
  pure per-view cache; `Scene::refreshBoxes/refreshMaterials` stay (snapshot inputs).
- **Tests**: `ContentMirrorTest` 11 + `RenderWorldTest` 7 + `DeltaChannelTest` 5 = 23 LEGACY cases deleted;
  `RenderWorldTest.cpp` keeps only `SnapshotTest` and `DrawListBakeTest`; `SnapshotShadowTest.cpp` became
  `SnapshotSourceTest` (published source vs Scene collecting directly, 600 frames + inside a batch + T17 + the empty-snapshot mutation).
- **Counts**: `test_graphics` 554 / `test_vsg` 542 / ctest 30/30 / TSan 0. 5b-2c (the `addPass` family /
  `PassRegistry` runtime refusal) was not done.
- **Trap**: `RenderEngine`'s contentCollectCount/ReuseCount read `FrameWorker::memoStores/Hits`; with LEGACY deleted
  only `SnapshotSource`'s memo is left, and `PassesSharingSceneAndCameraCollectOnce...` should still be green (`beginFrame`'s previous-frame
  grace is the premise).

## 2026-11-12 — GPU residency pin migration step 5: halves / descriptor sets

- **One table**: `ContentHalves` and `ContentSets` moved onto `core::ResourceTable`; `answerable` and `ContentSets`'
  sweep were deleted and replaced by one `retireUnpinned` predicate. Lookup went from a linear scan to a hash; the sweep went from O(entries × geometries)
  to O(entries).
- **Half pin**: `(program identity, revision, variant, kind)`. Layout does not take part — asking it would scan every geometry fact,
  exactly the cost this step deletes; the price is that layout / variant churn accumulates tens of KB of pipelines, watched by backlog `T28`, with misses not added back.
- **Descriptor-set pin**: program@rev + `declaresTexture` for every non-empty slot in the key + its own `texture.revision()`
  comparison. An empty source (all pass-level samplers) is pinned by the program alone.
- **Refused builds**: no GPU object, so they do not enter the table; a separate `unordered_set<Key>` records “do not retry”, forgotten with the program revision.
  So `halves()` / `sets()` counts match the old semantics (refused does not count as live).
- **`ResourceTable::forEach`**: `ContentSets::repoint` needs to walk every resident value; a visitor must not acquire/retire/clear
  (that moves `entries_`) but may change a value's body.
- **Trap**: a set's texture pin must call `declaresTexture` before dereferencing — the address may have been reclaimed, and only “a live row still declares it”
  guarantees that pointer is a `Texture` now; the reverse order is a use-after-free.
- **Tests**: `ContentHalvesTest.AHalfStaysPinnedByItsProgramWhenNoGeometryFeedsItsLayout`,
  the pin assertion at the end of `ContentPassTest.TheProducedSetsGiveEachTexturedDrawableItsOwnMap`,
  `ResourceTableTest.TheVisitSeesEveryResidentValueAndCanChangeItsBody`. `test_vsg` 544 / `test_graphics` 554.

## 2026-11-12 — same-day close-out: the half pin gains a layout declaration index (replacing the layout half above)

- **A fourth declaration index**: `ContentDeclarations` gained `layouts_` (`declaresLayout` / `hasLayoutIndex`);
  `GeometryTable` maintains `layout → live row count` in the same methods as append / eraseIf / reclaimBefore / clear
  (`Declarations<Key, Hash>` is now generic over the key; buffers / layouts / textures / materials share one rule).
- **Half pin**: `program@rev ∧ declaresLayout(layout)`; a screen half is pinned by the program alone. That makes “the last geometry row using this layout
  leaves the tree ⇒ the half is parked” O(1): no layout accumulation and no per-frame scan of geometry facts.
- **Optional index**: when a hand-built `ContentFacts` publishes no layout index, `ContentHalves` falls back to scanning its `geometries`
  (the same rule as scanning when `program_order` is empty); the production `ContentStore` always publishes, so the frame path never takes the fallback.
- **Public header**: `VertexLayoutKeyHash` (`vine/graphics/DrawState.hpp`; since 2026-11-21 the key is one
  `VertexLayoutSlot{location, components}` per declared attribute in binding order, and the hash covers both fields); the `ContentDeclarations`
  constructor puts layouts last, so old 2/3-argument calls are unchanged.
- **Tests**: `ContentStoreTest.TheDeclarationsFollowTheRowsAndOutliveThemForTheParkingWindow` gained the layout's
  refcount / last-row-leaves assertions; `ContentHalvesTest.AHalfIsPinnedByTheLayoutDeclarationAndLeavesWithIt`
  pins “the index says it is there ⇒ keep it, the index says not ⇒ park it”. Backlog `T28` was deleted (a close-out item, no longer a trigger).
- **Counts**: `test_vsg` 544 / `test_graphics` 554 / ctest 30/30 / TSan 554 cases with 0 warnings.

## 2026-11-15 — F5 ruling: one frame in flight (and correcting the “CPU is the bottleneck” misreading)

- **Key lesson (easy to repeat)**: **“a frame's wall clock” ≠ “the host's work”**. `executeFrame` calls `vkWaitForFences` internally, so the benchmark's
  wall clock (median 8.63–8.94 ms) **includes device execution**; host-side work = wall clock − `FrameReport::timing` (7.95 ms) ≈ **0.9 ms**.
  The earlier reading treated 8.2–9.0 as CPU time ⇒ the opposite conclusion “the CPU is the bottleneck”, corrected in `design/vk-backend.md` §2.3 and audit F5.
  **Rule**: any number quoted as “CPU/GPU time” must first say whether it is a wall clock, host work or a device timestamp.
- **Ruling**: keep one frame in flight (`../decisions/ADR-2026-11-15-vk-keeps-one-frame-in-flight.md`). The upper bound on the gain from more frames in flight is
  `max(host, device) ≈ 7.95 ms` (about 10%), at the cost of changing the “draw then read” contract; the trigger condition = device time < half the wall clock (the host becomes the bottleneck),
  a product shape that needs overlap with the GPU, or a second backend wanting the same semantics.
- **How to measure** (reusable): run the demo with `VN_BENCH_WARMUP=1 VN_BENCH_FRAMES=N`; the device time appears only on **sampled frames** (every 30 frames),
  so pick N so the last frame lands on a sample (on this machine **N=29** hits; N=28/30/58 all answer `gpu not measured`).

## 2026-11-15 — locating the `test_vsg` Release heap corruption (vsg backend resource lifetime) + the memory-checker recipe

- **Symptom**: the full Release `test_vsg` crashed about 50% of the time (`malloc(): unaligned tcache chunk` / SIGSEGV, with a drifting landing point:
  `FrameUploadsTest`, `PrepareUploadTest`); Debug rarely; **the old commit did the same** (A/B checked).
- **Weapon order (important)**: ASan (Debug tree) ran 3 times all green ⇒ not an ordinary out-of-bounds; `valgrind --tool=memcheck` on the **Release binary that crashes**
  caught 5 `Invalid read`s in one run: every reader was a `libvulkan_lvp.so` worker thread, every free stack was in this process ⇒ **the host freed driver memory early**.
  Validation cannot see this (the Vulkan objects' relationship is legal; what got freed was the driver's bookkeeping block).
- **Two root causes (fixed)**: ① `OffscreenSession/Session::assignFrameGraphs()` replaced `task->commandGraphs` outright, so the previous frame's
  `vsg::CommandGraph` lost its last reference → `~Buffer` freed driver memory; ② `VsgBackend::shutdown()` called
  `releaseContentWorld()` directly while the session was still pipelined (`FrameTimeline` + slot ring), so `MaterialImages`' images were destroyed while the driver thread was still reading them.
- **Fixes**: ① teardown calls `waitDeviceIdle()` on **every session** before anything is destroyed (counted in `RetirementQueue::noteDeviceWait()`);
  ② new `detail::GraphLifetime` (`GraphLifetime.hpp`): a replaced frame graph goes into a keep-alive list and is dropped frame by frame by
  **`FrameTimeline::completedFrame()`** (the completion evidence the slot reclaim also uses) — steady state does not sacrifice the pipeline.
- **A third one (fixed the same day)**: `OffscreenSession::waitDeviceIdle()` used **`timeline().submittedFrame() == 0` as an early return**,
  treating “no frame recorded” as “not running” — yet prepare builds pipelines and submits upload batches. The criterion became **“this session has ever created work”**
  (`beginFrame` sets it + the backend calls `notePreparedWork()` during prepare), which fixes prepare-only teardown and keeps
  “a session that never created work does not pretend to have waited” honest (`OffscreenSessionTest.TheDestructiveWaitIsCountedOnce`). Result:
  `PrepareUploadTest.*`'s valgrind went from **4 `Invalid read`s → 0**;
  `*FrameUploads*:*PrepareUploadTest*:*BlockStorageTest*:*ContentPassTest*` 44 cases with 0 errors.
- **Measure**: full Release **4/4 green** (before the fix it crashed about once every two runs).
- **Recipe**: for a memory/lifetime defect run ASan three times first (to rule out out-of-bounds), then valgrind on the Release binary (`--gtest_filter`
  narrows it), and only `--num-callers=16` shows the “Block was free'd at” free stack.

## 2026-11-15 — one definition for `PrepareReport.passes` (T41 closed) + a real VUID: “dependencies are part of compatibility too” between variants

- **The definition is settled (one place in the SDK)**: `FrameCounts` / `frameCountsOf` / `packetDraws` / `drawItemsOf` / `passHasEffect` went into
  `FrameDescription.hpp` (inline, no new exported symbol). The rule = **a pass with an effect**: at least one draw packet, **or** a declared
  clear (a “clear only” pass is a real pass); an entry with `draw == nullopt` does not count (it does not even declare a target). The two backends used to compute it differently:
  vk counted “entries with draws” (treating a call with no camera as a draw, +1), vsg counted “passes whose compiled draws are non-empty” (missing clear-only passes,
  −1), and `FrameCounters` was a third. Both now call `frameCountsOf(frame)`, matching the recording count by construction.
  (2026-11-20: the value is `FrameCounts` and carries `passes` / `draw_packets` / `draws` - the last is the `DrawItem` count a profiler calls draw calls.)
- **A real VUID (caught by the new cases, fixed)**: among `TargetImages`' three render-pass variants, the one with `depth_load == LOAD` widened
  `srcStage/srcAccess` (to cover “reading depth written by the previous pass”) while the CLEAR variant did not ⇒ **different dependency ⇒ the variants are incompatible**; the same
  framebuffer was compatible only with the CLEAR variant, so “two passes in one frame writing the same target with depth” reported
  `VUID-VkRenderPassBeginInfo-renderPass-00904` at `vkCmdBeginRenderPass`. Fix: dependencies **do not change with the load op** (the CLEAR variant covering the same source scope costs
  nothing). Every existing cross-backend case used “one target per pass”, so it had never shown up.
- **Cases**: `BackendParityTest.APrepareReportsTheShapeBothBackendsThenRecord` — one frame with three passes (clear only / a call with no camera /
  a real draw), asserting both backends' `PrepareReport` is `passes=2, draws=1`, the recording count agrees, and **asserting vk has zero
  warning/error** while the frame runs. Mutation: widening the dependency back to “LOAD only” makes the case red at once (“the direct backend reported a problem”).
- **Counts**: `test_vk` 89; `BackendParityTest` **13** (12 + 1); full Debug ctest 32/32; Release `test_vk` 89/89.

## 2026-11-15 —— `gfx_backend_vk` cross-session pipeline cache (F4/T44 landed): the location belongs to the host, the key to the device, the witness must be honest

- **Concept**: `DeviceDesc::cache_directory` (SDK, a creation input) = **the host says "where files may go"**, the backend says "what to store". When the host does not write it,
  the plugin uses `PluginLoadContext::ensureDataDirectory()` as the default inside `Plugin::load` (the framework's own rule: plugin files live in the plugin
  data directory); neither present = no persistence. `PipelineCacheFile` owns only the file format: `[magic][format][key][size][blob]`,
  key = vendor/device/driver/api/`pipelineCacheUUID`; the read side is strict (length, magic, version, key, **the trailing bytes must be used exactly**),
  the write side uses a temporary file + rename.
- **Trap 1: `pipelineCacheReport` used to fall back to 0 after shutdown**. The `preload_handed/refused` computed in `Device::initialize`
  lived in `ContentDraw` fields, and `shutdown()` calls `content.destroy()` before reading them ⇒ all reset. The fix: right after `create()`,
  **snapshot into `Impl::CacheBooks`** (the same home as saved_bytes); only `cache_hits` is read live while the session is alive, because it is a cumulative count.
  This is the third time for the same trap ("a report field living in an object that gets destroyed").
- **Trap 2: lavapipe both **advertises** the creation feedback extension and **never** reports a hit, and **does not validate** `pInitialData`** (change the blob's
  vendor and it is still accepted). So "the cache hit" is **not observable** on a software rasteriser and a test must not demand it; what the backend can honestly state is the
  **hand-over** (the blob really went to `vkCreatePipelineCache`, `preload_handed`); the hit count is only reported
  (`hits_measured` + `cache_hits`). The rule: **a witness must belong to the half you can prove**, do not treat driver silence as failure.
- **One incidentally useful corner**: when `vkCreatePipelineCache` refuses the preload, **retry once without data** (the session comes up as usual) and record
  `preload_refused` — on a real driver this is the visible answer to "the cache is stale".
- **Mutations (4/4 load-bearing)**: drop the key comparison → `AnotherDevicesFileIsRefused` red; drop the length/trailing-byte strictness → `ATruncated…` red;
  drop the version check → `AnotherFormatVersion…` red; erase `pInitialData` → `ASessionWritesWhatTheNextOneLoads` red
  (via `preload_handed`, not via the hit count).
- **Counts**: `test_vk` 89 (new `VkPipelineCacheFileTest` 5 + `VkPipelineCacheSessionTest` 4); full Debug ctest 32/32;
  Release `test_vk` 89/89.

## 2026-11-14 —— `gfx_backend_vk` device memory pool (F7/T45 landed): two rules that are easy to get wrong + mutation results

- **Concept**: `MemoryAllocator` (`internal/MemoryAllocator.hpp`) = a session-level **device memory pool**: it creates
  `VkDeviceMemory` blocks per memory type, a resource holds only `MemorySlice{memory, offset, size, block}` and **binds by offset**.
  `MemoryUsage` (`DeviceLocal` / `HostVisible`, the latter forces `HOST_COHERENT`) is translated to a memory type by the pool; `MemoryKind`
  (`Linear` / `Optimal`) exists for exactly one thing: `bufferImageGranularity` forbids a buffer and an optimal image sharing one
  granularity page — **only effective against a neighbour of the other kind**, same-kind neighbours get no padding. Ranges inside a block are **sorted and alternate live/free** ⇒ a release only merges with two
  neighbours, an allocation = first fit with alignment/granularity. A block that becomes empty while another block of the same type exists ⇒ destroyed (one big readback does not pin
  device memory until the session ends); the last block of a type stays warm. `Device::memoryStats()` is the externally readable witness.
- **Trap 1 (measured, worth remembering): whether `map` works is a property of the MEMORY TYPE, not of "why this block was created"**. I first gave `Block`
  a `usage` field and compared it in `map()` ⇒ on lavapipe (device-local and host-visible are the **same** type) the ring legally
  landed in the depth image's block, yet `map()` refused ⇒ `ensureRing` failed ⇒ the whole device would not come up (the window case only reported "no Vulkan device").
  The fix: `map()` asks `memoryTypes[type].propertyFlags & HOST_VISIBLE`.
- **Trap 2: establishment order**. The pool must open **before the first thing that consumes memory**: the window swapchain's depth image is created during `attach`,
  before `content.create`. `initialize()` now opens it right after `vkGetPhysicalDeviceMemoryProperties/Properties`;
  shutdown closes it after the last resource is released and before `vkDestroyDevice`.
- **Mutations (4/4 load-bearing)**: disable merging → only `FreeNeighboursMergeSoThePoolIsReused` red; disable granularity → only
  `LinearAndOptimalDoNotShareAGranularityPage` red; disable suballocation (one block per slice) → only
  `ManyTargetsShareThePoolBlocks` red; change release to keep live → only `AReadbackGivesItsStagingBytesBack` red.
- **The flaky `test_vsg` Release on this machine is pre-existing, not from this change**: the full suite occasionally reports
  `malloc(): unaligned tcache chunk detected` / SIGSEGV (the landing spot drifts: `FrameUploadsTest`, `PrepareUploadTest`),
  and `WindowCompositionTest` has also failed an X11 pixel read. **The A/B method**: `cp` the old and the new `build-release/bin/test_vsg` each
  to `/tmp`, set `LD_LIBRARY_PATH=<build>/lib`, run each 5 times alternately — **the old build segv/aborts the same way**. Two traps when reading the log:
  (1) after copying to `/tmp`, `$ORIGIN/../plugins` breaks, so `VsgBackendPluginTest.*` **falsely reds**; (2) with stdout redirected to a file
  gtest is **fully buffered**, so "the last `[ RUN ]` line" is not the crash point (use `stdbuf -oL`). `test_vk` Release run 5 times
  is stable at 80/80; full Debug ctest is stable at 32/32.
- **Counts**: `test_vk` 80 (new `VkMemoryPoolTest` 3 + `VkMemoryAllocatorTest` 2).

## 2026-11-14 —— `gfx_backend_vk` performance baseline (real host `Vine --open demo`, lavapipe)

- **Measurement method (new dev switch, demo plugin)**: `VN_BENCH_FRAMES=N` fires N back-to-back `RenderControl::renderFrame()` calls with a zero-interval `QTimer`
  after the assets are loaded (the host's own call: publish + engine half + backend record/submit/present), recording wall clock per call;
  `VN_BENCH_WARMUP=1` first calls `SceneView::publishContent()` and then `RenderEngine::prepare()` twice. Three log lines
  (`bench warm-up` / `bench first frames` / `bench`) + a last-frame count line `bench last frame`.
  **Measurement points**: a frame is **handed over asynchronously** (`frame()` waits for the previous frame's engine half) ⇒ the first reading is ≈ 0, the first-frame cost lands in
  the second number of `first frames`; steady state uses median/p95 (the mean is skewed by the upload frame). The control = move `gfx_backend_vk.so` out of
  `plugins/vine` and rerun the same command (**remember to move it back**; this tool's `trap EXIT` does not fire, `mv` it back by hand).
- **Release ×3 (this machine WSL2 + lavapipe, `VK_ICD_FILENAMES=lvp_icd.json`, Qt xcb, 60 frames)**:

  | Item | vk | vsg |
  |---|---|---|
  | Session up / first picture | 40 / 219 ms | 42 / 229 ms |
  | Longest application-thread occupancy during startup (`VN_BOOT_TIMING`) | 316 ms | 336 ms |
  | Warm-up batch (ms / passes / draws / halves / sets / uploads / pipelines) | **16.1–22.3** / 8 / 6 / 2 / 0 / 5 / 2 | **9.7–11.3** / 6 / 6 / 2 / 4 / 5 / 2 |
  | Steady-state frame median (three runs) / p95 | **7.06, 7.44, 6.93** / 7.95, 8.90, 7.94 ms | **5.63, 5.60, 5.63** / 6.52, 6.64, 6.26 ms |

  ⇒ vk steady state ≈ **+25–32%**, warm-up batch ≈ 1.8×, the two startup phases are nearly identical (vk slightly faster).
- **What the warm-up batch buys (vk, with/without warm-up alternating ×3, 40 frames)**: first frame 12.2–17.3 ms vs **30.2–35.8 ms** (those 5 uploads:
  2 streams + 3 textures) ⇒ first frame about −18 ms; the cost is 16–23 ms during load; steady-state medians are indistinguishable within noise (both land in 7.2–9.4).
  The second warm-up is 0.08–0.41 ms and all zeros = the contract "a warmed frame builds nothing".
- **Two measured findings (registered in the backlog)**: (1) `PrepareReport.passes` is vk 8 / vsg 6 / recorded count 7 on the same frame — three different accounts;
  vk counts every `FrameDescription` entry with draws (including the ones the recorder drops), vsg counts the compiled plan (T41);
  (2) vk allocates content/draw/screen descriptor sets **per draw per frame** (no cross-frame declared-set cache like vsg) ⇒ warm-up `sets` is always 0, the
  first frame still builds sets, possibly part of the steady-state +25% (not attributed, T42).
- **Boundary**: lavapipe is a software rasteriser, absolute values serve **same-machine comparison** and regression only, not GPU conclusions; Win32 and a real GPU are untested.
  The 60-frame window mixes the demo's PiP/overlay timers and one asset-upload frame.

## 2026-11-14 —— vk's per-frame cost model lands (T43+T42 from the same source; ring + dynamic offset + declared-set cache)

- **Shape**: `ContentDraw::Impl::UniformRing`, one persistently mapped buffer, `sliceSize()`-aligned slices; the four blocks are written into a slice, three set layouts
  (**after 2026-11-15 S3**: the ring and the set table live in `FrameScratch::Impl`, layouts and `buildPipeline` in `ContentCaches::Impl`;
  the `ContentDraw::*` spellings below name the same mechanism)
  are all `UNIFORM_BUFFER_DYNAMIC`, binding passes 4 dynamic offsets (content set 0/6/8 + draw set 0; the screen set is 6/8).
  A full frame **does not grow inside the frame** (that would destroy a buffer the command buffer already named): `reserveSlice` records the demand, skips that draw, and `beginFrame` grows by
  demand (the same rule as vsg's BlockStorage).
- **A set's key is "the resources it binds"** (5 texture views + the shadow view; the screen set has the same shape): the pool uses `FREE_DESCRIPTOR_SET`, releases per entry,
  **no longer resets every frame**; the draw set has one handle per ring generation. Eviction: `last_frame + 600 < frame_index`, scanned every 120 frames.
- **Witness**: `Device::contentCacheCounters()` (`ring_builds` / `set_builds` / `sets_live`) + two `VkUniformRingTest` cases;
  mutation (cache always misses) ⇒ both cases red. `test_vk` **74** cases.
- **Measured (Release + lavapipe, the same 11-pass scene, 3 runs each)**: steady-state median **9.03–9.23 → 8.16–8.30 ms (−10%)**;
  vk and vsg still **byte-identical**; warm-up unchanged (warm-up draws nothing).
- **Pipeline cache**: an in-session `VkPipelineCache` is added (passed to both `vkCreateGraphicsPipelines` call sites); persisting across sessions is still T44.
- **GPU timing (T46 closed)**: the SDK gains `FrameTiming{gpu_micros}` + `FrameReport::timing` (optional, absence ≠ 0); vk uses a pair of
  `VK_QUERY_TYPE_TIMESTAMP` queries (write TOP/BOTTOM, `vkGetQueryPoolResults` after the fence, absent when `timestampComputeAndGraphics` is false).
  **Sampling is mandatory**: measured on lavapipe, writing and reading a timestamp costs **~0.8 ms** per frame (off: median 8.30; on: 9.01–9.20, 3 runs each) ⇒ sample every 30 frames
  (`kTimestampSampleFrames`), an unsampled frame answers **absent** (not the previous frame's value). The demo's `bench last frame` prints gpu milliseconds when a sample exists
  (lavapipe measured **gpu 7.15–7.74 ms**, the same frame's **wall clock** median 8.2–9.0 — note that is wall clock including the fence wait,
  the host side is only ~0.9 ms, see the 2026-11-15 F5 ruling).

## 2026-11-14 —— `gfx_backend_vk` industry-standard review (conclusion + two small fixes)

- **Conclusion**: specification conformance/diagnosability is **industry grade** (validation 0 VUID, byte-identical cross-backend comparison, device-loss classification, barrier table,
  complete pipeline key); resource and performance architecture is **prototype grade** (per draw per frame UBO create/destroy, per draw per frame descriptor set allocation, per frame command buffer allocation,
  no `VkPipelineCache`, no suballocation, no GPU timing). A single frame in flight is the price of the **SDK contract** ("readable when the draw is done"), not a defect.
  The full text and F1–F13 are in `../research/graphics-2026-11-14-vk-industry-review.md`; backlog T43–T46.
- **Two fixes already in**: (1) physical devices are sorted by `VkPhysicalDeviceType` (discrete > integrated > virtual > cpu > other,
  ties keep the first seen) — it used to take the first serviceable device, silently using the iGPU on a laptop; (2) the `vkAcquireNextImageKHR` timeout changes from
  `UINT64_MAX` to **1 s** (a stuck surface turns from "hangs forever" into "skip that frame + report once per episode").
- **Measured numbers (do not forget)**: a demo frame is 22 content draws + 6 full-screen draws ⇒ **28 buffer+memory allocations / frame**
  (60 fps ≈ 1700 per second), all UBOs are `UNIFORM_BUFFER` (no dynamic offset); `vkCreatePipelineCache` and
  `vkCmdWriteTimestamp` appear 0 times in the whole repository.

## 2026-11-14 —— root causes of four "recorded, not drawn / no effect" cases (demo chain never adopted / vk full-screen inherits pass depth / vk full-screen binds only the shadow stand-in / demo previews share one name)

- **Host**: `PassChain::build()` **does not adopt itself**, `view->setChain(chain)` must be called (`Viewer` is the model). Without adoption,
  `SceneView::publishContent` does not publish the chain-owned transparent scene (one `never published`, that pass draws nothing) and
  `applySurfaceGeometry` does not resize the chain either (the demo used to resize in its own layout step, two sources of size). The demo is fixed, see
  `.ai/bugs/demo-chain-never-adopted.md`.
- **vk**: a full-screen packet must **always** be `DepthPolicy::Disabled` (enforced by `ContentCaches::planFullscreen`, the reference backend's M4b rule).
  A full-screen triangle sits at z = 0.0 = the reverse-Z far plane; the window pass's D24 clears to 0 and deferred's composite **borrows** the G-buffer
  depth ⇒ inheriting `TestAndWrite` discards the whole block, while **zero VUIDs and every `recorded=1` in the recording layer**. The case is
  `AScreenCopyIsDrawnWhateverThePassDepthPolicySays`; the old screen fixture explicitly set `Disabled`, which is exactly why it did not catch it.
  See `.ai/bugs/vk-screen-draw-inherits-pass-depth.md`.
- **vk's screen set must bind the map the pass resolved**: bindings 7/8 existing ≠ binding the right image. `recordFullscreen` now takes
  `ShadowSource` (`Device::executeFrame` already called `resolveShadow` for every pass): with a map, bind the real depth + the per-call packed
  `VineShadowBlock`; without one, the white stand-in + `params.x = 0`. Symptom = "forward has shadows, deferred does not, zero diagnostics"; the case
  `VkShadowTest.AFullscreenPassShadesWithTheMapItResolved` (samples binding 7 and writes depth, a white stand-in reads 255).
  See `.ai/bugs/vk-screen-pass-shaded-without-the-map.md`.
- **The plan identifies rows by `(owner, name)`, a name is not a label**: the demo's four G-buffer previews were all called `gbuffer_preview` ⇒ four declarations
  landed on the same row, only the last survived ("only block 4 shows"). The other half: the layout step only changed the demo's own `FullscreenPass`
  (`setViewport`), while the nodes in the frame are **built from declarations** ⇒ the reorder never took effect; after changing the object it must be **declared again** (`addDemoPass`
  applied again, in-place update for the same owner and name). The frame table can be read directly: `VN_FRAME_PLAN=1` should show 4 `gbuffer_preview_*` rows.
  See `.ai/bugs/demo-preview-passes-shared-one-name.md`.
- **Diagnostic recipe (reusable)**: (1) a recording-layer probe (per pass commands/recorded/why) separates "not in the commands" from "in, but not drawn";
  (2) **temporarily** change the 16F target under observation to RGBA8 (`ChainPresets.cpp`) to read the centre pixel back with `RenderEngine::device()->readColorBuffer`;
  (3) copy the GBuffer straight into a readable RGBA8 composite and read that, separating "source empty" from "copy broken". Remove the probe when done.
- **Two static-review findings (fixed 2026-11-14)**: (1) `RenderEngine::frameReport()` is **not** cross-thread safe (only
  `PresentRecord` explicitly says "readable from any thread") ⇒ a benchmark/HUD must `waitForFrame()` before reading it (the docs list "a benchmark" as
  a waitForFrame caller); (2) re-declaring a pass from the **layout step** (changing the viewport) is refused by `applyPlan` with `Busy`
  (the frame is recording) ⇒ check `PlanResult::applied()`, restate after `waitForFrame(250ms)`, otherwise the rectangle stays at the old value with only a
  one-shot warning.
- **clang-tidy baseline (`clang-tidy-22 -p build`, `bugprone-*` + `clang-analyzer-*`, 2026-11-14)**:
  `ContentDraw.cpp` 4 entries = 2 zero-initialised Vulkan structs (`stages[2]{}` / `multisample{}` whose enum fields are written afterwards,
  a convention, not a defect) + 1 **false positive** use-after-move on `build_why` (every `ensure*` takes `vn::String&`, nothing is moved on that path)
  + the `std::hash` specialisation (`ContentId.hpp`, intentional); `Device.cpp` 1 "Called C++ object pointer is null"
  (`window` is associated via `Runnable.window`, the collection site guarantees non-null — the analyser lost that association, a false positive); `DemoScene.cpp` 1
  `atoi` (a dev switch, consistent with the other `VN_*` switches). ⇒ static analysis of these three TUs is **clean**; new entries should first be ruled out against these categories.

## 2026-11-13 —— `gfx_backend_vk` M9: shadow map

- **Shape**: `TargetImages` accepts **depth-only** targets — `built()` no longer requires a colour view, `createRenderPass` with 0 colour attachments uses
  `colorAttachmentCount = 0` / `pColorAttachments = nullptr`, `buildPipeline` likewise (`blend.pAttachments`); `Device`'s
  per-attachment clear writes from `clear_values[0]`, and a depth-only target has no colour slot, so it must be skipped.
- **Which image is the shadow**: only the **target's own declaration** counts (`RenderTarget::shadowOf` + `producerViewProjection`), taking the first
  from the pass's `FrameDescription::Pass::inputs` (`Impl::resolveShadow`). **Do not** use "the first input with sampleable depth" —
  the G-buffer has depth too (`graphics-rendering.md` 6.3 records the defect the reference backend hit).
- **Layout**: the producing pass's render pass leaves depth in the attachment layout; **before** the consuming pass (outside the render pass) it moves to
  `SHADER_READ_ONLY`, `TargetImages::depth_sampled` books it, and it moves back before the next write to that target's depth — the same rule set as `color_sampled`.
- **Block**: `buildShadowBlock` (`ContentDraw.cpp`) has four switches: a map exists / the matrix is published / the light is in this call's `light_values` with
  `cast_shadow` and is directional or spot / the light has a slot in the light block. Matrix = `producer VP * inverse(view)`, **not folded** (the SDK clipping convention,
  the conversion happens in the shader); `params = {1, the light's own bias, 1, slot}`.
- **One predicate, two users**: `takesSlot()` in `LightBlock.cpp` drives both `packLightBlock` and `packedSlotOf`; deriving the slot separately would let the <!-- drift-ok -->
  shadow de-scale **another light**.
- **Sampler**: `Nearest` + `ClampToEdge` (`kShadowSampler`), the same values as the reference side's `ContentPipeline::depthSampler()` — filtering would average
  the caster's depth with the surface behind it and the silhouette would move.
- **Trap (Windows build)**: `test_vk` / `test_vsg` compile the plugin sources directly; when the target has no `VN_BACKEND_VK_LIB`,
  `VN_BACKEND_VK_API` expands to `dllimport` and 6 symbols stay unresolved at link time (on Linux it is only a visibility attribute, invisible).
- **Verification**: `test_vk` 51 cases (new `VkShadowTest` 3 cases); `BackendParityTest` case 10 (on Windows `test_vsg` does not compile because
  `VsgBackendTest.cpp`'s XCB case lacks a platform guard — pre-existing, Linux is its build environment).

## 2026-11-14 —— `gfx_backend_vk` M10: deferred path

- **Shape**: the engine's deferred frame = one scene pass writing a four-attachment RGBA16F + D24 G-buffer (`defaultGbufferGeometryProgram()`),
  followed by one SCREEN pass (`defaultDeferredLightProgram()`) sampling the four attachments by the pass's declared inputs (`Pass::inputs` +
  `DrawDescription::source`), with the light block at set 0 binding 6. **The backend needed no change**: M3's MRT / per-attachment clear
  (`extra_colors` defaults to transparent black), RGBA16F images, M4's multi-source full-screen draw and the light block were already enough. This is evidence that "the seam is enough",
  not a new capability.
- **Picture facts** (this machine): composite centre 204/204/204 (0.8 linear albedo × the sRGB encoding of the ambient term); the four attachments copied to RGBA8 read back
  204/204/204, 0/0/127 (octahedral encoding of normal (0,0,1) + roughness 0.5), 255 (alpha = occlusion), 4/0/127.
- **Tests**: `VkDeferredTest` 2 cases (the composite centre is the albedo under ambient light; each of the four attachments is copied and read back, the index really changes what is read);
  `BackendParityTest` case 11 (the same deferred frame 0/4096 differences, passes=2 draws=2). `test_vk` 53 cases (52 pass 1 skipped),
  `test_vsg` 519 cases (516 pass 3 skipped).
- **Trap**: feeding geometry with texcoords to vk's G-buffer pass triggers the validation warning
  "Vertex attribute at location 8 not consumed by vertex shader" — vk builds the vertex input from the geometry channel list,
  it does not filter by what the shader consumes. In the test, declare only the two channels the program reads (position + normal); the pipeline itself is legal.
- **Windows**: `VsgBackendTest.PrepareBuildsEveryIdentityAndTheNextFrameThenBuildsNothing` uses an XCB window without
  `#if !defined(_WIN32)` (pre-existing, invisible on Linux); the same guard as the top of the file is added, otherwise `test_vsg`
  does not compile on Windows.
- **T26's old assertion**: `OffscreenSessionTest.TheUploadScratchIsGivenBackAndALaterUploadStillLands` still asserted "all given back",
  contradicting ADR-2026-11-13 (blocks ≤ `minimumStagingBufferSize` are kept); changed to "the 4 KiB upload's block is kept (release returns 0) +
  the one-off 32 MiB block is given back".

## 2026-11-14 —— T39 (`vsg` warm-up really submits textures) + T40 (`vk` depth resolve)

- **T39 `vsg`**: `MaterialImages::queueUploads(Device&, TransferTask&)` hands the images that still carry staging bytes to the session's transfer task
  (compiling the VkImage with the device pool when needed — warm-up does not run the compile traversal); `detail::flushUploads(task)` submits with
  `TransferTask::transferData(TRANSFER_ALL)` (the frame's own copy path), then adds a "wait only" queue submission to consume the completion semaphore
  and waits on the fence; on success `MaterialImages::releaseUploadedStaging()` drops the host bytes (otherwise a later compiled descriptor's
  ImageInfo would copy again on the grounds of "not copied yet"). `PrepareReport::uploads` now counts **streams + textures**; `VsgBackend::prepareFrame`
  calls `ensureOffscreenSession()` first for a windowless frame (creates the viewer/transfer task, acquires no image, submits no frame). Tests `PrepareUploadTest` 2 cases.
- **T40 `vk`**: `TargetImages` creates `depth_resolve` images/views for "multisampled + has depth" (`DEPTH_STENCIL_ATTACHMENT |
  SAMPLED`), the render pass carries `VkSubpassDescriptionDepthStencilResolve` (`sample0`; D24 has stencil, stencil is
  `sample0` too) — it can only hang off `VkSubpassDescription2`, so such targets use `vkCreateRenderPass2` (Vulkan 1.2), other targets still use 1.0's
  `vkCreateRenderPass`. Attachment order = [sample buffers…, colour resolve…, depth, depth resolve]; `depthPicture()` / `depthPictureView()`
  are the read side's only index (`resolveShadow` samples it, `depth_sampled` transitions act on it too); `ensureTarget`'s refusal changes from
  "multisampled + sampleable depth" to "device below 1.2".
- **Tests**: `VkMsaaTest.ASampleableDepthResolvesWithTheColour`; `VkShadowTest.AMultisampledMapCastsTheSameShadow`
  (a multisampled shadow map is byte-identical to the single-sampled one = the resolve really ran and samples the picture); `test_vk` 62 cases, `test_vsg` 562 cases,
  `ctest` 32/32.
- **Trap**: `vsg::Device::deviceMemoryBufferPools` is an observer — the pool is gone after the compile pass, so warm-up must hold its own
  `MemoryBufferPools`, otherwise what it gets is always null. `VkAttachmentReference` **cannot** be `reinterpret_cast` to
  `VkAttachmentReference2` (the latter appends sType/pNext/viewMask), build it field by field.

## 2026-11-14 —— sample-count contract closed: `max_samples` is a count, unbuildable requests are refused (framework first)

- **Decision**: `../decisions/ADR-2026-11-14-sample-count-refused-not-lowered.md`. `Capabilities::max_samples`
  is a **count**, legal counts are powers of two; a request the device cannot build (above the limit or not a power of two) is **refused once**, not lowered — so
  `RenderTarget::samples()` is always the number that was drawn.
- **Before the change there were three answers**: the docs said "refuse, never silently lower"; `vsg` behaved correctly but `max_samples` / `setMaxSamples` carried a
  **bit mask** (this machine answers 15, a host `setSamples(15)` walks all the way to `samplesToVk` rounding to 2 while `shape().samples` stays 15),
  and did not check for "not a count" requests; `vk` (M11) **lowered** over-limit requests, and lowered "multisampled + sampleable depth" to single sampling.
- **`vsg`**: new `largestSampleCount(flags)` (`StateCommands`, next to `samplesToVk`); `capabilities()` and
  `setMaxSamples` both carry counts (this machine 8); `HostTargets::build` additionally refuses non-powers-of-two; `reportUnbuildableTarget` separates
  "above the limit / not a count / borrowed depth" into three sentences.
- **`vk`**: `ensureTarget` decides with `ensureBuildableSamples(...)` (power of two ∧ in the supported set), otherwise reports once and
  `return false` (target not built, pass skipped, `readColorBuffer` answers `NotReady`); "multisampled + `isDepthPromoted`"
  is refused the same way (backlog **T40**); `clampSampleCount` is deleted.
- **Frame counters corrected along the way**: `executeFrame`'s `FrameCounters` count only **actually recorded** passes / draws (the semantics
  `FrameCounters` documents, and consistent with vsg's packets), a refused target no longer counts a draw; a refusal no longer adds an `Info`
  "no pass this backend can run" either (the refusal already said why).
- **Tests**: `VkMsaaTest` 5 cases — the count limit; a 4-sample picture (**now really multisampled**: that target used to promote depth by default,
  was silently lowered to single sampling, i.e. resolve was never tested); over-limit refused + reported once; 3 refused; multisampled + sampleable depth refused.
  `MsaaTargetTest` gains a 3 assertion; new `BackendParityTest.TheSampleLimitsAgreeBetweenTheBackends`
  (the same machine, both backends, the same number: this machine vsg=8 / vk=8).
- **Verification**: `test_vk` 61 cases (60 pass 1 skipped, validation silent), `test_vsg` 520 cases (517 pass 3 skipped), all eight gates clear.

## 2026-11-14 —— `gfx_backend_vk` M13: warm-up submits its own "transfers only" batch (framework first)

- **Decision written first**: `../decisions/ADR-2026-11-14-prepare-may-submit-transfers.md`. `prepareFrame` still **submits no frame**
  (no acquire, no present, no touch of `FrameProgress::submitted` / `presented`), but may submit **one command buffer containing only transfers**:
  copies + layout transitions, no render pass, no draw.
- **Changed the contract text (not only the backend)**: `RenderFrameExecutor::prepareFrame`'s "must not submit" splits into
  "submits no frame / may submit one transfers-only batch"; `PrepareReport::Status::Prepared` and the `uploads` comments change with it
  (`uploads` now counts **streams + textures**, same meaning as `FrameUploads`); design doc §3.7 / §6.11 `P11` / §7 `D13` / §8 `T35`;
  `.ai/README.md` index +1.
- **vk implementation** (`Device::prepareFrame`): lazily allocate one command buffer (only at the first serviceable pass), each pass calls
  `ContentDraw::preparePass(batch, draw.draws)` after `content.prepare(...)` (1×1 stand-in + material textures),
  after the loop `vkQueueSubmit` + `vkWaitForFences` only when `hasPendingUploads()` is true (reusing `impl->completion`),
  success then `ContentImages::releaseUploadStaging()`. **Zero work, zero submission**: a second warm-up of the same frame submits nothing.
- **Two small mouths on `ContentImages`**: `releaseUploadStaging()` (drops staging only, `releaseFrame()` now reuses it) and
  `hasPendingUploads()` (non-empty staging == a copy batch is recorded but never waited on — that is the answer to "submit or not").
- **Honest failure path**: a submit / fence failure is a device-level failure (OOM / lost), the entry is already resident but the image was never written, so it reports
  `SubmissionFailed` only, and **does not** promise "retransmit next frame" (an unchanged revision never retransmits).
- **Tests**: `VkPrepareUploadTest` 2 cases (warm-up reports 3 uploads = 2 streams + 1 texture, the following frame's `stream_uploads` /
  `texture_uploads` are all 0 and the pixels are the texture colour; the second warm-up's `uploads` / `halves` / `pipelines` are all 0 and the frame watermark does not move);
  `VkResidencyTest.PrepareBuildsWhatTheFrameNeedsAndSubmitsNothing` passes as-is (it now also pins "a transfer batch is not a frame");
  `test_vk` 59 cases (58 pass 1 skipped, validation silent), `test_vsg` 519 cases (516 pass 3 skipped).
- **`vsg` still leaves the upload to the first frame** (its copies live in the frame's transfer task, not the frame's command buffer) ⇒ backlog **T39**.

## 2026-11-14 —— `gfx_backend_vk` M12: the escape hatch at the exposure boundary and its gate

- **Shape** (`../research/graphics-2026-11-13-vk-exposure-boundary.md` §4.5): `support/Handles.hpp` declares only
  `Handles vkHandles(const RenderDevice& noexcept)`; the value `Handles` lives in `internal/Handles.hpp`. **The dependency direction can only be
  support → internal**: `internal/Device.hpp` never includes `support/` (otherwise the gate becomes the plugin's own dependency, and E1 becomes
  an empty check).
- **`Handles`**: instance / physical / device / graphics / graphics_family + `validation` (M0's evidence line relies on it).
  Empty before `initialize()` and after `shutdown()`; a non-vk device makes `dynamic_cast` fail and answers `{}`. `Device::handles()` is an internal
  accessor; `src/support/Handles.cpp` is the one place that `dynamic_cast` happens.
- **Gate**: `scripts/check_vk_exposure.py` (CTest `vk_exposure`) — the V2 SDK backend surface includes no vulkan/volk/vsg;
  V4 the plugin `shell/` has zero `Vk*` (comments count); E1 neither internal half includes `support/Handles.hpp`.
  `internal/` and `support/` deliberately have no gate (§6.2: a gate would only force out shadow types).
- **Tests**: `VkHandlesTest` 1 case (not started → running → after shutdown lifecycle); `test_vk` 57 cases (56 pass 1 skipped).
- **New finding on this machine**: `test_graphics` does not link on Windows (W3's `detail::expandFrame` / `FrameRunner` lack
  `VN_GRAPHICS_API`), recorded as backlog **T38**; so "whole-tree ALL_BUILD" is not a valid criterion on this machine, the evidence is
  `test_vk` / `test_vsg` / plugin targets + the gates.

## 2026-11-14 —— `gfx_backend_vk` M11: multisampled targets

- **The limit is a count**: `caps.max_samples = largestSampleCount(framebufferColorSampleCounts & framebufferDepthSampleCounts)`
  (this machine 8). `ensureTarget` clamps a request to "the largest supported count ≤ the request" with the same set, reports once above the limit and builds with the closest count;
  unsupported odd counts (e.g. 3) are silently lowered. **vsg still answers bit mask 15** (backlog T37).
- **Shape**: `TargetImages` creates **sample buffers** (`COLOR_ATTACHMENT` usage only) + a **single-sampled resolve image** when multisampled;
  render pass attachment order = [sample buffers…, resolve…, depth], `pResolveAttachments` points at the resolve, the framebuffer is in the same order.
  **`colors` / `color_views` are the picture (the resolve image) from now on**: full-screen draws sample it, `readColorBuffer` reads it,
  `color_sampled` transitions act on it too; the sample buffers are valid only inside the render pass.
- **depth does not resolve**: created with the same count, but when `target.isDepthPromoted()` (depth may be sampled) it is forced to single sampling and reported once —
  otherwise the shader / readback gets samples instead of the picture.
- **Clear values by attachment index**: a multisampled target's depth slot = `colorCount()*2` (`depthAttachmentIndex()`), not `colorCount()`.
- **pipeline**: `rasterizationSamples = StateMapping::sampleCount(key.compatibility.samples)`;
  `RenderPassCompatibility` already includes samples in the key, so single and multisampled never share a pipeline.
- **Tests**: `VkMsaaTest` 3 cases (limit=8; a 4-sample target's full-screen monochrome centre/corner = 51/102/153, and the centre equals the single-sampled one;
  an over-limit request is served and reported once); `test_vk` 56 cases (55 pass 1 skipped); `test_vsg`'s parity / offscreen / sdk-pixel 20 cases all pass.

## 2026-11-13 —— third-round audit W3: `FrameWorker` split into `PublicationStore` + `FrameExpander`

- **Object-level back edge removed** (`G2` / `G12`): `detail::PublicationStore` (`src/viz/graphics/src/PublicationStore.hpp`)
  owns publishing and binding (`publish` / `bindSnapshot` / `hasExplicitSnapshot` / `beginFrame` / `sourceOf` + the table lock);
  `detail::FrameExpander` (`src/viz/graphics/src/FrameExpander.hpp`, deleted in W9a) only reads it (`runPass` / `run` / `unbound`).<!-- drift-ok -->
  The content half no longer needs the engine half's objects; the two old `FrameWorker` files are deleted, `SceneSnapshotRef`'s friend changes to
  `detail::PublicationStore`.
- **Publication granularity**: `buildFrameValue` first runs every `before_draw` of this frame (recording each hook's cost), then publishes "once per frame per scene",
  and finally describes. The old shape published once per pass (the following N-1 `Unchanged` still paid the lock + epoch comparison); publishing first and then running later hooks would leak
  what a hook wrote out of this frame (`RenderEngineTest.AFrameAnswersOneStateSoEveryPassSeesWhatAnyHookWrote` pins this).
- **`record_micros`**: the hook phase records hook costs first, the describe phase adds publishing (the first pass that names the scene) + resolve + describe,
  the total account stays "describe + collect".
- **Tests**: the old `FrameWorkerTest` (deleted) splits into `PublicationStoreTest.cpp` and `FrameExpanderTest.cpp` (renamed `FrameExpandTest.cpp` in W9a);<!-- drift-ok -->
  `FrameRunnerTest` / `ValueChannelTest` use the two objects. `T3` / `T31` are pinned by
  `PublicationStoreTest.PublishAnswersPostedUnchangedAndInsideBatch`; `T34` by
  `FrameExpanderTest.AFrameExpandsTheSamePictureTheSceneWould`, `T35` by
  `FrameExpanderTest.ABoundPublicationIsThePictureTheFrameDraws`.
- **Counts**: `test_graphics` 556 / `test_vsg` 542 / TSan 556 cases 0 warnings. Full parallel ctest on this machine
  occasionally reports `test_vsg`'s `backend->initialize()` false (4 cases) and a moving-camera measurement over budget; a single-suite rerun is green, rerun before suspecting a regression.

## 2026-11-13 —— third-round audit W4: the plan expresses only the shape of a `PassKind`

- **Rule**: a plan can only say `Scene` / `Fullscreen`; a subclass pass is `describe()`'s escape hatch, outside the plan contract. An in-place update of a declaration with the same name and kind
  keeps it (the node and `describe()` both stay alive); a kind change would rebuild it as the built-in base class, so `applyPlan` refuses it.
- **New code**: `PlanProblemCode::SubclassPassWouldBeRebuilt` (`subclass-pass-would-be-rebuilt`), decided by
  `RenderEngine::collectRebuildProblems` after `validatePlan` — a pure plan check cannot see "which object is registered under this name".
  The decision uses the C++ dynamic type (`typeid`), not the metatype: a quick subclass without `VN_OBJECT_META_DECL` must be caught too.
- **Tests**: `PlanTest.AKindChangeOnACustomPassIsRefusedWithItsCode` (in-place update keeps the node → kind change refused →
  a built-in pass can still change kind); `TheCodeSpellingsAreStable` gains the new token. `test_graphics` 557.

## 2026-11-13 —— third-round audit W6a: `Scene`'s derived side moves into `detail::ScenePublisher`

- **What moved**: `SceneBake`, the per-view `DrawListMemo`, `content_revision_` / `memo_epoch_` / `content_frame_`,
  the edit batch `edit_depth_`, the published version pair and `published_snapshot_`, and three counters all land in `src/ScenePublisher.{hpp,cpp}`.
  `Scene` keeps only the author tree (root / lights / visible / opacity), queries (boundingBox / findNode) and delegation
  (collect / publish / beginEdit / endEdit / setContentFrame / invalidateContent / counters). The dependency direction is only
  Scene → publisher (the publisher reads the author's tree via `Scene&`; `Scene` is its friend).
- **The gate did not change**: `detail::SceneRows::snapshot(scene)` is still a one-line gate, forwarding to `ScenePublisher::snapshot()`; `SnapshotShadowTest` /
  `RenderWorldTest` need no change to their references. The empty shared command table is unified by one `detail::noCommands()` (two TUs each holding a copy would break
  `TheSharedCollectionIsOneListAndTheOwningSpellingCopiesIt`'s "the empty list is the same" assertion).
- **New files need a reconfigure**: library sources are `file(GLOB_RECURSE)` (no `CONFIGURE_DEPENDS`), after adding a .cpp you must
  `cmake -S . -B build` (`build-tsan` likewise) before building, otherwise the link only sees undefined symbols.
- **Tests**: `test_graphics` 557 / `test_vsg` (gtest_list 546 cases) all green / TSan 557 cases 0 warnings; public API and test semantics untouched.

## 2026-11-13 —— third-round audit W2: state marks on the migration APIs

- The four entries `applyPlan` / `plan` / `bindSnapshot` / `prepare` are marked "migration API, not yet a host contract": the design docs
  (`graphics-frame-pipeline.md` §4, `graphics-threading.md` §4.2, `graphics-architecture.md` §1.3 / §2.10) and the
  public headers' `@note` say so together; no new public entry before 5b-2c.
- **Decision**: `FramePlan` is renamed `FrameTable` in 5b-2c (it reads the compiled frame table, not the plan); `SessionBusy` moves out of
  `PlanProblemCode` with `W7` (it describes a runtime precondition, not a shape defect). Both change together in the W9 window, public signatures stay untouched until then (`C11`).
- Counts: 0 code changes; the production path is still the `addPass` family + the implicit publish at frame start.




## 2026-11-13 —— W9a (W6b): the frame value holds only publications, `Scene` is no longer a `DrawListSource`

- `Scene` drops the `DrawListSource` base class: `collectRenderCommands` is still the content thread's own query (no longer an override),
  `ScenePublisher` no longer implements that interface either. The frame's binding and expansion are centralised in `detail::FrameExpand`: `bindSceneDraws` points unbound
  scene draws at their publication source, `expandPass` / `expandFrame` only read values.
- `RenderPass::describe` writes only VIEW (camera / lights values), not content; `buildFrameValue` binds after describe.
  `FrameExpander` (bind + `unbound()`) is deleted entirely — binding was its only job; `PublicationStore::sourceOf` now looks up by
  `Scene`, lookup only, no creation (not published ⇒ null ⇒ draws nothing, `FrameExpandTest.ADrawNoPublicationAnswersDrawsNothing`).
- The internal single-pass execution helper (`RenderPassExecute.hpp`, no longer a public `RenderPass` method) publishes + binds itself: `PublicationStore` must outlive `expandPass`; putting it in the
  `if` scope is a use-after-free (hit locally, `RenderPassTest.Execute*` segfaults).
- Tests: `FrameExpanderTest` → `FrameExpandTest` (6 cases; file and suite both renamed), `FrameRunnerTest` / `ValueChannelTest`
  changed to pass the publication source, `PassDrawTest` goes through binding too. `test_graphics` 558 / `test_vsg` 546 all green.

## 2026-11-13 —— W9b: the frame no longer publishes, publishing is the content writer's verb

- **Deleted**: `RenderEngine::buildFrameValue`'s "implicit publish once per frame per scene"; `PublicationStore::publish` /
  `hasExplicitSnapshot`. `bindSnapshot` drops from "take over" to **override** (the default is the scene's own latest publication).
- **Added**: `Scene::publishedSnapshot()` (the one the frame build takes); `PublicationStore` holds one `SnapshotSource` per `(content, revision)`,
  `beginFrame` drops sources nobody draws any more (there is only one frame in flight ⇒ at most two per content); `SceneView::publishContent()`
  / `PassChain::publishContent()` (the chain-owned transparent scene); `AxisGizmo::update` / `FpsOverlay::update` publish themselves in their hooks
  (a hook that writes content must publish, otherwise this frame does not see it).
- **Host**: `SurfaceWindow::renderFrame` calls `view()->publishContent()` then `engine->frame()` every frame. No wait, no bind —
  the frame in flight pins the value taken at build time.
- **Failure shape**: an unpublished scene ⇒ the draw names no source ⇒ nothing is drawn + one `ContentSkipped` ("pass 'x' draws a scene that was
  never published"), instead of silently reading the live tree.
- **Tests**: `PublicationStoreTest` rewritten as four cases (three states / one publication one source / a source dropped / binding overrides); `test_graphics` 561 /
  `test_vsg` 546 all green. Engine/pixel cases move to "host verbs": `scene->publish()` or `view->publishContent()`, hook cases publish
  inside the hook.

## 2026-11-13 —— W9c: the light live-pointer channel is deleted

- `DrawDescription::lights` (a `rptr<const Light>` array) and `FrameRecorder::setLights(std::span<const Light* const>)`
  / `snapshotLights(Light*...)` are deleted; `light_values` is the only channel, `Light::value()` is called on the content side only.
- The old `FrameRecorder::render(..., const ShaderProgram*)` overload that read a live program is deleted along the way (only the description version remains).
- Tests: `MockBackend` reads `light_values` (`last_light` becomes `std::optional<LightValue>`), `OwnedFrame` copies
  `light_values`; LightBlock/ShadowBlock/ContentPass tests convert at the call site with the new `tests/test_vsg/LightValues.hpp`.
  `test_graphics` 561 / `test_vsg` 546 all green.
- `RenderCommand::geometry/material/program` stay: they only carry identity and lifetime (stream binding, residency, `releaseContent`'s "who still holds it"),
  the recording side no longer reads revision / transparency / light values from them; deleting them needs a content registration channel (triggered by T30/T22).

## 2026-11-13 —— W9d: the `addPass` family is deleted, the plan is the only shape

- **Deleted**: `RenderEngine::addPass` ×3 / `removePass` / `clearPasses` (`removePass` becomes private, for the plan's own diff and
  scope teardown); `PassRegistry::add` ×3 / `remove` / `clear` / `addOwnedBy`; `PassProblemCode::SubclassPassWouldBeRebuilt`
  (a plan expresses only `PassKind`, subclass passes no longer exist).
- **Added**: `applyPlan(plan, const void* owner)` (scope form: **upsert only, no deletion**, identity is `(owner, name)`),
  `planFor(scope)`, `pass(name)` / `passFor(name, scope)`; `PassRegistry::applyPlan` / `pass` / `passFor` / `clearOwnedBy(scope)`.
- **Chains**: `PassChain` only collects declarations (`addPass` no longer touches the engine), `apply()` submits the whole plan at once (so "one pass reads another's produced
  name" validates as a whole); `PassChain::build(engine, desc, owner)` lets the host name the scope, **a rebuild restates the same scope** (nodes update in place,
  backend state untouched); `SceneView` is its chain's scope and `clearOwnedBy(this)` on destruction; `Viewer` / `buildFor` pass the view.
- **Other contributors**: `DemoScene` uses its own `RenderControl` as scope; the `addOffscreenToScreen` preset uses the engine as scope, two
  declarations in one plan; tests use `tests/PlanTestSupport.hpp` (`applyPassForTest` / `registerPassForTest`, scope = the engine).
- **Trap**: `apply()`'s "refresh declarations from nodes" can only work on **already submitted** rows (`applied_`), otherwise a rebuilt new declaration would be overwritten by the old node.
- **Tests**: `test_graphics` 560 / `test_vsg` 546 all green (one case testing only the subclass kind change deleted; `AddSamePassTwice...` changed to
  "same name twice = one row, the last declaration wins").

## 2026-11-13 —— W9e: result shapes closed, `FramePlan` renamed `FrameTable`

- **`FramePlan` → `FrameTable`** (file / type / accessor): `RenderEngine::framePlan()` → `frameTable()`, the row type
  `PassPlan` → `PassRow`, the dump header becomes `frame table:`; the demo's `logFramePlan` becomes `logFrameTable`. Reason: it reads the
  compiled frame table, not the plan (`Plan` is the declaration).
- **`frame()` two states**: `FrameCallOutcome` changes from an enum to a struct — `Status::{Ran, Submitted, NotReady}` + `reason`
  (`EngineNotReady::{NoDevice, NotInitialized}`), predicates `ran()` / `submitted()` / `driven()`. `NotReady` is a precondition,
  not a frame ending; `prepare()` reuses the same `EngineNotReady` (`Outcome::NotReady` + `reason`).
- **`applyPlan()` three states**: returns `PlanResult` — `Applied` / `Invalid` + `problems` / `Refused` + `PlanRefusal`
  (`Busy` / `EngineGone` / `InvalidScope`); `PassRegistry::applyPlan` has the same shape. `SessionBusy` is deleted from `PlanProblemCode` (`planCodeText` loses one entry),
  busy -> `Refused{Busy}` (answered before validation, diagnostics still come from `sessionChangeAllowed` once per episode).
- **Migration window closed**: the "MIGRATION ENTRY" notes on `applyPlan` / `plan` / `bindSnapshot` / `prepare` are deleted, the design docs and
  `docs/guides/graphics.md` follow; the guide's old `addPass` example gains W9d's registration spelling note (the example fields are still `RenderPass`
  setters, registration translates through `PassDesc` + `applyPlan`).
- **Tests**: `test_graphics` 561 (new `PlanTest.ABusyEngineRefusesThePlanInsteadOfBlamingItsShape`; the `SessionBusy`
  spelling assertion deleted; `frame()` assertions use predicates) / `test_vsg` 546 all green.

## 2026-11-13 —— F11 + F12: a total-order sort key and `FrameResult`

- **F11**: `detail::SortKey` (`DrawListBake.hpp`) replaces `sortCollected(commands, eye)`'s lambda — drawOrder → layer
  (`std::countr_zero(layers)`) → opaque/transparent → quantised camera-space depth (`view * center`'s -z, 1/4096 units, clamped to ±1e9) →
  `(row_index << 32) | primitive_index`. The representative point is the row's `world_box` centre (a view-resolved row uses `local_box.transformed(world)`),
  a box-less row falls back to the matrix origin. The key is produced by `selectRows` (row data lives only there), `sortCollected(commands, keys)` uses `std::sort`
  (unique tie ⇒ no equal keys, no reliance on stability). Both producers (`ScenePublisher` / `selectSnapshot`) pass keys now.
- **F12**: new `sdk/vine/graphics/FrameResult.hpp` — `FrameQuery{snapshot, view}` + `FrameResult{frame, present, query,
  passes, draws, diagnostics}`; `RenderEngine::frameResult()` is written once in `runEngineHalf` (`frame_result_mutex_`),
  `presentedCamera()` reads its `query.view` (`presented_camera_` deleted). `EngineFrame` gains `presented_snapshot`
  (`buildContentHalf` takes `publicationFor(presenting->content())`, at the same moment as the camera) and `diagnostics_before` (`diagnosticCount()`'s initial value).
- **Tests**: `SelectTest` (4 cases: total-order permutation, field order, box centre vs node origin, box-less fallback); `RenderEngineTest.
  TheFrameResultIsThePictureThatWasAnswered` (empty value → snapshot/camera/counts/diagnostics → an inter-frame publication does not change the answered frame). `test_graphics` 566.

## 2026-11-13 —— F8 rejected: one engine drives one surface

- **Decision**: `ADR-2026-11-13-one-engine-one-surface.md` — keep one engine per area; multiple windows = one device with multiple engines (one engine / one area / one `Viewer` per window).
- **Deleted / rewritten**: graphics-next's F8, `R37`, `T29`, `K10`, §9.3 step 4 deleted; `R21` / `R27` changed to one engine one surface; `SurfaceId` leaves the id table;
  §3.8 becomes "multiple windows: one engine drives one surface"; §7 gains `D12`.
- **Document contradiction fixed**: `graphics-architecture.md` F19 used to say "one engine can serve multiple windows" (contradicting the code's `createArea()` refusing a second area and
  the same document's §7 D2), now fixed; D2 gains the ADR link; §2.8's "the `Session` type lands with F8" becomes "none needed and none exists".
- **Reasons** (evaluation conclusion): no real consumer (`G8`); `FrameResult` / `PresentRecord` just landed as single values in F12, making them per-surface is rework (`G10`);
  appfw ownership (a window owns an engine) would need a rewrite; estimated ~900–1400 lines / 14–20 files.
- **Triggers**: a real host needs "the same plan in two windows with different viewports"; or a second backend makes "device = Session" necessary.

## 2026-11-13 —— T8: `select` is a pure function, concurrent runs agree

- **Test**: `SelectTest.SameInputSameList` — a 40-node scene (drawOrder / layer / transparency / depth all present) snapshot: repeating with the same view,
  interleaving another view, and after `scene.setRoot(nullptr)`, all match the serial reference `diffDrawLists` item by item; 8 threads × 32 rounds share one snapshot,
  each producing output, item by item equal to the serial answer. Assertions on the main thread only, workers count with `std::atomic` and record the first failing thread.
- **Why concurrency is legal (evidence)**: `sptr` counters are atomic; snapshot chunks are read-only; `AutoTransformPlacement`
  holds numbers only; `selectRows`/`Frustum`/`SortKey` have no static state. So a red is a real bug.
- **Boundary**: the test calls `detail::selectSnapshot` directly, **not** through `SnapshotSource` (the memo belongs to the engine thread alone); `R15` (fold once)
  reuses `GraphicsTest`'s `contentCollect*` cases, no new counter.
- **Result**: `test_graphics` 567 all green; `scripts/tsan_check.sh` 567 cases 0 warnings (the parallel case 31 ms).

## 2026-11-13 —— backlog §2.2 review + T25/T26/T29 landed

- **Review conclusion (written back to the backlog)**: T9 (V2 `forget`) deleted (`forget(` exists neither in src nor in vsg 1.1.16); T24 rewritten
  (the old 1597 µs measured `Scene::collectRenderCommands`'s direct path, the frame goes through `SnapshotSource::selectSnapshot`,
  re-measure with the select recipe first); T31 upgraded to §1's **known potential race** (`StreamUploads.cpp`'s engine thread reads `Buffer::revision()`,
  that field is not atomic; today no host changes a buffer every frame); 2.4's duplicate T22 → T32; T8 notes the evidence rig is in place;
  the "content out of the library" entry is deleted (ADR-2026-11-13-content-seam-stays-in-the-plugin).
- **T25 + T29**: new `FrameUploads` (SDK `FrameReport.hpp`) hangs off `FrameReport::uploads` — this frame's stream/texture
  upload count, bytes and release count. `StreamUploads` gains `uploadedBytes()`, `MaterialImages` gains `built()` / `uploadedBytes()`;
  `VsgBackend` takes a baseline at `executeFrame` frame open and the difference **after recording** (uploads happen in `recordContent`, not `collectFrame` —
  the first version took the difference after collect and got all 0), the failure path zeroes first.
- **T26**: `StagingTask::releaseStaging()` gives back only blocks with `staging->size > minimumStagingBufferSize`, blocks at the limit are kept
  (a steady-state host uploading every frame allocates nothing); a new ADR supersedes ADR-2026-11-10's "keep nothing".
- **Tests**: new `FrameUploadsTest` (increments, steady state 0, buffer revision retransmit, content change reports releases); `UploadScratchTest` changed to
  "every live block is a multiple of the floor + one-off big blocks are given back" (`makeBigTriangle` 17 MiB). `UploadScratchTest`'s floor is no longer fixed at
  16 MiB: each used frame slot keeps one block (at most 3 blocks).
- **Shared fixtures**: `tests/test_vsg/TestTriangleContent.hpp` (TriangleFixture / makeTriangle / makeBigTriangle / makeCamera).

## 2026-11-13 —— T24: culling per row, not per chunk

- **Test**: `SelectTest.OneChunkCullsEachRowOnItsOwnBox` — one snapshot chunk (`row_count < kRowsPerChunk`) with two
  sibling segments each carrying its own parent transform (x = 1000 / x = 0), the walk order puts the **off-screen** one first; with the camera looking at the second segment, select answers exactly it
  (a chunk-level skip by the first row's box would answer nothing), and after changing the camera it answers exactly the other one (culling was not disabled). Assertions: `row.identity` finds the node,
  `parent_world.element(0,3)` proves the parent transforms differ, `Frustum::isOutside(row.world_box)` proves one box in and one out.
- **Account**: a chunk is a sharing unit, not a culling unit; if "chunk-level early culling" is ever done, the chunk box must be the union of all rows in the chunk (conservative),
  never `chain[0]`.
- **Docs**: `graphics-frame-pipeline.md` §3.3 F2 acceptance gains `T24`; §8's T24 criterion becomes "culling per row, not per chunk", implemented.

## 2026-11-13 —— backlog T24: select's Release recipe and re-measurement

- **Recipe**: `SelectTest.MeasureWhatOneSelectCostsWithAMovingCamera` — 2000 / 10000 drawable grids (all in view,
  depth layered), the snapshot published once, 10 views swept past the eye (pre-built, timing excludes camera construction); prints pure `detail::selectSnapshot` and
  the production miss (`SnapshotSource::collectRenderCommands`, including the memo lookup and the command vector's shared allocation), asserts the answer count and
  "every moving view is a miss".
- **Numbers (RelWithDebInfo, this machine ×3)**: 2000 → select 337–340 µs / source 435–443 µs; 10000 → select 2348–3067 µs /
  source 3388–3626 µs. Debug for reference only: 1815 µs / 10675 µs.
- **Conclusion**: 10k < 4 ms gate, 2000 < 2 ms line ⇒ no optimisation, T24 stays trigger-gated; but 10k already crosses 2 ms, the production path costs ~0.9 ms more than pure
  select (lookup + allocation), so when 10k drawables become everyday, look at that half first.
- **Docs**: backlog T24 replaces "add the recipe first"; `graphics-threading.md` §1.1's 1597 µs/frame (the old direct path) becomes the frame path's
  select / source numbers.

## 2026-11-13 —— backlog T31: race reproduced + TSan evidence

- **Case**: `StreamUploadsTest.AnEditFromTheHostThreadRetiresTheSameUploadASerialOne` — one thread loops
  `StreamUploads::beginFrame`, the main thread changes bytes inside a `Buffer::edit()` scope; the normal build asserts "a concurrent edit and a serial edit give the same answer"
  (the old upload retires, the next acquire retransmits).
- **TSan (clang-23, hand-relinked `test_vsg`)**: 1 report — write `Buffer<float>::bumpRevision()`
  (`Buffer.hpp:363`, from `Edit::~Edit`, main) vs read `Buffer<float>::revision()` (`Buffer.hpp:181`, from
  `StreamUploads::beginFrame`'s lambda, `StreamUploads.cpp:228`, T1).
- **Link trap**: `test_vsg` cannot be linked with `-fsanitize=thread` directly — `tests/test_vsg/AllocationCounter.cpp` replaces global
  new/delete, conflicting with `libclang_rt.tsan_cxx`'s strong definitions (multiple definition). Evidence recipe: `ninja -t commands test_vsg`
  to take the link command, drop `AllocationCounter.cpp.o` and relink. Formal coverage recorded as backlog T34.
- **Same-kind live reads (fix them together)**: `ChannelFacts::streamKey()` (`ContentFacts.hpp:233`), the instance buffer
  (`ContentPass.cpp:1123`), textures (`ContentSets.cpp:268`, `MaterialImages.cpp:516`).
- **Docs**: `graphics-threading.md` §2.4 gains the case pointer; backlog T31 records the evidence and the fix scope.

## 2026-11-13 —— T31 fix: revision counters made atomic

- **Change**: `Buffer<T>::revision_` and `Texture::revision_` become `std::atomic<std::uint64_t>`; writers (`Edit` scope
  end / `setRevision` / `setLayer`) use release, `revision()` uses acquire. `Geometry` / `ShaderProgram` / `Material`
  untouched — the frame side reads description values, not live objects.
- **Why it is enough**: observing a new revision ⇒ the bytes written before are visible; polling therefore has a defined order. Still not a value channel: writing bytes after the announcement without a new
  revision remains outside the contract.
- **Verification**: `StreamUploadsTest.AnEditFromTheHostThreadRetiresTheSameUploadASerialOne` is green in the normal build; the same TSan
  binary (relinked without `AllocationCounter.cpp.o`, see backlog T34) goes from "1 warning" to 0 warnings.
- **Docs**: `graphics-threading.md` §2.4 / F7 and `graphics-geometry.md` F18 become "counters atomic, bytes still not on the value channel";
  backlog §1 is emptied, T34's trigger recorded as hit.

## 2026-11-13 —— T30 evaluation: GPU resource abstraction

- **Conclusion**: stays trigger-gated (a second backend); no `GpuResource` base class. The rule layer (pin / retirement / residency books / frame values / capabilities /
  target decisions) is **complete**; the type layer is **incomplete and should not be completed now** (the host has no verb that creates a GPU resource, 0 of `RenderDevice`'s 18 virtual verbs).
- **Facts**: `backend/` 24 headers 3,897 lines (`BackendHalfGuard` compile-time isolation); the vsg backend 28,354 lines / 85 internal files —
  the second backend's cost is in the materialisation layer, not in "resource types". The loading path exists: `RenderBackendRegistry` / `RenderBackendFactory` /
  `RenderApi` / `vn_add_plugin`.
- **Preconditions**: T15 (`device_color_formats` / `subpass` and other Vulkan policies → opaque device format codes) and T32 (`RenderBackend` aggregate split
  into device / executor exits); S4/S5 separately.
- **Docs**: `../research/graphics-2026-11-13-gpu-resource-abstraction.md` (dated, non-normative), backlog T30 linked.

## 2026-11-13 —— vk's generalisation boundary (design argument)

- **Decision**: do Vulkan only; write new code and easily changed code in the general shape; shaders get no implementation-level generalisation, concepts only.
- **Principle**: generalise in "values / rules / mapping tables", not in "API objects". Criteria J1 (input vs output), J2 (is there a second consumer today),
  J3 (does it touch the public surface).
- **General from now (cost ≈ 0, by "not writing a second copy")**: `RenderBackendInfo`, `Capabilities`, `planTarget`, `PipelineKey`/
  `VariantPool`, `ResourceTable`/`RetirementQueue`/`FrameTimeline`, `ResidencyLedger`, `ReadbackResult`,
  `DiagnosticsRoute`, `FrameDescription`. Shadow types forbidden (`vn::backend_vk::PipelineKey` and the like).
- **The only new general thing**: the `BarrierPlan` mapping table (`ImageLayout` as purpose + `LoadOp/StoreOp` + `AccessKind` → Vk
  barrier), 150–250 lines + device-free table-driven tests; the counter-example is a "general barrier type".
- **Shaders keep concepts only**: what is missing is the **source language** (no fields, only the future shape `ShaderSourceLanguage` + a per-backend compile entry),
  not the block layout (`ShaderAbi.hpp:107` already states that both std140 / cbuffer packing hold); the toolchain (DXC / SPIRV-Cross) goes through an ADR.
- **Explicitly not done**: allocator abstraction, a second recorder, descriptor model abstraction, resource base class, swapchain abstraction, a general barrier type.
- **Discipline gates**: D1 `backend/` public surface zero diff; D2 `Vk*` only in `src/internal/`; D3 residency books complete; D4 same values same picture;
  D5 resize / state changes do not rebuild pipelines.
- **Docs**: evaluation §9 (J1–J3, the list, D1–D5), backlog T35 linked and `BarrierPlan` scheduled into M1.

## 2026-11-13 —— Vulkan exposure boundary (design argument)

- **Conclusion**: the plugin's `internal/` + `support/` **may** expose Vk freely (18/57 headers contain `Vk*` today); the SDK host surface and the SDK backend surface carry **zero Vk types**
  (the measured hits are all comment text); the plugin `shell/` is 0, but **shape only, not a gate** (plugin headers are not installed, no second consumer, `G8`).
- **The Vk access a learning backend needs**: a **free function** in `support/Handles.hpp` (not in `RenderDevice`'s verb table, named after the backend,
  not installed, not included by the production path) — the same shape as Diligent's `ITextureVk` / QRhi's `nativeTexture()` / Godot's `get_driver_resource()`.
- **What is checkable**: V1 host surface zero Vk types (today distinguished by hand/comments), V2 backend surface zero `<vulkan>`/`<vsg>` includes (already 0),
  V3 the install component contains no Vulkan headers, V4 the plugin `shell/` zero Vk (already 0). Upgrade triggers: plugin headers start being installed / a second module includes `shell/` /
  `support/` is included by the production path.
- **Downgrade**: the previous round's "D2 only allows `src/internal/`" is withdrawn (inconsistent with vsg's `include/vine/backend_vsg/internal/` layering, and with no victims),
  replaced by V4 + upgrade conditions.
- **Docs**: `../research/graphics-2026-11-13-vk-exposure-boundary.md` (dated, non-normative).

## 2026-11-13 —— `gfx_backend_vk` M0 lands (two rounds of naming: `vkraw` → `vk` → `vn::backend_vk`)

- **Naming**: plugin `gfx_backend_vk`, registration name `"vk"`, namespace `vn::backend_vk`, include path `vine/backend_vk/`,
  classes `vn::backend_vk::{Device, BackendFactory, Plugin}`, macros `VN_BACKEND_VK_{LIB,API,NS_BEGIN,NS_END}`,
  tests `tests/test_vk` (`VkBackendTest`). **The two namespace segments each say one thing**: `backend` = this is an **implementation** of the render seam
  (`vine/graphics/` is the seam itself), `vk` = the **direct Vulkan** implementation path (`vsg` goes through VulkanSceneGraph).
  The previous version was `vn::vk`, rejected for two reasons: it reads like "Vine's Vulkan wrapper library", and `vn::vsg` collides with VulkanSceneGraph's own
  `::vsg` namespace. `"vk"` as a **registration name** is unchanged (the host creates by name); `"vsg"` is `RenderApi::Vulkan` like it, the difference is the
  implementation path, not the API family.
- **Hard constraint**: the `Vk*` spelling belongs to Vulkan's own types inside the module (volk brings in `vulkan.h`), so our own classes **cannot** be called `VkDevice` /
  `VkInstance` and the like; `vn::backend_vk::Device` is the safe name.
- **M0 content**: volk creates the instance (validation layer and debug-utils enabled by availability) / picks a physical device with a graphics queue / creates the logical device;
  `capabilities()` honestly reports `render_targets=false`, `presentation=false`; `executeFrame` and `setRenderTarget` each report
  "M1/M2 not implemented" once; `shutdown()` is idempotent and reentrant.
- **One trap**: `tp::volk` is compiled with `VOLK_NO_DEVICE_PROTOTYPES`, device-level functions have **no** free-function declarations; the correct usage is
  `volkLoadDeviceTable(&table, device)` then `table.vkDestroyDevice(...)`. Including `<vulkan/vulkan.h>` + `<volk.h>` directly
  makes `vkEnumeratePhysicalDevices` ambiguous between the global and `volk::`.
- **Verification**: `test_vk` 3 cases all green; this machine `validation=on`, `InitFailed` diagnostic count 0; `plugins/vine/gfx_backend_vkd.so` builds and deploys.

## 2026-11-13 —— the vsg backend aligns its naming: `vn::backend_vsg`

- **Scope**: `vine/vsg/` → `vine/backend_vsg/`, `vsg_global.hpp` → `backend_vsg_global.hpp` (the old name is recorded only here `<!-- drift-ok -->`), `vn::vsg::` → `vn::backend_vsg::`,
  `VN_VSG_{LIB,API,NS_BEGIN,NS_END}` → `VN_BACKEND_VSG_*`. 176 files in total (src/tests/cmake/scripts/docs/.ai).
- **Untouched**: VulkanSceneGraph's own `::vsg` (2134 `::vsg::` occurrences and the global `namespace vsg {` forward declarations) — inside the module the spelling always carries a leading
  `::`, which is also why the batch replacement was safe.
- **Class names unchanged for now**: `VsgBackend` / `VsgExecutor` / `VsgHostWindow` … are redundant under `vn::backend_vsg`, but that is ~1000 references with no
  behavioural gain; left as a separate step (if done, follow the vk module's `Device` / `BackendFactory` / `Plugin`).
- **One real trap (a gate failing silently)**: `scripts/check_doc_symbols.py`'s `MAPPED_DIRS` said
  `PLUGIN / "include" / "vine" / "vsg"` (segmented strings), the text replacement could not match, so it **still reported OK**, but the covered units fell from 104 to 47.
  Fixed to `"backend_vsg"`, restored to 104. Lesson: after a rename, look at the gate's **counts**, not only its exit code.
- **Rest**: the old path in `scripts/vn_shader_check.sh`'s comments is updated; `content_seam` ctest green.
- **Verification**: `test_vsg` 548 all green (1 of 5 runs had a flaky red `EachAttachmentClearsToItsOwnColour`, recorded as backlog T36 with diagnostics),
  `test_vk` 3/3, `gfx_backend_vsg` / `gfx_backend_vk` both build and deploy, the four doc/header gates + the symbol gate all clear.

## 2026-11-13 —— `gfx_backend_vk` M1: offscreen clear + readback

- **`BarrierPlan`** (§9.3's general table): `ImageLayout` (as "purpose") + `LoadOp`/`StoreOp` → `VkImageLayout`/stage/
  access; plus `transferReadState()` (a readback is not a pass, so this end has no SDK spelling, it stays in the plugin) + `barrierBetween`.
  5 device-free table-driven tests: one distinct layout per purpose, no barrier needed for itself, fields on both sides of a barrier, Undefined/Present ends, load/store mapping.
- **`TargetImages`**: one set of VkImage/memory/view/render pass/framebuffer per target; the render pass is fixed at `CLEAR`/`STORE`,
  initialLayout `UNDEFINED` (M1's contract: a pass drawing into a target must declare clear, otherwise it reports once and skips). resize in M1 is a rebuild
  (M3 replaces it with `planTarget`'s `ResizeInPlace`).
- **Device**: command pool + fence (created in init, destroyed in shutdown), `executeFrame` one command buffer per frame, waits on the fence after submit;
  `readColorBuffer` goes through a staging buffer (HOST_VISIBLE|COHERENT), barrier → `vkCmdCopyImageToBuffer` → barrier back to
  `COLOR_ATTACHMENT_OPTIMAL`, supports RGBA8 only (other formats answer `Unsupported`).
- **capabilities**: `render_targets` becomes true; `presentation` stays false. M0's test assertions change with it.
- **Verification**: `test_vk` 10 cases all green (3 backend + 5 barrier + 2 offscreen), this machine `validation=on` and the new path reports nothing;
  `plugins/vine/gfx_backend_vkd.so` builds and deploys.

## 2026-11-13 —— the second backend is set to hand-rolled Vulkan (`vk`, learning/research)

- **Trigger correction**: it is a second backend of the **same API family** ⇒ neither T15 (device independence) nor T30 (unified types) **triggers**; their trigger narrows to
  "a second **API family** backend"; T32 does not block (implement the aggregate directly).
- **What it consumes is the seam**: `RenderDevice` (18 verbs) + `RenderFrameExecutor` (2 verbs) + `WindowPresentTarget`; lifetime rules reuse
  `backend/`'s `ResourceTable` / `RetirementQueue` / `FrameTimeline` / `ResidencyLedger`, L1 blocks follow `ShaderAbi`.
- **Shape**: plugin `gfx_backend_vk` registers factory `"vk"` (`RenderApi::Vulkan`); not the default backend; tests separate
  (new `test_vk`, compiling the plugin sources directly like `tests/test_vsg`).
- **Milestones**: M0 plugin+device; M1 offscreen clear+readback; M2 one content draw (glslang→pipeline, channels→upload, View/Draw blocks);
  M3 targets/state/MRT; M4 material/texture/light/full-screen draw; M5 swapchain; M6 residency/prepare; M7 comparison with vsg.
  M0–M2 about 2–4k lines, M3–M6 about 10–20k lines. Details are in backlog T30.
- **Docs**: backlog §1 new T35 (the only "doable now" item).

## 2026-11-14 —— the light block moves up into the SDK (`LightAbi.hpp`): one shape, one home

- **Motivation**: when `vk` landed it copied `VineLightsBlock` and `packLightBlock` from vsg (the M4/M9 notes are the evidence) —
  the same ABI rule written by hand twice; the comparison then proved such copies drift (M7's depth fold is one example). The trigger "a second backend needs
  the same light layout" has hit, so backlog `S5` closes.
- **The home is not `ShaderAbi.hpp`**: the light block's capacity `kMaxLights`, unused-slot label `kLightKindEmpty`, shape `VineLightsBlock`
  and packing `packLightBlock` / `packedSlotOf` all live in `sdk/vine/graphics/LightAbi.hpp` (implementation
  `src/viz/graphics/src/LightAbi.cpp`). Reason: packing needs `LightValue` / `CameraSnapshot`, pulling them into
  `ShaderAbi.hpp` would make the ABI leaf depend on the scene model (back edge + rebuild fan-out); the dependency direction is fixed as
  `ShaderAbi.hpp` <- `LightAbi.hpp` <- backends.
- **Deleted copies**: each backend's `LightBlock.hpp` + `LightBlock.cpp` (`ContentPass` / <!-- drift-ok -->
  `ShadowBlock` / `ContentPipeline` / `ContentDraw` now include `LightAbi.hpp`); `vk`'s `ContentDraw.cpp`
  private `struct VineShadowBlock` (80B, same shape as the SDK) is deleted too, replaced by `vn::graphics::VineShadowBlock`.
- **Tests moved**: the pure packing cases move from `tests/test_vsg/LightBlockTest.cpp` to `tests/test_graphics/LightBlockTest.cpp`
  (10 cases: shape/view space/rotation/disabled and unavailable lights/empty announcement/point light/spot light/8 slots/no camera/slot rule); `test_vsg` keeps only three
  device picture cases (content four-band, two paths same binding, full-screen three-band).
- **New trap**: `LightValue::identity` defaults to null — taking the **address** of a stack `LightValue` as identity in a unit test always answers
  `kMaxLights`; a light that must be named needs an explicit `identity = &stable_id`.
- **Verification**: `test_graphics` / `test_vk` / `test_vsg` all green; gates in the same commit.

## 2026-11-14 —— material / draw block packing moves up into the SDK: one block packed in one place (C8)

- **Motivation**: the continuation of the light block's ruler — the material and draw field mappings were written once per backend (vsg `blockOfMaterial` /
  `packDrawBlock`, vk `buildMaterialBlock` / `buildDrawBlock`). Adding one factor meant editing two places, and missing one left a backend
  "old" with nothing in the log.
- **Homes**: `MaterialAbi.hpp`'s `packMaterialBlock(values, present_slots, out)`, `DrawAbi.hpp`'s
  `packDrawBlock(model, opacity, point_size, out)`, one `.cpp` implementation each; `ShaderAbi.hpp` stays the zero-dependency leaf.
  This "shape vs fill surface" layering and "one block packed in one place" are written into `graphics-shader-params.md` §5.1's C7 / C8.
- **Details**: the material block's slot mask is the **caller's** declaration (vsg = slots with declared textures; vk = slots that really uploaded, a failure leaves 0 so the
  shader falls back to constants); the default material does not call packing (`VineMaterialBlock{}`'s member defaults are the default material's values). The draw block's
  reserved words `params.z/w` are always written 0, not merely by `{}`.
- **Deleted vsg units**: `DrawBlock.hpp` / `DrawBlock.cpp` (the public name disappears with them, `packDrawBlock` is now <!-- drift-ok -->
  `vn::graphics::`); `ContentPass` / `ContentSources` call the SDK; vk's `buildMaterialBlock` /
  `buildDrawBlock` are deleted, call sites hand the values to the SDK themselves.
- **Tests**: the arithmetic cases move to `tests/test_graphics/DrawBlockTest.cpp` (3 cases), new `MaterialBlockTest.cpp`
  (4 cases: field row / no clamping / default material == ABI default / mask passthrough); vsg's `DrawBlockTest` keeps only the "value path"
  case (recorder → compiler → bytes).
- **The shadow block's exception** (written into §3.3): the input `ShadowFacts` is in the backend half (`backend/FrameCompiler.hpp`, D1 not open),
  each backend packs its own; but slot derivation must call `packedSlotOf`.

## 2026-11-16 —— vsg S8c-1: the frame body shares the device, device content goes behind one content lock (T48)

- **Which gate changed**: `graphics::FrameGate` (one frame at a time) in vsg's place becomes `internal/DeviceGate` (new unit):
  the frame body takes **SHARED**, host verbs take **EXCLUSIVE**, thread-local depth turns "a callback from inside the frame body" into an **empty lease + refusal**
  (readback `InsideFrame` → `ReadbackResult::Failed`; content verbs false/no-op + `vsg.device.reentry`), never waits on itself.
  The diagnostic route and the episode lock must be **recursive** (the sink calls back).
- **Frame state belongs to the driver**: `VsgExecutor::FrameDrive` (scratch / driving / uploads_before / last_uploads) replaces
  `Data::{driving, scratch, driving_executor, uploads_before}`; `presentWindow` takes the driver back through the **thread-local frame in flight**
  (`FrameInFlight`) — the window's `present()` has no frame parameter. `driving` is **not cleared** at frame end (the test seam
  `BackendContentAccess::windowTarget` and diagnostics read "the last frame's window"), only cleared at shutdown.
- **Frame-head snapshot**: `openFrameHead` takes the content lock once: `passes.adopt`→`FrameScratch::pass_ids`, `adoptHostTarget`,
  `targets.observe`, `store.track` (moving the tracking out of `collectContentDraw/collectFullscreenDraw`),
  `collectTargetFacts`→`scratch.facts`, staging sweep, `growBlockStorageIfNeeded`, upload baseline.
  Collect/compile (`collectFrame`/`closeFrameBooks`) read scratch only ⇒ the plan compiler's report reaches the sink **without holding the lock**
  (that is where the overlap evidence is caught). **Content phase**: `commitFrameThrough` takes the content lock once for applyTargetPlans/material arena/
  `recordContent`/`executor.record`/sweep/commit, and writes `last_uploads` + `last_counters` at every exit.
- **Per-session frame claim**: `WindowSlot::frame` / `Data::offscreen_frame` two mutexes, the frame body holds one until the end. Two frames of the same window / the same offscreen session
  **wait** (two offscreen sessions producing pictures concurrently is a supported shape, it cannot refuse); different windows do not wait on each other.
- **Counters belong to the session**: `SessionOptions.observe` no longer borrows `d->observe` (the recorder resets counters at frame open, sharing would overwrite them);
  `frameReport().counters = Data::last_counters` (a copy of the last finished frame), retention stays device-level.
- **The real race hit**: two drivers running an offscreen frame for the **first** time concurrently — `ensureOffscreenSession`'s lock-free lazy creation lets the loser overwrite a half-built viewer
  (segfault, appearing irregularly in the test suite) — creation must happen under the content lock.
- **Still open for S8c-2**: the recording path still reads the device tables (halves/sets/uploads/images/material slots) ⇒ `C3` does not hold for vsg yet; the shape = at frame head
  resolve per-draw needs into values (the same shape as vk's `CommandPlan`).
- **Evidence**: `test_vsg` 561/561, parity 13/13; `ACompilingFrameDoesNotWaitForAnotherDriversFrame` (mutation: the gate back to exclusive
  ⇒ 5 s timeout red), `TwoDriversOnTwoThreadsEachKeepTheirOwnPicture`, `AReadbackFromInsideAFrameBodyAnswersInsideFrame`;
  TSan (vsg subset) 0 reports (521 pass / 6 expected skips, suppression only lavapipe's 290); ASan new path PASS.

## 2026-11-16 —— vsg S8c-2: the recording path is lock-free, content split into resolve/record/commit phases (T48)

- **New unit**: `internal/ContentPlan` (`ContentPlan.hpp/.cpp`) — the **values** resolved for one frame: one `Call` per draw packet
  (`ContentDraw*` recorder + the resolved `Draw`/`FullscreenDraw` + fixed arrays for block bindings/push blocks/vertex bindings), one slot per pass
  (with its own `core::StateRegistry`); `Pass::pass/registry` are borrowed, `halves_` is a **pin** on `shared_ptr<const void>`
  (`ContentHalves::pin()`), so another driver's frame-head sweep does not release a recorder this frame still needs (retirement parking does not care about
  "a frame not yet submitted"). A call **stores no spans** (`Call::value()` assembles from the call's own arrays) — vector reallocation would invalidate a span pointing into itself.
- **`commitFrameThrough` three parts**: **resolve** (content lock: `applyTargetPlans`, material arena growth, `resolveContent` →
  `ContentAssembly::resolve` → `ContentPass::resolve`, refusals/reports happen here), **record** (lock-free: `ContentPlan::record`
  builds vsg nodes), **commit** (lock again: `executor.record`, sweep, session submit, `finish`). The frame head writes the view/lights/shadow/draw/
  material blocks and hands only offsets to recording — another frame head rotating a ring/sweeping/growing in between does not affect this frame.
- **Resolve half / record half separated**: `ContentDraw::plan(key)` (takes the layer + variant pool, returns `Identity{pipeline, variant}`) and
  `record`/`recordFullscreen` (bind only the resolved pipeline, **no acquire, no pool touch**); `core::StateRegistry` gains a
  `resolve(std::uint64_t variant, …)` overload — the pool is only asked at frame head, recording carries values. `ContentDraw`'s counters become `std::atomic`
  (the same half may be recorded by two drivers at once). A command with zero geometry is refused in the **resolve** phase (before identity resolution, "a refused draw is not compiled" still holds).
- **`ContentHalves::Scope::Entry` gains a trailing field `keep_alive`** (`ContentPlan::Pin`); `serve()` now takes `shared_ptr<Half>`.
  `ContentAssembly::record` (the old convenience entry) is kept = `resolve` + `ContentPlan::record`; `prepareContent` is warm-up going through the same
  offer loop (`offerInputs` extracted) but only `prepare`.
- **Test seam**: `BackendContentAccess::setRecordSeam` (at recording start, no content lock held); new case
  `VsgBackendTest.ARecordingFrameDoesNotStopAnotherDriversContent` (an offscreen frame is stopped inside recording, a window frame completes fully, and the stopped frame's
  read-back pixels are still its own red); **mutation: three phases back to S8c-1's single lock ⇒ 5 s timeout red**. Test side: every case that called `ContentDraw::record`
  directly now calls `plan()` first (ContentDrawTest's "refused before memoised" becomes a hand-built identity-less Draw).
- **Evidence**: `test_vsg` **562/562**, parity 13/13, `test_graphics` 587, `test_vk` 133; TSan vsg subset 0 reports (three reruns
  all green; the occasional `initialize()` false is the existing `VSG_MAX_DEVICES` flakiness, see backlog T36/T33, not this step); ASan
  new path PASS; nine doc/code gates 0 findings (`check_doc_symbols` requires `docs/guides/vsg-backend.md` §5 to name <!-- drift-ok -->
  `ContentPlan.hpp`). `C3` holds for vsg from now on; `T48`'s migration table is fully landed (the backlog entry deleted per the rules). <!-- drift-ok -->
- **Test-infrastructure note**: the plugin `.so` and test binaries in `build/` must be **rebuilt from the same source** — mixing across `git stash` produces
  `undefined symbol` and inexplicable device-limit failures (this investigation took time; lesson: after a stash, build `ninja test_vsg gfx_backend_vsg` together).

## 2026-11-16 —— vk F4: the three-state residency wired into the device (`ensureGeometry` asks the table, `FrameBuilds` publishes at frame completion)

- **Wiring shape**: `ContentCaches::Impl` holds `ResidenceTable residence`; `ensureGeometry(description, builds, why)`
  first checks this frame's resolutions (`builds.entryOf`), then asks `residence.admit(&description, session)`: `Use` takes the cache entry (**and calls
  `fillStreams` to fill the holes `releaseStreams` punched** — this was once missed and `VkResidencyTest.ReleasingOneBuffer…` went red immediately),
  `Build` fills the cache entry and hands the `Claim` to `FrameBuilds`, `Copy` creates a **detached** entry (`builds.noteCopy`). When the table and the cache disagree
  (`Use` but no entry), `forget` and ask again once — the cache is the truth.
- **`ContentCaches::FrameBuilds` (nested class, frame-scope value)**: `resolved_` (this frame's Use/Build/Copy answers),
  `claimed_` (`Claim` + entry pointer, used to skip failed fills), `copies_` (`unique_ptr<GeometryEntry>`).
  `publishAll()` is called after the frame fence wait; a failed fill **never registers a claim**, so `FrameBuilds` holds claims only, not cache entry
  pointers (a host `releaseContent` while the frame is in flight would move the entry away and the pointer would dangle); the destructor withdraws unpublished claims and calls
  `owner_->releaseTemporary(copies_)` (**immediate destruction**: a copy never enters the table, only this frame can name it; not inside the frame-head lock, it takes the lock itself).
  A copy's upload counts `stream_builds`, its destruction **does not count** `stream_releases` (not a release announcement).
- **Publish points**: `executeFrame` calls `publishAll()` after `completed` (submit failed / command buffer not closed ⇒ no publish, the guard withdraws);
  `prepareFrame` uses the `transfers_completed` flag (batch not closed or not run ⇒ no publish; zero-work batch = host memcpy already done ⇒ publish).
  `FrameBuilds` is declared outside the frame head's `{ }`, so its destructor takes the cache lock without holding it.
- **Release/teardown**: `releaseGeometry` calls `residence.forget(description)` first (even when the entry does not exist); `destroyAll` clears the table.
  Lock order is always cache lock → table lock; `publishAll` takes the table lock only (so `VkFrameHeadTest`'s lock counts are unchanged).
- **Tests**: `tests/test_vk/ResidenceWireTest.cpp` 4 cases — (1) under a fake lease (`device->residence().admit(desc, 9999)`, the same gate as
  `TargetClaimFrameTest`), one frame copies and the pixels are correct, exactly 2 streams, `used_bytes` back to baseline; after revoking the lease the next frame Builds+publishes,
  the frame after that allocates nothing; (2) two real sessions on two threads first-drawing the same geometry: claims 1 / published 1 / copies ≤ 1 / both pictures red / then zero uploads per session;
  (3) `setMemoryBlockCreator` refuses the block + a 20 MiB vertex stream (>16 MiB host-visible first block) ⇒ the failed fill is withdrawn
  (`uploading 0`, `stateOf Absent`), a rebuild after release succeeds; (4) after release `stateOf Absent`, the next frame claims/publishes again.
  **Mutations 3/3 red**: do not ask the table (4 cases red), publish a claim for a failed fill (case 3 red), release without forget (case 4 red).
- **Evidence**: `test_vk` **137/137**, `test_vsg` (including parity) all green, `test_graphics` 587; TSan `test_vk` 0 reports
  (132/132, windows/probes/plugin excluded by the existing rules, suppression only lavapipe); ASan focused
  (`VkResidenceWireTest`+`VkResidencyTest`+`VkMultiSessionTest`+`VkFrameHeadTest`) PASS.
- **Build note**: `tests/test_vsg` compiles the vk backend sources too, the new `ResidenceTable.cpp` must go into <!-- drift-ok -->
  `tests/test_vk/CMakeLists.txt` **and** `tests/test_vsg/CMakeLists.txt`, otherwise `all` reports a run of
  `ResidenceTable::Claim` undefined at the test_vsg link.
- **Still a boundary**: the two drivers' frame-head resolution still sits on one cache lock (`C3` governs the recording path); a fill is a host memcpy, so `fillStreams`
  returning proves completion — after M6 moves uploads to device-local, the publish point is still `publishAll`, the evidence becomes the fence.

## 2026-11-16 S2 batch 2a: one frame gate, two sides, two backends (B2a)

- **The same rule had three implementations**: vk's per-driver `graphics::FrameGate` (`enter()` exclusive + same-thread reentry refusal), the vk device's
  `std::shared_mutex body_gate` (16 unique/shared_lock sites in `Device.cpp`), vsg's private `internal::DeviceGate`. Now
  **one**: `graphics::FrameGate` has `enterShared()` / `enterExclusive()` + `Shared` / `Exclusive` leases +
  `heldByThisThread()` / `inSharedEntry()` + `Counters{acquisitions, waits}`; nesting is recorded **per gate** on a per-thread stack
  (vk's driver gate EXCLUSIVE wrapping the device gate SHARED is normal nesting, a single depth would treat the inner one as reentry). `internal/DeviceGate.hpp` is deleted.
- **The empty lease has a refusal value at every vk host-verb site**: `shutdown` / `setMemoryBlockCreator` / `setDefaultContentProgram` /
  `createSession` (null) / `releaseSession` / `setRenderTarget` / `createSurfaceTarget` (`UnsupportedSurface` + why) /
  both readbacks (`Failed`) / `contentPipelines` (0) / `contentCacheCounters` / `memoryStats` / `retirementNumbers` /
  `pipelineCacheReport` (empty). These used to be **deadlocks**. One `vk.device.reentry` episode (a new diagnostic code) names that verb;
  `Impl::report_mutex` becomes `std::recursive_mutex` — the sink calling back is exactly this path.
- **`s_frame_depth` / `FrameBodyDepth` are deleted**: the readback precondition asks `impl->body_gate.heldByThisThread()` (a window frame's
  exclusive body covers it too). `executeFrame` / `prepareFrame`'s body lease can also get an empty lease (another driver, same thread), answering `Refused`.
- **`FrameReport::locking` (new `FrameLocking{acquisitions, waits}`)**: the frame's own content-lock spending. vk's delta comes from
  `ContentCaches::lock()` (new `waits`: a failed try counts, then blocks; `lockWaits()` atomic read) and `FrameBooks::locking`;
  vsg uses `Data::lockContentForPhase()` (counted at frame head / commit / warm-up only, a host verb using `content` directly is not counted) and
  `FrameDrive::locking_before` + `Data::last_locking`. Steady state = a constant + `waits == 0`.
- **The tests moved once**: `tests/BackendSeamTest.cpp` = the seam's 14 `Core*` (TargetPlan / RetirementQueue / DrawState /
  Readback / DeviceClock) + 6 `FrameGateTest`, listed once in **three CMake files** (`test_graphics` reads
  `vine/graphics/` directly). The vsg-only Cores (Timeline / Arena / Observe /
  PhaseTable / DepthProbe / DeviceRequirements) stay in `tests/test_vsg/BackendCoreTest.cpp`; the FrameGate case file in the vk suite
  is deleted with it (the cases are merged into the shared source).
- **New cases**: `FrameGateTest` 6 (shared side, empty host lease, cross-gate nesting, waits counting); `VkFrameHeadTest.AFrameReportsWhatItSpentOnTheCacheLock`;
  `FrameLockingTest.AFrameReportsWhatItSpentOnTheContentLock` (vsg); `VkConcurrentFrameTest.AHostVerbCalledFromInsideAFrameIsRefusedInsteadOfHanging`
  (`contentPipelines()` in the sink answers 0 + one reentry, the frame still ends).
- **Counts**: `test_graphics` 607 / `test_vk` 158 / `test_vsg` 571 / `BackendParityTest` 13.

## 2026-11-16 S2 batch 2b: the `FrameHead` vocabulary (same name, same shape in both backends, no shared type)

- **One concept, two shapes → one name and shape**: the values resolved at frame head were `CommandPlan` + `ScreenPlan` + `ResolvedTextures`
  in vk and `ContentPlan::Call` in vsg; now both are called **`FrameHead`** + **`FrameHead::DrawPlan`**.
  **No shared header**: the ADR rejected "a shared `ResolvedDraw` across the backends" (only type erasure, the reverse of `G7`) — what is unified is the name and shape, not the type.
- **vsg**: `internal/ContentPlan.{hpp,cpp}` → `FrameHead.{hpp,cpp}`; class `ContentPlan` → `FrameHead`, nested `Call` → `DrawPlan`
  (`Pass` / `Pin` / `kMax*` follow the class prefix). `FrameScratch::content`'s type follows; `tests/test_vsg/CMakeLists.txt`'s hand-written list follows;
  `docs/guides/vsg-backend.md` §5 names `FrameHead.hpp` (`check_doc_symbols` requires every unit to be named). <!-- drift-ok -->
- **vk**: new header `internal/FrameHead.hpp` (header only, no new `.cpp`): `FrameHead` holds per-pass `Pass{std::vector<Call> draws}`,
  `Call{std::vector<DrawPlan> plans; ContentRefusal refusal}`, and **frame-level** `fallback_view` / `fallback_sampler` / `shadow_sampler`;
  `DrawPlan` = `kind` (Content/Fullscreen) + pipeline/resolved + content payload (material/variant/streams/…) + this call's `slots`.
  `ContentCaches::planCommand` / `planScreen` **merge into one verb, two overloads** `planDraw(RenderCommand,…)` / `planDraw(DrawDescription,…)`;
  `resolveTextures(material, commands, FrameHead&, FrameHead::DrawPlan&, refusal, lock, batch)` writes frame-level facts into head, slots into plan.
  `ContentDraw::record(…, span<const FrameHead::DrawPlan> plans, const FrameHead& head, …)`, `recordFullscreen(…, const DrawPlan&, const FrameHead&, …)`.
  The old `FrameDriver::DrawContent` / `PassContent` are deleted, replaced by one `FrameHead frame_head`.
- **One visible difference (honest)**: `record`'s "1x1 stand-in missing" check moves from "this call's first plan's fallback" to "the frame's fallback".
  Today a call whose first command is refused would therefore report one extra `vk.content.stand_in_missing` (the stand-in actually exists); after the change only a real head refusal is reported.
  No case pins that wording; the stand-in is only missing on OOM, and the new check still refuses when it is really missing.
- **Zero behaviour, zero test renames**: `test_graphics` **607** / `test_vk` **159** / `test_vsg` **571** / `BackendParityTest` 13;
  nine gates + `content_seam` / `vk_exposure` all green; this batch does not touch threading (no TSan needed).
- **Trap**: the vsg plugin has a GLOB source list → after renaming a `.cpp` file you **must reconfigure `build/`** (`cmake -S . -B build`), otherwise the old path is still on the target.

## 2026-11-16 S4: target tables unified (B5) + one shared light value (B11)

- **B5a `0e9a9b84` (vk `TargetTable`)**: map, shape/build/rebuild, claim books, release/park, `drain` in one object;
  `TargetClaims.{hpp,cpp}` deleted, `TargetTableTest` 8 cases (+1: drain clears records and leases in one go), `TargetClaimFrameTest` 2 cases;
  `Device::targetTable()` replaces `targetClaims()`; a readback holds a `shared_ptr` (a concurrent release parks instead of the map keeping it alive);
  `ReleaseRenderTarget` becomes one `table.release()` sentence. `test_vk` 165 → 166.
- **B5b `81e0ba0d` (vocabulary + one vsg table)**: vk `TargetImages`→`TargetObjects`; vsg `OffscreenTarget`→`TargetObjects`,
  `HostTargets`→`TargetTable`, with `VsgTargetRegistry` **merged in**: `Entry` holds the owner label (`std::string`, fixing the old
  `const char*` dangling read into a temporary `std::string::c_str()`) and the executor's `unapplied` episode; `resolve` / `adopt` are table verbs,
  the `clearTargets` / `addTarget(nullptr)` paths disappear. The three test sets keep their names except the `TargetObjectsTest` suite name following its type.
- **B11 `1d57dc77` (lights no longer allocated per pass)**: the SDK gains `LightSet` (`std::shared_ptr<const LightSet>`, immutable
  `vector<LightValue>`); `Light::revision()` is incremented by every setter that feeds `value()`; `Scene::lightSet()` caches its values by
  (identity, revision); `DrawDescription::light_values` becomes `LightSetPtr` (null = no announcement, an empty set = no lights),
  both backends read `->values()`, vsg's per-pass `light_scratch` intermediate copy is deleted (the recorder snapshots into the frame arena itself).
  Engine witness: `ValueChannelTest.EveryPassOfOneFrameHoldsTheSameLightSetUntilALightMoves` (two passes share the pointer, steady state shares the pointer,
  changing a light makes a new set). vk witness: `FrameHead::storageGrows()` + `Device::frameHeadStorageGrows()` (**not** a `FrameReport` field),
  `VkFrameHeadTest.ASteadyFrameDoesNotGrowTheHeadsStorage` (5 frames unchanged after a 3-frame warm-up). Fixed along the way: `planDraw`'s
  `plan = FrameHead::DrawPlan{}` (releasing and reusing the vector per command) → `plan.clear()`.
- **Honest**: **the whole frame still makes about 97 allocations/frame** (the pipeline key's `channels`/`bindings`/`attributes`, `buildPipeline`'s by-value key
  copy, content cache map inserts) — B11 only proves the head pass/call storage is reused, it does not claim global zero allocation; see the investigation record in the bundle.
- **Trap (rename tooling)**: combining `vscode_renameSymbol` with `mv` writes **the old path's file back** (with the new name inside), resulting in two files with
  the same symbols → multiple definition at link time. Rename order: change the symbol first, then `mv`, and finally look at `git status` for "new files under old names" and delete them.
- **Counts**: `test_graphics` **614** / `test_vk` **167** / `test_vsg` **571** / `BackendParityTest` 13; TSan three suites 0 reports;
  `Vine --open demo` 0 errors.

## 2026-11-17 B8: the seam drops Vulkan spellings (`DeviceFormat` + `RenderPassKey`)

- **One type, two responsibilities**: the device format code used to be a bare `std::uint32_t` (the comment said "this is a `VkFormat` value"), subpass was another
  Vulkan noun. Now **`DeviceFormat`** (a strong type over `std::uint32_t`, `kUndefined` = 0) carries the device's own format codes,
  **`RenderPassKey`** (u64, `kNotStated` = 0) carries the pass structure — computed by the backend that builds the render pass, the SDK only hashes/compares.
  `TargetShape` / `RenderPassCompatibility`'s fields become `std::vector<DeviceFormat>` / `DeviceFormat` / `RenderPassKey`;
  `subpass` disappears from both structures.
- **The "not stated" rule stays**: `kNotStated`/`kUndefined` **do not take part in comparison** in vsg's `statedShapeAgrees` (do not argue about what the plan has not learned),
  the same rule as the old device format's "unknown ≠ absent"; vk's `TargetTable::ensure` fills both halves every time, so `planTarget` agrees on both sides.
- **Mapping points** (one per backend): vk `TargetTable::ensure` / `WindowTarget::compatibility`, vsg `TargetObjects::shapeOf` /
  `WindowTarget::sampledShape`; each emits `kSingleSubpassRenderPass` ("every render pass of this backend is single-subpass"),
  the constant lives in each internal's `TargetObjects.hpp` (the render-pass builder).
- **One manifestation of type safety**: `ContentCaches::PipelineKey::operator<`'s `lexicographical_compare` eats `DeviceFormat`'s
  `operator<` directly; places inside vk that take `VkFormat` back write `.code` uniformly.
- **Evidence**: `test_graphics` **616** / `test_vk` **167** / `test_vsg` **572** all green; `content_seam`, `vk_exposure` all green;
  nine doc/code gates all green. Zero behaviour change: the pixel comparison and existing cases (including the PlanCarries/StatedShape two) pass directly after the type change,
  and an assertion is added that "the render pass key in the plan is its own copy".

## 2026-11-17 B16: one pass author shape (E-04 / E-05 / E-06, BC-08)

- **B16a (`tag` deleted)**: `PassDesc::tag` / `PassRow::tag` deleted — 12 writes, 0 reads (E-06). The frame table uses `name`.
- **B16b (callbacks belong to the object)**: the SDK gains `FrameUpdate` (`update()`, implemented by AxisGizmo / FpsOverlay);
  `PassDesc::before_draw` is deleted, `buildFrameValue` no longer runs hooks (`record_micros` is only describe + expand).
  `PassChain::update()` calls the overlays' `update()` in registration order; `SceneView::update()` forwards;
  `SurfaceWindow::renderFrame` updates → publishContent → frame every frame. `OverlayLayout` becomes **returning** `Viewport`
  (`std::function<Viewport(int,int,double)>`), `resize()` restates the rectangle from the chain — the callback no longer receives a mutable pass.
  Witness `PassChainTest.AnOverlaysUpdateRunsWhenTheChainUpdatesAndNeverInsideAFrame`. BC-08: a host driving the engine itself
  must call `SceneView::update()` / `PassChain::update()` itself.
- **B16c (PassDesc is the only author shape)**: `RenderPass`'s public surface is read-only (`declaration()`/`name()` + the readers);
  the 35 setters and `FullscreenPass::setProgram` are deleted. The engine's write gate is `detail::PassNode`
  (`adopt` / `resolveTarget` / `setDrawSize`, friend). `PassChain::restate(desc)` is the chain's "one explicit diff"
  (the name deviates from the research doc's `chain->update(d)`: `update()` is already a per-frame verb, avoid one name two meanings). `PassChain::apply()` no longer
  refreshes from nodes — `pending_` is the current shape. `RenderEngine::bindPassContent` becomes adopting a declaration with changed content.
  One **semantics-preserving point**: in `adoptDesc`, "an engaged invalid `DepthView`" = explicitly clear the borrowed depth; `nullopt` = say nothing.
  An empty input name is skipped in plan validation and resolution (the old setter's "empty name ignored").
- **Migration surface**: demo (`addDemoPass` takes `PassDesc`, PiP re-anchors through `applyPlan`, preview layout holds declaration values),
  `tests/PlanTestSupport.hpp` (`applyPassForTest(desc,order)`, `updatePassForTest`, `restatePassForTest`,
  `asFullscreenPassForTest`), all of test_graphics / test_vsg / test_vk / test_gui.
- **Counts**: `test_graphics` **617** / `test_vk` **167** / `test_vsg` **572** all green; nine gates all green;
  `Vine --open demo` 0 errors (session up + Pending -> Presenting).
- **Trap**: when batch-editing tests, check every oldString of `multi_replace` character by character (several "successes" actually hit another site);
  a new `.cpp` (`FrameUpdate.cpp`) needs a `build/` reconfigure. `clang++-23` occasionally had a parser bus error, a rerun passes.

## 2026-11-18 B7: the application names its render backend

- **Defect**: `SurfaceWindow::useDefaultBackend()` took `RenderBackendRegistry::entries().front()`. That vector is
  ordered by NAME, so the renderer was picked by the alphabet (`vk` < `vsg`); a plugin named `aa` would have switched
  every window silently. The backend guide claimed "按名创建可显式选 `vsg`" while no host named one - the demo could
  not run on vsg from a normal build at all.
- **The rule (new private header)**: `src/fw/appfw/src/gui/BackendChoice.hpp`, header-only `chooseBackend(entries,
  named) -> BackendChoice{name, refusal}`: stated name that is registered → it; stated but unknown → refusal naming it
  and what is registered (a typo must not pick another renderer); no name + exactly one → it; none → "no render backend
  is registered"; no name + several → refusal listing them and `RenderControl::setDefaultBackendName()`.
- **The application's one statement**: `RenderControl::defaultBackendName()` / `setDefaultBackendName(name)` - **static
  members** of `RenderControl`, not free functions: the repo's process-wide settings live on their owning class
  (`Application::current()`, `MainWindow::current()`, `PluginManager::setSkipList`), and the only reader here is the
  attach of a control (state = `s_default_backend_name` in `RenderControl.cpp`).
  `SurfaceWindow::useDefaultBackend()` now returns the refusal, and `init()` hands it to `failAttach`.
- **The host**: `app_shell` calls `chooseRenderBackend()` at the top of `AppShellPlugin::load()` - `vk`, overridden by
  `VN_RENDER_BACKEND`. `VN_RENDER_BACKEND=vsg ./Vine --open demo` is how the reference backend is exercised now.
- **Evidence**: `test_gui` **332** green (`RenderControlTest` 26, `BackendChoiceTest` 5); `test_appfw`, `test_graphics`
  green. Demo on vk: session up 86 ms, `Pending -> Presenting` 300 ms, 0 `[error]`, 3 `[warning]` (B8's). Same build with
  `VN_RENDER_BACKEND=vsg`: 68 ms / 276 ms, 0 `[error]`. With `VN_RENDER_BACKEND=no_such_backend`:
  `Failed after 3 ms: the render backend "no_such_backend" is not registered (registered: vk, vsg)` - 4 attempts then it
  stops (the startup path retries a bounded number of times).
- **Trap**: do not test the rule by registering stub factories in `test_gui` - the registry has no `unregisterFactory`,
  so the stubs would be permanent and `ReportsFailedWhenNoRenderBackendIsRegistered` would skip forever. The rule is a
  pure function for exactly that reason; the end-to-end case names an UNREGISTERED backend instead.
- **Docs**: `docs/guides/graphics-backends.md` §1 (which rule decides), `docs/guides/render-views.md` §2 comment,
  `.ai/design/appfw-render-surface.md` F6 / C6 / R6 / T6 / D7-D8, backlog T39 retired (B3 had already landed it).

## 2026-11-18 B8: the demo's validation log is empty

- **Two warnings, two different causes** (both vk-only, both were "known and owned by B8"):
  1. *`fragment writes Location 0 ... no pColorAttachments[0]`* (twice): the shadow pass has no program, so every
     drawable drew with its own - the content program, whose fragment writes colour - into a depth-only target.
  2. *`Vertex attribute at location 1 not consumed by vertex shader`*: the sky box is a `makeDirectionBox` (position +
     normal + direction) drawn by `skyboxProgram()`, whose vertex stage reads only position and the direction.
- **Fix 1 (engine)**: `BuiltinShaders::depthOnlyProgram()` = the CONTENT vertex stage (`builtin_forward.vert`) + a new
  `builtin_depth.frag` whose `main` is empty; `ChainBuilder::buildShadowPass` sets `desc.program_override` to it. Not a
  position-only vertex stage on purpose: that would declare inputs the geometry need not carry (an *error*, not a
  warning, for a normal-less geometry), and it would duplicate the instancing/push-constant math. Variants still apply.
  Bonus: the shadow pass no longer shades per fragment (demo `session up` 86 -> 42 ms, `Pending -> Presenting` 300 -> 190 ms).
- **Fix 2 (vk)**: a content pipeline declares only the vertex-input locations its **vertex stage reads**, read back from
  the compiled module (`SpirvModule::input_locations`, `describeInputLocations` in `ShaderCompiler.cpp`: `OpVariable`
  in the Input storage class + its `Location` decoration + the TYPE's width, so a matrix input owns one location per
  column and the instance stream keeps 12-15). `ProgramEntry::vertexStageReads`; the binding NUMBER stays the geometry
  channel's index, so `ContentDraw`'s `vkCmdBindVertexBuffers` is untouched. Unknown (unreadable module) means
  "declares everything", so narrowing never happens on a guess.
- **Deliberately not done**: removing the sky box's normal channel (a demo-content fix that would break again under a
  pass program override) and a vsg equivalent (vsg's `ContentPipeline` builds from the geometry and has no reflection
  path; the difference is only in the declaration, never in what is fetched - recorded in the backend guide's §3 table).
- **Evidence**: demo 0 `[error]` / **0 `[warning]`**; `test_vk` **174** (169 + `VkVertexInputTest`'s 5), `test_vsg` 572,
  `test_graphics` green; `scripts/vn_shader_check.sh` PASS (10 stages, `builtin_depth.frag` embedded byte-for-byte).
- **Trap**: the SPIR-V width matters - `layout(location = 12) in mat4` produces ONE `Location` decoration, so a reader
  that keys on the decoration alone drops columns 13-15 and instanced draws read the wrong rows. `VertexInputTest` pins it.

## 2026-11-18 B8b: a resize is a session change too (found after B8)

- **Symptom** (user's run): `applyPlan was refused` (a frame being recorded) right after `open_demo`; my repeated runs
  also showed four `plan refused [unknown-input]` for the G-buffer tiles, at shutdown.
- **Cause 1 (SDK)**: `SceneView::applySurfaceGeometry` hands the surface size to the adopted chain, and
  `PassChain::resize` RESTATES the passes it re-lays out (gizmo + FPS HUD) - i.e. it applies a plan - without waiting for
  the frame, which `RenderEngine::applyPlan` requires. Every host's resize could therefore be refused mid-frame.
- **Cause 2 (demo)**: `install()` states rows (and `PassChain::build` applies the whole chain) at whatever moment it
  runs - measured: a 208/358 ms start puts it *after* the first attach - with no wait.
- **Cause 3 (demo)**: the G-buffer tile step re-states four rows after the chain that publishes `GBuffer` is gone (a view
  runs its layout steps when it DROPS a chain, see `SceneView::setChain` -> `applySurfaceGeometry`).
- **Fix**: `applySurfaceGeometry` waits (bounded 250 ms) before touching the chain; the demo's `addDemoPass` and the
  `PassChain::build` call wait the same way; the tile step returns when `view->chain() == nullptr`.
- **Evidence**: 18 demo runs (incl. kills at 2 s / 5 s) 0 `[warning]`; `test_graphics` **618** (new
  `RenderEngineTest.AViewResizeWaitsForTheFrameBeforeItRestatesItsChain`, mutation-checked: removing the wait reddens it),
  `test_vk` 174, `test_vsg` 572, `test_gui` 332 green.
- **Trap**: `waitForFrame(timeout)` returns FALSE immediately when no frame was ever handed out (`number == 0`), so a
  "wait then apply" that ignores the answer is a no-op on a fresh engine - harmless there, but do not read the return as
  "a frame is in flight".

## 2026-11-18 B9: a frame's host allocations, counted once

- **What was wrong with the old number**: "the whole frame still makes about 97 allocations/frame" (2026-11-16, above)
  describes the **backend's recording window**, not the frame. Quoted as "the frame" it is off by a factor of ~20.
- **Measurement 1 (backend window, exact window, stable)**: vk's `executeFrame`, 64x64 RGBA8+D24, `unlitForwardProgram`,
  16 steady frames after 8 warm-ups: **85 allocations / 10,612 B** for ONE draw packet, **133 / 12,424 B** for FOUR -
  the same number on every frame, so churn, not growth. That is ~16 per further draw packet and 69 fixed; bands 66/10/8/1
  (<64 B / <256 B / <1K / <4K). Recipe: temporarily add a counting `operator new` to a `test_vk` TU and count around
  `executeFrame` (the probe is NOT committed: an `operator new` replacement in `test_vk` would break its TSan build, the
  trap test_vsg already carries).
- **Measurement 2 (whole chain frame)**: the demo's deferred path (10 passes / 10 draws, shadows + sky + HUD), counting
  every C allocation of the process through a throwaway `LD_PRELOAD` counter and dividing the difference between
  `VN_BENCH_FRAMES=8` and `=120` by 112 frames: **≈1966 allocations and ≈2.6 MB per frame** (one pair: 315,712 ->
  535,872 calls, 711.7 MB -> 1,007.1 MB). Two 8-vs-40 pairs gave 2,127 and 1,911, so treat the figure as ~1.9-2.1 k.
- **Consequence**: the design pages now state both numbers with their scopes (`vk-backend.md` 9.1 says they are not
  interchangeable; `graphics-threading.md` 1.1 names which backend its 33-per-triangle baseline belongs to). No allocator
  was written, and none is owed: the number is churn in short-lived vectors, and the frame still measures 8.2-8.6 ms
  median on lavapipe. If it ever becomes the reason a frame is slow, the measurement above is the baseline to beat.

## 2026-11-18 B11: the concept tables (docs only)

- **Delivered**: `docs/guides/graphics.md` gained chapter §5 (`延伸阅读` is §6 now) - 5.1 translation against
  Filament / O3DE / UE, 5.2 false friends, 5.3 the five `Frame*` values, 5.4 the six target roles, 5.5 "the engine is
  a frame compiler, not a render graph", 5.6 `SceneView` as the per-window controller. §3.12 points at 5.3.
- **Normative halves** (one fact one home - the guide translates, the design page states): `graphics-frame-pipeline.md`
  2.11 (five values, one question each; `FrameQuery` is `FrameResult::query`'s TYPE, not a sixth answer, and
  `FrameCallOutcome`'s `NotReady` is a precondition) and 2.12 (no render graph; `Transient` borrows the WORD, not the
  read/write edges; `G8`); `graphics-architecture.md` 2.13 (`SceneView`; the `View` VALUE is camera snapshot +
  device-pixel area + layer mask, one derivation long).
- **Wording fix** (C-A3-05): `vk-backend.md` 2.6 called the ANSWER "the SDK's `TargetPlan`"; the answer is
  `TargetDecision`, `TargetPlan.hpp` is the unit and `planTarget` is the verb.
- **No duplication**: `.ai/memory/glossary.md` §3 keeps the code-spelling ↔ Chinese table and now points at the guide
  chapter instead of copying it; §1 gained the five frame values (帧描述 / 帧表 / 帧结果 / 调用结果 / 帧所见).
- **Trap for the next editor**: the guide is under `check_doc_symbols.py` - a backticked unit file name has to exist in
  the tree, so a concept table may name types freely but must not invent a unit name (the gate said so while this entry
  was written).
- **Gates**: `check_ai_docs` 194 notes, `check_design_docs` 56, `check_doc_symbols` 2 docs / 138 units,
  `check_public_docs` 974 baseline / 0 new / 0 stale - all green. Docs-only batch: no build, no test run.

## 2026-11-18 B13: three plug-in-internal names, one role each

- **Why**: three near-names (`Residency*` report / `ResourceTable` / `ResidenceTable`) plus one opaque one
  (`ProgramHalves`, "half of what?"). Now `PinnedResources` (vsg, the pin-driven template), `ResidencyClaims` (vk,
  who may build a key), `CompiledPrograms` (vsg, one pipeline layer + recorder per key).
- **Method**: `git mv` eight files (3 headers, 2 `.cpp`, 3 test units), then ONE sed over `src tests docs .ai/design
  .ai/research`, explicitly excluding `.ai/memory` (dated history) and `.ai/decisions` (records).
- **The guard bit**: `ctest -R content_seam` FAILED first with "ProgramHalves.hpp is gone - update this list with it
  (a rename must not silence the guard)" - which is exactly what `scripts/check_vsg_content_seam.cmake` is for. Update
  that list in the same batch, plus `tests/test_vk/CMakeLists.txt` AND `tests/test_vsg/CMakeLists.txt` (the latter
  compiles vk's ResidencyClaims.cpp too - the trap already recorded above for the old vk table's `.cpp`).
- **What stayed, and why**: the member spelling (`halvesFor` / `halves()`) and the word *half* in prose and test names.
  Renaming them item by item is churn and the case names quote the word (`G8`); instead each class doc says once that
  one *half* IS one compiled program, so the type name answers the question at the call site.
- **Records**: the three ADRs that named the old classes got a dated
  `- **Correction (2026-11-18, audit-4 B13)**` line; two lines of this page and one ADR heading that name the file as
  it was keep `<!-- drift-ok -->` - history is not rewritten, and `check_ai_docs --strict` is what asks for the marker.
- **Evidence**: `test_vsg` 572, `test_vk` 174, `BackendParityTest` 13, `content_seam` + `vk_exposure` green; demo on
  vk 79 ms / 286 ms and on vsg 113 ms / 406 ms with 0 `[error]` / 0 `[warning]`; nine gates green.
  One WSLg flake on the first run: `VsgBackendTest.ARefilledImportedTextureIsReuploadedForTheNextFrame` failed with
  `initialize()` false after 10.4 s (window reported 4294967295x4294967295); it passed alone and on the suite rerun -
  the backlog T33 family, not the rename.

## 2026-11-18 B14: the seam is a property, not a namespace

- **Question** (third round `C-A3-10` / audit-4 `T-14`): the 8 mechanisms both backends use live in `vn::graphics`
  beside the host's model types, so no spelling says "this is the seam". The two options were a namespace alias group
  `vn::graphics::backend`, or the file-set gate (B3) alone.
- **Decided: no alias group** (`ADR-2026-11-18-seam-identity-is-a-property-not-a-namespace.md`), for two measured
  reasons: the shared surface is 25 SDK headers both backends include directly (`SEAM_SHARED_HEADERS`), so an alias
  over the 8 mechanisms would claim a boundary at 8 of 25; and an alias gives one class two names, with
  `graphics::backend::X` reading as a plugin namespace beside `vn::backend_vk` / `vn::backend_vsg`.
- **What the batch actually added** is the mechanical half that was missing: `check_include_hygiene.py` now requires
  each page that states the seam (`.ai/design/graphics-architecture.md` 2.9 and `docs/guides/graphics-backends.md` 5)
  to name EVERY mechanism `SEAM_HEADERS` holds (`SEAM_DOCS`), so the decided list and the prose cannot drift apart.
  Coverage only - staleness cannot be decided from prose, because both pages name mechanisms in other sections too.
- **Mutation evidence**: un-backticking `DiagnosticDraft` in the guide reddens the gate ("the seam list holds
  `DiagnosticDraft`, and this page no longer names it"); restoring it is green. Steady state: 0 findings / 1350 files.
- **Trap for the next editor**: the ADR index in `.ai/README.md` is itself checked (`check_ai_docs` R2) - a backticked
  `*.md` token there must be a note name, so an ADR bullet says "the backend guide 5", not the guide's file name.
- **Gates**: nine green (195 notes / 56 design / 138 units / 974 entries). No C++ changed, so the build and the suites
  were not re-run (B13's green build still describes the tree).

## 2026-11-18 B12: the public vocabulary, renamed whole (explicit go)

- **What changed** (five spellings, one batch, ~1,200 references): `RenderCommand` -> `DrawItem` (and
  `collectRenderCommands` -> `collectDrawItems`; its header and `.cpp` renamed with it), `DrawDescription` ->
  `DrawPacket`, `MaterialBase` / `MaterialBasePtr` -> `MaterialValues` / `MaterialValuesPtr` (files renamed),  `EngineNotReady` -> `EngineNotReadyReason` (file renamed), `createSession` / `releaseSession` ->
  `createFrameDriver` / `releaseFrameDriver`. Rationale and rejected options: ADR-2026-11-18-public-vocabulary-unification;
  migration notes BC-17..BC-21 in `graphics-rendering.md` 2.10.
- **No aliases kept, on purpose**: B4's deprecated shims migrated a *shape* whose in-tree callers still existed; a migrated
  *word* has no callers left after the sweep, and an alias would restore the double spelling the batch removes.
- **Trap 1**: the `src/` glob is not CONFIGURE_DEPENDS, so renaming a `.cpp` leaves a stale ninja rule ("missing and no known
  rule to make it"). `cmake -B build` once, then build with the tool. (Same trap as adding a file.)
- **Trap 2**: `check_public_docs.py` keys its baseline by declaration name - a rename shows the new names as NEW and the old
  as stale; `python3 scripts/check_public_docs.py --update` moves them (974 entries before and after).
- **Trap 3**: `check_ai_docs --strict` flags a record that names a unit which no longer exists, so the ADR's rename table
  needs `<!-- drift-ok -->` on those rows - a record has to name the old file.
- **One flake**: `SceneTest.MeasureWhatOneCollectionCostsWithAMovingCamera` failed in a direct full-suite run, then passed
  alone (111 ms) and under ctest - the recorded load-sensitive measurement case.
- **Evidence**: `test_graphics` 618, `test_vsg` 572, `test_vk` 174, `BackendParityTest` 13, `content_seam` + `vk_exposure`
  green; demo on vk and on vsg 0 `[error]` / 0 `[warning]`; nine gates green (196 notes / 56 design / 138 units / 974
  public docs).

## 2026-11-18 review 5: the first example is code, references are gated

- **The finding**: the module guide's first example (`docs/guides/graphics.md` §3.1) **did not compile** -
  three public-API changes had passed it by (`make_intrusive` named unqualified, a `RenderArea` built
  directly although the constructor is private and `RenderEngine::createArea` is the only door, and
  `engine->frame(dt)` where `frame()` takes no time). Nothing compiled a snippet and no gate read it.
- **The fix that lasts**: the block is now a translation unit - `tests/test_graphics/GuideExample.cpp` -
  whose device-free half (`guideScene` / `guideCamera`) `GuideExampleTest` **executes** (asserts one collected
  draw item) and whose device half compiles. `check_doc_symbols.py`'s rule 3 requires every statement of a
  `// example: <path>` block to exist in that file (statements compared, comments ignored, so the page can
  keep Chinese prose and the file English).
- **New gate**: `scripts/check_cross_refs.py` resolves every `name.md §N.M` in `.ai/**` and `docs/guides/**`
  against the target page's numbered sections (headings plus `N.M **point**`). It found four dead references -
  in `async-design.md`, `base-crash.md`, `graphics-threading.md` and `graphics-architecture.md`, at sections
  4.4, 2.10, 3.1.6 and 8.2 respectively - all repaired. The numbers are written apart from the file names on
  purpose: the entry records the repair, and a reference shaped like the live ones would be read as one. A page
  that *must* name a dead reference writes the bare `<!-- drift-ok -->` marker on any line the reference spans.
- **New rule R6** in `check_design_docs.py`: numbered items ascend, in both forms (`### N.M` and
  `N.M **point**`). Found one instance (2.10 before 2.9 in `graphics-architecture.md`); fixed by moving the
  block, **ids unchanged** - renumbering would break every citation.
- **Design truth added**: `graphics-scene.md` 2.12 (and guide §5.2) - the three derivation verbs are chosen
  by INPUTS: `collect*` (a node), `resolve*` (a value + a context), `effective*` (a node, the one-step
  composition). `effectiveRenderState` == `applyStateDefaults(collectRenderState(node))` (the one-argument
  overload was renamed on 2026-11-18, see the entry after this one).
- **Registered, not done** (arguments in `../research/graphics-2026-11-18-review-5.md` §2): **T40** a
  `FrameContext` for the per-frame hook (the frame verb has no time; `FpsOverlay` is the only consumer and it
  self-clocks - `G8` says wait); **T41** `DiagnosticsRoute` should be named as the handle it is.
- **Measured, refuted**: "the engine is still a god object" - 26 public members, three delegated mechanisms.
- **Evidence**: `test_graphics` **619** (+`GuideExampleTest`), `test_vk` 174, `test_vsg` 572,
  `BackendParityTest` 13, `content_seam` + `vk_exposure` green; **ten** gates green (197 notes / 56 design /
  1351 include files / 974 public docs / 138 units). Both new rules mutation-tested (red on a reintroduced
  defect, green after restore). No host or backend code changed, so no demo run.

## 2026-11-18 review-5 follow-up: the other three complete examples are compiled

- **What**: `tests/test_graphics/GuideExamplePasses.cpp` now compiles the guide's §3.3 (two-pass
  offscreen composite), §3.4 (hand-built deferred pipeline) and §3.5 (the builder plus a HUD overlay).
  All three carry `// example:` and are therefore statement-checked by `check_doc_symbols.py`; the guide
  says so in each section. Compile-only, no executed half: each needs a device and a chain.
- **Seven defects found**, every one of the R5-01 family - a snippet drifts because nothing compiles it:
  three unqualified `make_intrusive` calls (§3.3 twice, §3.5 once); `chain->addOverlay` on a variable
  the block never declared (it is `pipeline`); `engine.setDefaultContentProgram` - wrong object AND
  wrong syntax, the setting lives on the device's frame half
  (`engine->device()->executor().setDefaultContentProgram`); `PassChain::build(&engine, ...)` where the
  parameter is already a `rptr`; `addOffscreenToScreen`'s `[[nodiscard]]` ignored (now captured and
  checked, which also teaches that the answer says whether the PiP was built); and `intrusive_ptr<
  Camera>` / `<Scene>` spelled as if they were `vn::graphics` names - they are `vn`'s, and that only
  resolves inside the SDK's own namespace, never in a host translation unit.
- **Style unified**: §3.3/§3.4 dropped their `vn::graphics::` prefixes and open with
  `using namespace vn::graphics;`, the way §3.1 already did - one style in the chapter, and it is what
  the compiled copy uses.
- **Trap**: a python block-rewriter keyed on the first `// example:` fence hit §3.1 first and put the
  new note in the wrong section. Fix by keying on the block's TARGET path, not on its ordinal.
- **Evidence**: `test_graphics` 619 (no new case - these are compile-only), `test_graphics`/`test_vk`/
  `test_vsg` + `content_seam`/`vk_exposure` green; ten gates green (197 notes / 56 design / 1352
  include files / 974 public docs / 138 units). Mutation check: changing `gbuffer_pass.order = -3` to
  `-4` in the guide reddens `check_doc_symbols`, restoring greens it. No host or backend code changed.

## 2026-11-18 a public name says what you are handed (T41 + two neighbours)

- **What**: three spellings changed because each named a neighbouring thing rather than the thing in the
  caller's hand. `DiagnosticsRoute` -> **`DiagnosticsHandle`** (`Diagnostics` stays the route; a DEVICE is
  handed the route via `setDiagnosticsRoute`, the ENGINE hands out the lease-backed handle); the duplicate
  `MaterialPtr` alias deleted from `Geometry.hpp` (`Material.hpp` is its home); the one-argument
  `resolveRenderState(state)` -> **`applyStateDefaults(state)`** (it takes no context, so under the
  derivation rule of `graphics-scene.md` 2.12 it was never a `resolve*`). Notes `BC-22`/`BC-23`/`BC-24` in
  `graphics-architecture.md` 2.14; argument and rejected roads in
  `../decisions/ADR-2026-11-18-names-state-what-is-handed-over.md`. **T41 is closed** and deleted from the
  backlog. No deprecated aliases.
- **Trap 1 - a sweep must not rewrite history.** A blanket `\bDiagnosticsRoute\b` rewrite also hit
  `.ai/memory/graphics.md`, `../research/graphics-2026-11-18-review-5.md` and `.ai/README.md`, where those lines record what
  the code *was*. Restore them (`git checkout HEAD -- <the record>`), let the design pages carry the new
  name, and append a dated correction to the record instead. The backlog's T41 row became nonsense after
  the sweep ("`DiagnosticsHandle` does not say it is a handle") - closed rows are deleted, so it went.
- **Trap 2 - the renamed `.cpp` needs one `cmake -B build`** (glob without CONFIGURE_DEPENDS), then build
  with the tool. Same trap as every file add/rename.
- **Trap 3 - grep by the function NAME, not by an assumed argument name.** Three test call sites of the
  one-argument overload survived my first sweep because I searched for `resolveRenderState(state)`; the
  compiler found `resolveRenderState(RenderState())`, `(partial)` and `(content)`.
- **No baseline move needed**: `check_public_docs.py` reported 0 new / 0 stale after the rename (unlike the
  B12 vocabulary batch, which required `--update` because whole units moved).
- **Evidence**: `test_graphics` 619, `test_vk` 174, `test_vsg` 572, `BackendParityTest` 13; `content_seam`
  + `vk_exposure` green; ten gates green (198 notes / 79 ADRs / 56 design / 974 public docs / 138 units).
  SDK + both plugins rebuilt (a class rename in a header reaches the plugins).

## 2026-11-18 T40: the frame carries its context (explicit go, ahead of its trigger)

- **What**: new `FrameContext.hpp` (frame id, `elapsed_seconds`, area size in logical pixels, pixel ratio,
  `renderWidth`/`renderHeight`/`hasArea`); `RenderEngine::frameContext()` composes it; `FrameUpdate::update(const
  FrameContext&)` takes it; `PassChain::update(context)` / `SceneView::update(context)` forward ONE value per call;
  appfw's `SurfaceWindow` passes `engine->frameContext()`. `FpsOverlay` **stops reading `steady_clock`** - the system
  is back to one clock. Design: `graphics-frame-pipeline.md` 2.13; note BC-25; ADR-2026-11-18-the-frame-carries-its-
  context; T40 closed and deleted from the backlog.
- **Shape decided** (and why): the value is a PURE READ (facts live, time stored), so two reads of one frame agree; the
  clock is read once at the head of `frame()` **after** the readiness checks (a NotReady frame is not an interval), so
  `elapsed_seconds` is one frame behind. `update(double dt)` rejected (names one field, invites re-derivation); a
  host-supplied clock rejected for now (`G8`; the replay/determinism argument therefore stays OPEN and the docs say
  so); a `FrameClock` lease rejected (a third narrow boundary so hosts could keep a zero-arg call).
- **Wins beyond the contract**: the FPS readout's test lost its `sleep_for(80ms)` - it now states the interval and
  asserts the published figure, so a timing-dependent case became deterministic. `AxisGizmo` ignores the argument and
  says so (it mirrors the source camera, not the frame).
- **Trap**: `RenderContext` is in `vn`, not `vn::graphics` - but `FrameContext` is the SDK's, so a host TU reaches it
  through `<vine/graphics/FrameContext.hpp>`. Also: `SceneView.cpp`'s out-of-line definition must change with the
  header, or clang reports "out-of-line definition does not match any declaration" (the body edit alone is not enough).
- **Flake seen**: `SceneTest.MeasureWhatOneCollectionCostsWithAMovingCamera` failed inside the parallel ctest run and
  passed alone (2850 µs against its 7000 µs budget) - the recorded load-sensitive measurement case, not a regression.
- **Evidence**: SDK + both plugins + appfw + `Vine` rebuilt; `test_graphics` **621** (+2: `PassChainTest.
  OneUpdateHandsEveryOverlayTheSameFrameContext`, `RenderAreaTest.TheFrameContextCarriesTheAreasSizeAndRatio`),
  `test_vk` 174, `test_vsg` 572, `test_gui` 332; `content_seam` + `vk_exposure` green; ten gates green (199 notes /
  80 ADRs / 1353 include-checked files / 974 public docs / 138 units); demo `Vine --open demo` on vk: 0
  `[error]` / 0 `[warning]`, session up 47 ms, `Pending -> Presenting` 225 ms.

## 2026-11-18 the hook's verb: `FrameUpdate::update()` -> `onFrame()`

- **What**: one method rename, no type renamed. `FrameUpdate::onFrame(const FrameContext&)`; `AxisGizmo`, `FpsOverlay`
  and the two test doubles follow; `PassChain::update` / `SceneView::update` keep their names. Rule now stated in
  `graphics-architecture.md` 2.14: a **driver** is `update` (its job is to walk and call), a **reaction** is
  `on<Event>` (`onSurfaceResized`, `onResize`, `onKeyDown`, `onScroll` - the repo already spoke this way). BC-25 covers
  both halves of the T40 migration. ADR-2026-11-18-the-frame-carries-its-context carries a dated correction rather
  than a rewrite.
- **Why it was worth a public-API batch**: "update" was doing three jobs at once (the interface, its method, and the
  two drivers) and `FrameUpdate::update` read as a stutter; the call site now says what happens
  (`overlay.update->onFrame(context)`).
- **Rejected**: `FrameUpdateCallback` - in this SDK "callback" means the `std::function` a host passes in (prose only:
  `DiagnosticSink`, `OverlayLayout`, `Step`, `StepWithRatio` are named by ROLE, never `XxxCallback`), while the hook is a
  facet of a content object discovered by cast. `FrameStep` would be right only if the work became a function object.
- **Doc drift fixed on the way**: backlog T6 said "`FrameContext` has no consumer" - it has two now; what has none is a
  walk of the SCENE graph. T6 restated accordingly.
- **Evidence**: `test_graphics` 621, `test_vk` 174, `test_vsg` 572, `test_gui` 332; `content_seam` + `vk_exposure`
  green; ten gates green. No behaviour changed and no case renamed.

## 2026-11-18 the residency ledger speaks the host's words (`BC-26`)

- **What**: `ResidencyKind` is now the host's content model - `Geometry` / `Textures` / `Materials` / `Programs` -
  replacing `Streams` / `Images` / `MaterialBlocks` / `Halves`; `Sets` is deleted (no producer: one reference in the
  tree, its own name table). No aliases. Both backends now note ALL four kinds: vk reports `Materials` at `live = 0`
  (material values go into each frame's own scratch), vsg reports `Programs` from
  `ContentAssembly::halves()` (`halves()` / `builds()` / `refused()`), and vsg notes a zero `Materials` row when it
  has no arena. `nameOf()` answers the new words.
- **Why**: the ledger is the one part of the old T30 question that IS public, and it was promising a taxonomy no
  backend implemented whole - `Halves` was vk-only, `MaterialBlocks` vsg-only, `Sets` nobody, so `rows()` was 3 rows
  with a backend-dependent composition and a host could not write one loop over it. The criterion that decided it is
  `graphics-architecture.md` 2.15 (public = the host must decide on it). T30 itself is now only the placement of
  `PinnedResources` / `ResidencyClaims`, each still with one backend consumer.
- **Rejected**: keeping `Streams` / `Images` (a host translates its own content types into backend plumbing);
  keeping `Sets` "for symmetry" (`G8`: zero producers, zero readers); filling vsg's `Programs` from
  `ContentStore::programEntries()` (those are table ROWS, a superset of compiled halves).
- **Evidence**: `test_graphics` 621, `test_vk` 174, `test_vsg` 572, `test_gui` 332; `content_seam` + `vk_exposure`
  green; eleven gates green (incl. `check_translations`). New assertions: `VkResidencyTest` fresh-device expects
  `rows().size() == kResidencyKindCount` and a zero `Materials` row; `VsgBackendTest`'s frame-report case expects the
  same count.

## 2026-11-18 dead research-page citations in source comments (trap)

- **Fact**: `.ai/research/` holds only the two current pages; a conversion deletes its source page, so a code comment
  citing `../research/*.md` is usually dead - 16 of them were, in 6 headers/sources and 8 test files, and none showed
  up in a gate because `check_cross_refs.py` scans `.ai/**` and `docs/guides/**` only.
- **Trap**: the gate's section rule cannot see that class either - a page that does not exist reads as PROSE
  (`candidates is None -> continue`), so "the citation resolves" and "the page was deleted" look the same.
- **Why the gate was NOT extended**: an existence rule would also flag the ADR pointers the archive policy deletes on
  purpose (a superseded ADR is removed, git keeps it), so it needs to tell a current claim from a dated record first.
  Registered as backlog T44 together with the 35 section-number drifts the same scan found in `src/` + `tests/`.
- **Where the claims went**: `vk-backend.md` 2.1 (the two halves / the escape door) / 2.4 (the cost model) / 2.7
  (barriers) / 2.10 (the test is half the contract) / 2.17 (residency's three states), plus
  `ADR-2026-11-16-no-backend-half.md` for the seam relocation. **Also corrected**: `BackendFactory.hpp` claimed
  "`vsg` remains the production backend ... nothing selects `vk` implicitly", while `AppShellUi.cpp`'s
  `chooseRenderBackend()` names `vk` and honours `VN_RENDER_BACKEND` - the header now states that split.

## 2026-11-18 residency bytes: three kinds measured, `Programs` cannot be

- **What landed**: vk's `Materials` row now reports `bytes = 0` (a real 0: material values live in each frame's own
  scratch, so nothing survives a frame); vsg's `Geometry` row reports `StreamUploads::residentBytes()`, a new
  on-demand sum over the entries (each entry keeps the size of the array its bind reads, set at build). Summed per
  call rather than kept as a counter, because the table retires inside `PinnedResources` and a second running total
  would be one more number to keep in step.
- **Pinned by tests**: `VsgBackendTest`'s frame-report case asserts the Geometry row's bytes > 0, and
  `ReleasingAStreamBufferDropsTheUploadButNotTheGeometry` asserts they FALL on a retire and return to the same value
  after the re-upload (a churn counter would not); `VkResidencyTest`'s fresh case asserts `Materials` has an engaged
  0.
- **The finding that ends T45 as a tally**: `Programs` cannot report bytes on EITHER backend - Vulkan has no query for
  the memory a compiled pipeline occupies and vsg exposes none. So `unknown` is 1 on both and `totals().bytes` stays
  disengaged permanently; a partial sum is exactly what `ResidencyTotals`' own rule rejects. T45 now records a
  DECISION (delete `bytes` + `unknown`, or keep them and accept the figure is unavailable) rather than work.

## 2026-11-18 `BC-27`: the ledger's byte total is deleted

- **What**: `ResidencyTotals` (`bytes` + `unknown`) is gone; `ResidencyLedger::live()` - the sum of every row's
  `live` - is the only figure the ledger adds. `totals()` went with it. No aliases.
- **Why**: `bytes` could never be engaged. No GPU API reports the memory a compiled pipeline occupies, so the sum
  would always have left `Programs` out while looking complete - exactly what the struct's own rule rejected
  ("known added to unknown is a number nobody can act on"). `unknown` existed only to explain that gap, so it left
  with it. Same rule that deleted `ResidencyKind::Sets`: a promise no backend can keep does not stay on the public
  surface.
- **What a host does instead**: reads the rows it needs (each row's `bytes` is an `std::optional`, documented
  "absent is not zero"), and for a device-wide VRAM figure waits for the capability + report part in backlog T46 -
  vk already measures it internally (`MemoryStats`), it just has no public door.
- **Tests rewritten, not deleted in spirit**: the two cases about a silent total are replaced by
  `ARowThatDoesNotCountBytesSaysSoRatherThanReportingZero` (the "absent is not zero" rule at row level, and why only
  the COUNT is summed) and `ANoteReplacesItsKindInsteadOfAccumulating` (a row is replaced, and its bytes must go
  down). 5 cases in the suite.

## 2026-11-23 — a measurement states the shape, the time is the record (N2 / K1)

- **What changed**: `SnapshotTest.MeasureWhatOneEditCostsToPublishAndSelect` no longer asserts `publish ≤ 250 µs`.
  It asserts what N2 actually means - an edit is a NEW publication that shares every 32-row chunk but the one it
  touched (`shared == chunks - 1`) - and still prints `publish` / `select` / `shared`. `N2` and `K1` in
  `graphics-frame-pipeline.md` are restated in the same terms.
- **Why**: an absolute microsecond figure is a property of the machine. On this box (Windows, MSVC 19.52,
  RelWithDebInfo) the case reads **publish 321-346 µs, select 560-600 µs, shared 62/63** over ten runs - stable,
  not noise - while `SelectTest`'s 2026-11-13 reading of a comparable workload was 337-340 µs for select. A gate
  calibrated on a faster box therefore fails here while the code does exactly what it should, and a red test that
  cannot tell "this machine is slower" from "the copy-on-write broke" teaches nothing. `SelectTest` already states
  the rule ("the times are the record, not a CI gate"); this case now follows it.
- **What still catches the defect K1 names**: the sharing count. A whole-table copy makes `shared` 0 while
  `makeSceneSnapshot` otherwise looks perfectly correct, and the assertion fails on any machine.
- **If the time is ever revisited, measure the split first**: on an epoch change `ensureRows` walks the row table
  three times (`rowsStillMatchTheGraph`, `refreshBoxes`, `refreshValues`) before `makeSceneSnapshot` copies the one
  dirty chunk. The chunk copy is NOT the cost (`shared == 62/63`); the three walks are the candidates, and the
  250 µs figure predates the four-named-steps refactor (`17ab42eb`) that made them explicit.

## 2026-11-23 — vk on Windows: the platform branch runs, and the pixel instrument landed the same day

- **Measured**: `build\bin\RelWithDebInfo\test_vk.exe --gtest_brief=1` on this Windows box (MSVC 19.52, hardware
  Vulkan - `vulkaninfo --summary` lists an RTX 3050 and an Intel UHD 770; the run reports `max_samples = 8`,
  validation on): **174 tests from 42 suites, 174 passed, 0 skipped, ~11 s**. The plugin module builds here too
  (`build/bin/RelWithDebInfo/plugins/vine/gfx_backend_vk.dll`).
- **What that proves**: `WindowSystem.cpp`'s `#if defined(_WIN32)` half RUNS, not merely compiles -
  `VkProbeTest.AProbeDeviceBringsUpItsOwnWindowAndPresents` creates a window with `CreateWindowExW`, creates the
  surface through `vkCreateWin32SurfaceKHR`, presents into it, and destroys window and surface with the session.
- **The pixel half landed the same day** (this closed the gate's last platform item): `WindowPresentTest` no longer
  has its own XCB window; both cases take `tests/test_vsg/TestHostWindow.hpp` - T12's fixture, one instrument for
  XGetImage (X11) and `PrintWindow` + `PW_RENDERFULLCONTENT` after `DwmFlush` (Win32) - and assert the presented
  picture on both platforms. The suite read **172 passed + 2 skipped** before the port (the two window cases had no
  instrument on Windows) and **174/174 with no skips** after it.
- **The mutation is the evidence**: with the window pass' clear changed to black, the corner assertion fails with
  `rgb = 0, 0, 0`; with it magenta it passes. So the case reads the composited picture, not the window's own
  background - a pixel case that passes for both colours would have been an instrument check in disguise.
- **Trap (write assertions against a CHANNEL, not an order)**: a Win32 read hands back the surface's own order
  (blue-green-red for a GDI window, the swapchain's for a Vulkan one) and X11 hands back the server's. Pure colours
  whose red and blue bytes are EQUAL survive both: green and magenta for the picture, white for the instrument
  paint. That is also why the frame's clear moved from red to magenta.
- **Consequence for T35's gate**: the platform item is closed; open are a measured Wayland fallback (T13) and a
  performance reading the gate accepts. (**Corrected 2026-11-28**: T13's premise was wrong - there is no Wayland branch
  in `gfx_backend_vk` at all, so nothing about Wayland is "implemented, unmeasured"; a Wayland-only host answers
  `UnsupportedSurface` and runs off-screen. See the platform facts in §4 and `vk-backend.md` 1.3 / 9.2.)
- **Three homes held one stale fact**: the user guide, `vk-backend.md` 1.3 / 9.2 / 9.3 and this plugin's
  `CMakeLists.txt` all still said "Win32 待实现 / only Linux/X11 ships". A platform claim is a MEASURED fact, so it
  moves only with a run to quote - this one came with the numbers above. Deleting `vsg` is a separate criterion
  (backlog T60), not part of the switch gate.

## 2026-11-24 — the layout record is per IMAGE, and that is what made two fixes stick

- **What changed**: `TargetObjects` dropped `color_sampled` / `depth_sampled` for one stored `ImageLayout` per image
  (`color_layouts`, `sample_layouts`, `depth_layout`, `depth_picture_layout`); `beginPass` now TRANSCRIBES those records
  into `PassAttachments` instead of deriving four layouts from three flags, and every mover writes the record of the image
  it moved (`beginPass`, `resolveShadow`, the full-screen source transition, both readbacks). `PassAttachments::color_from` /
  `picture_from` are spans, one entry per image. `TargetObjects::fresh` stays - it is the one SET-level, atomic hint a
  reader outside the frame gate takes.
- **Why per image and not per role**: the two bugs of 2026-11-23/24 both came from one flag standing for two images (an
  MSAA depth attachment + its resolve picture) or for one image in two roles (a single-sampled depth that IS the picture).
  With a record per image neither shape has an expression left.
- **The borrow edge now OWNS its record**: `TargetObjects::depth_lender` is a `shared_ptr<TargetObjects>`, so the borrower
  states the lender's real layout and writes it back, and the lender's images cannot be destroyed while a borrower still
  attaches them (a `borrowed_depth_image` handle could dangle before).
- **Measured**: `test_vk` **188 cases / 44 suites**, `test_graphics` **642 / 82**, ten gates green.
  `VkDeferredTest.TheDeferredFrameIsDrawnAgainAfterItsGbufferWasSampled` is the colour-half witness (one sample and the
  device's maximum): forcing `color_from` to `ColorAttachment` turns it red with
  `VUID-vkCmdBeginRendering-pRenderingInfo-09592` + `vkCmdDraw-None-09600`, the mirror of the depth half's 09588.
- **Lesson (the one worth keeping)**: a *derived* record pair invites the same bug twice - first in the depth direction,
  then in the colour one. Storing the fact next to the image it describes costs one enum per image and removes the class.

## 2026-11-24 — review of the same change: what the records had wrong, and one correction

- **Correction to the entry above**: `depth_lender` does NOT keep the lender's images alive while a borrower attaches them -
  the device's park still destroys them once the completion watermark passes. What refuses such a frame is
  `TargetTable::ensure`, which needs the lender's map entry and answers `vk.target.borrow_source_missing` when it is gone.
  The shared pointer buys the RECORD's lifetime (and the layout, which cannot be read any other way without the table lock).
- **One image playing two roles had one record but two write paths**: `beginPass` still special-cased `depth_borrowed`
  while the image/view/layout accessors delegated. The indirection now lives in all four accessors
  (`setDepthAttachmentLayout` added), so `beginPass` has no borrowing branch at all.
- **A colour-only target was given a depth record**: `depth_layout = DepthAttachment` ran unconditionally, describing an
  image the set does not have. The depth roles are now stated only `if (hasDepth())`, and no depth record is written then.
- **Readbacks stopped being movers**: each reads ONE image from its own record and puts it back there (transfer layout
  lives inside the command buffer), so a device verb changes no record - and a readback of one attachment no longer drags
  the whole set out of `SHADER_READ_ONLY`.
- **The pass contract is four ROLES**: `PassAttachments` = `color` / `picture` (`PassRole`: images + views + records, three
  parallel spans because the bind path needs one contiguous view span) + `depth` / `depth_picture` (`PassImage` values) +
  the aspect. 13 fields -> 5, and the silent `Undefined` fallback for a short layout span is gone with them.
- **Renamed**: `sample_layouts` -> `multisample_color_layouts` (`sample` in this domain reads as "sampled", and the sibling
  vectors say `multisample_*`).
- **Measured again**: `test_vk` 188 / 44, `test_graphics` 642 / 82; forcing the colour role's and the depth role's records
  to a constant layout turns all three `*DrawnAgain*` cases red (09588 for depth, 09592 + 09600 for colour), so the two
  witnesses still pin the plumbing, not the old field names.

## 2026-11-24 — the second design pass: what the records, the cache key and the failure path had wrong

- **A cache key must name the sampler**: `FrameScratch`'s descriptor-set key was (screen, five views, shadow view) while a
  `VkDescriptorImageInfo` binds a view AND a sampler, and a material authors its own (`setTexture(slot, texture, sampler)`).
  Two materials reading ONE texture through two samplers therefore shared one set and the second silently got the first's
  sampler. The key now carries the five samplers and the shadow sampler (`TwoMaterialsReadingOneTextureThroughTwoSamplers…`,
  whose witness is `set_builds` going up by exactly one, not a pixel - a filter difference on a 1x1 texel is invisible).
- **A resolved role is stored `DontCare`**: `PassLoad` now carries the seam's `LoadOp` / `StoreOp` instead of two booleans,
  `beginRendering` downgrades a role whose resolve consumes it (sample buffers, a resolving depth), and `loadOpOf` /
  `storeOpOf` became live - before this they had zero production call sites while the design page justified `BarrierPlan`'s
  seam include with them (G8 by accident, G6 by claim).
- **A mover is one call**: `BarrierPlan::transitionImage` (record + barrier together) and
  `TargetObjects::transitionDepthPicture` (the indirect depth record) replaced every hand-assembled
  `barrierBetween(stateOf(record), …)` + `record = to` pair - the shape that produced 09588/09592 twice.
- **A borrowed depth is a claim on the LENDER**: the borrower's pass attaches the lender's image and rewrites the lender's
  ONE record, so claiming only the borrower let two drivers submit against one depth image. The frame now claims
  `depthSource()` too (`TargetClaimFrameTest.ABorrowedDepthIsTheLendersToHold`, witnessed by `claimNumbers().refused`).
- **A frame that never reached the queue moved nothing**: `resetLayouts()` for this frame's own sets, an exact `MovedLayout`
  rewind for a sampled source / shadow map, and `WindowTarget::abandonFrame()` for an acquired-but-unpresented image (its
  `image_available` semaphore may not be handed to a second acquire). See `P17`; the texture half stayed open as `T66`.
- **The recording path allocates nothing in a pass**: the colour attachment-info array and the clear-value array are stack
  values of `kMaxColorAttachments` (Vulkan's maximum), and a shape asking for more is refused as `vk.target.too_many_colors`.
- **`ScreenSource::images` deleted**: no reader - the source's transitions belong to the pass-order loop, against the
  source's own records.
- **Measured**: `test_vk` **191 cases / 44 suites**, `test_graphics` **642 / 82**. Mutations: reverting the sampler key and
  the lender claim turns exactly the two new cases red and nothing else.

## 2026-11-24 — the third design pass: what the clock measured, and the three costs nobody counted

- **A boundary that does not wait measures arrival**: every per-pass clock boundary was written at `TOP_OF_PIPE`, so
  `FrameTiming::passes` reported when the command processor reached each boundary, not what each pass spent. Boundaries
  now wait (`ALL_COMMANDS`, one per pass, written after it), the frame's start keeps `TOP_OF_PIPE`, and the query pool
  shrank from `2 + passes + 1` to `2 + passes`. Submission moved to `vkQueueSubmit2` in the same pass, so no 1.0 stage
  mask survives next to a 1.3 command buffer.
  **The trap**: a software rasteriser cannot see this difference (it executes commands in order, so the old stage looked
  right and the mutation stayed green here) - which is why the stage is a named constant (`kPassClockBoundaryStage`,
  `kFrameClockStartStage`) pinned by `BarrierPlanTest.APassClockBoundaryWaitsForEveryCommand`, with
  `VkPassTimingTest.AHeavyPassReportsMoreTimeThanACheapOne` stating the property for hardware.
- **One pass = one value**: `FrameHead::Pass` now carries `entry` / `draw` / `target` (and, since review 9,
  `sources` / `shadow_map` / `shadow` - what the pass READS), and
  the local `Runnable` list plus the `pass_position` / `pass_index` arithmetic are gone. The frame's own working set
  (`moved_layouts`, `lent_depths`, `stamp_values`) moved onto the driver (`FrameRun`, cleared per frame), and so did the
  command buffer (`FrameDriver::commands`, created with the pool, reset by `vkBeginCommandBuffer`) - so the frame path
  has no per-frame allocate/free pair and `vk.frame.command_buffer_missing` no longer exists.
- **One pass entry = one dependency**: `BarrierPlan::recordBarriers` (and `BarrierBatch` for sampled-source moves) state
  a pass' transitions as one `VkDependencyInfo`; a seven-attachment multisampled set is now one command with seven
  barriers instead of seven commands.
- **A state command is issued when the state changes**: `ContentDraw` keeps a `RecordedState` shadow (viewport, scissor,
  line width, depth bias, cull, polygon, depth test/write/compare, blend), reset by `beginFrame()` ALONE - since review 9
  it survives a pipeline bind, because every pipeline declares the same eleven dynamic states
  (`VkContentDrawTest.TwoAlternatingPipelinesRestateNoState`). `T54` made state a command; this makes a REPEATED state
  free - the viewport and the scissor are pass facts and used to be re-stated per draw.
- **The frame names itself**: one `VK_EXT_debug_utils` region per frame and one per pass, from `RenderPass::name`, so a
  capture tree and the per-pass timing agree. `transferWriteState()` moved next to its read twin in `BarrierPlan` (the
  write half was a private helper in `ContentImages.cpp`: one table in name, two in fact).
- **The witnesses are one accessor**: `Device::recordingNumbers()` answers `barrier_dependencies` / `barriers` /
  `state_commands` / `debug_labels`, and `debugMarkers()` says whether this session can label at all.
- **Measured**: `test_vk` **196 cases / 44 suites**, `test_graphics` **642 / 82**. Mutations: one dependency per barrier
  turns `APassEntryIsOneDependencyWhateverItWrites` red; always re-stating the viewport turns
  `ARepeatedStateIsNotARepeatedCommand` red (13 vs 12 state commands); reverting the clock stage turns the value pin red.

## 2026-11-24 — the fourth pass: residency waits for the fence, and the frame has one walker

- **A texture is resident when its fill is PROVEN** (`T66`, closed): `ContentImages` keeps a recorded copy PENDING in the
  batch that recorded it and promotes it in `batchCompleted`, which is called exactly where the fence was waited;
  `batchAbandoned` parks it instead, so the last proven revision stays. The second half nobody had written down:
  another driver's frame head used to find the entry before its copy was even submitted. `Progress::pending` /
  `pending_bytes` say what is recorded and not proven, and they are deliberately NOT part of `live`.
  A batch is a DRIVER (a frame and its warm-up share one command buffer and one fence), so `endFrame(batch, completed)`
  replaced both `releaseFrame` and `releaseUploadStaging` - and a warm-up's replaced revisions are now parked instead of
  sitting in a batch nobody closed.
- **The 1x1 stand-in is a SHARED CONSTANT, not an asset**: a frame that finds it mid-fill binds it rather than refusing
  every draw that needs it (the first attempt - per-batch visibility - turned the two-driver race case black). Its
  failure is not shared: a batch that never ran drops it, so a black stand-in cannot outlive the frame that failed.
- **ONE WALKER for both frame verbs**: `FrameDriver::claimPasses` (Record / Prepare) is the one place "which passes can
  this device run, and which claims does each take"; the warm-up's copy had already lost the depth LENDER, a full-screen
  source and a declared input. `resolveFrameHead` is the one resolution, which deleted `ContentCaches::preparePass`
  (the warm-up now records the same uploads a frame would, and the frame finds them resident).
- **A pass' attachment set is a value** (`PassTarget`): extent, compatibility, `holdsPicture()`, `begin` / `end` /
  `rewind` over an off-screen set or the window's acquired image - the four `if (window) A else B` pairs in the frame
  body are gone. The load rule moved to `DynamicRendering::decidePassLoad(...)`: it was the same expression written
  twice, with only "does the attachment already hold a picture" differing. The pass' rectangle moved to
  `ContentDraw::DrawScope` (computed once per pass, not once per draw).
- **The frame is one value** (`FrameRecording`) and the command buffer is the driver's: the frame body's dozen locals
  became one value with capacity kept, and `record` / `recordFullscreen` lost four arguments each (nine to five, ten to
  six) and answer nothing now (nobody read the count).
- **Smaller**: `surfaces_mutex` deleted (the body gate is the protection - `prepareFrame` proved it by reading the list
  without it), `lent_depths` is a small vector (an `unordered_set` allocated a node per entry in the path that promises
  "a steady frame allocates nothing"), `planDraw` split back into `planCommand` / `planScreen`, and the test door
  `Device::refuseNextSubmit()` makes the failed-submission classes reachable.
- **Measured**: `test_vk` **197 cases / 44 suites**, `test_graphics` **642 / 82**. The new case
  `VkPrepareUploadTest.APrepareWhoseSubmitFailsPublishesNothingAndTheNextFrameUploadsAgain` goes red when `viewFor`
  publishes at record time (verified by mutation), and it also pins P17's rewind: a refused frame leaves the target's
  record `Undefined`, so the readback answers `NotReady`.
- **Trap**: `endFrame`'s batch id must be the DRIVER's (`uploadBatch()`), not a hard-coded 0. The warm-up and the frame
  record the same batch, and a mismatched id means `hasPendingUploads(0)` answers false, so the batch is never submitted
  (measured: a prepared texture samples black).

## 2026-11-24 — per-attachment load/store

- **The seam states one pair per attachment** (`AttachmentLoadStore` in `DrawState.hpp`): `ClearPolicy::color_ops` (one
  per colour attachment) + `depth_op`, authored through `PassDesc`'s same two fields. Empty/unset keeps the group
  spelling (`clear_color` / `clear_depth`), so every existing pass is unchanged; a stated entry overrides its own
  attachment.
- **A pass that states only ops announces a policy**: `RenderPass::clearPolicy()` returns a `ClearPolicy` when either
  group flag clears OR an op is stated - "load both, discard one" must reach the backend.
- **vk's `PassLoad` is now per attachment**: `span<const PassAttachment> color` + one `PassAttachment depth`;
  `decidePassLoad` applies the group default, the per-attachment override, and `Load` on a set with no picture ->
  `Clear` (the old safety net). The resolve downgrade stays in `beginRendering`. A BORROWED depth forces BOTH halves
  (`Load` + `Store`) - a borrower may neither clear nor discard the lender's image; the borrow test states
  `DontCare`/`DontCare` so a missing override turns it red (the load half deterministically).
- **Witnesses**: `PassLoadTest` (6 device-free cases), `VkContentTargetTest.EachColourAttachmentLoadsOrClearsOnItsOwn`
  (one pass, three answers: clear / load / DontCare, read back at a corner), and
  `RenderEngineTest.APassAnnouncesPerAttachmentOpsToTheBackend`.
- **Rejected**: backend-only arrays (no author, `G8`); renaming `ClearPolicy` in the same batch (a word sweep with no
  witness). ADR-2026-11-24.
- **`PassDraw::clear == nullopt` now means "no clear"**: it used to be read as "clear both". The demo's
  `forward_transparent` and every window overlay/preview announce no policy, so they were wiping the deferred result
  (`deferred_lighting clear=-` is a fresh target and still clears; `forward_transparent clear=-` must load). The black
  render area was this, not the per-attachment arrays. A fresh set still falls back to `Clear` (nothing to keep).
  Witness: `PassLoadTest.NoAnnouncementKeepsThePicture`.
- **A presented image is always stored**: `WindowTarget::beginPass` forces `Store` on the window's one colour
  attachment (a stated `DontCare` is ignored there); the depth is not forced, because it is not presented. Witness:
  `VkWindowPresentTest.AWindowFrameIsDrawnAndPresented` draws a second frame stating `{Clear, DontCare}` and still
  reads the clear.

## 2026-11-24 — attachment vocabulary follows the engine families (`Op` stays)

- `LoadOp`/`StoreOp` **stay**: `Op` is Vulkan (`VkAttachmentLoadOp`) and WebGPU (`GPULoadOp`/`loadOp`);
  `Action` is UE5/Unity/Metal's. The enum rename was withdrawn after review.
- `AttachmentLoadStore` → `AttachmentOps`; `ClearPolicy` → `AttachmentPolicy` (fields keep `color_ops`/`depth_op`);
  `RenderPass::clearPolicy()`/`PassDraw::clear` → `attachmentPolicy()`/`attachment_policy`.
- Backend: `PassLoad` → `PassAttachmentOps`, `PassAttachment` → `ResolvedAttachment`, `PassAttachments` →
  `PassAttachmentSet`, `decidePassLoad` → `resolveAttachmentOps`; test `PassLoadTest` → `AttachmentOpsTest`.
- Why: `ClearPolicy`/`PassLoad` no longer said what they hold; `Op` is the neutral term the seam already used.
- Verified: build 0; test_vk/test_graphics green; gates.

## 2026-11-24 — `ensure` answers the record (the claim path could be handed null)

- **The defect** (recorded 2026-11-17 in `../bugs/vk-target-fresh-data-race.md` as "neighbouring ... recorded in the
  backlog", and it was never in `../backlog/graphics.md`): `Device::claimPasses` did `ensure(*draw.target)` and then
  `*target_table.lookup(draw.target)`. `releaseRenderTarget` takes no body gate (R6), so a host thread could erase the
  entry between the two calls and the second `lookup` answered null - dereferenced unchecked.
- **Fix**: `TargetTable::ensure` returns `std::shared_ptr<TargetObjects>` (null = refused/unbuildable) taken under the
  same map lock the build ran under; `claimPasses` keeps that record and `setRenderTarget`'s announce discards it.
  One call, one answer (`G4`); the window the release used is gone by construction (`G10`).
- **Witnesses**: `TargetTableTest.EnsureWithoutASessionAnswersNoRecord` (device-free: a null record and no entry);
  `VkMultiSessionTest.AReleaseCannotTakeAwayTheRecordAPassHasJustResolved` (the answer is still whole after an erasing
  release, while `lookup` answers null); `VkMultiSessionTest.AReleaseRacingTheFramesClaimsNeverLeavesAPassWithoutATarget`
  (a release loop racing frames - the interleaving is **not** forced by any hook, so it asserts the invariant).
- **Honest boundary**: no test reproduces the original null dereference deterministically; what changed is the shape.
- Verified: `test_vk` **207**/45 green, `test_graphics` green, TSan `test_vk` 207/207 with 0 warnings, ASan+LSan focused
  PASS, eleven gates green, demo 0 error / 0 warning (session up 40 ms, `Pending -> Presenting` 183 ms).

## 2026-11-24 (later) — the pass handle owns the record it draws into

- **Why the `ensure` fix alone was not the whole answer**: the claim is an EXCLUSION book (`holders_`), not a hold on the
  record. A record survived a recording frame only because three invariants happened to hold together - one frame in
  flight, frame bodies serialised device-wide, every body waiting its fence - and no type stated it. That is `G12` debt
  that ADR-2026-11-15's own trigger (multi-frame in flight) would turn into a use-after-free.
- **Change**: `PassTarget::forTarget` takes the `std::shared_ptr<TargetObjects>` that `TargetTable::ensure` answered and
  keeps it; `claimPasses` moves the record straight into the handle. The window half still borrows (the device owns the
  window for the session). The park now dates only the SUBMITTED window, which is the one a handle cannot cover.
- **Witness** (ASan is the instrument, a plain run cannot see it): `VkMultiSessionTest.APassHandleKeepsItsTargetAliveAfterARelease`
  releases the target, runs frames until `retirementNumbers().pending == 0` (the park's release act really ran), then reads
  the handle. Mutation checked: with the borrowing handle the same case is
  `heap-use-after-free ... in vn::backend_vk::PassTarget::holdsPicture()`.
- **Note**: a head clears its pass slots at the NEXT `beginFrame`, so a released record is held at most one frame body
  longer than the frame that resolved it. Bounded by design, not a leak.

## 2026-11-24 (third) — a release ends residency, not the objects (two windows)

- **The hole**: a release does not wait (R6) and off-screen frame bodies OVERLAP (the body gate is SHARED), so one
  engine's frame end runs the park while another engine is still recording. The park only dated the SUBMITTED window;
  the recording window was covered by an implicit and partly false invariant set.
- **The rule** (`ADR-2026-11-24-residency-borrowing`): destroy only when no submitted work names the object AND no
  value the device lent still names it; a release never waits. The park asks the second question itself
  (`Impl::parkRelease`, a `use_count` probe) and re-asks at a later frame end.
- **Seam**: `RetirementQueue::ReleaseFn` is `void(const FrameTimeline*)` (null = teardown), so a release act can ask
  for another window without the clock lock it runs under - the queue's note already promised that and could not.
- **Values that keep a record alive**: the off-screen `PassTarget` (draws into) and `FrameRecording::read_records`
  (reads: a screen draw's source, a shadow map). Both dropped by `FrameHoldCloser` at the frame's end, in both frame
  verbs.
- **Two defects surfaced, both in the backlog and both trigger-HIT**: `T60` (content entries are not shared, so
  `releaseContent` beside a recording frame is a destroyed `VkBuffer` named by a live command buffer) and `T61` (an
  idle frame window freezes the park: `updateWatermark` folds a MINIMUM over live windows, so `submitted` reached 7
  while `completed` stayed at 2 - the clock's own note says an idle window constrains nothing). T61 is what currently
  hides T60, so one batch should fix both.
- Verified: `test_vk` 209/209, `test_graphics` green, TSan + ASan runs, eleven gates, demo.

## 2026-11-24 — T60 + T61: completion belongs to the submission, content is borrowed too

- **The concept that was wrong (T61)**: `DeviceClock`'s watermark was a MINIMUM over registered windows, so an engine
  that stopped framing kept its last report forever and no parked release ever ran (`submitted` 7 / `completed` 2,
  measured). Now every submit takes a number inside the queue's lock (`noteSubmission`) and reports its proof after
  the fence (`noteCompletion`); the watermark is the oldest unproven submission minus one, or every number when
  nothing is unproven. Registration (`addDriver` / `removeDriver`) is identity only. `FrameTimeline` keeps only
  frame-number minting (no `submittedFrame` / `completedFrame` / `completeUpTo` / `retirePoint`), and
  `RetirementQueue::retire/advance/retirePoint` take the clock. `ADR-2026-11-24-completion-belongs-to-the-submission`.
- **The second window, applied to content (T60)**: the caches hold `shared_ptr` entries (`GeometryEntry`,
  `InstanceStream`, `PipelineHandle`, `ContentImages::Impl::Entry` and its stand-in), `FrameBuilds::borrow` (deduped by
  address) keeps every entry a frame head resolved until the frame ends, and every release path erases or REPLACES the
  table's share before it parks. Replacing rather than mutating is load-bearing: a table's own share inside a parked
  entry makes the `use_count` probe count it and never destroy anything (that is why `releaseStreams`,
  `ensureInstanceStream`'s revision change and `failGeometry` all build a new entry).
- **Traps**:
  * A frame whose pass walk finds nothing reports `NoRunnablePass` (Info) - while a diagnostic sink is holding a frame,
    that report waits on the sink's own `report_mutex`, which is why a test that holds a frame with a sink must run a
    frame that DRAWS something (or must not run a frame at all).
  * A park is dated against the SUBMISSION sequence: a frame that submits nothing (`frame.passes` empty) proves nothing,
    so only submitting frames drain a park.
  * A test that builds a `DrawPacket` on the driver thread while another thread releases the objects it names is a race
    in the TEST (TSan names `ShaderProgram::description()`); build the `FrameDescription` once, before the threads.
  * `retirementNumbers()` is a host verb (body gate EXCLUSIVE): it cannot be read while a frame is deliberately held.
- **Evidence**: `test_vk` **212/212**, `test_graphics` 644/644, TSan `test_vk` 212/212 with **0** warnings,
  ASan+LSan focused **PASS**, 11 gates green. Mutations: an extra driver freezing the watermark reddens
  `CoreDeviceClockTest.AnIdleDriverHoldsNothingBack` and the source-keeps drain; `borrow` as a no-op reddens
  `VkMultiSessionTest.AFrameKeepsTheContentItResolvedUntilTheFrameEnds` (the picture is black).

## 2026-11-25 - review 9's first batch: the read set, the state shadow, the device floor

- **A pass owns what it READS** (`K7`): `FrameDriver::resolveReadSet` resolves each full-screen packet's source record and
  each pass' shadow map AFTER the claim walk (so a record a later pass builds, or a depth a later pass lends, is still
  seen), and the pass slot (`FrameHead::Pass::sources` / `shadow_map` / `shadow`) keeps them. `FrameRecording`'s
  `read_records` list is gone - it was the same fact in a second place. `executeFrame`'s record loop takes NO target-map
  lock; the shadow's LAYOUT transition stays there (a command, not a resolution).
- **The state shadow survives a pipeline bind** (`K6c`): every pipeline comes from `buildPipeline` with the same eleven
  dynamic states, so a bind resets nothing - a second BUILDER with a narrower list must invalidate the shadow where it
  binds. The recorder's vertex-bind lists are its own members (`K6a`), so a bind is no longer a heap operation.
- **Device choice filters before it ranks** (`K3`): `DeviceChoice.hpp`'s `candidateRefusal(DeviceOffer)` is the floor as
  one testable predicate; `initialize` drops any candidate that misses it and ranks only survivors. The three refusal
  codes are published only when NOBODY serves, and they then describe the highest-ranked device the floor turned away.
- **Still open** (backlog): `T17` (a cold build under the device-wide cache lock, and the build-admission vocabulary),
  `T67` (streams are host-visible), `T68` (the variant rule's SDK owner), `T69` (the descriptor ceiling's trigger).
- **Evidence**: `test_vk` green after the batch (`ctest -R test_vk`, 18 s), with the new cases `VkDeviceChoiceTest.*`,
  `VkContentDrawTest.TwoAlternatingPipelinesRestateNoState` and
  `VkMultiSessionTest.AReleaseBetweenTheClaimAndTheRecordStillDrawsTheSampledSource`; gates: ai-docs strict,
  design-docs, cross-refs, include-hygiene, api-style, vk-exposure, diagnostic-formats, export-annotations.

## 2026-11-25 - the window-manager cases prove their own premise (backlog T47 retired)

- **What was wrong**: two `test_gui` cases read a window's position as if it were the code's answer. A window manager
  decides it: this session's (WSLg) refuses a programmatic top-level move and reverts `pos()` with a ConfigureNotify,
  so `DockGeometryTest.TitleBarStaysReachable` could never set up "dragged off screen", and the backstage drag compared
  `before + delta` against a window that never moved.
- **The trap worth remembering**: `QWidget::move()` writes `pos()` optimistically (the widget's own crect), so a value
  read immediately after the call proves nothing; only what is observed after the event round trip is the WM's answer.
- **Shape of the fix** (test-only, `tests/test_gui/test_gui.cpp`): `placeWindowExactly()` moves and watches 60 ms for
  the value to hold; `pumpUntil()` waits (bounded) for a settled geometry; a premise the machine cannot provide becomes
  `GTEST_SKIP` naming the window manager, never an `EXPECT`; the title-bar rect is built from `frameGeometry()` (the
  rect the rule clamps), and the overlay-follows assertion stays immediate because it is Qt state, not a WM answer.
- **Evidence**: ctest `test_gui` (offscreen, what the suite runs under) passes, 13.9 s; on this session's real display
  `TitleBarStaysReachable` skips in 63 ms (the WM refuses the off-screen placement) while the drag case passes in
  189 ms - both outcomes the backlog asked for, and each failure now names the window manager instead of the code.

## 2026-11-25 - the variant rule moves to the SDK (`ProgramVariant`, backlog T68)

- **Why**: the backend derived four bits (textured / vertex colour / cube texcoord / instanced) and fixed their
  numbers, while the INPUTS are SDK values (a material's slots, a geometry's channel widths, the draw's instance
  stream) and the OUTPUT names are the SDK's own stage text (`#pragma import_defines`). A second backend would have had
  to restate "three scalars is a cube" - the divergence `ADR-2026-11-23` D1 exists to prevent.
- **What**: `sdk/vine/graphics/ProgramVariant.hpp` + `src/ProgramVariant.cpp` now state the four switches, the bit
  constants (`kTexturedBit` 1 / `kVertexColorBit` 2 / `kCubeTexcoordBit` 4 / `kInstancedBit` 8, so `bits()` IS the
  number `PipelineKey::variant` carries), `defines()` (the names the shipped stages gate on, one texcoord kind always
  named), `describe()`, and `variantOf(geometry, material, instanced)` - the one place the bits are derived.
- **Boundary**: a backend that compiles the text takes `defines()`; one that ships precompiled stages maps `bits()`.
  Neither derives the bits again. The vk plugin deletes its own `ProgramVariant.{hpp,cpp}` and imports the SDK names,
  so its `internal/` no longer owns a rule - only the use.
- **Evidence**: `VkVariantTest` 7/7 device-free, ctest `test_vk` and `test_graphics` green, gates green.

## 2026-11-25 - a backend module states its SDK ABI (backlog T65 retired)

- **What was missing**: the backend interfaces are virtual classes with no explicit ABI, so a change to one is a silent
  break for a module that was already built. Measured 2026-11-23: a stale backend plugin registered and then segfaulted.
- **What landed**: `sdk/vine/graphics/BackendAbi.hpp` - `VN_RENDER_BACKEND_ABI_VERSION` (what bumps it, and what does not),
  `RenderBackendAbi{abi_version, sdk_version}` (standard layout, revision first), `isRenderBackendAbiCompatible`,
  `vineRenderBackendAbi()` + `VN_DECLARE_RENDER_BACKEND_ABI()` (one definition per module). `registerFactory` takes the
  handshake and refuses `AbiMissing` / `AbiMismatch` BEFORE it calls any virtual; the refusal is reported on the registry's
  own `diagnostics()` route (`engine.backend.abi_missing` / `engine.backend.abi_mismatch`, severity Error).
- **The trap**: the report cannot live on the factory (a virtual) or in `RenderBackendInfo` (a layout) - reading either is
  the crash the check exists to prevent, which is also why the refusal names the two revisions and not the backend. And the
  one-argument `registerFactory` overload must stay resolvable: under `RTLD_LAZY` a missing symbol aborts the process at the
  call site, so deleting it would put a crash back where a sentence now is.
- **The cost, measured**: a program that compiles a backend's sources into itself IS a module and must define the handshake -
  `tests/test_vk/BackendTest.cpp` needed one line (its link failed with `undefined reference to vineRenderBackendAbi`).
  Letting `Registrar` pass the header constant instead was rejected: that value can be interposed by another DSO's copy, and
  it would be a second answer to "what revision is this module?".
- **Evidence**: ctest `test_graphics` (648 cases, 4 of them new registry cases) and `test_vk` (219 cases) green; gates green.

## 2026-11-25 - T64 deferred; registry identity becomes a configuration option

- **The owner's decision**: do NOT build `ADR-2026-11-23` D5.3's "keep-first + report" now; registry identity becomes a
  configuration option the host states, and it is scheduled only when a host needs that choice.
- **Trap for a future session**: the ADR's D5 text still says "keep-first", because a record is not rewritten - the
  amendment appended under it supersedes the shape. Read the amendment before implementing anything from D5.3.
- **What still holds**: for a given configuration, "which registration owns a name" must follow the module identity
  (name + `VN_RENDER_BACKEND_ABI_VERSION`), never the load order; a policy value that means "last one loaded wins" is
  excluded. The route the policy will report on already exists: `RenderBackendRegistry::diagnostics()`.

## 2026-11-25 - the colour vocabulary is `channels x family` (backlog T59 retired)

- **What was missing**: `ColorFormat` had three four-channel values, so an SSAO/coverage mask, a luminance buffer, a
  velocity buffer or a depth-like slice had no target to live in - a post-process product that is not a colour could
  not be expressed at all.
- **What landed**: nine values (`R8` / `RG8`, `R16F` / `RG16F`, `R32F` / `RG32F` are new); the rule is `channels x family`
  (1/2/4 x 8-bit UNORM / 16-bit float / 32-bit float), stated once in the enum's own note. `colorReadbackOf` now states
  one byte per channel for the 8-bit family (1/2/4 bytes), so a mask reads back like a colour; the float family still
  answers `UnreadableFormat` (a byte count does not describe a float texel - `D10`).
- **What the device decides**: a colour format is a target only when `vkGetPhysicalDeviceFormatProperties` backs colour
  attachment + sampled + transfer-source for it (the exact usage mask `buildTarget` asks for). The mask is computed once
  at session open (`buildableColorFormats` -> `TargetTable::Limits`), so the build path is an AND and not a driver call
  per frame; a refused format reports `vk.target.color_format_unsupported` once per episode and names the value.
- **The trap**: a narrow attachment is a mask, not a picture with three empty channels - size a read with
  `colorReadbackOf(format).bytes_per_texel`, never a literal 4, or the probe walks a quarter of the image at the wrong
  stride (`graphics-rendering.md` `P4`).
- **Cost of a new value, measured**: the enum + `kColorFormats` (backend "every value" list) + `colorFormatOf` +
  `colorFormatName` + `colorReadbackOf` + the extension-point table in `graphics-architecture.md` 2.11 (now 5 places).
- **Evidence**: ctest `test_graphics` (649 cases) and `test_vk` (222 cases) green; the device case asserts that a value builds exactly when the
  device mask has its bit and reads the 8-bit family's centre/corner texels; gates green.

## 2026-11-25 - a readback has one vocabulary and one classifier (`BC-42`)

- **What changed**: `readColorBuffer` / `readDepthBuffer` -> `readColorImage` / `readDepthImage`; `colorReadbackOf` /
  `depthReadbackOf` -> `colorBytesPerTexel` / `depthBytesPerTexel` returning `std::optional<std::uint32_t>` (`nullopt` =
  no packing); `ReadbackFormat` deleted; the seam's second classification (`readbackOf` / `ReadbackState` /
  `ReadbackRequest` / `ReadbackRefusal` / `readbackStatusOf` / `detail::refusalName` / `ReadbackKind`) DELETED and `T70`
  closed by deletion; `ReadbackResult` gained a constructor, so no default answer exists.
- **Why**: the seam table's `*_captured` facts described a copy-back-node model neither backend has (the reference backend
  is retired) and only `BackendSeamTest` consumed it; the precedence it carried now lives on `ReadbackStatus` - a request
  that can never be served answers permanently first, a not-yet-built target answers `NotReady` before it is judged.
- **The defect it fixed**: the vk depth verb sized its copy from `RenderTarget::depthFormat()` (the host's CURRENT
  declaration) while the image had been built with the record's format - an `attachDepth` before the next frame produced a
  half-true picture (buffer over-sized, half the staging decoded as floats). Both verbs now take the format from the record
  and share one copy sequence (`Device::copyImageToHost`).
- **Rule kept**: `Unsupported` means "this device never will" and gates a feature off; a borrowed depth is `Invalid` (the
  request names an image the target does not have), and "no host-visible memory" is answered before the wait
  (`MemoryAllocator::supportsHostVisible`), so a refusal costs no device stop.
- **Witness**: `VkContentTargetTest.ADepthReadbackAnswersAboutTheImageThatExistsNotALaterDeclaration`.

## 2026-11-25 - review 10: the corpus, the concept inventory, the extension surface

- **What this round read** (and what it did NOT): not the code paths (6/7/9), not the seam with `vsg` leaving (8) -
  the three artefacts the module's discipline rests on: the 11 normative design pages (5744 lines), the public
  concept inventory (101 headers / 139 `VN_GRAPHICS_API` types), and the extension surface. Page:
  `.ai/research/graphics-2026-11-25-review-10.md`; **nothing was changed in the tree** (findings are decisions).
- **Measured baseline** (`python3 scripts/measure_graphics_claims.py`, the repo's own stick): `RenderEngine.hpp`
  1198 lines / 59 public signatures / 25 includers; 8 `detail::` mechanisms; `RenderDevice` 19 virtuals (5 pure),
  executor 4 (1 pure), factory 3 (2 pure); seam = 8 mechanisms in a 37-header shared surface; 107 diagnostic
  codes; 154 public `bool` answers; `test_graphics` 647/82, `test_vk` 220/46.
- **`G2` is clean, and it is measured, not read**: SDK → std/base only (0 leaks); 50 API-family words in the SDK
  with **0 dependencies** (35 prose, 15 `RenderApi` vocabulary); no plugin include of a private `src/**` header
  (structural: only `sdk/` is on the include root); appfw → graphics 17 one-way, graphics → appfw 0; graphics →
  other modules 44, all into `src/base`.
- **L1 - the extension table (2.11) rots and is the table `DrawKind.hpp:31-37` sends a developer to.** Its pass-kind
  row names `RenderPass.cpp`'s kind→node mapping, which moved to `PassTable.cpp:338-349` in 2.8's split; "6-8
  places" is ~9 SDK files + 4 backend sites; four axes have no row (a `PassStage`, a `Topology`, a built-in
  `ShadingMode`, a content node type). Fix shape: state the DECISION SITE + a **grep** per row; a file list rots,
  a grep cannot.
- **L2 - numbers in normative prose have no witness, two are wrong**: `graphics-architecture.md:106-107` says "the
  shared surface is 35 headers" (gate list = 37); `backlog/graphics.md:17` says `test_vk` "186 cases / 45 suites"
  and "186/186" (today 220/46). Class = `K9` applied to counts; the measuring script exists, the numbers just do
  not name it.
- **L3 - `RenderStateOrigin` is computed and never read outside tests**: `StateResolution.hpp:71` (7 items),
  written at `StateResolution.cpp:96-132`; every `.origin` read is `tests/test_graphics/GraphicsTest.cpp:9601-11058`;
  the backend calls `resolveRenderState` (`ContentCaches.cpp:1148,1240`) and uses `.state` only. `G8` + `G10` -
  same class `BC-26`/`BC-27`/`BC-42` closed by deletion; deleting it is a seam ABI batch.
- **L4 - which sets are closed on purpose is stated in four different @notes and nowhere as a rule**: closed =
  `DrawKind`, `PassStage`, `Topology`, `ShadingMode`; open = `PassDesc` fields, host programs, `MaterialValues`
  subclasses, node types. Peers state the split (WebGPU's topology set, Filament's five shading models). 2.11's
  "touching the core model needs an ADR" must be restated so a closed member is not "the core model".
- **L5 - the 14 defaulted `RenderDevice` verbs have per-verb reasons but no rule**, and `releaseRenderTarget`'s
  default is a bare `(void)target;` - the one whose omission LEAKS. Rule to state: a default is legal only when its
  absence is a true statement about the device, and every such default says so.
- **L6/L7 - names**: `ImageSource.hpp` declares `ImageInput` (what a host writes) and is named after the resolved
  half; the surface mixes three header granularities with no stated rule or index.
- **Verdict**: the code rounds have converged; what is left is corpus upkeep and one public fact with no consumer.
  Steps 1-2 of §5 are doc-only, step 3 (`L3`) is the only code batch.

## 2026-11-25 - review 10 landed: the corpus, BC-43 and BC-44

- **What changed, in four commits**: `d59b7585` (2.11 rewritten as decision site + grep with four new axes, 2.17 the
  closed/open split, 2.18 a header is named after what a host writes, three stale counts deleted, the count rule in the
  design-docs skill), `4140cd15` (`BC-43`: `StateOrigin` / `RenderStateOrigin` / `origin` / `topology_origin` deleted,
  ABI `2u`), `7990b2d9` (the rule that decides when a device verb may carry a default, plus `releaseRenderTarget`'s
  sentence), `a8569946` (`BC-44`: `ImageSource.hpp` -> `ImageInput.hpp`).
- **The two refinements the batches made to the review's plan**: the `L2` regex gate was WITHDRAWN - the population is
  ~40 legitimate `SomeTest.cpp (N cases)` sites, and a check that must be switched off is worse than none; the rule is
  the writer's (skill) and the three stale counts were simply deleted. `L7` needed no file moves: 2.18 states the
  granularity rule and the guide's §5.1 table is the index.
- **Traps worth keeping**:
  - `multi_replace_string_in_file` again reported a FILE-level success while one entry silently failed (`2.11`'s
    replacement did not apply; only a `grep` showed the old table still there). Verify each entry, not the file.
  - `clang-format-diff-23 -p1` output must be applied with `git apply -p0` (git apply defaults to `-p1`, which strips
    `src/` and fails); generate it with `git diff -U0 --no-prefix` and apply with `-p0`.
  - The `<!-- drift-ok -->` marker is matched PER LINE: it has to sit on the line that names the deleted symbol, not on
    the paragraph's next line.
  - clang-23 SEGFAULTED once (SIGBUS in `ParseSwitchStatement`) on `GraphicsTest.cpp` under the parallel build; the
    identical source rebuilt clean on retry, so it is an environment/compiler fault - retry once and only then look for
    a code cause.
- **Evidence**: build 0 errors / 0 warnings; `test_graphics` 647 cases / `test_vk` 220 cases green after each code
  batch; 11 gates exit 0 (ai-docs strict included); `clang-format-diff` 0 hunks; tree clean.

## 2026-11-26 - review 11 A7: a pass cost belongs to the frame (ADR-2026-11-26)

- **The defect** (review-6 P2-1 restated): `record_micros` was stored on `PassTable::Entry` and written in two phases by
  two threads - the compile added the describe share, `publishEngineMicros` added the engine share at the START OF THE
  NEXT frame. So after `waitForFrame(N)` a host saw N's half number, the last frame ever run never got one, a `prepare()`
  zeroed the slot it had just completed, and the two threading modes meant two different things.
- **The shape now**: `detail::PassCost { std::uint64_t ticket; std::uint64_t micros; }`, one per entry on
  `detail::EngineFrame::pass_costs`; both halves add their share to the frame they own;
  `FramePump::publishAnswer(FrameResult, span<const PassCost>)` publishes it under the answer's lock;
  `PassTable::frameTable(span<const PassCost>)` joins BY THE ROW'S REGISTRATION TICKET (positional folding is a
  silently wrong number, and the pass node's address is not identity - a replacement node often reuses the removed
  node's block; measured 2026-11-28: 2251 us inherited by a pass that had never run).
  Deleted: `Slot::record_micros`, `addEngineMicros`, `publishEngineMicros`, `note/takePendingMicros`, `engine_micros`, the
  `!threaded()` branch in `runEngineHalf`, and the compile's second walk over the slots.
- **Never put a per-frame measurement in a session cell** - the two-writer cell is the defect. Peers agree: Filament's
  `Renderer::getFrameInfoHistory()` returns `FrameInfo`s keyed by `frameId`, Godot publishes `get_frame_profile()` WITH
  `get_frame_profile_frame()`, timestamp readback rings key results by frame index.
- **Traps**: `MockBackend` answers `PrepareReport::Status::Unsupported` from `prepare()` (it keeps nothing compiled), so a
  prepare test must assert "not NotReady", not `Prepared`; a table read is a diagnostic path, so a copy + linear scan per
  read is the right cost.
- **Witnesses** (mutation-checked): `AFrameThreadedEnginesPassCostIsWholeOnceTheFrameIsAnswered` (uses `GatedBackend` to
  make "in flight" a fact), `PreparingAFrameDoesNotRewriteTheLastFramesNumbers`,
  `APassAnswersItsOwnCostNotTheOneThatLeftItsSlot`. Positional-join mutation kills only the third; an empty published cost
  span kills all four including the pre-existing `TheFrameTableCarriesWhatEachPassLastCost`.


## 2026-11-26 - review 12: the gate was half a frame, and the report had no answer (ADR-2026-11-26 x2)

- **The defect**: "a frame is being recorded" was `FramePump::busy()` = "the runner is running a job". That is blind to
  the CONTENT half (it ends before the job is submitted) and to every INLINE engine (no runner exists). So
  `applyPlan` / `removePassesOwnedBy` were applied while `PassTable::compile` was walking `entries_` - which
  `applyValidatedPlan`/`removePass` insert into and erase from, dropping a pass the frame value still names. `prepare()`
  compiled with no check at all. The episode `ReportOnce` was a plain `bool`, so two host threads raced on it too.
- **The shape now**: `FramePump` owns the phase as two facts with one answer - `compiling` (opened/closed by
  `FramePump::Build`, an RAII guard from `beginFrame()`/`beginBuild()`) and `answering` (set by `submit`, cleared by
  `publishAnswer`) - and `recording()` is their OR. `RenderEngine::beginPassTableChange(verb)` answers a
  `std::unique_lock` from `FramePump::phaseGate()` (not a bool), so the decision and the change are one critical section
  against the phase flip. The lock is never held for a compile, and the episode report is emitted AFTER releasing it (a
  sink may ask for a pass-table change itself). `ReportOnce` is atomic (`exchange`) + copyable (an episode is carried from one
  compile to the next).
- **Second defect, same family**: the vk driver's `FrameBooks` were read live by `frameReport()` - the struct the frame
  body increments - so a HUD read while a frame ran was a data race, and the only statement of the rule was a comment in
  `DemoScene`. Now `books` (recording thread) is published into `answered_books` under `books_mutex` by
  `closeFrameBooks`, and `frameReport()` copies that. Mutation measured: live read = **15 TSan reports**, published read
  = 0.
- **Smaller ones in the same batch**: `waitForFrame(n)` now answers false at once for `n > lastNumber()` (never built is
  not "pending"; `number_` became atomic for it); `publishAnswer` is ONE verb (present word + `FrameResult` + costs +
  completion), so polling cannot see one frame's picture beside another's numbers; `setFrameThreading` from the frame
  thread reports `engine.threading.refused_from_frame` instead of silently doing nothing; `FrameGate` asserts when a
  thread nests past `kMaxEntries` (that is a caller defect, not `vk.device.reentry`).
- **Witnesses**: `PlanTest.AFrameRefusesAPlanFromInsideItsOwnCompile` (a sink applies a plan from inside the compile -
  red under the old predicate), `APrepareRefusesAPlanFromInsideItsOwnCompile`,
  `APlanFromAnotherThreadIsRefusedWhileThisOneCompiles` (the pool-thread case),
  `FramePumpTest.ThePhaseCoversTheBuildAndTheAnswer` / `...StaysOpenUntilAFrameHandedToItsThreadIsAnswered` /
  `AFrameThePumpNeverHandedOutIsAnsweredWithoutWaitingForTheOneInFlight`,
  `VkConcurrentFrameTest.TheFrameReportIsTheFrameThatEndedWhileTheNextOneRuns`.
- **Trap**: `FrameBooks::counters` is NOT optional (only `uploads`/`timing`/`locking` are), so `report.counters` is
  engaged even before a frame ends - use `uploads`/`locking` as the "a frame has ended" witness, not `counters`.
- **Evidence**: build 0 errors; `test_core` / `test_graphics` / `test_vk` green; TSan 0 warnings on the new filters
  (`PlanTest.*:FramePumpTest.*:ReportOnceTest.*:FrameRunnerTest.*` and `VkConcurrentFrameTest.*`), 15 with the mutated
  live-books read.
- **Found by the same full-suite run, and fixed in its own commit**: the process default `ContentRegistry` was a
  function-local static, so it was destroyed at finalisation BEFORE the file-scope caches whose destructors release
  content handles (`AxesMarker`'s `s_prototypes`) - a SEGV in `release()` during `__cxa_finalize`. It is immortal now
  (`static ContentRegistry* const` constructed once), which is what its header always claimed. Postmortem:
  `.ai/bugs/graphics-default-content-registry-outlived-by-statics.md`. A FILTERED TSan run cannot see this: the exit
  path belongs to no case.

## 2026-11-26 - a diagnostic cannot cost a frame its answer; device verbs and lock order stated

- **Code (F-2)**: `Diagnostics::report` now swallows a throw out of the host's sink. Every report site sits inside a
  frame path, and an escaping exception used to skip the frame's answer - `waitForFrame(N)` then timed out on a frame
  that had actually run. The counters move before the sink is called, so the report is still counted; only the host's
  observation of its own bug is lost.
- **Witness**: `RenderEngineTest.AThrowingSinkStillLeavesTheFrameAnswered` (inline + threaded; `diagnosticCount() == 1`
  proves the count survives). **Mutation**: removing the swallow turns it red (the exception escapes the test body).
- **Design correction (F-1)**: `createSurfaceTarget` / `initialize` / `setWindowHandle` were described as the host's
  between-frame duty. Measured: only `initialize()` (the creator's, before any frame) and a window target's
  `setWindowHandle` are; `createSurfaceTarget` (`Device.cpp:3764`), `setRenderTarget`, `createFrameDriver` /
  `releaseFrameDriver`, the readbacks and `shutdown` take `body_gate.enterExclusive()` and WAIT, and
  `releaseRenderTarget` / `releaseContent` park instead of waiting. `graphics-threading.md` 2.6 / 3.1.3 F9 / 6.3 P3
  now say exactly that.
- **Also stated where the verb lives**: `areaWidth`/`areaHeight` are content-thread (the engine half reads the frame's
  own size); `setDefaultContentProgram` is the one host verb that is a value write under `program_mutex`.
- **The device's lock order is written down** (2.16): the only nesting is `queue_submit` -> `clock_mutex`;
  `TargetTable`'s `map_mutex_` / `claims_mutex_` are never held together; `report_mutex` is recursive, `reentry_mutex`
  a leaf; the cache lock is taken only at the frame head. A new nesting states itself in that list first.
- **`RenderDevice.hpp`**: the sink promise is scoped to the device's OWN reports; the shared route may be entered by
  two threads, which is what `Diagnostics` already documented (the two sentences disagreed before).
- Counts: `test_graphics` 660/660 (84 suites), `test_vk` 223/223 (46 suites); TSan 0 warnings on both; 11 doc/style
  gates + `check_ai_docs.py --strict` green. No ASan run: no ownership or allocation path changed.

## 2026-11-26 - review 14: the frame vocabulary names its question, not a metaphor

Audit first, then two renames and one doc correction. Each name was judged against what the industry calls the same
thing; changes are only where the second word was a metaphor or named another concept.

- **`FrameHead::Call` -> `FrameHead::Packet`, `Pass::draws` -> `Pass::packets`.** The head held ONE DRAW PACKET under
  the word the vocabulary retired on 2026-11-20 (`DrawCall` -> `DrawPacket`, `PassDraw::draws` -> `packets`), so one
  fact had two spellings in two layers and the vk one said the opposite (a packet records as N draws - the number
  `FrameCounters::draws` counts). The resolved vector stays index-parallel to `draw->packets`, which is the contract
  (one plan per packet). `beginPass(draw_count)` -> `packet_count`.
- **`detail::FrameScheduler` -> `detail::PassScheduler`** (with `PassSchedule`, the files, the forward declarations and
  the suite `PassScheduleTest`). It sorts the frame's PASSES; Filament's `FrameScheduler` is frame pacing (begin/end,
  vsync, refresh rate), so the old name taught the other concept. Stated in the class note, `graphics-architecture.md`
  2.5 and a new glossary row.
- **`FrameHead`'s name note rewritten** - it still claimed "the seam's vocabulary", but the reference backend retired
  2026-11-23 and this header is `backend_vk/internal/`. It now says why no borrowed word exists (Filament
  `CommandStream`, UE's cached `FMeshDrawCommand`, Frostbite's compiled frame graph: three peers, three nouns) and that
  the name is the MOMENT that produces the value - which is what makes "the head resolves, the recording reads" true.
  The name stays: 24 files / 77 hits, and that phrase is load-bearing.
- Deliberately kept: `FramePump` (a software pump is a driving loop), `FrameRunner`, `DrawPlan` (the `resolve` verb chain
  is load-bearing, and the public `Plan` is another layer), `FrameBooks` / `SurfaceLedger` (two accounting metaphors,
  private and documented - the cheaper fix is tying `FrameBooks` to `FrameReport`, deferred).
- Verified: build 0 errors (`test_graphics`, `test_vk`, `gfx_backend_vk`); `test_graphics` 660/660 (84 suites),
  `test_vk` 223/223 (46); 12 doc/style gates + `--strict` exit 0; `clang-format-diff-23` clean. No TSan/ASan run: no
  ownership, allocation, locking or ABI change (identifiers and comments only).

## 2026-11-26 - review 15: entering the frame interval is a value, not a race

The audit question was "does `frame()` need a mutex". It does not - it needed the same refusal the device already makes,
stated once for both layers.

- **What was wrong**: `RenderEngine::frame()` / `prepare()` documented "one host thread drives the frames" and never
  checked it. `FramePump::beginFrame` rotated `slot_` / `current_` (plain members) after `waitIdle()`, so two host
  threads raced two frames into one slot - UB, not a refusal - while the device side already refused the re-entrant case
  (`vk.session.frame_reentry`, `vk.device.reentry`) and made the second thread wait.
- **Why NOT a mutex**: the race is not in `beginFrame` but in the content half, which writes the single-writer world
  (`Scene::publish`, the reused `PassDraw` storage). A lock there would have to span the whole frame (serialising the
  callers - i.e. a frame queue) and would still advertise an ability that is not there. `D12` already rejected the
  queue, and no peer locks its frame entry: WebGPU objects are thread-affine (a validation error off the owning
  thread), Unity throws, Godot guards the thread, D3D12's debug layer reports concurrent recording, Filament documents
  "not thread-safe"; the engines that DO take several producers (UE, Godot) take them through a command queue.
- **What landed**: `FramePump::claimInterval()` (a compare-exchange of `compiling_`, under `phase_mutex_`), and
  `FramePump::Build` became the engine's LEASE on the interval - empty with a reason, exactly like a `FrameGate` lease.
  `Build::Refusal::Reentrant` (this thread holds it) and `Concurrent` (another host thread does) map to
  `EngineNotReadyReason::{Reentrant,Concurrent}` in `frame()` / `prepare()`; `slot_` is rotated only by the winner. A
  thread-local `s_building_` (previous value saved and restored) answers "is the holder ME?", so a hook driving another
  engine does not mislabel the outer build - the `FrameGate` idiom without a hidden lock or an
  `atomic<std::thread::id>` (whose generic form may spin).
- **Contract change (public)**: `EngineNotReadyReason` gained `Concurrent` (fixed `uint8_t`, no ABI break, nothing
  switches on it). The frame clock is read AFTER the claim now, so a refused call takes no reading.
- Design point: `graphics-threading.md` **2.17** (the entering-vs-waiting table) + `T38`; `RenderDevice.hpp` and the two
  engine headers point at it instead of restating policies.
- **Verified**: build 0 errors; `test_graphics` 661/661 (84 suites), `test_vk` 223/223 (46); TSan **0 warnings** on both
  suites; 12 gates + `--strict` exit 0; clang-format clean. Mutation: `claimInterval` forced to answer `true` -
  `RenderEngineTest.AFrameFromASecondHostThreadIsRefusedInsteadOfRacingTheCompile` fails ("a refused call takes no frame
  number"), restored and green.

## 2026-11-26 - review 16: every entry that changes the interval takes it, and the wait outlives the mode

The audit question was "what else may a second host thread call". The answer was "everything except the entries" -
and one verb was neither: a thread-mode change wrote `runner_` beside a frame's reads of it.

- **`FramePump::setThreaded` is an interval verb now** (`takeInterval`, answering `Build::Refusal`), because it changes
  the fact a frame asks before it builds and switching back joins the thread an answer runs on. `frame()` and `prepare()`
  lost their own `onEngineThread()` pre-checks: the pump answers `Reentrant` for the engine's own thread (after claiming,
  then releasing - a claim won on the engine thread is the same self-wait one `waitIdle` later) and `Concurrent` for
  another host thread, which removed one TOCTOU read of `runner_` per frame.
- **`runner_` is `std::atomic<std::shared_ptr<FrameRunner>>`**, and `FrameRunner` gained `live_` (an atomic set false
  after the join). Reason: `waitForFrame` is documented as callable from any thread, and both the pointer and
  `thread_.joinable()` were read by a waiter while a mode change could free or join underneath it. A waiter now holds the
  object by shared ownership and asks `live_`, so a switch ends on a runner a waiter still owns instead of a dangling one.
- **Two codes, two causes** (`G4`): `engine.threading.refused_from_frame` (this thread holds it) and the new
  `engine.threading.refused_in_flight` (another host thread is building), both once per episode.
- Design: `graphics-threading.md` **2.17** gained the mode-change row, the "the turn is ordered, not merely tolerated"
  sentence and the `runner_`-publication paragraph; **T39** (driving in turn / concurrent prepare / two waiters) and
  **T40** (mode change as an interval verb, exceptional exit, two pumps on one thread, nested engines) are new.
- Eleven cases at the pump and the engine, plus one for the deliberate asymmetry (a switch REFUSES a build and WAITS
  for an answer already in flight): `FramePumpTest.{TheIntervalAnswersWhyASecondEntryWasRefused, ABuildThatLeavesByAn
  ExceptionLeavesTheIntervalFree, TwoHostThreadsDriveThePumpInTurnAndNumberEveryFrameOnce, OneThreadMayHoldTwoPumpsAnd
  EachKeepsItsOwnInterval, AThreadModeChangeIsAnIntervalVerb}` and `RenderEngineTest.{APrepareFromInsideAPreparesCompile
  IsRefusedInsteadOfWaitingForItself, TwoHostThreadsPreparingAtOnceLeaveOneAnswered, ASecondHostThreadDrivesTheNextFrame
  OnceTheIntervalIsFree, TwoThreadsWaitingForOneFrameAreBothAnswered, ASinkDrivingAnotherEngineLeavesTheFirstOneWhole,
  ASecondThreadCannotChangeTheFrameThreadWhileAFrameIsInFlight, SwitchingBackToInlineWaitsForAnAnswerInsteadOfRefusingIt}`.
- **Verified**: build 0 errors (three targets); `test_graphics` 673/673 (84 suites), `test_vk` 223/223 (46); TSan **0
  warnings** on both suites (309 third-party suppressions on vk: 306 `libvulkan_lvp.so`, 3 validation layer); 12 gates +
  `--strict` exit 0; clang-format clean. Mutation: `setThreaded` forced to skip `takeInterval` - both new mode-change
  cases fail ("the mode did not change under the frame"), restored and green. ASan on `test_graphics` is NOT runnable in
  this tree (pre-existing ODR violation at load: the target compiles `SnapshotSource.cpp` itself while linking
  `libvnGraphics`), so TSan carried the concurrency evidence.

## 2026-11-26 (later) - review 17: the pick sees the picture, and the display order is stated

- **W1 - an orthographic pick starts at the NEAR plane.** `CameraSnapshot::screenRay` unprojected the pixel at clip
  depths 1.0 and 0.0, believing the snapshot carried a reverse-Z projection; it carries the SDK's GL-range one, so a
  perspective camera was right by accident and an orthographic ray began in the MIDDLE of the depth range - everything
  nearer, a model fitted at its own distance included, sat behind its own origin. `screenRay` now unprojects at the
  projection's own ends (-1 and +1); the perspective answer is unchanged. Case:
  `CameraSnapshotTest.AnOrthographicPicturePicksWhatItShows` (a real triangle through the snapshot's ray).
- **W2 - the transparency class opens the blend.** `resolveRenderState` / `applyStateDefaults` take a `transparent`
  input (= `DrawItem::isTransparent`, the sort's own question); a command in the transparent queue that authored no
  blend resolves to the default pair enabled, and an authored blend (even a disable) keeps its word. Cases:
  `StateNodeTest.TheTransparencyClassOpensTheDefaultBlendAndAnAuthoredBlendWins` and the vk pixel case
  `VkContentDrawTest.ABlendedDrawFollowsTheEngineOrder`, which no longer authors a blend itself.
- **W3 - face orientation.** `vnFacingNormal` (vine_material.glsl) turns the interpolated normal on a back face and
  both shading stages call it; glTF's `doubleSided` reaches `models::Material` (`hasDoubleSided` / `isDoubleSided`, read
  from assimp's `AI_MATKEY_TWOSIDED`) and `sceneFromModel` wraps the leaf in a `StateNode` with `CullMode::None` /
  `Back`. "Stated nothing" is not "false": the engine default stays `None`, now a sentence in `graphics-scene.md` 2.13,
  and the mirrored-winding limit is recorded there and in 9.2. The vk shadow fixture had been lighting the BACKS of its
  quads (its camera saw the +z side of a +z-facing surface); the rule folded that away, so the quads' winding and
  normals and the light now face the camera together. `AStateChangeIsACommandNotAPipeline` drew its "blend off" frame
  at opacity 0.5, which now blends by itself - it authors `enabled = false` at full opacity.
- **W4 - the pick and the picture.** A pointer names a pixel, so `makeScreenRay` normalises `(index + 0.5)`; a hidden
  scene and a subtree that folds to opacity 0 are not picked. What a pick deliberately does NOT read (clip planes, cull
  mode, a topology override, a billboard's per-view rotation, lines/points with no tolerance) is stated in
  `RayIntersection.hpp` and `graphics-scene.md` F28.
- **W5 - the host-program contract.** `VineViewBlock` (288 B, uploaded by nobody) is deleted; `VinePushRange` (128 B:
  folded projection + model-view) is the whole contract and lives in `ShaderAbi.hpp`, and the vk backend's
  `PushRangeConstants` is a `using` of it. `ADR-2026-11-26-host-program-contract-is-the-push-range`; the dead
  `buildViewBlock` references now name `ContentDraw::foldToDeviceClip`.
- **W6 - the display pipeline.** Linear light becomes an encoded pixel at the swap-chain write and nowhere else; an
  offscreen 8-bit target is a DATA format (a lit picture that must survive an offscreen hop is RGBA16F); no tonemap, no
  exposure; a readback answers the stored bytes. `ADR-2026-11-26-linear-light-is-encoded-by-the-target-format`;
  `graphics-rendering.md` 2.14 / F28 and the guide's 3.9 state it.
- **W7 / W8 / W9 - the boundaries.** `graphics-geometry.md` 2.11 states the three closed geometry facts (uint32 indices
  only, no primitive restart, no per-instance attribute beside the matrix) with a trigger each. `PassDesc::clear_depth`
  says a clear is a load operation on the WHOLE attachment, not the pass' viewport. Opacity is clamped at both setters
  (`Node` / `Scene`) and a subtree that folds to 0 emits no command and answers no ray.
- **`test_graphics` did not link at HEAD**: `FramePump`'s private TU was missing from the target's source list. It is
  compiled into the binary now, following the rule that file already states for the private half.
- **Verified**: build 0 errors; `test_graphics` 677/677 (84 suites), `test_vk` 223/223 (46), `test_meshio`,
  `test_gui` green; the 12 gates + `--strict` exit 0 (no clang-format binary on this Windows host).

## 2026-11-26 (third) - review 17's follow-up: the front face was inverted all along

The default demo lost its lighting and shadows after W3, and the cause was not the normal rule: it was
`StateMapping::kFrontFace = CLOCKWISE`.

- **What was wrong.** The SDK's front face is the picture's counter-clockwise polygon. The vk backend's
  constant said `CLOCKWISE`, on the reasoning that the projection's Y fold turns CCW into CW. A W3-driven
  pixel probe (`kFacingFragment`: red for `gl_FrontFacing`, green for a back face) measured the opposite:
  the SDK's front triangle reported GREEN and a mirrored one RED. So every correctly wound surface was a
  BACK face to the shading - W3 then turned its normal away from the light, which is why the demo's ground
  and boxes went ambient-only and the shadow term had nothing to darken - and `CullMode::Back` culled the
  faces it was told to keep.
- **The fix.** `kFrontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE`, with the reasoning replaced by the
  measurement. `VkContentDrawTest.TheFragmentStageSeesTheSdksFrontFace` now pins four facts in pixels:
  the SDK front reads front, a mirrored placement reads back, `CullMode::Back` keeps the first and drops
  the second, `CullMode::Front` the other way. `VkStateMappingTest.TheFrontFaceStatesTheSdksCounterClockwiseRule`
  pins the constant itself; the case that asserted the old value is gone.
- **What it caught in the tests.** The shadow fixture had been "repaired" by me an hour earlier - its quads
  re-wound and its light flipped - to make the then-green suite pass under the inverted constant. Reverting
  that (`makeQuad` faces +z, light travels -z) is what the fixture's own comment always said, and it is
  front-facing under the measured rule. Lesson recorded: when a fixture has to be re-wound to keep a rule
  test green, the rule is the suspect.
- **Demo verified by picture, not by argument**: `Vine.exe --open demo`, window captured before and after
  (baseline: pre-W3 shaders; fixed: W3 + the constant). Lit faces and the ground's shading are back.
- **Verified**: `test_vk` 230/230 (46 suites) - the contract case plus the restored shadow fixture;
  `test_graphics` 677/677; `test_meshio`, `test_gui` green; the 12 gates + `--strict` exit 0.
## 2026-11-27 - navigation redesign: the viewpoint and the picture have separate owners

- **The error.** The orthographic picture's scale was `distance * tan(fieldOfView / 2)`; `apply()` rewrote the window on
  every gesture (so an authored off-centre window was erased by the first one); `pan` divided by a field of view an
  orthographic camera does not have; and the wheel and `dolly()` were two different models of "zoom" - one flew the eye
  through the scene and moved the orbit centre with it, the other shrank a radius - of which only `dolly` read
  `setDollyToCursor`. `Mode::Pan` / `Mode::Zoom` were compared nowhere, and a first-person drag called `orbit()`.
- **The model now.** The manipulator owns the viewpoint and `apply()` writes `lookAt` and nothing else; the CAMERA owns
  the picture, so `Camera::orthographicHeight()` is the parallel picture's scale and `clampEyeOutsideBounds` is clipping
  only. The wheel is `dolly(factor)`: perspective multiplies the eye-to-centre distance and stops at the picked surface,
  orthographic scales the window and does not move the eye. Travel is `moveForward` / `moveRight` / `moveUp` (WASD), and
  `Mode` is `{Orbit, FirstPerson}`.
- **Landing oracle.** `.ai/design/graphics-navigation.md` (10 chapters) and `CameraManipulatorTest` (18 cases); the
  load-bearing ones are `TheWheelIsOneFactorInBothProjections`,
  `WheelKeepsThePickedPointWhereItWasUnlessDollyToCursorIsOff` (drop the lateral slide and it reports 0.2894 vs 0.3328),
  `AnAuthoredOffCentreOrthographicWindowSurvivesGestures`, `AnOrthographicPanMovesThePictureAtTheWindowsOwnScale` and
  `AFirstPersonLookTurnsAboutTheEye`.
- **Trap for the next session.** `test_vsg` no longer exists in `build/` (the reference backend was retired on
  2026-11-23). `build/bin/test_vsg` is a stale binary that fails with an undefined `RetirementQueue::retire` symbol -
  that is not a regression from this batch.
- **Verified**: whole tree builds; `test_graphics` 684/684, `test_vk` 224/224; the doc/API gates plus `--strict` exit 0.
## 2026-11-27 - Y1 fixed at the raster, not in the shading: the front face follows the draw's placement

- **The error.** `vnFacingNormal` turns a BACK face's normal toward the viewer, which is only right while "front" means
  the AUTHORED front. A mirror (a negative scale) reverses the winding and leaves the authored normal pointing outward,
  so after `W3` every visible face of a mirrored subtree was shaded as the solid's FAR side - with the engine's default
  `CullMode::None`, i.e. on the shipped path. §9.2's recorded "costs culling only" trigger never fired.
- **Why not the review's three routes.** A draw-block flag + flat varying + per-vertex `determinant(mat3(model))` pays per
  vertex and still cannot serve an instance matrix; a dynamic front face "per instance" is not a thing; refusing a
  negative scale loses a legal placement. The shading question ("which side of the surface is this") and the raster's
  answer ("which winding is front") are ONE fact, so it is fixed where the winding is DECIDED.
- **The model now.** `DrawItem::reversesWinding()` (derived, never stored: affine determinant < 0) + `StateMapping::frontFace(bool)`;
  the backend states `VK_DYNAMIC_STATE_FRONT_FACE` per draw when the value changes (12th dynamic item, core Vulkan 1.3 -
  no new extension, no pipeline variant, no shader/varying/ABI byte). `CullMode` and `gl_FrontFacing` then both mean the
  AUTHORED side, so review 11 `V3`'s culling half is fixed by the same fact.
- **Landing oracle.** `DrawItemTest.AMirroredPlacementReversesTheAuthoredWinding` (device-free),
  `VkContentDrawTest.TheFragmentStageSeesTheSdksFrontFace` (front + authored back x both cull directions x mirrored/not) and
  `VkContentDrawTest.AMirroredPlacementIsLitAsItsUnmirroredTwin` (a symmetric quad, `scale(-1,1,1)`, same centre pixel;
  the normals-away twin is the unlit control). Mutation: forcing `false` at the call site fails exactly the mirrored
  assertions and the lit-vs-mirrored equality.
- **Remaining limit (§9.2).** A MIRRORED INSTANCE inside an unmirrored draw (one draw states one front face); trigger = the
  first host that needs it, fix = a split per handedness in the collection.
- **Trap.** The old pixel expectation "a mirrored placement is a BACK face" WAS the bug written down; if a fixture has to
  be re-wound or a front-face sign flipped to keep a rule case green, the rule is the suspect.
## 2026-11-27 - Y7: one coverage rule, and a depth pass records what occludes

- **The two halves of Y7.** (a) The depth stage declared no output and READ NOTHING, so a `Mask` material's cut-out never
  reached a shadow map: a leaf cast the shadow of its quad. That was a FRAMEWORK defect - the material block and the base
  slot were already bound in the same content set, and the threshold was spelled twice (forward, G-buffer) and missing
  from the third writer. (b) "Does blended content cast?" was a design hole with no statement anywhere.
- **The model now.** `shaders/vine_alpha.glsl` owns the coverage: the base colour slot's declaration (moved out of
  `vine_material.glsl`, which now includes it) plus `vnAlphaMode()` / `vnAlphaFactor()` / `vnAlphaCoverage(surface_alpha,
  opacity)` and `vnSurfaceCoverage(opacity, uv|direction)` for a stage with no surface. Three callers, one threshold:
  forward (`vn_alpha = vnAlphaCoverage(...)`), G-buffer (Blend discards, Mask cuts) and `builtin_depth.frag`. The opacity
  is an ARGUMENT, not a hidden `vn_draw` read (the deferred path has no draw block).
- **The policy.** `PassSelection { All, Opaque }` on `PassDesc` / `PassDraw` / `PassRow`; the shadow pass states
  `Opaque`, and the vk backend applies it in `planCommand` (empty plan, NO refusal) so the collected list stays shared and
  immutable - the same trade `program_override` documents. `Mask` casts (opaque to the sort); `Blend` and opacity < 1 do not.
- **Landing oracle.** `VkShadowTest.AMaskedCastersSilhouetteIsTheShapeTheMapHolds` (reads the map: covered half 0.5,
  cut-away half 0.0, plus an Opaque control that writes both halves) and `VkShadowTest.ADepthPassRecordsOnlyWhatCanOcclude`
  (same blended caster, selection `Opaque` vs `All`). Device-free: `PassChainTest.ARequestedShadowIsBuiltOnTheDeferredPath`
  reads `PassRow::selection` off the frame table; `ShaderAbiTest.TheAlphaModeDecidesWhatTheMaterialsAlphaMeans` now counts
  thresholds per stage (exactly one) instead of pinning a copy in each.
- **Trap.** A D24 shadow map CANNOT be read back (`ReadbackStatus::Unsupported` - combined depth/stencil), so a witness
  that judges the map by its texels must state `D32F`/`D16`. And the Mask witness only proves the variant plumbing because
  it FAILS when the depth stage compiles without `VN_TEXTURED` (the factor alone keeps the whole quad).
- **Verified.** Whole tree builds; `test_graphics` 685/685, `test_vk` 227/227; `vn_shader_check.sh` PASS.

## 2026-11-27 - Y9: the sky is a background, and its depth contract is a pair

- **The finding.** The sky had no depth contract: it was a world-sized direction box the HOST had to keep the camera
  inside of and size against the far plane (`DemoScene`'s `kSkyRadius = 400` beside a 1000 far plane), its render state
  (`LessEqual` + no write + `CullMode::Front`) was only accidentally true because the demo put it in the transparent
  scene, and "the colour of a ray that hit nothing" had two owners (the host's box, and `builtin_deferred_lighting`'s
  hard-coded `0.06` grey).
- **The model now.** `builtin_skybox.vert` removes the camera's TRANSLATION from `view * model` (the box follows any
  eye, no per-frame work, radius irrelevant) and writes `kFarClipZ` (`ShaderAbi.hpp`, 0 = the cleared depth under
  reverse-Z) as clip z while keeping the fragment's `w`; it also scales the box by the window's own extent for an
  ORTHOGRAPHIC projection (`1 / projection[0][0]`, `1 / projection[1][1]`). The state that goes with it is
  `skyboxRenderState()`: `DepthState{test, !write, LessEqual}` + `CullMode::Front` - the cull is a CORRECTNESS rule, not
  an optimisation: both shells sit at the far plane and an ortho view has no `w` to clip the near one, so keeping it
  samples the antipodal hemisphere.
- **The composition.** `BuiltinPipelineDesc::background` (`std::optional<BackgroundOptions{map, world_to_map}>`) makes the chain
  build a scene of its own (unit direction box + material + `StateNode` root carrying the pair) and a pass of its own:
  name `skybox`, stage `Transparent`, `order = passStageOrder(Transparent) - 1`, `clear_enabled = false`,
  `TestOnly`, and on the Deferred path `target = composite` + `depth_view = gbuffer`. A declared background therefore
  FORCES the composite on the deferred path (the same rule transparent content follows). A null map builds the row
  DISABLED; `BuiltinPipeline::setBackgroundMap` sets the material's texture and the enabled flag together, so a streamed
  environment costs one call and re-registers nothing.
- **Landing oracle.** `VkBackgroundTest.TheBackgroundFollowsTheCameraAndHoldsTheFarPlane` (a quad 50 units away beats
  the unit box, and the frame is the map with the camera 5 units from the box's origin - the pre-Y9 shader fails both),
  `VkBackgroundTest.AnOrthographicViewKeepsTheShellItsRaysLeaveThrough` (identity camera: never the antipodal face),
  `PassChainTest.ABackgroundIsAChainOwnedPassAboveTheShading` (own scene, root state == `skyboxRenderState()`, row
  order in the frame table, published by the chain) and
  `PassChainTest.ABackgroundMakesTheDeferredChainCompositeAndInstallsItsMap` (composite, borrowed depth, live map
  switch, refusal without a declaration).
- **Trap.** `PassRenderState::depth` is a POLICY for content that authored none, so the sky's depth must be on the
  CONTENT (`StateNode` root) - a pass-level `TestOnly` alone would let the pass' write flag reach the far plane and
  stamp it over the whole rectangle. And a rotation for `world_to_map`, never an axis swap (det -1 mirrors the sky).
- **Verified.** Whole tree builds; `test_graphics` 687/687, `test_vk` 229/229; `vn_shader_check.sh` PASS; the demo now
  declares `BuiltinPipelineDesc::background` and installs its map from `installContent`.

## 2026-11-27 - Y11 + Y12: the sentences the landings left behind, and a spelling that is two states

- **Y11 (doc only, seven sites; the eighth was already gone).** `Camera.hpp` / `Camera.cpp` said "the view block"
  builds the projection - that block was deleted by `ADR-2026-11-26-host-program-contract-is-the-push-range`, so
  both now name the push range (`VinePushRange`). `BuiltinShaders.cpp`'s shadow term said the light block's clip z
  is "0 at the near plane to 1 at the far one"; it is the SDK's backend-neutral range (-1 / +1) and the LINES BELOW
  it are what fold it into the map's reverse-Z. The same file's `forwardFragmentSource()` note described review-9
  bindings (map 0 / 3, block 4, lights 5); the content set is material 0, texture slots 1-5, lights 6, shadow pair
  7 / 8. `builtin_forward.vert` cited `SceneBridgePipeline` twice (a retired backend file) - now `ProgramVariant`
  for the texcoord kinds and `ShaderAbi.hpp`'s `kFarClipZ` for the depth, and it says the pushed projection is
  the already-folded one. The first attempt also named `ContentDraw::foldToDeviceClip` and `check_vk_exposure.py`
  refused it (`C4`: a public shader names no unit a plugin keeps in `internal/`), so the fold stays the backend's
  and the stage only reads the convention. `SortKey::depth` said "near = larger"; `makeSortKey`
  computes `-(view * point).z`, so it grows away from the eye. `Light::direction()` said "only meaningful for
  directional lights"; spot lights have one and the packer zeroes a point light's. `CameraManipulator::onResize`
  said a manipulator should refresh "typically the camera projection aspect ratio"; it deliberately does not - the
  camera owns the shape and `OrbitCameraManipulator` keeps only the pixel extent (plus the ortho window).
- **Y12 (naming, doc only, no ABI).** The review called `PositionAttitudeTransform::attitude()` and
  `AutoTransform::rotation()` "one property, two names". They are not: an attitude IS the node's whole orientation
  (`transform()` → `Isometry3d::rotation`), while a billboard's rotation is the SPIN applied after the automatic
  orientation, so the two name one quantity only under `NoRotation`. Both headers now say that and cross-reference
  (§2.14); the rejected rename is `D6` - what would remove the difference is the CLASS name, and that moves both
  names together. No accessor changed, so no host breaks.
- **Verified.** Whole tree builds; `test_graphics` 687/687, `test_vk` 229/229; `vn_shader_check.sh` PASS (the
  forward stage's comment text changed, the embedded copy is regenerated); all 12 doc gates green.

## 2026-11-27 - Y6 settled: one world, one up, and the engine turns nothing

- **The decision (owner's call, not a gap any more).** The world is right-handed and Z-up, and the engine performs NO
  axis conversion and takes NO up-axis parameter: `setWorldUp` is rejected (`graphics-navigation.md` §7 `D6`), and so
  is an automatic conversion at the import boundary (`D5`). A Y-up source (glTF states +Y) is brought into the world by
  the HOST, as one placed `MatrixTransform` over the imported subtree - +90 deg about X for a +Y source (`y -> z`).
- **Why (the argument to keep).** A conversion in the engine rotates a host's content behind its back, so the numbers
  the host wrote (a camera, a light direction, a pick's coordinates) live in a different frame from the tree; and a
  per-host up axis has to reach EVERY default beside it (the sun's direction, the billboard's axis, the shadow
  camera's reference axis) or the world is half-converted: a Z horizon with a Y-up sun. A visible placement node is
  testable, reversible, and keeps picking/bounds answering in world coordinates (`G1` `G7` `G13`).
- **Where it is said / marked.** `graphics-navigation.md` §2.9 (the convention + this boundary), `docs/guides/graphics.md`
  (the 世界约定 line), and the defaults a reader actually meets: `Camera`'s private `eye_` now says the defaults are a
  Z-up TOP VIEW, not a Y-up one - review 11 read that exact line as "implies Y-up", which is the misreading to prevent.
- **What is still missing (one thing, trigger-gated).** No importer reports a source's stated up axis: a Y-up asset
  arrives lying on its back with no diagnostic. Trigger: the first glTF (or other axis-stating) asset in a Z-up scene;
  the answer is a report, never a rotation.
- **No ADR.** §2.9 + the two `D#` entries carry the argument and the rejected options, which is where the next reader
  looks; a dated ADR would restate them (design-docs skill: ADR only for a decision likely to be re-litigated).

## 2026-11-27 - Z9: the test binary is a second image of the module's objects (ASan now runs on test_graphics)

- **The defect.** `test_graphics` linked `vn::Graphics` AND compiled twelve of its private translation units into the
  same binary (the comment said the reason was Windows-only; nothing guarded it). Two definitions of every private
  class in one process: `ERROR: AddressSanitizer: odr-violation ... 'typeinfo name for
  vn::graphics::detail::SnapshotSource'` - one copy in `bin/test_graphics`, one in `libvnGraphicsd.so` - and the
  process aborts at LOAD, before a case runs. This retires the earlier note that "ASan on `test_graphics` is NOT
  runnable in this tree, so TSan carried the concurrency evidence" (2026-11-26): ASan runs now.
- **The rule, not the list.** `vn_add_library(<var> <ShortName> OBJECT_TARGET <objects_var>)` compiles the module's
  sources once into an object set named `<ShortName>Objects` and makes the shared library a shell that links it
  PRIVATE; `<objects_var>` receives the name. `tests/test_graphics` links `GraphicsObjects` (no `vn::` - that namespace
  is the installed package) and names no file: the module's own test
  is INSIDE the module, so one definition per process holds on every platform. `ADR-2026-11-27-a-module-test-links-the-
  modules-objects`; `graphics-architecture.md` 2.19 / C6 / D9.
- **Trap (measured).** An object set that feeds a shared object must be PIC:
  `relocation R_X86_64_TPOFF32 against ... FramePump::s_building_ ... local-exec is incompatible with -shared`. The
  helper now sets `POSITION_INDEPENDENT_CODE ON` on the object target (a shared library would have implied it).
- **Trap (cache).** The module's compile-time configuration must reach the OBJECT target, not only the shell: the object
  set is what compiles. `src/viz/graphics/CMakeLists.txt` sets `VN_GRAPHICS_VERSION` and the link libraries in one
  `foreach` over both images, and wires `vn_use_embedded_shaders` to the object set. `vn_add_library` now checks it at
  the end of the module's directory (a setting only the shell carries stops the configure), so the rule no longer
  depends on a reader remembering the loop.
- **Evidence.** `test_graphics` 687/687 in `build/`; `ldd build/bin/test_graphics` names no graphics library;
  `VN_ASAN_TARGET=test_graphics VN_ASAN_FILTER='*' scripts/asan_check.sh` → `RESULT: PASS` (687 cases);
  `scripts/tsan_check.sh` → 687/687, 0 warnings; `ctest -R 'test_graphics|test_vk'` 2/2 green.

## 2026-11-27 - Z7: a description is built once per revision, behind one lock

- **The defect.** `Geometry::description()` / `MaterialValues::description()` / `ShaderProgram::description()` were the
  same rule written three times by hand, and only the geometry copy had a lock (its comment records the 2026-11-16 TSan
  find). The other two compared and wrote `mutable` members raw, so two engines describing one program or one material
  could tear the cache member or build TWO values for one revision - two identities for one `(id, revision)`, which is
  the key the backend's tables use. TSan had named `ShaderProgram::description()` on 2026-11-24 and the reading then was
  "a race in the test"; it was the cache.
- **The rule (C22).** One type, `vn::graphics::detail::DescriptionCache<Description>` (SDK header, `detail` namespace -
  it is a private member of three public classes, not new vocabulary). `get(measure, build)` measures the source's
  revision, compares it with the cached value's own `revision()` and builds on a miss, ALL inside one `std::mutex`;
  `build` receives the measured revision, so the value's revision and the key cannot disagree. `peek(measure)` never
  builds. `Geometry`'s `shared_mutex` pair and `MaterialValues`' `described_`/`described_revision_` trio are deleted.
- **Trap.** The key must be measured INSIDE the lock: `MaterialInstance::revision()` resolves its parent's values on
  first read, so it WRITES. Measuring outside (the tempting shared fast path) races two readers inside `resolved()`
  before the cache is consulted. `MaterialInstance::parent_` is an `intrusive_ptr<Material>` (an asset), so the resolve
  chain is one level and never cycles.
- **Cost (measured).** Uncontended lock/unlock: `std::mutex` 2.8 ns vs `std::shared_mutex` shared 13.2 ns (20 M rounds,
  clang-23 -O2, 2026-11-27). The plain mutex is CHEAPER than the shared lock Geometry used, so the change is not a
  regression on the steady path; a describe happens per row at publication (`DrawListBake::refreshValues`), not per
  draw per frame.
- **Evidence.** `DescriptionCacheTest` (4 cases) - one build for 8 concurrent readers, a new revision is a new value,
  `peek` never builds, and one program + one material + one geometry described from 8 threads all give one identity;
  `test_graphics` 691/691; `scripts/tsan_check.sh` 691/691 with 0 warnings; ASan on `test_graphics` `RESULT: PASS`.
  `ADR-2026-11-27-a-description-is-built-once-behind-one-lock`; `graphics-threading.md` 2.4 / 2.14 / 2.16 / C22 / T41.

## 2026-11-27 - Z1 + Z2: a door is gated or locked, never neither

- **The defect (two doors).** The frame interval was stated (C20) but two ways into the engine's shared state stayed
  outside it, each because its mechanism was written for one caller: (a) `publish` / `unpublish` / `resolve` /
  `transientTarget` reached `detail::FrameResources`, whose own doc said "no synchronisation is needed", while the
  compile walks those same tables every frame - a `std::map` mutated during `seedFromHostBindings` is UB, not a
  refusal; (b) `bindPassContent` rewrote `PassDesc::content` ("the same one storage a plan writes and the compile
  reads") without the `beginPassTableChange` gate `applyPlan` takes, so one door answered `PlanRefusal::Busy` and the other
  answered nothing.
- **The rule (C23 + C20).** The image tables take ONE lock (`tables_mutex_`) in every verb a host can reach - lookup,
  insert, eviction, never across a device call - and the frame head COPIES the host's bindings (`beginFrame`), so the
  compile seeds, checks and resolves against one value while the host's `resolve` keeps answering the live table
  (compile side: `frameBindings()` / `resolveForFrame()`). The content bind takes the shape's gate and answers
  `ContentBindOutcome` (`Bound` / `NotRegistered` / `Refused`) - no `operator bool`, so every call site had to decide.
- **Trap (the two patches that look like the fix).** Locking the four named host verbs is not enough while
  `hostBindings()` hands out a reference into the locked container (a fifth door that makes the lock decorative) -
  and `recordPublication` must not return a pointer into `publications_` for the same reason; it answers the target
  the name served before, so the collision report reads its other half from a value. A `bool` refusal is the other
  patch: "not registered" and "retry between frames" are different moves.
- **Trap (release outside the lock).** A replaced or retired transient is told to the device AFTER the lock is dropped
  (`releaseRenderTarget` takes the backend's locks); under the lock it would nest the table's lock under the backend's,
  an order nothing else states.
- **Cost.** One plain `std::mutex` per verb, 2.8 ns uncontended (same measurement as C22's cache); a handful of verbs
  per frame (`recordPublication` per pass, `resolve` per declared input).
- **Evidence.** `FrameResourcesTest` (the head's value; 2000 rounds of a host publishing/withdrawing/resolving/reading
  transients against a compile); `PlanTest.AFrameRefusesAContentBindFromInsideItsOwnCompile`;
  `PlanTest.TwoPassesPublishingOneNameAreReportedAndTheLastOneServesIt` (the collision report had no case before);
  `test_graphics` 695/695; `scripts/tsan_check.sh` 695/695 with 0 warnings; ASan `RESULT: PASS`.
  `ADR-2026-11-27-a-door-is-gated-or-locked`; `graphics-threading.md` 2.16 / 2.18 / C20 / C23 / T42 / T43;
  `graphics-architecture.md` 2.7 (the three-state answer).

## 2026-11-27 - Z22: a take-back is accepted, never refused

- **The defect.** `SceneView::~SceneView` (and `~PassChain` for a one-off chain) ends by asking the engine to take back
  its rows (`clearOwnedBy` → `removePassesOwnedBy`), and that ask took the pass-table gate and was REFUSED while a frame
  records - with a diagnostic telling the caller to wait or to change passes between frames. A destructor can do
  neither: no later call, and waiting is a deadlock when the frame it is inside is the one destroying it. So the rows
  stayed with a dead `owner` and a dropped chain, and `removePass`'s per-pass backend release never ran. Reachable from
  the shipped host: threaded `SurfaceWindow` destroys the view right before the engine whose destructor stops the frame
  thread - closing a window during a frame is enough (review 19 `Z22`).
- **The rule (C24, 2.19).** A pass-table change divides by "can the caller retry?". `applyPlan` / `bindPassContent` are
  retryable → refused with a value + one report. `removePassesOwnedBy` is not → NEVER refused: between frames applied at
  once, while a frame records RECORDED (`PassTable::deferTakeBack`) and applied at the head of the next compile
  (before `compileFrame()` reads `entries_`), and by `shutdown()` after the pump stopped so it never outlives the engine.
  No `engine.pass.changed_during_frame` for this path - that sentence asks for a retry a destructor cannot make.
- **Trap (the patch that looks like the fix).** Deferring keyed by the OWNER ADDRESS is a new defect: `operator new`
  hands the next view the memory the last one freed, so a record that outlives its address by one frame deletes the
  rows of the object that registered second. `Entry::ticket` (monotonic, stamped by `insertEntry`, the only place a
  entry joins the table) + `next_ticket_` read under the same `phaseGate` a registration takes → the drain removes
  only rows older than the ask. Capturing the doomed passes AT the ask is impossible (reading the table there is the
  very race the gate prevents).
- **Trap (the queue's lock).** `deferred_take_backs_` is appended from a destructor on any thread and swapped by a drain
  inside a frame, so it has a leaf `std::mutex`; order `phaseGate` → `deferred_mutex_` on the append path, never the
  reverse; the drain holds it only across the swap and releases backend state after it.
- **What it costs nobody.** A frame already built keeps the shape it compiled (a pass holds camera/content/program/
  target by `intrusive_ptr`), so the dead owner's pass is drawn once more at most; the drain runs after `beginFrame`'s
  `waitIdle`, so no compiled frame still holds a `rptr` to a removed row. Cost: one vector append per dead owner
  (2.8 ns plain mutex) + one `swap` per frame.
- **Caveat, stated.** A row the SAME address updates IN PLACE after asking is still older than the ask and goes with it
  (a live owner that asks to be taken back and then re-declares is a contradiction, not a case).
- **Evidence.** `PlanTest.ATakeBackAskedInsideAFrameLandsOnTheNextFrame` (deferred, no refusal report, backend release
  at the next head), `PlanTest.ATakeBackThatWaitedLeavesRowsRegisteredAfterTheAskAlone` (the recycled address),
  `PlanTest.ATakeBackStillWaitingWhenTheEngineStopsIsApplied` (shutdown drains),
  `PlanTest.ATakeBackWhileAFrameIsAnsweredWaitsForTheNextHead` (threaded, the shipped host's order); `test_graphics`
  699/699; `scripts/tsan_check.sh` 699/699 with 0 warnings; ASan `RESULT: PASS`.
  `ADR-2026-11-27-a-take-back-is-accepted-never-refused`; `graphics-threading.md` 2.19 / C20 / C24 / T44;
  `graphics-architecture.md` 2.6 / 2.7.

## 2026-11-27 - Z21: a teardown is an interval entry, and a runner says where a job will run

- **The defect.** `RenderEngine::shutdown()` took no interval, so a diagnostic sink ON THE FRAME THREAD (where the vk
  backend reports a lost device) could tear the engine down under the frame it was inside. Worse, `FramePump::stop()`
  called from that thread could not join itself and returned before clearing `runner_`, while `live_` stayed true
  although the loop had exited: the pump still answered `threaded() == true`, the next `frame()` handed its job to a
  loop that had left, `has_request_` stayed set - `waitForFrame` timed out and the frame after blocked for ever in
  `beginFrame`'s `waitIdle`.
- **The rule (C25, 2.20).** `shutdown()` takes the lease `prepare()` takes (`FramePump::beginBuild`) and holds it across
  the whole teardown; a call from a frame body refuses with `engine.shutdown.refused_from_frame`, one from another host
  thread mid-build with `refused_in_flight` - once per episode, NOTHING torn down - and a frame ANSWERED on the thread is
  waited for and joined. `detail::FrameRunner` has ONE life fact (`State` Inline/Running/Stopping/Stopped);
  `stop()` publishes `Stopping` under the lock `submit` decides under BEFORE it returns (even from the frame thread, where
  the join belongs to somebody else), a job handed over just before the stop is still run, and `wait`/`waitIdle` answer
  from the job in flight. `FramePump::threaded()` publishes `runner->accepting()`.
- **Trap (a race the review's minimal patch would not have).** The loop's leave condition must be an ASKED-FOR stop
  (`Stopping`/`Stopped`), NOT "`state_ != Running`": the loop may already be waiting before its constructor publishes
  `Running`, and reading that window as a stop made the loop exit at birth. TSan caught it deterministically (the normal
  build passed, the instrumented one left the loop immediately); `wake`'s predicate now names the two leaving states.
- **Evidence.** `RenderEngineTest.AShutdownFromTheFrameThreadIsRefusedAndTheEngineKeepsRunning` (the sink case: refused
  once, the engine keeps driving and the next frame is answered - the wedge), `RenderEngineTest.ASecondThreadCannotShut
  TheEngineDownWhileAFrameIsBeingBuilt`, `FrameRunnerReentryTest.ARunnerAStopHasLeftRunsTheNextJobOnTheCaller`,
  `FramePumpTest.AStopAskedFromTheFrameThreadLeavesAnInlinePump`; `test_graphics` 703/703; `scripts/tsan_check.sh`
  703/703 with 0 warnings; ASan `RESULT: PASS`; `ctest` 31/31.
  `ADR-2026-11-27-a-teardown-is-an-interval-entry`; `graphics-threading.md` 2.17 / 2.20 / C25 / T45 / F10;
  `scripts/diagnostic_codes.txt` (two new codes).

## 2026-11-27 - Z11: a pass says whether it writes its target

- **The defect.** "Does this pass change the target it draws into" was answered three times by two rules. `schedulePasses`'
  `writes` lambda said `camera != nullptr && (content != nullptr || isClearEnabled())` with the comment "a clear is part of
  a draw, not a substitute for one", so a camera-less pass added NO producer edge while the backend recorded its clear
  (`target.begin` with its load ops); `recordProduced` and the wiring's `noteFilled` said
  `renderTarget() != nullptr`, i.e. a pass with a target fills it. A consumer of a camera-less clearing pass' target
  could therefore be ordered BEFORE the clear with nothing reported (the fill checks had already called the target
  filled), while a pass that announces nothing at all silenced its reader's `engine.pass.input_target_not_produced`.
- **The rule (2.16 / C9).** `RenderPass::writesTarget()` is the ONE answer: true when the entry the pass announces changes
  its target - a draw packet, OR an announced attachment policy (a clear is a write: the backend opens the pass' own load
  ops even with no packet). `describe()` fills the value and `passHasEffect(const PassDraw&)` already asked the same rule
  of it; the pair is pinned shape by shape. The scheduler's edge, `FrameResources::recordProduced` and the wiring's filler
  check all call `writesTarget()`; the `obj_cast<FullscreenPass>` branch and the `renderTarget() != nullptr` shortcut are
  deleted. `FullscreenPass` overrides it beside its `describe()`: no produced input in the declaration = nothing can
  resolve to be its source; past that gate, program AND camera, or a stated policy. `attachmentPolicy()` widened from
  private to protected so a subclass answers from the same rule.
- **Residual (N15).** The full-screen gate is a PREDICTION (the order is compiled before any input resolves): a
  full-screen pass whose declared input a producer does not fill this frame is a writer on paper and announces nothing -
  a superfluous edge (harmless) but the reader of its target goes unreported. `writesTarget()` may over-count, never
  under-count: an under-count is the wrong picture.
- **Test-shape consequence.** Every test that modeled "a writer" as `camera + target` now names content
  (`vn::test::emptySceneForTest()` in `tests/PlanTestSupport.hpp`): that shape announces nothing, which is what the
  corrected rule says. `RenderEngineTest.TheFrameValueIsEveryPassAndEveryDrawTheFrameRan` re-derives its run order -
  the camera-less pass it already contained now clears the target its composite samples, so it runs first.
- **Evidence.** `PassScheduleTest.TheWriterPredicateIsTheShapeOfTheAnnouncement` (7 shapes, declaration == announcement),
  `PassScheduleTest.AClearOnlyPassRunsBeforeTheConsumerThatSamplesItsTarget` (fails on the old lambda),
  `PlanTest.APassThatAnnouncesNothingDoesNotFillItsTarget` (fails on the old fill rule); `test_graphics` 706/706;
  `scripts/tsan_check.sh` 706/706 with 0 warnings; ASan `RESULT: PASS`; `ctest` 31/31.
  `ADR-2026-11-27-a-pass-says-whether-it-writes-its-target`; `graphics-rendering.md` 2.16 / C9 / N15 / F31 / T10;
  `graphics-architecture.md` 2.5.

## 2026-11-27 - Z12: a table entry holds its key, and ends when its share is the last

- **The defect.** `instance_streams` was the one content table that held NOTHING it was keyed by: the key was a
  `Buffer`'s address, the only version compared was `Buffer::revision()` (every fresh buffer starts at 0), and nothing
  but an explicit `releaseContent(Buffer)` ever removed an entry. Two facts followed: a `Buffer<float>` allocated at a
  recycled address at the same revision was served the previous object's GPU bytes (silently - the revision check
  passed, so only the picture was wrong); and every dropped buffer left a `VkBuffer` plus a pool slice for the session.
- **The rule (2.5 / N11).** `InstanceStream::source` holds the buffer its key is the address of, so the address is an
  identity (no later object can take it while the entry lives) and `revision` compares versions of ONE object - the
  rule `ADR-2026-11-09-address-keys-hold-the-object` already states and the geometry / program entries already follow.
  `ensureInstanceStream` takes the command's `BufferSlice`, so the share is GIVEN by its owner instead of invented from
  a borrowed reference.
- **The withdrawal.** Holding makes the cache an owner, so an entry ends two ways: the host's announcement, and the
  frame end where the cache's share is the last one (`Impl::sweepUnheldStreams` from `endFrame`, tested as
  `source->useCount() == 1`). One body (`withdrawInstanceStream`) serves both and ERASES the entry - the table's states
  are "held" and "absent", no placeholder. The parked act keeps the ENTRY (the park's `use_count` probe counts frames
  through that share) and the entry's source dies with the act.
- **Rejected (D9 / D10).** Hold-only (the review's own prescription) leaves the accumulation standing and makes it
  larger - the entry would pin the host's bytes too, and this table's host pattern rebuilds the instance buffer every
  frame with no verb to announce; a weak handle in `base/core` (a control block beside `RefCounted`'s in-object counter,
  and it does not answer two caches holding the same buffer); an id on `Buffer`; a TTL / LRU / byte cap (the SDK states
  the opposite rule); sweeping at table growth (quadratic in a frame that names many buffers for the first time).
- **Residuals.** A buffer two sessions' caches both hold is never swept by either (each sees a count of 2) - the
  announcement remains the way out. A GEOMETRY entry keeps the announcement-only rule: scene content's residency is the
  host's decision and its rows leave the tree, while a `Buffer` has no row that could say it is gone.
- **Evidence.** `VkBuiltinProgramTest.AnInstanceStreamHoldsItsBufferAndEndsWhenNobodyElseDoes` (the cache's share shows
  in `useCount()`; the stream leaves at a frame end with no announcement) and
  `ARecycledAddressDoesNotInheritThePreviousInstanceBytes` (the fresh buffer at the withdrawn address draws ITS matrix;
  under the old rule it drew the previous object's - the address search keeps its candidates alive, so the allocator's
  LIFO list is walked, and the case skips if no address comes back). `ADR-2026-11-27-a-held-entry-is-withdrawn-at-the-frames-end`;
  `vk-backend.md` 2.5 / N11 / D9 / D10 / T11 / F5 / 9.3; `graphics-content-lifecycle.md` 2.5 / 2.6; the backend guide.

## 2026-11-27 - Z6: a binding is keyed by the scene's identity, and it can be withdrawn

- **The defect.** The publication OVERRIDE had two holes. (a) `PublicationStore::bindSnapshot` always stored and
  `bindings_` had no erase path, so a host that bound once never saw that scene's later publications again - and the
  documented way to "clear" a binding was to bind an EMPTY handle, which means "draw nothing" (an empty picture), i.e.
  two different facts shared one spelling and the honest one did not exist. (b) The row was keyed by `const Scene*` and
  outlived the scene, so a `Scene` allocated at that address inherited the destroyed scene's picture, found before the
  fallback to `Scene::publishedSnapshot()` was ever reached.
- **Why it was not only a verb.** The source table (`publications_`) carries the same address key but not the defect:
  its key is `(scene, revision)` and `SceneSnapshotRef::revision` is a PROCESS-WIDE counter, so a recycled address never
  matches. That safety is an accident of a global counter, not a property of the key - so the fix is a key, not a
  comparison.
- **The rule (2.13 / 2.15 / N19).** `Scene` now carries a `SceneId` (`Id<SceneTag>`, i.e. a `Handle`) allocated at
  construction and released by its destructor, exactly as `Node` / `MaterialValues` / `ShaderProgram` do - the identity
  `ContentId.hpp` states content must carry because "an address is reused". Both tables of the publication channel key
  by it, so inheritance at a recycled address is impossible by construction.
- **The withdrawal.** `RenderEngine::unbindSnapshot(scene)` (and the store's verb) ends the override; a frame takes the
  scene's latest again. An empty handle KEEPS its one meaning - a bound picture that happens to be empty - because the
  review's alternative (empty handle = "no override") deletes a value a bake with nothing in it legitimately binds.
- **The end of the row.** A scene cannot announce its death (content never knows which engines bound it - `G2`), so
  `beginFrame` erases bindings whose handle answers gone (`ContentRegistry::alive`): the store's existing settle point,
  one registry read per bound scene per frame. A destroyed scene's publication is therefore not kept for the engine's
  life.
- **Rejected.** Add the verb only (leaves the inheritance); hold the scene alive in the binding (`intrusive_ptr<Scene>` -
  the engine becomes an owner of host content with no observable end); key by the bound publication's address (does not
  answer "is there an override FOR THIS SCENE", and a publication cannot name its scene); a private per-scene ticket (a
  second identity for content); announcing from `~Scene` (a back edge plus a destructor calling host code); stating the
  bind permanent (writes the defect into the contract). ADR options A-H.
- **Residuals.** A scene destroyed mid-build keeps its row until the next frame open (one frame of retention), and an
  engine that never opens a frame never settles. `publications_` rows need no liveness check (the revision is unique).
- **Evidence.** `PublicationStoreTest.ABindingOverridesTheScenesLatestPublication` (bind / empty bind / withdraw twice /
  re-bind), `PublicationStoreTest.ASceneAtARecycledAddressDoesNotInheritAnOverride` (storage a `Scene` occupies, built
  over by the next scene: it draws its OWN publication and the dead row leaves at the frame open - the same address is
  forced with placement new, so the case is deterministic in Debug, ASan and TSan),
  `FrameExpandTest.ABoundPublicationIsThePictureTheFrameDraws` (bind, publish, withdraw, the frame draws the scene's
  latest). `ADR-2026-11-27-a-binding-is-keyed-by-identity-and-can-be-withdrawn`; `graphics-threading.md` 2.13 / 2.15 /
  4.1 / 4.2 / N19 / T46; `graphics-frame-pipeline.md` F3 / 4 / 9.1; `graphics-architecture.md` 2.10; the graphics guide.

## 2026-11-27 - Z8 + Z10: a look is one verb, and a device only converts into it

- **The defect.** In `Mode::FirstPerson` the left-drag turned the view about the eye (`lookRotate`) while the arrow keys
  called `orbit()`, the TURNTABLE's verb - `apply()` put the eye back on the orbit sphere, so a keyboard "look" carried
  the eye round an arc of the orbit radius (the defect review 18 fixed for the drag, one device over). `F5` said the
  arrows travel: one mode, three statements, only the mouse matching its mode.
- **The cause is a missing verb, not a wrong sign.** Travel had three public verbs of its own
  (`moveForward` / `moveRight` / `moveUp`); the gaze had none, so the keyboard reached for the nearest angular verb,
  which belonged to the other metaphor. Two devices then each decided what "look" meant, and the page decided again.
- **The rule (2.10 / R5 / P7).** `OrbitCameraManipulator::look(deltaYaw, deltaPitch)` is the ONE look: yaw about the
  world up through the eye, then pitch about the resulting picture-right axis; the eye does not move and the target
  follows at the same eye distance (`C2`). A view along the world up has no pitch axis, so the step is refused WHOLE.
  The angles name the VIEW's rotation - positive yaw turns left, positive pitch looks up - while `orbit()`'s deltas stay
  the EYE's angles about the centre, and both say so in the header.
- **Devices only convert.** `lookRotate(dx, dy)` is now `look(-dx * drag_sensitivity_, -dy * drag_sensitivity_)` and
  nothing else; `onKeyDown`'s arrows are `look(±rotate_step_, 0)` / `look(0, ±rotate_step_)`. The left/right direction
  is unchanged; only the path changed (no arc).
- **Why `look()` is public.** A host that flies a camera programmatically had only `orbit()` for a gaze - the defect of
  this ADR offered to hosts. It is an ADDITION (no field added or moved, no signature changed), so a host built against
  the previous header links and runs unchanged and simply cannot call it until it recompiles.
- **Rejected.** Point the arrows at a private look (leaves hosts with `orbit()` only); arrows travel / look on the mouse
  only (gives `moveForward` two key sets and the gaze none, and a keyboard-only walkthrough loses its look); keep
  `orbit()` and fix the page only; a second look implementation for the keyboard; arrows that orbit in `Orbit` and look
  in `FirstPerson` (two meanings for one key set, no consumer); ship no key map at all (the travel map already ships).
  ADR options A-G.
- **Residuals.** A key step is per PRESS (a held key arrives as further platform repeats), so a smooth walk is a host's
  integration - stated, not hidden, and unchanged here.
- **Evidence.** `CameraManipulatorTest.AFirstPersonArrowKeyLooksAboutTheEyeWithoutTravelling` (eye fixed for every arrow;
  left/right and up/down are opposite steps of one turn; the target stays at the orbit distance);
  `AFirstPersonLookTurnsAboutTheEye` unchanged and still green. Mutation: arrows back on `orbit()` fails the case at its
  first assertion (the eye moved ~5 units for one key step). `ADR-2026-11-27-a-look-is-one-verb-whatever-the-device`;
  `graphics-navigation.md` 2.10 / F2 / F5 / 4 / R5 / P7 / D7 / T11 / 9.3; the graphics guide.

## 2026-11-27 - Z16: a graphics pipeline states two stages, and the builder is where that is required

- **The finding is half wrong, and the wrong half is its remedy.** `Z16` said a program with no vertex/fragment module is
  "cached as compiled" and the null handle reaches `vkCreateGraphicsPipelines`. The guards existed (`ensureContentPipeline`
  / `ensureFullscreenPipeline`, older than the review - `git log -S "a content program needs a vertex and a fragment
  stage"`), so the driver was never called invalidly. Its prescription - fail the PROGRAM ENTRY - would refuse a legal
  use: a fragment-only program IS a whole full-screen program (that path states the engine's vertex stage itself).
- **What was actually wrong (three things).** (1) The requirement was stated twice, in two ensure functions, with two
  sentences neither of which named the absent stage, and NOT at `buildPipeline` - the only place a module reaches
  `vkCreateGraphicsPipelines`. (2) A missing stage was reported as `vk.content.pipeline_refused` ("the driver refused the
  state") - a false sentence sending a host to blend/depth state. (3) `ensureProgram` `continue`d past a Compute stage, so
  a compute-only program was cached as compiled with no modules and reported as a missing GRAPHICS stage.
- **The rule (2.22 / C15 / P20).** A program is a VALUE, not a verdict: any stage list is legal (`clearStages()` then
  `addStage()`), and which stages a DRAW needs belongs to the draw. `buildPipeline` refuses a pair with a hole, names the
  stage, and answers `PipelineFailure` (StageMissing / DriverRefused); the two ensure guards are deleted. The planners map
  it to `vk.content.program_stage_missing` (new code) or their path's pipeline code.
- **No stage disappears silently.** A Compute stage is refused at the entry with `vk.content.program_refused` and a
  sentence saying this backend stages no compute program (M2 is where a compute pipeline states its own rule).
- **Rejected.** The review's entry verdict (refuses a legal full-screen draw for the session, and per-need verdicts would
  be two answers under one key); keeping the hole under `pipeline_refused` (false sentence); guard in the builder AND the
  two ensure functions (three statements); validating in the engine's compile (a layer that does not state a pipeline's
  stages answering for the API's requirement); refusing to describe a program without both stages (forbids a legal editing
  state); a `declaresStage()` query each caller must remember. ADR options A-G.
- **Residuals.** The refusal lands after the geometry upload (pipeline resolved last): one upload, once. Not an ABI
  change - three internal signatures, one new cause; one new code, nothing renamed.
- **Evidence.** `VkContentDrawTest.AProgramWithNoVertexStageIsRefusedAsAProgramFault` (the code, the sentence naming the
  stage, the clear picture), `AFragmentOnlyProgramIsAWholeFullScreenProgram` (the same program is complete for a
  full-screen pass - the case that fails under the review's shape), `AComputeStageIsRefusedRatherThanDropped`. Mutations:
  every pipeline failure as `pipeline_refused` -> first case red; entry failed on a missing vertex module -> second case
  red; builder guard removed -> the null handle reaches the driver and the draw is reported as a pipeline refusal.
  `ADR-2026-11-27-a-graphics-pipeline-states-two-stages`; `vk-backend.md` 2.22 / C15 / P20 / T12 / 9.3;
  `graphics-rendering.md` F20.

## 2026-11-27 - Z15: an upload is prepared, then recorded

- **The finding.** `ContentImages::recordUpload` recorded the `TRANSFER_DST` barrier FIRST and created one staging
  buffer per layer inside the copy loop, so a refusal on a later layer returned with the barrier and the earlier copies
  already recorded - and `viewFor`'s failure path then ran `destroyEntry` (an immediate `vkDestroyImage`) while the
  caller's command buffer named that image. The frame went on to SUBMIT it (`VUID-vkDestroyImage-image-01000`, or a
  use-after-free on a driver that does not check). `ensureFallback` had the same shape one step later: `vkCreateImageView`
  ran after the barrier, the copy and the second barrier.
- **The rule (2.23 / C16 / P21).** A command the driver already holds cannot be taken back, so the failure is removed
  from the recording phase instead of being paid for there. PREPARE (`prepareUpload`: one host-visible buffer holding
  every layer and mip + the region array; may fail, records nothing) then RECORD (`recordUpload`: two transitions, ONE
  `vkCmdCopyBufferToImage` carrying every region, `void` - nothing left to refuse). The stand-in creates its image,
  memory and VIEW before its copy (a view does not need content) and calls the same record verb.
- **Rejected.** Parking the failed entry through `releaseLater` (keeps "may fail halfway" as the function's contract and
  leaves a batch holding staging for a copy whose destination nobody publishes - D13); a per-upload secondary command
  buffer (a second object, and it cannot be un-recorded either); one staging buffer per layer built up front (N
  allocations, N mappings, N copy commands); a validate-then-allocate probe (still fails between the two walks).
- **The witness had to be a number.** This machine had no validation layer when the case was written, and a mutation
  recording the transition before the allocation left the first version of the case GREEN - the submitted destroyed image
  bothered nobody. Fix: the upload's barriers now carry the frame's `RecordingTally` (they were the one frame-path
  recorder no report counted), so `Device::recordingNumbers()` answers "a refused upload records nothing". Case reads a
  baseline frame with no upload and requires the refused frame to spend exactly the same; mutation -> red (one
  dependency, one barrier more). **Correction, measured after installing the layer** (`vulkan-validationlayers`
  1.4.341, user-local `~/.local/share/vulkan/explicit_layer.d`, 2026-11-27): the layer says NOTHING about this shape -
  the destroy precedes the submission, so its in-use check never sees the reference. Ordering defects of this kind have
  to be pinned by counters, not by the layer.
- **Evidence.** `VkResidencyTest.ARefusedTextureUploadRecordsNothingSoTheFrameNamesNoDestroyedImage` (21 MiB texture: its
  image fits the first 64 MiB device-local block, its staging exceeds the first 16 MiB host-visible one, so the refusal
  lands on the staging and nothing else). `test_vk` 236 passed / 1 skipped (no `VK_EXT_debug_utils`), 237 cases / 47
  suites. `ADR-2026-11-27-an-upload-is-prepared-then-recorded`; `vk-backend.md` 2.23 / C16 / P21 / T15 / D13 / 9.3.
- **Trap.** A texture's staging request is written for the whole upload now, so a cube map asks the pool for one block
  sized to the request instead of six small ones - the cost model is unchanged in bytes, and `MemoryTest` is where a
  future block-policy change would show it. The same shape needs ONE contiguous run: a large upload can be refused on a
  fragmented heap where six small requests would have fit, and `vk.memory.out_of_memory`'s "(largest run ...)" is how to
  tell that trade from a real shortage (`vk-backend.md` 2.23 / `P21`). A refused texture upload is also NOT remembered
  (no "this revision failed" field, unlike `InstanceStream::failed`): it is retried every frame the texture is bound,
  one `VkBuffer` create/destroy and one refused `vkAllocateMemory` each - Z13's asymmetry on the other fill.
  **Correction (2026-12-29, review 68 / T71 closed)**: a refused texture upload is now remembered per revision in
  `ContentImages::Impl::FailedUpload` and cleared by a new revision, `releaseTexture` or the unheld sweep.

## 2026-11-27 - the validation layer runs here, and the first thing it found was a fixture

- **Installed user-locally** (no root): `vulkan-validationlayers` 1.4.341 unpacked to
  `~/.local/share/vulkan/{layers,explicit_layer.d}` with the manifest's `library_path` made absolute; the loader searches
  `$XDG_DATA_HOME/vulkan`, so no environment variable is needed. `VkBackendTest` prints `validation=on`, `test_vk` is
  237/237 (the `VK_EXT_debug_utils` case stopped skipping), and the suite is now a real R1/T5 gate.
- **23 WARNINGs, one shape, all from `VkShadowTest`**: "vkCmdDraw(): Inside the fragment shader, it writes to output
  Location 0 but there is no VkRenderingInfo::pColorAttachments[0]". The PRODUCT was right - `ChainBuilder::buildShadowPass`
  states `PassDraw::program_override = depthOnlyProgram()` (a fragment stage that declares no output) - and the FIXTURE was
  wrong: `shadowFrame` and the full-screen case built their map pass without the override, so a depth-only pass drew the
  content's colour-writing program, the write was discarded, and the picture looked unchanged. Fixed by one fixture helper
  (`ShadowTest::useDepthProgram`) used by all three map-pass sites, and the case that collects driver messages now
  asserts NONE arrive instead of tolerating warnings. Measured after: **0 layer messages across the suite**.
- **Lesson.** A validation message about a pass' PROGRAM is usually a statement about the frame, not the backend: ask
  which program the pass actually bound before touching the backend. And a tolerance comment ("a WARNING is expected
  here") is a defect marker - if it is expected, the fixture is modelling a shape the product never produces.

## 2026-11-27 - Z19 + Z20: a failed frame answers for itself

- **The finding.** Two answers a frame that did not run gave were not its own. `rewindUnrunFrame` gave the acquired
  image back (clearing `recording.window_acquired`) BEFORE the present block read that same flag, so the
  `completed ? present() : PresentOutcome::Lost` branch was unreachable and every failed window frame answered
  `Skipped` - the answer for "there was nothing to present". And every `books.timing` reset sat inside
  `if (completed)`, so a frame whose submit or fence failed reported the PREVIOUS sampled frame's GPU time and
  per-pass costs. The second was a code path behind its own written contract (`N7`).
- **The rule (2.24 / C17 / P22 / N7 / D14).** One flag was answering two questions - "is the presentation engine's
  image still owed back" (the HOLD) and "did this frame promise the surface a picture" (the PROMISE) - and the failure
  path has to clear the first. Split: `window_acquired` (cleared by the give-back) and `picture_owed` (set with the
  acquire, cleared only by the next frame's `clear()`). The answer is ONE function both non-presenting exits call,
  `FrameRecording::unrunOutcome()` -> `Lost` when the promise was made, else `Skipped`; the give-back became one method
  on the same value (`FrameRecording::giveBackWindowImage`), which also absorbed the copy `claimPasses` kept. The device
  time needed no failure path: `books.timing.reset()` moved to the frame's START, so `N7` holds by construction and the
  two inner resets were deleted.
- **A third branch the review did not name.** With the answer read from the promise, the `vkBeginCommandBuffer` and
  `vkEndCommandBuffer` failure paths - which returned `Skipped` - answer `Lost` too, because they hold the image and the
  picture never arrived. `Skipped` is left to a frame with no presenter, and to a walk that claimed no pass (there the
  give-back WITHDRAWS the promise: answering `Lost` would buy a device wait per frame for a content defect a rebuild
  cannot fix).
- **Evidence.** `VkWindowPresentTest.AFrameWhoseSubmitIsRefusedAnswersLostAndTheNextOnePresents` (its assertion read
  `Skipped` - the defect itself, under a comment that already said `Lost`) and `VkDeviceClockTest.AFrameReportsItsDeviceTime`
  (a `Device::refuseNextSubmit` frame between two frames: the refused one answers DISENGAGED). Mutations, both run:
  reading `window_acquired` again -> first case red (0x01 Skipped instead of 0x02 Lost); resets back inside
  `if (completed)` -> only the new timing assertion red. `test_vk` 237/237, `test_graphics` 710/710, 0 driver messages.
- **Trap.** A comment that states the intended answer immediately above an assertion that pins the actual one is the
  signature of this class: the branch reads correctly because it is well formed and UNREACHABLE. And "clear the flag
  where you return the resource" is only safe when the flag answers the resource question alone.

## 2026-11-27 - review 19's host half (`Z17` + `Z18`) is DECLINED, not pending

- **The decision.** The owner declined both, so the review's proposed order is complete: nothing in
  `research/graphics-2026-11-27-review-19.md` is waiting for a batch. Do not re-open either without an owner decision -
  they are known, named and costed, not oversights, and a later round that "finds" them again has found nothing new.
- **What stays true in the tree.** A release the surface never sees (window deactivated mid-drag, a platform window
  recreated through `setWindowHandle`) leaves `held_buttons` set and the manipulator's `drag_` non-None, so every later
  hover steers the camera and repaints: `handleDestroyed` clears no capture, `event()`'s switch has no focus-out case,
  and `InputRouter` sends every button-less event to `onMouseMove` whatever the manipulator believes. And
  `SurfaceWindow`'s attach wait (`:744`) and first-picture wait (`:915`) keep the engine's default five seconds with a
  `(void)`: a hung device freezes the GUI once per attach and once per first frame.
- **What the corpus now says.** `graphics-frame-pipeline.md` 3.6 states the 250 ms bound as
  `SceneView::applySurfaceGeometry`'s ALONE - it is the one application-thread wait with a continuation (the next
  surface event re-applies the resize), while an attach cannot proceed past its wait without doing what the wait exists
  to prevent. The sentence used to claim the bound for all three sites, which the tree never did: that over-claim, not
  the missing timeout, is what a declined `Z18` still had to fix.
- **Symptom -> cause map for the next reader.** A camera that turns on pure hover after a window loses focus, or after
  the dock reparents itself, is `Z17` (a press whose release never arrived), not a manipulator bug and not a routing
  bug.

## 2026-11-28 - V2 + Y8: a normal is not a position (inverse transpose, one fragment, both content stages)

- **The defect.** Both content vertex stages handed the shading `mat3(model_view) * normal`. That is the normal transform
  only for a rigid or uniformly scaled placement, and a non-uniform one is legal (`PositionAttitudeTransform`'s scale
  VECTOR, a shear from a non-uniform parent, an instance matrix). Measured with a probe fragment writing
  `abs(normalize(vn_view_normal))`: a y-stretch of 16 turned `(0, 0.707, 0.707)` into `(0, 0.998, 0.062)`; the correct
  answer is `(0, 0.062, 0.998)` - the surface was lit from the wrong side of the stretched axis, silently.
- **The rule and its home.** `shaders/vine_normal.glsl` holds `vnTransformNormal(mat4 model_view, vec3 normal)` =
  `transpose(inverse(mat3(model_view))) * normal`; `builtin_forward.vert` and `builtin_gbuffer.vert` include it and call
  it with the COMBINED matrix (`vn_pc.modelView [× vn_InstanceModel]`), so an instanced non-uniform scale needs no second
  path. The depth stage reads no normal and does not include it. The local was renamed `vn_model` -> `vn_model_view`
  (it always held `view * model`).
- **Why not a CPU normal matrix.** It cannot serve an instanced draw - the instance matrix is per-instance data and never
  reaches the per-draw packing - so it would have been two rules. Cost of the chosen rule: one 3x3 inverse per vertex of
  those two stages (stated in `graphics-material.md` 2.12 / N7).
- **Y8's other half (doc truth, no ABI change).** `VineDrawBlock::model` is the one place the world model is published
  (the push range carries `view * model` only): a host stage that declares the block reads it, and NO built-in stage does.
  `vine_params.glsl` no longer says "the host rewrites" it; `ShaderAbi.hpp` states the contract. Removing the member
  (80 -> 16 bytes) is an ABI decision for a later batch, recorded as a rejected option - not a per-frame saving invented
  now.
- **Witnesses.** `VkContentDrawTest.ANonUniformlyScaledDrawTransformsItsNormalByTheInverseTranspose` drives the SHIPPED
  forward vertex stage (taken from `forwardProgram()->stages()`, not copied) with a probe fragment and reads three
  placements: y-stretch `(0,16,254)` (defect: `(0,255,16)`), stretch behind a 30-degree turn `(0,113,228)` (defect:
  `(0,212,141)`; plain inverse: `(0,58,248)`), rigid `(0,66,246)` (unchanged by the fix).
  `EmbeddedShadersTest.TheContentVertexStagesTransformNormalsThroughTheOneFragment` pins that both stages carry the one
  function and neither spells `vn_view_normal = mat3(`. `scripts/vn_shader_check.sh` covers the new fragment's include
  matrix.
- **Trap (paid for once in this batch).** `for (const ShaderStage& s : forwardProgram()->stages())` walks a span into a
  temporary that dies before the loop body: the program reported "declares no vertex stage". Hold the
  `intrusive_ptr` for the walk. Same class as "zero-copy borrow: who still holds it at the consuming moment".
- **Docs.** `ADR-2026-11-28-the-normal-transform-is-the-inverse-transpose.md`; `graphics-material.md` 2.12 / F12 / C7 /
  R5 / N7 / T8; `graphics-shader-params.md` §2.2 / §2.8.

## 2026-11-28 - V4: no stage derives a normal, and four documents said one did

- **The finding (review 11 `V4`, still open in review 18).** `Geometry::setNormals` said "when unset the renderer
  derives normals from the positions"; `VertexAttribute::Normal` said "derived when the geometry authors none";
  `loadMerged` dropped a partial normal array WHOLE on the strength of that promise ("an absent channel already means
  derive them from the geometry to the renderer"). No stage derives one, in any layer.
- **What the tree actually does.** The built-in SMOOTH stages read location 1; a geometry that authors none does not
  put location 1 in the pipeline's vertex layout, so the stage reads undefined values. The FLAT program derives the
  face normal from screen-space derivatives of the view position and needs no channel. `aiProcess_GenNormals` is
  where the common import path really gets its normals, and a merged mesh whose meshes do not all provide them ends
  with none - the silent case.
- **The fix (documentation and comments only, no code).** `Geometry.hpp` / `ShaderAbi.hpp` / `MeshLoader.hpp` /
  `MeshLoader.cpp` now state the contract; `graphics-geometry.md` F28's contract bullets lost the retired
  `StreamUploads` vocabulary (a "shared binding cache" keyed by buffer+revision+offset+length and a "derived normal
  cache") and describe the shipped rule: the entry holds the `GeometryDescription`, a stream records the buffer and
  the revision its bytes came from (`detachStaleStreams`), a segment change is a new description, and an unstated
  channel is simply absent - nothing is invented.
- **Recorded, not built.** Backlog `T76`: a missing-normal fallback (derive per geometry from positions+indices, one
  owner on the geometry side, or refuse/report a smooth draw whose normal input is absent). Trigger: the first
  imported model without normals, or the first host-built geometry drawn with the default preset.
- **Also confirmed closed from review 18's table** (no work left): `V1` (Z-up and no conversion settled by `Y6`);
  `V3`'s documentation half (the §9.2 trigger now names the INSTANCE limit, and a mirrored NODE is served); `V6` (the
  shadow's clip sentence now says -1..+1); `V10` (the sort-key comment says "growing away from the eye" since
  `118e585b`). **Still open and needing the OWNER's decision**: `V5` (camera validation / named refusals), `V7` (light
  falloff unit), `V8` (shadow bias), `V9` (Mask threshold multiplied by opacity).
- **Gates.** Comments and `.ai` only; no behavioural change, so no build or suite was run. Doc gates 0/0/0/0.

## 2026-11-28 - review 21 §6 closed: the sweep anchors on the share, not on the driver

- **The open item.** Review 21 §6: the frame-end sweep runs at one driver's frame end while another driver may be
  recording; "safe by construction (the recording driver holds the description)" had no case.
- **The witness.** `VkMultiSessionTest.AFrameEndBesideARecordingDriverKeepsTheContentThatDriverNames`: driver B is held
  inside its record by a refused packet (the `ContentSkipped` sink), the host drops the geometry handle, driver A's
  frame ends run the sweep (the geometry row stays at 2 live, twice), then B finishes (the picture is still red - it
  kept what it resolved) and the next frame end takes the row to 0 with its bytes. `rowOf` in the file reads the ledger
  row a report carries.
- **Mutations.** Withdraw regardless of the share (`<= 1U` -> `< 100U`): red at the FIRST residency assertion, because
  even the warm-up frame's own draw list names the revision - a steady state pays the re-upload too. Geometry sweep
  off: red at the tail only (`gone->live` 2, bytes 48 == 48). Both arms restored by reverse patch.
- **Docs.** `graphics-content-lifecycle.md` §2.10 sentence + T13; `vk-backend.md` 2.25 + T17.
- **Gate.** `test_vk` 242/242 (was 241); no other suite touched (the backend source was restored).

## 2026-11-28 - peer probe of the sampler path: the mip model was right, and the trap is OpenGL's

- **What was asked.** Iterate against industry practice: the SDK's `Sampler` states `min_filter` and `mipmap_mode` as
  two axes plus `min_lod` / `max_lod` / `lod_bias` - WebGPU's shape - and the hypothesis was that the backend's
  `info.minFilter = filterOf(sampler.min_filter)` (a plain `VK_FILTER_LINEAR`) silently disabled mip selection, the way
  OpenGL's `GL_LINEAR` does. **The witness refuted it before any "fix" was written**: the new case passed against the
  unchanged mapping.
- **The rule that settles it (Vulkan spec, `chapters/samplers.adoc` "Mapping of OpenGL to Vulkan Filter Modes").**
  `minFilter` and `mipmapMode` COMPOSE: `VK_FILTER_LINEAR` + `MIPMAP_MODE_NEAREST` corresponds to
  `GL_LINEAR_MIPMAP_NEAREST`, and the spec says there is no Vulkan spelling of plain `GL_LINEAR`/`GL_NEAREST` -
  Vulkan always mip-selects, level chosen by `mipmapMode` and `[minLod, maxLod]`, `minFilter` filtering only WITHIN a
  level. So the backend's base-spelling mapping is correct and a `VK_FILTER_*_MIPMAP_*` value would state the mip half
  twice. `maxLod = 0` pins the base level (spec: always-magnification, so the MAG filter applies - not "min filter at
  level 0").
- **Trap for the next round.** The GL model (one enum carrying both axes) is the wrong mental model for Vulkan, and it
  produces a very plausible false finding. Rust/wgpu's `sampler` model is the same two-axis one the SDK uses.
- **What landed (no behaviour change).** `VkContentDrawTest.ASamplerReadsTheMipLevelItsLodClampNames`: a 2-level image
  (level 1 green, base red), `min_lod = max_lod = 1` reads green, the control (`max_lod = 0`) reads red; dropping the
  LOD range from `samplerFor` reddens the first assertion (mutation run and restored; backend diff empty). A comment in
  `samplerFor` and `vk-backend.md` §3.1.7 F7 + T18 state the composition rule so nobody "corrects" the mapping later.
- **Gate.** `test_vk` 243/243 (was 242).

## 2026-11-28 - review 24: the abstraction surface maps to the peers, and one conversion answers too little

- **What the round asked.** One question per public abstraction: which peer-engine shape answers the same question,
  and where do we differ? Peers: wgpu (device/queue), Diligent (`IRenderDevice` + `IDeviceContext`), Filament
  (Engine/Renderer/View, Material/MaterialInstance), three.js (renderer/scene/camera), assimp (import errors).
- **Verdicts (all "already stated"):** device/driver are separate contracts with a stateless aggregate
  (`RenderBackend` adds only a destructor); the composition root keeps only composition (2.8's `detail::` mechanisms);
  a frame is a declared value (2.2); a view is a value with a per-window `SceneView` controller (2.13); a material is
  the Filament split plus a revision identity; ownership is one four-spelling vocabulary in `graphics_global.hpp`.
- **The one finding (`T77`).** `sceneFromModel` counts skipped meshes/nodes, `geometryFromShape` answers null for an
  unconvertible kind AND for malformed data alike - peers name the dropped item and the cause (assimp
  `aiGetErrorString`; glTF loaders warn by name). Trigger: a host that reports an import to its user. No fix now
  (no consumer).
- **Landed.** `RenderBackend.hpp` now includes only the two contracts it composes (the pass model / frame value /
  window target / diagnostics arrive through them); the class note states the rule. No semantics: `test_graphics`
  714/714, `test_vk` 243/243, include hygiene 0/1174.
- **Trap.** Do not read "the aggregate exists" as "the contracts are merged": they are separate types, and the
  factory's inability to return a device alone is `T32`'s trigger, not a defect of the aggregate.

## 2026-11-28 - review 25: the backend's unit map, and two limits answered wider than the device

- **What the round did.** Wrote the backend's concept map down (unit -> fact -> state -> lock) and checked every
  public promise (a `Capabilities` limit, a diagnostic cause, a plan value) at the unit that owns the fact.
- **B1 (fixed, witnessed).** The colour-attachment refusal compared against the API's `kMaxColorAttachments` (8), not
  the device's `maxColorAttachments` - which Vulkan only guarantees to be 4. A 5..8-attachment target on a 4-max
  device passed the check and reached `VkRenderingInfo` with an invalid count (and the recorder's array is 8 wide).
  `TargetTable::Limits::max_color_attachments` now carries the device answer and the ceiling is `min(device, 8)`; the
  message and `DiagnosticLimit` name the request against the applied ceiling.
  Witness: `VkContentTargetTest.ATargetAboveTheReportedColourAttachmentLimitIsRefusedNotDrawn` (reported limit + 1
  attachments; one `vk.target.too_many_colors`, `requested/supported` pair, readback NotReady). Mutation: ceiling +1
  -> the target is accepted and the case reddens at the refusal assertion.
- **B2 (fixed, un-witnessable here).** `max_line_width` answered `lineWidthRange[1]` without the `wideLines` gate -
  a limit is only reachable with the feature that legalises it (`max_anisotropy` already followed that rule). Now
  `wideLines ? range : 1`. lavapipe offers the feature, so no case can produce the old answer on this machine.
- **B3 (recorded, `T78`).** A point size has a state, a feature (`largePoints`) and no limit/clamp -
  `Capabilities::Limits` reports the other two rasterisation ceilings. Trigger: a point-drawing host with a
  user-chosen size (T23's viewer); the cost is a `Capabilities` field (ABI bump).
- **Trap.** `makeTarget(N)` with N above the device ceiling became an ACCEPTED target under the mutation and the
  frame still answered `Skipped` - the failure was the missing refusal, not an observable crash. Do not read
  "the frame ran" as "the target was fine".
- **Gates.** `test_vk` 244/244, `test_graphics` 714/714; doc gates 0/0/0/0.

## 2026-11-28 - review 26: the layout question had one answer for the barrier and a second spelling everywhere else

- **The seam.** Review 25 §6 named `BarrierPlan` vs `DynamicRendering`; asked as ONE question - "which layout does this
  image hold at this point". Census: the rendering attachment info (`imageLayout` / `resolveImageLayout`), two
  descriptor kinds, two copy commands and four creation `initialLayout`s each spelled a raw `VK_IMAGE_LAYOUT_*` - 14
  places in 7 files, every one equal to a table row, nothing keeping them equal.
- **Landed.** every consumer reads the table's `.layout` (`stateOf` / `transferReadState()` / `transferWriteState()`),
  and a repeated consumer (a draw's five texture slots) takes it once;
  `BarrierBatch::order` (append a barrier even between identical usages, never write a record) is the dependency-only
  verb, `move` = record check + `order` + write-back, and `beginRendering` states the pass' entry through one batch
  (`order` per role, one `flush`) - the recorder builds no barriers itself any more. `ReadbackStaging::recordCopy`
  takes the caller's `transferReadState().layout` (the unit stays seam-free, C10 / E2).
- **Gate.** `scripts/check_vk_layout_literals.py` (ctest `vk_layout_literals`): no `VK_IMAGE_LAYOUT_*` outside
  `BarrierPlan.{hpp,cpp}`, and the table must still state all seven rows (a rename cannot silence it). Mutation: a
  probe literal in `FrameScratch.cpp` reddens it (1 finding); removing it restores 0.
- **Witness.** `BarrierPlanTest.ABatchOrdersASameStateBarrierButOnlyMovesAChangedOne` (pure: an equal record = move
  false, `order` appends anyway, a full batch refuses and writes no record);
  `APassEntryIsOneDependencyWhateverItWrites` guards the batch path on a device. Mutation: `order` refusing the
  identical-state pair reddens exactly that case (1/8 in `BarrierPlanTest`); reverse patch restored byte-identical.
- **Trap.** "The one place" written in a header is a claim, not a rule: it was true for barriers and false for 14
  other consumers until the gate made the grep the judge. When a page says ONE PLACE, grep the spelling it names -
  the consumers that restate it are usually in files the claiming header never had to include. Second trap, same
  batch: marking a header-declared / .cpp-defined function `constexpr` makes it `inline` with no definition in the
  callers - 19 `-Wundefined-inline` and a link error; drop the property, do not move the table for it.
- **Next.** The binding numbers: the set layouts (FrameScratch), the shader ABI and the descriptor writes each spell
  "1 = textures, 6 = lights, 7/8 = the shadow pair" - three files, one question, and a mismatch is a VUID rather than
  a compile error.
- **Gates.** `test_vk` 245/245, `test_graphics` 714/714; doc gates 0/0/0/0; `vk_layout_literals` 0.

## 2026-11-28 - review 27: the binding numbers had already drifted (the SDK promised 5/6, the code did 7/8)

- **The seam.** Review 26 §6 named the binding numbers. One question - "which (set, binding) is each descriptor slot" -
  answered in six places: ContentAbi.hpp (only 3 of the numbers), ContentCaches' set layouts (literals 0, 1+slot, 6,
  set1's 0), FrameScratch's writes (0, 1, 6), ContentDraw's offset-order comment (digits), the shipped GLSL
  (vine_params / vine_alpha / vine_material), and BuiltinShaders.cpp's `shadowBindings(0u, 7u, ...)` calls.
- **The drift was real, in prose first.** `BuiltinShaders.hpp` documented the shadowed deferred program's map at
  binding 5 and its block at 6 while every piece of code said 7/8. A reader following that sentence would sample the
  depth slot as a shadow map. (The code copies agreed with each other only because they were written once.)
- **Landed.** `ContentAbi.hpp` is the complete table (`kContentSet`, `kMaterialBinding`, `kTextureBindingBase`,
  `kTextureSlots`, `kLightsBinding`, `kShadowMapBinding`, `kShadowBlockBinding`, `kFullscreenSamplerBindingBase`,
  `kFullscreenSamplerBindings`, `kDrawSet`, `kDrawBinding`) + three `static_assert` guards (slots fit before lights;
  block == map + 1, which the engine's generator states; full-screen samplers end before lights). ContentCaches and
  FrameScratch read only the table; ContentDraw's offset comments cite names; the SDK doc states 7/8.
- **Gate.** `scripts/check_vk_bindings.py` (ctest `vk_bindings`): parses the constants from ContentAbi.hpp and the slot
  order from MaterialValues.hpp, then compares `vine_params.glsl`'s three blocks, every `vn_<slot>Map` sampler, and
  BuiltinShaders.cpp's `shadowBindings(...)` call - never restating a number, and a missing constant/block/slot/call
  is a finding too. Mutation: lights 6->5 in vine_params + generator 7u->5u => 2 findings, restored byte-identical
  (`git diff` empty for both files).
- **Trap.** Do not "solve" a cross-language number by injecting `#define`s from C++ into the GLSL: the shipped shaders
  must compile STANDALONE (vn_shader_check.sh), so a backend preamble would make them backend-only. The honest fix is
  one C++ home + a gate that reads both sides.
- **What stays.** The recorder's `pDynamicOffsets` arrays are hand-ordered: Vulkan matches offsets by order, both sets
  use binding 0, so a table-driven loop needs (set, binding) pairs plus a switch - more machinery than the array.
- **Gates.** `test_vk` 245/245, `test_graphics` 714/714, `vk_bindings`/`vk_layout_literals`/`vk_exposure` green, build
  0 warnings, doc gates 0/0/0/0.
- **Next.** "What is this device's limit": VkPhysicalDeviceLimits -> Capabilities::Limits -> TargetTable::Limits ->
  DynamicRendering's stack arrays; three owners and a trust assumption, one question.

## 2026-11-28 - review 28: the extent ceiling was read by nobody, and a default was the API ceiling

- **The seam.** Review 27 §5 named "what is this device's limit". Four parties answered: `VkPhysicalDeviceLimits` (the
  driver), `Capabilities::Limits` (the SDK answer), `TargetTable::Limits` (its copy of the sample set + colour ceiling)
  and `DynamicRendering`'s stack arrays (trusting the API cap of 8).
- **Finding A1 (live).** `createAttachments` refused only `<= 0` extents and more than 8 colours: a target wider than
  `maxImageDimension2D` (llvmpipe here: 16384) reached `vkCreateImage` - VUID-VkImageCreateInfo-extent-00944 - and a
  driver refusal surfaced as `vk.target.build_failed` "see the memory report" (wrong cause). Industry keeps the request
  at the object's own seam: wgpu validates `size` against `limits.max_texture_dimension_2d` at `create_texture`,
  Diligent validates `TextureDesc` against `DeviceProperties::MaxTexture2DDimension`, and Vulkan's own table has a
  Minimum column (4096 / 4) beside the Maximum one (8) - two different facts.
- **Landed.** `Capabilities::limits.max_target_extent` = min(maxImageDimension2D, maxFramebufferWidth/Height,
  maxViewportDimensions[0..1]), read once in `Device::initialize`; `TargetTable::Limits` gained it; `ensure` refuses
  above it (`vk.target.extent_above_limit`, one episode, `DiagnosticLimit{requested, supported}`) before any
  `vkCreateImage`; `RenderTarget::setSize` points at it.
- **Finding A2 (latent).** `TargetTable::Limits::max_color_attachments` defaulted to the API's 8 while its own comment
  said the API ceiling is "never a substitute"; `close()` resets to that default, so the next opener that forgot the
  field could accept 5..8 attachments on a 4-attachment device - the defect review 25 B1 fixed, reachable again. The
  defaults are now Vulkan's FLOORS (4 attachments, 4096 extent). WebGPU's `Limits::default()` is the base set every
  adapter supports - same rule.
- **Finding A3 (cross-check).** Two limits sit under the device floor and need no ask; now stated as `static_assert`s in
  `ContentAbi.hpp`: push range 128 B (`maxPushConstantsSize` floor 128), samplers `kTextureSlots + 1 <= 16` (floor 16).
- **Witness.** `VkContentTargetTest.ATargetAboveTheReportedExtentLimitIsRefusedNotDrawn` reads the REPORTED ceiling and
  declares ceiling + 1 -> holds on any device; asserts one diagnostic, requested/supported, readback NotReady.
  Mutation: `widest_extent > ceiling` -> `> ceiling + 1` reddens exactly that case; restored byte-identical, 246/246.
- **Trap.** A default value in an "internal" limits struct is still an ANSWER: a table opened without the device's
  number literally accepted what the device may not serve. When a struct states a ceiling, its default must come from
  the spec's Minimum column, never the Maximum.
- **Not fixed, recorded.** The sample and borrow refusals use `UnsupportedRequest` while `TargetBuildFailed`'s
  definition ("an off-screen RenderTarget could not be built") covers them; six cases count that category, so aligning
  it is a host-visible contract change and its own decision.
- **Gates.** `test_vk` 246/246, `test_graphics` 714/714, `vk_bindings` / `vk_layout_literals` / `vk_exposure` green,
  diagnostics 115/115 codes, doc gates 0/0/0/0, build 0 warnings.
- **Next.** The same question one layer up: "what does the SURFACE allow" - `VkSurfaceCapabilitiesKHR`'s
  currentExtent / min-maxImageExtent / imageCount / supportedUsageFlags against what `WindowTarget` asks for.

## 2026-11-28 - review 29: the surface's answers, and the two we assumed

- **The seam.** Review 28 §6 named "what does the SURFACE allow". The swapchain request has seven fields a surface
  answers; five were resolved inline in `createSwapchain` (extent, count, composite, format preference, transform), one
  was never asked and one legal answer was passed through.
- **Finding S1 (live).** `info.imageUsage = COLOR_ATTACHMENT` without consulting `supportedUsageFlags`
  (VUID-VkSwapchainCreateInfoKHR-imageUsage-01276): a surface whose images are not colour attachments has no window
  target, and the fact arrived as `vkCreateSwapchainKHR` failing with "refused the window's surface" - a sentence
  naming no cause.
- **Finding S2 (live).** `chooseSurfaceFormat` returned the format list's first entry verbatim, and one legal entry is
  `VK_FORMAT_UNDEFINED` ("the application chooses"), which `imageFormat` may not be (VUID-01273). Substituted with the
  classic `B8G8R8A8_UNORM` + `SRGB_NONLINEAR` pair, the same fallback vk-bootstrap uses.
- **Landed.** `surfaceSwapchain(capabilities, formats, w, h)` (pure function, `WindowTarget.hpp/.cpp`) resolves the
  answers into `SurfaceSwapchain{ format, extent, image_count, composite_alpha, refusal }` with
  `SurfaceRefusal { None, NoFormats, ZeroExtent, NoColorUsage }`; `createSwapchain` fills `VkSwapchainCreateInfoKHR` from
  the value and maps a refusal to its sentence. `chooseSurfaceFormat` and the inline derivation are gone.
- **Witness.** `test_vk/WindowSurfaceTest.cpp` (8 synthetic cases, no window needed): the surface's own extent, the
  free-surface clamp into min/maxImageExtent, the minImageCount+1 cap, the sRGB preference, the sentinel substitution,
  the composite fallback, and the three refusals. Mutations: usage check neutered -> exactly that case red; sentinel
  substitution gated to >1 entries -> exactly that case red; both restored byte-identical.
- **Trap.** Every field of an API create-info struct that the platform ANSWERS is a VUID waiting if the code assumes it:
  the review's two findings are exactly the spec's two VUIDs for this struct, and both had been invisible because
  desktop surfaces always say "yes". A pure resolution function is what lets a test produce the answers hardware never
  gives.
- **What stays.** FIFO (guaranteed), `preTransform = currentTransform` (the transform the engine applies),
  `imageArrayLayers = 1` (guaranteed >= 1), `oldSwapchain = NULL` after a device idle (the deliberate stall a resize
  pays), and one usage bit (window pixels are read through the platform capture, never a transfer).
- **Flake recorded (T79).** `VkPassTimingTest.AHeavyPassReportsMoreTimeThanACheapOne` went red twice in five sequential
  full-suite runs in a loaded window; 20/20 lone, 3/3 quiet full and 10/10 under 8-way CPU load were green. Unrelated
  to this seam; the backlog entry says capture the failing numbers before touching the threshold.
- **Gates.** `test_vk` 254/254 (48 suites), `test_graphics` 714/714, `VkWindowPresentTest` 7/7, static gates 0, build
  0 warnings.
- **Next.** "What do the QUEUE FAMILY properties allow": `timestampValidBits` (never read - a family with 0 valid bits
  makes every timestamp query result undefined), `minImageTransferGranularity`, the family flags.

## 2026-11-28 - review 30: the clock asked the device, not the queue family

- **Landed.** The chosen family's `timestampValidBits` is read where the family is chosen (`Candidate::timestamp_valid_bits`
  -> `Impl::timestamp_valid_bits`), and `queueWritesTimestamps(bits, period)` (`DeviceChoice.hpp`, `>= 36 && period > 0`)
  decides BOTH the timestamp query pool and `GpuTimings`. Before: both read the device-wide `timestampComputeAndGraphics`,
  so a mixed device whose chosen graphics family supports timestamps kept `FrameTiming` DISENGAGED and the feature off.
- **Why 36, not >0.** Vulkan defines `timestampValidBits` as 0 or 36..64 ("The valid range for the count is 36 to 64
  bits, or a value of 0"); wgpu spells the same rule with the same comment. A sub-36 count is not a legal answer, and a
  clock wrapping there corrupts tick subtraction.
- **Examined, pinned, not read.** `minImageTransferGranularity` must be (1,1,1) for a family carrying graphics/compute,
  and `queueCount` must be at least 1; the selection requires `GRAPHICS_BIT` and every copy (frame uploads, readbacks)
  records in a pool of that family at offset 0 with the image's own extent - inside the granularity by construction.
  Stated at the selection (a transfer-only family would have to read it), no runtime ask (G8: no conformant device can
  fail it).
- **Witness.** Four new `VkDeviceChoiceTest` cases: 0 bits -> off (whatever the device promises), 36/64 -> on (the case
  the old gate refused), 20 -> off, zero period -> off. Mutations: `>= 36U` -> `> 0U` reddens exactly the 20-bit case;
  the pool gate set to `queueWritesTimestamps(0U, period)` with `GpuTimings` on the real rule reddens both
  `VkPassTimingTest` cases. Restored byte-identical (`cmp` clean).
- **Trap.** Zeroing the carried field turns `GpuTimings` OFF, and the real-device agreement case then SKIPS - a silent
  coverage loss, not a red. The real-device case can only witness a feature advertised without a report (the wiring), so
  the wiring mutation is the one to run there.
- **Gates.** `test_vk` 258/258 (48 suites), `test_graphics` 714/714, doc + static gates 0, build 0 warnings.
- **Next.** "What does the memory heap allow": `memoryHeaps[].size` and `maxMemoryAllocationCount` are read by nobody;
  the pool can only learn "out of device memory" from the driver after the attempt.

### 2026-11-28 - review 31: the surface resolved once (one rank, one sentence, one count)

- **Landing.** `formatRank(VkSurfaceFormatKHR)` (`constexpr`, `WindowTarget.cpp` file scope) ranks 2 = 8-bit sRGB image
  format, 1 = any `SRGB_NONLINEAR` colour space, 0 = else; `surfaceSwapchain` takes the FIRST pair of the highest rank
  in ONE scan. The two scans it replaced (an sRGB one, then an 8-bit one overriding it) were behaviourally identical but
  stated the priority through loop order.
- **Also landed.** `surfaceRefusalSentence(SurfaceRefusal)` (declared in `WindowTarget.hpp`, defined in
  `WindowTarget.cpp`): one home for the words of each cause, printed by `createSwapchain`. `createSwapchain`'s format
  listing now separates its two facts - a FAILED query says "the format list could not be read", an empty list reaches
  `SurfaceRefusal::NoFormats` - and `formats.resize(format_count)` makes the listing call the authority on its own count.
  `WindowTarget::imageIndex()` deleted (no consumer, `G8`); the class note's "first acquire builds the chain" corrected
  (`attach` builds it).
- **Why the rank is the engine's rule, not taste.** Passes write linear, an off-screen 8-bit target stores linear
  (`RenderTarget::ColorFormat`, `ADR-2026-11-26-linear-light-is-encoded-by-the-target-format`), and the presenting
  target's `*_SRGB` format is where the encode happens. wgpu sorts the surface's list with
  `sort_by_key(|fc| !fc.format.has_srgb_suffix())` and documents the first entry as preferred; vk-bootstrap's default
  desired pairs are the two 8-bit sRGB pairs with `available_formats[0]` as fallback.
- **Witness.** `VkWindowSurfaceTest` 8 -> 11: `TheFirstPairOfTheHighestRankWinsWhateverOrderTheSurfaceLists`,
  `AtTheSameRankTheEarlierPairWins`, `EveryRefusalHasItsOwnSentenceAndNoneHasNone`. Mutations: `>` -> `>=` reddens only
  the same-rank case; dropping the rank-2 tier reddens the wide-pair case plus the earlier sRGB preference case; a
  shared sentence reddens the sentence case. Restored-identical, 261/48 green.
- **Trap recorded.** Restoring a mutated file with `copy2`/`copyfile` keeps the mtime and ninja then does NOT rebuild -
  the battery must REWRITE the file (or `touch` it) between arms, else the next arm measures the previous binary.
- **Examined, not changed.** `compatibility()` does two `push_back`s into empty vectors per call (two allocations per
  window pass by construction): the copy lands in `PassTarget`'s per-frame snapshot by design, so an optimisation
  belongs there (`G10` costed). The composite-alpha fallback's last arm needs no test because Vulkan states
  `supportedCompositeAlpha` has at least one bit set.
- **Gates.** `test_vk` 261/261 (48 suites), `test_graphics` 714/714, doc + static gates 0, build 0 warnings.
- **Next.** Review 30 §6 still names the next NEW seam: the memory heap (`memoryHeaps[].size`,
  `maxMemoryAllocationCount` read by nobody).

### 2026-11-28 - review 32: the device's largest allocation (one ceiling, one clause)

- **Landing.** `MemoryAllocator::open` takes `max_allocation_bytes`
  (`VkPhysicalDeviceMaintenance3Properties::maxMemoryAllocationSize`, read by `Device::initialize` beside
  `vkGetPhysicalDeviceMemoryProperties`; 0 = not read). `Impl::ceilingOf(type)` = the smaller of the type's heap and
  that maximum (stated 0 = unknown, never "nothing fits"). `allocate` refuses `requirements.size > ceiling` BEFORE the
  block scan as `MemoryRefusal::BeyondAllocationLimit` (report gains `limit_bytes`); `createBlock` clamps `wanted` to
  the ceiling so the 64 KiB rounding cannot cross it. `memoryRefusalClause(refusal)` (next to the enum, null for `Ok`)
  is now the one home of each refusal's lead clause; the device's switch spells only code/category/severity.
- **Why it is a refusal and not an OOM.** `VUID-vkAllocateMemory-pAllocateInfo-01713` makes `allocationSize` above the
  heap INVALID, and `maxMemoryAllocationSize` is "even if there is more space available in the heap" with a spec floor
  of only 1 GiB - so above it the driver answers `VK_ERROR_OUT_OF_DEVICE_MEMORY` although releasing cannot help. The
  correct repair is "the resource must shrink", so it is its own value
  (`vk.memory.beyond_allocation_limit`, Warning / UnsupportedRequest).
- **Correction of the previous note.** Review 31's "Next" said `memoryHeaps[].size` is read by nobody - WRONG: the
  pool already read it (`heapBytesOf`) to cap the first block at an eighth of the heap. What nobody read was the
  HEAP AS A CEILING and `maxMemoryAllocationSize` at all. Lesson: a "next seam" line is a claim, and the census
  that opens the next round must re-check it before it is trusted.
- **Witness.** Six new `VkMemoryAllocatorTest` cases: above-heap refused without a driver call (creator never reached,
  report carries request + ceiling), above-`maxMemoryAllocationSize` refused with heap room, request AT the ceiling
  still reaches the driver, block rounded to 64 KiB stays inside the ceiling, unstated ceiling refuses nothing, every
  refusal has its own clause. `test_vk` 261 -> **267** (48 suites).
- **Mutations** (each restored by REWRITING the source, ninja rebuilt every arm): M1 guard off -> the two refusal
  cases; M2 `>` -> `>=` -> the boundary case; M3 clamp off -> the rounding case (message names the block past the
  heap); M4 heap-only `ceilingOf` -> the max-alloc case; M5 one clause removed -> the vocabulary case; M6 0 read as a
  ceiling -> the unstated case. Restored tree: 0 markers, 267/267, 714/714, 0 warnings.
- **Examined, not changed.** `maxMemoryAllocationCount` stays unread (floor 4096 vs a handful of blocks; exceeding it
  is UB, "may return TOO_MANY_OBJECTS" - nothing to check without tracking allocations the pool does not own, `G8`);
  no `VK_EXT_memory_budget` (policy advice, and §2.12 has no eviction ladder); the ceiling stays per memory type, not
  a model of total heap occupancy.
- **Gates.** `test_vk` 267/267 (48 suites), `test_graphics` 714/714, doc gates (ai/docs/cross-refs/doc-symbols) and
  the static gates 0, build 0 warnings.
- **Next.** "What may a `VkBuffer` be": `maxBufferSize` (maintenance4, core 1.3) and
  `maxStorageBufferRange` / `maxUniformBufferRange` are read by nobody; census first (creation bound vs descriptor
  range bound), then a refusal where the size is decided.

### 2026-11-28 - review 33: what a buffer may be (one factory, `maxBufferSize`)

- **The seam.** Review 32's "next" named `maxBufferSize`; the census found the bigger fact: a `VkBuffer` was created in
  THREE spellings (ContentAbi's factory, a verbatim copy in `ContentImages`, an inline sequence in `ReadbackStaging`),
  so any creation rule was one-path-at-a-time. The copy is the finding; the missing ceilings are what it would have
  missed.
- **Landed.** `HostBuffer.hpp` holds `detail::createHostBuffer` / `destroyBuffer` (the one creation site, its own header
  so `ReadbackStaging` includes it without the content vocabulary). `MemoryAllocator::open` takes `max_buffer_bytes`;
  `acceptsBufferSize` refuses `BeyondBufferLimit` (`limit_bytes` = ceiling) or `InvalidRequest` (zero) through the one
  sink; `Device::initialize` reads maintenance3 + maintenance4 in ONE `vkGetPhysicalDeviceProperties2`. New code
  `vk.memory.beyond_buffer_limit` (Warning / UnsupportedRequest), clause + vocabulary walk (9 causes), sentence names a
  buffer ("could not be created", "the largest buffer ... is"). Readback maps `NoType` / `BeyondAllocationLimit` /
  `BeyondBufferLimit` / `InvalidRequest` to `StagingRefusal::Unsupported`. Uniform descriptor ranges: one
  `static_assert` (<= 16384) beside the push-range floor. The `vk.content.uniform_ring_full` note no longer promises
  growth.
- **Facts to keep.** `maxBufferSize`'s spec floor is **2^30 (1 GiB)**, NOT 4 GiB-1 (this machine states 0xffffffff;
  the floor is what a floor device gives); `maxMemoryAllocationSize`'s floor is also 2^30, and the two ceilings are
  INDEPENDENT (here 2 GiB vs 4 GiB-1). wgpu reads both and refuses `MaxBufferSize{requested, maximum}`; VMA checks
  neither.
- **Witness.** 5 cases: over-ceiling refused with a null buffer and no allocation, and the size AT the ceiling created;
  zero refused (`InvalidRequest`, one report, no allocation); unstated ceiling (0) refuses nothing; the sink report
  carries requested + limit; the readback answers `Unsupported`. `test_vk` 267 -> **272** (48 suites).
- **Mutations.** M1 factory skips the ask -> the over-ceiling and zero cases; M2 `>` -> `>=` -> the at-ceiling half;
  M3 zero rule dropped -> the zero case; M4 `open` stores 0 -> the three ceiling cases; M5 readback maps to `Failed` ->
  the readback case; M6 clause null -> the vocabulary walk ("value 5"). Restored: 0 markers, 272/272, 714/714,
  0 warnings.
- **Gate lesson.** `check_vk_buffer_creation.py`'s first run printed 10 findings, ALL in comments - a "second creation
  site" rule must scan CODE. It now strips line/block comments (a small state machine; `//` and `/*` in strings are a
  documented non-goal) and was probed with a real second spelling (1 finding, exit 1). A gate that has only ever been
  green is not evidence.
- **Examined, not changed.** T67 stays trigger-gated (this machine: one heap whose one type is device-local AND
  host-visible, so the trigger is not hit) - and this round made its fix a one-function change. No runtime read of
  `maxUniformBufferRange` (compile-time floor); `maxStorageBufferRange` has no consumer. The ring's refused growth is
  reported by the pool's own refusal, not by a new episode.
- **Gates.** `test_vk` 272/272, `test_graphics` 714/714, doc gates (ai-docs / docs / cross-refs / doc-symbols) and the
  static gates 0, `vk_buffer_creation` 0 in 52 file(s) with 2 factory mentions, diagnostics 117/117 registered, build
  0 warnings.

## Review 34 (2026-11-28): the backend contract surface is frozen at `4u`

- **The revision had no lock.** `Capabilities::Limits` gained `max_target_extent` in `9c2d3b47` while
  `VN_RENDER_BACKEND_ABI_VERSION` stayed `3u`; `capabilities()` returns `Capabilities` BY VALUE, so a module built at
  `3u` is accepted by the registry and writes the shorter struct into the host's return slot - the host reads a garbage
  extent ceiling. The registry's check can only refuse a module that states its own revision; the host's half had no
  mechanism. Now `4u`.
- **The gate.** `scripts/check_backend_abi.py` (ctest `backend_abi`) hashes the quoted-include closure of the contract
  headers a module implements or reads by value (57 headers, 758 declarations: class/struct/enum heads, `virtual`s,
  data members at type scope, enum bodies; comments stripped) against `scripts/backend_abi_baseline.txt`, an
  append-only `<revision> <sha256>` history. To move the surface: bump the `#define`, run
  `python3 scripts/check_backend_abi.py --print-baseline`, append the line in the same change. Probes: one field added
  at a frozen revision -> 1 finding; header `3u` vs baseline `4u` -> 1; restored -> 0.
- **A limit is refused or clamped, and the field says which.** Target SHAPES are refused before creation
  (`max_samples`, `max_color_attachments`, `max_target_extent`); QUALITY values are clamped (`max_anisotropy` ->
  `samplerFor`; `max_line_width` -> `recordRasterState`). The `Limits` class note claimed "refused, never silently
  lowered" for all five; corrected.
- **Recorded, not done.** `T80` attachment load/store has a group boolean AND a per-attachment list (peers have only the
  latter); `T81` shader input is GLSL source only (peers take bytecode). Both trigger-gated.
- **Examined, no finding.** No umbrella header (57-header closure in every TU; guide 5.1 is the map), `Device.cpp`'s
  4636 lines (units already separate), one frame in flight (`ADR-2026-11-15`), the honest-default rule (every default
  on `RenderDevice` / `RenderFrameExecutor` read against its note: none lies).
- **Verified.** Build 0 errors / 0 warnings; ctest `backend_abi` green; `test_graphics` 714/714, `test_vk` 272/272;
  doc gates 0/0/0/0 (279 notes / 60 docs); static gates 0 (include hygiene 1175, api-style 0 new / 1 baseline, public
  docs 0 new / 0 stale / 101 files, export 20/20, vk_exposure 0, diagnostics 117/117).

## Review 35 (2026-11-28): the frame table's cost join uses the row's ticket

- **The defect**: `detail::PassCost` held the pass NODE's address and `PassTable::frameTable` joined on it. A
  whole-session plan removes a row before the replacement node is allocated, so the allocator hands the removed
  node's block to its successor and a pass that had never run reported the removed pass' **2251 us**. Silent: the
  number is the one a host reads to pick a pass to profile.
- **The fix**: `PassCost::ticket` (`PassTable::Entry::ticket`, monotonic, never handed out twice) filled
  in `EngineCompile` and joined in `frameTable`; `graphics-architecture.md` 2.20 gained the fifth spelling ("a row
  across frames"), `graphics-threading.md` 2.12's "BY PASS IDENTITY" claim corrected, `FrameTable.hpp` says a
  replacement answers 0.
- **Witness**: `RenderEngineTest.ARecycledPassAddressDoesNotInheritTheRemovedPassesCost` - red-first at 2251 vs 0,
  with the address-reuse precondition asserted (the `Z32` shape); green after. Mutation `cost.registration != 0U`
  (any answered row is taken) reddens it AND `TheFrameTableCarriesWhatEachPassLastCost`; restored by rewriting.
- **Trap**: a class note can call a token "identity" while it is a stand-in. An address is identity only in 2.20's
  backend-table shape, where the table HOLDS the object; a cross-frame join must use a ticket.


## Review 36 (2026-11-28): the full-screen ABI's depth slot is bound

- **The defect**: `kFullscreenSamplerBindings` (5) says the fifth binding is the source's DEPTH ("four colour
  attachments and its depth"), `graphics-rendering.md` F14 says "depth follows", `ImageSource` says a full-screen
  draw binds "(and its depth)" - and `ContentDraw::recordFullscreen` filled every slot past `color_views` with the
  1x1 white stand-in. A full-screen program reading the depth sampled a constant; measured red-first: source depth
  0.2500, copy `(255,255,255,255)`.
- **The fix**: `FullscreenSource::depth_view` (`TargetObjects::depthPictureView()`, null for colour-only and
  borrowing sources) bound at binding `views.size()` when the ABI has a slot; the source-sampling loop moves the
  depth picture to the sampled layout through `transitionDepthPicture` (the shadow map's own verb) and logs it in
  `MovedLayout{depth_picture=true}` so a frame that never reaches the queue restores the record.
- **Witness**: `VkDeferredTest.AFullscreenProgramReadsTheSourceDepthAtTheBindingAfterItsColours` - one-colour
  source at binding 1 and the four-colour G-buffer at binding 4, two frames (layout round trip), green at
  `(64,0,0,255)` for depth 0.25 with the uncovered corner 0.
- **Mutations**: (A) never bind the depth view -> both blocks red (stand-in); (B) bind it but skip the layout move
  -> red only through the DRIVER SINK (`VUID-vkCmdDraw-imageLayout-00344`, "doesn't match the previous known layout
  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL") - the pixels stay green on lavapipe, so a layout fact needs
  the validation layer as its instrument; (C) hard-code the slot to 1 -> red on the four-colour block only.
- **Recorded `T82`**: `byImage` does not narrow (the declaration names the wiring identity; the PROGRAM's binding
  picks the texel) and an imported texture on a full-screen pass is resolved, ordered and kept alive but never
  uploaded or bound. F13/F14 corrected to the shipped rule.
- **Trap**: a capability can be stated by a constant, a set layout and three design sentences and still be
  unreachable, because the recorder is the only place that decides what is BOUND. Read the recorder against the
  constant, not the constant against itself.

## Review 37 (2026-11-28): a full-screen pass' imported textures reach its sampler slots

- **The defect**: three SDK statements - `FullscreenPass::resolveInputTextures` ("bound at the sampler bindings the
  program declares beyond the source's attachments"), `ImageSource`'s imported note and the SDK case
  `PassChainTest.AFullscreenPassKeepsImportedTextureInputsForItsProgram` (which names binding 1 as the import's slot) -
  promised that a full-screen pass' `byTexture` input is sampled, and the shipped recorder had no slot for it: every
  binding past the source's picture set was the white stand-in. Measured red-first: a green texel declared at binding 1
  of a colour-only source read `(255,255,255,255)`; behind a D32F depth picture (import at 2) the same white; and a
  no-room declaration (G-buffer + import) was dropped with NO report.
- **The fix (one declared slot order)**: `FrameHead::DrawPlan` gains `imports` / `import_count`; the new
  `ContentCaches::resolveImports` walks the pass' resolved inputs, takes the `ImportedTexture` entries in declaration
  order, uploads each through `ContentImages::viewFor` on the frame's command buffer (the head - a copy may not be
  recorded inside a rendering instance), borrows the entry for the frame and builds the declared `Sampler` when the
  input names one. `recordFullscreen` places them at `first_import = views.size() + (depth_view ? 1 : 0)`, so the slot
  is the picture set's answer, not a constant; an import the five-binding span leaves no room for (or one the cache
  cannot serve) is reported as `vk.content.screen_import_skipped` and samples the stand-in while the draw still runs.
- **Witness**: `VkDeferredTest.AFullscreenProgramReadsItsImportedTextureAfterTheSourcePictures`, four blocks - the
  import at binding 1 of a colour-only source (green texel), at binding 2 behind a depth picture, a declared
  `ClampToEdge` sampled at uv (1.25, 1.25) reading the EDGE texel (green; the default Repeat wraps to texel 0, red),
  and the no-room declaration reported once.
- **Mutations** (restored by rewriting, `grep MUTATION` 0): (A1) resolved but `present = false` -> blocks 1/2/3 red,
  block 4 green (the report rides the resolved count, a separate guard); (A2) the head never resolves -> all four red;
  (A3) `first_import` pinned at 1 -> block 2 and block 4 red, blocks 1/3 green; (A4) the declared sampler dropped ->
  block 3 red only.
- **Trap**: a slot COUNT is not a slot ORDER. `kFullscreenSamplerBindings` says how many samplers a set offers; the
  bindings after the source's picture set are the only ones an import can take, and the recorder - not the constant -
  is the party that knows the picture set (review 36's lesson, held for imports). A source with its five pictures
  fills the span: the declaration then has no binding and must be reported, not folded into the stand-in.
- **Closed**: backlog `T82` deleted. Its first half is built here; its second (`byImage` does not narrow) is the
  design - the declaration names the identity the frame orders and reports, the PROGRAM's binding picks the texel
  (F13/F14, and every in-tree preview relies on it) - now stated in `PassDesc::inputs` instead of "in binding order".

## Review 38 (2026-11-29): the SDK's window clear is the shipped rule, and it has a witness

- **The defect**: `AttachmentPolicy`'s note stated the RETIRED vsg backend's window mechanism as the engine's
  contract - one render pass instance per frame, a scissored depth clear at the pass' viewport
  (`vkCmdClearAttachments`), and a later COLOUR clear "refused and reported" (`UnsupportedRequest`; `vsg-backend.md`
  `F7` records that mechanism as history). The shipped backend has dynamic rendering (one instance PER PASS) and ONE
  load rule for both target kinds: `preserve = window_written` / `holdsPicture()`, and a stated dimension always
  wins - so a later window pass' colour clear CLEARS. The note also claimed the scissored clear that
  `PassDesc::clear_depth` already contradicted ("a clear is a LOAD OPERATION ON THE WHOLE ATTACHMENT"), named the
  long-dead `FrameRecorder::setClearPolicy`, and never stated the shipped half: the frame's FIRST window pass clears
  both attachments whatever it states (the acquired image holds nothing a pass may keep).
- **The fix**: the note states the one rule and the one differing input (off-screen: an earlier pass' picture;
  window: nothing before the frame's first pass, the frame's own passes after it); a later colour clear is a stated
  dimension like any other; a backend that cannot honour reports it; a previous frame's depth needs an off-screen
  target. The whole-attachment clear lives in `AttachmentPolicy`; `PassDesc::clear_depth` keeps the consequence and a
  pointer; `depthOnly()`'s doc drops the rectangle. `vk-backend.md` §2.7 gains the window input and the never-refused
  clear, §7 `D15` (the scissored clear is not carried over), §8 `T24`.
- **Witness**: `VkWindowPresentTest.ALaterWindowPassKeepsOrResetsTheColourByItsOwnPolicy`, three blocks on a real
  window - a later `depthOnly()` pass keeps the magenta+green picture; frames where a later pass clears WHITE wipe
  the triangle (and every swapchain image then holds white); a FIRST pass that states keep-the-colour draws the
  triangle on opaque BLACK. Green from the start: the behaviour was right, the contract statement was not.
- **Mutations** (restored by rewriting, `grep MUTATION` 0): (A1) `preserve = false` for windows -> block 1 red
  (white where green/magenta were expected); (A2) `preserve = true` -> block 3 red (the corner reads the previous
  frame's white); (A3) the group colour clear dropped when preserving -> block 2 red (centre green, corner magenta)
  and `AttachmentOpsTest.TheGroupSpellingAnswersEveryAttachment` red.
- **Trap**: the SDK type that OWNS a contract can describe a retired backend just as a design page can. When two SDK
  headers answer the same question (`AttachmentPolicy` vs `PassDesc::clear_depth`), the tie-break is the
  implementation plus which mechanism the shipped backend actually has - not which sentence is older or richer.

## Review 39 (2026-11-29): the area's one-picture rule states the shipped reason, in the guides too

- **The defect**: the user guides and `RenderArea.hpp`'s class note justified "one area, one picture" with the
  retired mechanism review 38 had just removed from `AttachmentPolicy` - "the backend keeps only the first clear"
  (`docs/guides/graphics.md` §3.11, `docs/guides/render-views.md` intro) and "the swapchain's ONE clear means the
  presenting pass is whose clear policy the frame starts with" (the SDK note). Shipped: several passes may draw one
  window (the chains run `present` plus HUD overlays), every clear is honoured (a later colour clear CLEARS - review
  38's witness), the frame's first window pass clears both attachments whatever it states, and the deferred chain's
  presenting pass (`present`, `DrawKind::Fullscreen`) states no clear at all - so the note's clause is false in the
  shipped demo.
- **The fix (statement-only)**: the area owns WHICH pass is the picture - input routing (`routedView()`), the size,
  `presentingPass()` - and says nothing about clearing; the guides say the same and state "only the first pass
  clears" as the host's consequence of the whole-attachment clear (review 38), not as backend arbitration. No code
  change, no ABI change; behaviour and witnesses were right (`RenderAreaTest.OneAreaDrawsOnePicture`, review 38's
  window case).
- **Examined, not changed**: `T80` (the ADR-2026-11-24 default+override split has one resolution point and a witness;
  "one storage" in the peers' shape needs the clear value travel with the op = an ADR amendment + ABI revision),
  `T81` (needs the start-up measurement), `appfw-render-view.md`'s "no second answer for clearing/order" (reads as
  "the framework does not arbitrate", correct), `PassTarget::holdsPicture()`'s window branch (by design; its caller
  branches on the kind).
- **Trap**: a user guide is a contract home. When a rule is corrected in the SDK, grep the guides for the mechanism
  it replaced - the guides may justify a different, still-correct rule with the retired reason, which teaches a host
  to avoid a mechanism that works.

## Review 40 (2026-11-29): a texture's extent is a device answer, and the failed slot's bit has a witness

- **The defect**: `vk-backend.md` §2.27 claims every device limit this backend CONSUMES is read once; a texture's
  extent was consumed without being read - `ContentImages::createTextureImage` copied `Texture::width()/height()`
  into `VkImageCreateInfo::extent`, so above `maxImageDimension2D` (or `maxImageDimensionCube` for a cube) the call
  was spec-invalid (VUID-VkImageCreateInfo-extent-00944 / -00945) and its refusal read as a memory problem. Measured
  red-first: `InitFailed == 1` (the layer's VUID), no `vk.content.material_texture_skipped`.
- **The fix**: `Capabilities::Limits::max_texture_extent` = min(maxImageDimension2D, maxImageDimensionCube), read
  once and forwarded beside `max_anisotropy`; `VN_RENDER_BACKEND_ABI_VERSION` `5u` + baseline line in the same batch;
  `ContentImages` refuses above it before the create, with both numbers in the sentence (0 = unstated refuses
  nothing); the existing `MaterialTextureSkipped` / `FullscreenImportSkipped` vocabulary carries the cause - no new
  code (G1/G8).
- **Witness**: `VkContentDrawTest.ATextureAboveTheDevicesCeilingIsRefusedAndItsSlotFlagStaysClear` - a
  ceiling+1 x 1 texture (one row, cheap; nothing is created); a probe fragment draws the material block's presence
  bit (GREEN present / RED absent); the 1x1 control is GREEN, the refused slot RED, one report names both numbers,
  `InitFailed == 0`; `BackendTest` asserts `>= 4096`. This is also what closed T75: the bit follows `binding.present`.
- **Mutations** (restored by rewriting, `grep MUTATION` 0): M1 check removed -> red (`refused 0`, `InitFailed 1`);
  M2 numbers dropped -> red on the two message assertions; M3 every bit forced set -> red (refused frame GREEN);
  M4 `>`->`>=` -> green, depth (no texture AT the ceiling can be built here).
- **Examined, not changed**: the fullscreen path sizes its slot storage/loops/fit-check with the MATERIAL count
  (`kTextureSlots`) while its layout uses `kFullscreenSamplerBindings` (equal today, nothing keeps them equal) - a
  shape change for its own batch; array-layer/mip floors hold by construction once the extent is bounded.
- **Trap**: an upstream doc sentence ("every limit is read") is a CLAIM about all consumers; the way to test it is
  to enumerate the places that BUILD the thing the limit bounds, not the places that already read it.

## S8/S9, round two (2026-12-02): the resolve follows the declaration, and a baked picture is 16F

- **The defect**: `TargetObjects::resolvesDepth()` and `TargetTable`'s refusal keyed the depth resolve on the SHAPE
  (`multisampled && hasDepth`), while `RenderTarget::setSamples`' own doc keyed it on USE ("a depth a shader samples").
  So the multisampled forward picture resolved a D24 nobody reads, every pass, and a device with colour multisampling
  but no depth-resolve mode refused the whole picture (`vk.target.multisampled_depth_unsupported`) over a feature it
  would not have used.
- **The fix**: the declaration travels in the plan value - `TargetDesc::sampled_depth` (filled from
  `RenderTarget::isDepthPromoted()`, part of `operator==` so a flip rebuilds), and `resolvesDepth()` reads it. An unread
  multisampled depth keeps its sample buffer only: `hasDepthPicture()` is false, `depthPicture()`/`depthPictureView()`
  answer null (the fullscreen binding and the shadow path already skip a null), `readDepthImage` answers `Unsupported`,
  and a target that BORROWS from such a lender is refused (`vk.target.borrow_source_unreadable`). `BuiltinPipeline`'s
  picture sets `setDepthPromotion(false)`.
- **Second defect, same batch**: the baked pictures were RGBA8, i.e. linear light in 8 bits across an offscreen hop -
  the exact thing design point 2.14 forbids. Both (`kPictureTarget`, `kCompositeTarget`) are `RGBA16F` now. A comment
  claiming "RGBA8 is the window image's own format" is the tell: the window's RGBA8 is the sRGB spelling, the offscreen
  one is UNORM (`TargetObjects.cpp`, `colorFormatOf`).
- **Also**: the blended pass declares the same shadow map (`kTransparentRole`, a role so a host can hide it), a mode
  with no light term builds no shadow pass, the bias is constant + `dFdx/dFdy` slope, and `ShadowSettings::strength`
  stopped being a hard-coded 1 in `ContentDraw::buildShadowBlock`. The deferred role loop had a sentinel bug: an absent
  background left `background_writer == 1`, which is where the blended pass landed - `kNoWriter` now means "none".
- **Trap**: `PassChain::passByRole(String)` is ROLE-keyed, not name-keyed. A test that wants a pass by its declared name gets
  null (and a segfault if it dereferences); a recipe pass a host must reach needs a role constant, not just a name.
- **Trap**: a test double that answers `Capabilities{}` says "1 sample, a 1-pixel extent". A build that pre-checks
  `Limits` (right: the shape is asked before it is made) then refuses every offscreen recipe - the doubles must state
  the limits a device that draws has (MockBackend gained `capability_max_target_extent`, the GUI stub an override).
- **Trap**: `dFdx`/`dFdy` are undefined in NON-uniform control flow. The shadow term's branch on
  `params.x && vn_i == params.w` is uniform per draw; the branch on "is this fragment inside the map's rectangle" is
  per fragment. The receiver-slope bias therefore lives in the former, never the latter.

## Review 41 batch R41-2 (2026-12-03): four edges get their one owner

- **V5 (a dropped light is reported)**: the recorder packs the block, so it answers the counts
  (`ContentDraw::LightCounts` = enabled non-ambient lights announced / represented; an announced ambient is on neither
  side - it fills the ambient field - and an unplaced positional light lands in the difference like one the block had no
  room for). The device reports ONE `ChannelIgnored` per driver episode (`FrameDriver::lights_report`, re-armed when a
  frame's draws all fit) with the new code `vk.content.lights_ignored`, sentence naming carried / announced /
  capacity. It is NOT a refusal: the draw records and `content_refused` stays clear. Witness
  `VkContentDrawTest.ALightOverflowIsReportedOncePerEpisode`.
- **V6 (the picture's empty colour has one owner)**: the deferred lighting program `discard`s where the G-buffer's
  write mask says nothing was drawn, and the recipe states the lighting pass' clear (`clear_enabled = true` in BOTH
  shapes: the window pass and the composite writer) - a stated clear is honoured every frame while a fresh-target
  coercion is not, so a host's changed `clear_color` reaches the next frame as on the forward path. Witnesses
  `VkDeferredTest.ABackgroundPixelKeepsTheLightingPassesClearColour` and
  `RenderAreaTest.TheAreaDoesNotTouchTheClearPolicyOfItsPicture` (its deferred half now expects the clear).
- **V7 (one spot-cone ceiling)**: `kMaxSpotConeDegrees = 85` (`Light.hpp`) is read by `setInner/setOuterConeAngle` and by
  `spotShadowMatrix`'s clamp, so a cone that lights is always a cone the map covers. 85 and not 90: a hemisphere's
  perspective map is a 180-degree field of view (degenerate; `Camera::setPerspective` validates nothing). Witness
  `PassChainTest.ASpotAtTheConeCeilingIsAConeItsShadowCameraCovers`.
- **V8 (the memo key is the DECLARATION)**: `selectRows` sets `Selection::viewport_used` from
  `declaredDependence() == ViewAndViewport`, not from `dependence(view)` - a viewport-less collection is stored
  viewport-sensitive, so a later view with the same camera and a rectangle cannot reuse it. Witness
  `SelectTest.AViewportlessCollectionIsNotReusedForAViewportView` (and its rotation-only half: a HIT across rectangles).
- **Trap**: a FullscreenPass asks for no clear BY DEFAULT; a recipe that starts stating one makes every test that read
  the default THROUGH the recipe (here `RenderAreaTest`) a statement about the old recipe. When a recipe starts stating
  a field, grep the tests that assert the default through a recipe-built chain, not only the field's own docs.

## Review 41 batch R41-3 (2026-12-03): the comments name what exists

- **V9 (stale `Class::member` pointers)**: the cause fix is `scripts/check_header_symbols.py` (ctest
  `check_header_symbols`) - a symbol table over 480 public SDK headers (classes / structs / unions / enums
  with members, nested types and bases, enumerators) and a resolver for every `Class::member` a comment
  names; a class the SDK does not declare is skipped, and a line carrying `drift-ok` is exempt. Red-first:
  51 findings, 0 after the sweep. Traps: a forward declaration is not a type (Qt's `QObject` made every
  `QObject::tr` a false finding); splitting an enum body must NOT count angle brackets, or
  `LongRunning = 1u << 1` swallows every later enumerator; `Key::operator<` spells no identifier; the ABI
  revision lists name removed members on purpose and keep them behind `drift-ok`.
- **V9's guide half**: `check_doc_symbols.py` gained rule 4 - the SAME resolver over the two living guides
  (they taught `RenderPass::setDepthView` / `setPolygonModeOverride`; red-first with a stale sentence, and a
  foreign name in a comparison table carries `<!-- drift-ok -->`).
- **V10 (doubled `@brief`)**: the cause fix is `scripts/check_comment_blocks.py` (ctest
  `check_comment_blocks`): one `@brief` per `/** */` block and per `///` run, and it opens the block
  (`@file` above it is Doxygen's file-block convention and is allowed). Sweep: 356 `@brief @brief` lines in
  87 files, plus one stray `@brief` line the conversion had inserted above a real block
  (`ContentTargetTest.cpp`'s `kPointVertexStage`), which the gate's "carries 2" rule found after the
  mechanical pass. `drift-ok` exempts a block that must quote the defect.
- **Gates registered**: both are ctest entries beside `check_product_ids`; `vk-backend.md` R5 and
  `graphics-architecture.md` T2 name them. Comment-only batch: no build was run.

## T74 batch (2026-12-03): uploaded bytes are shared by their identity

- **The rule now**: `StreamKey` = `(Buffer address, revision)` is the identity of ONE uploaded copy, and every reader binds it
  (`ChannelBinding{upload, offset, vertex_count}` / `IndexBinding{upload, first_index, count}`). `impl/StreamKey.hpp` is the value;
  `ContentCaches::ensureStream` is the only upload path (usage follows the element type through `StreamUsage<T>`), `withdrawStream` the only
  withdrawal, `dropUploads` the only announced release. `VertexStream` / `IndexStream` / `InstanceStream` / `instance_streams` /
  `ensureInstanceStream` / `detachStaleStreams` are deleted; the caches keep FIVE tables (programs, geometries, uploads, pipelines, textures).
- **A published `GeometryEntry` is never mutated**: any binding change (a revision moved, a hole filled, an announced release) publishes a
  replacement and lets the old object live with the frames that borrowed it. A geometry entry owns no Vulkan object, so nothing is parked for it;
  the uploads it shared are collected by the stream sweep.
- **Who keeps an upload**: a reader binds it, or the host still holds the buffer **and it is that buffer's live revision**
  (`hostHoldsLiveCopy`). Without the revision half a host that edits its instance buffer per frame leaves one upload per revision
  (`VkResidencyTest.AnInstanceBufferEditedEveryFrameLeavesOneUpload`; the mutation that drops it is red).
- **Sweep order**: `sweepUnheldGeometries` BEFORE `sweepUnheldStreams`, so an upload whose last reader a withdrawal just dropped leaves in the
  same frame end (the report a host reads after the frame says what it means).
- **Numbers that moved**: `ASupersededShapeLeavesTheResidencyItReplaced` uploads 1 instead of 2 and shows 3 live (old positions + shared indices +
  new positions) - 3 rather than 2 because the case's `Content` still holds the superseded buffer, so the case now drops that member before the
  frame that expects the bytes to leave. `AReleaseIsHandedOverParkedAndDestroyedAfterTheFramesThatCouldNameIt` parks 2 acts (one per upload) instead
  of 1 (one entry owning both). `AKeyAnotherDriverIsFillingIsCopiedForThisFrameAndDiscarded` now measures "the copy aliases the shared table"
  (0 allocations on its second frame, and publishing copies nothing) instead of "the copy's bytes die with the frame".
  New: `StreamKeyTest` (5, device-free), `StreamSharingTest` (4: two geometries over one buffer, an arena sliced twice, the FPS-shaped 6048 B edit,
  the instance-buffer edits).
- **Trap**: `check_vk_exposure` (rule V2) refuses an SDK header that names a unit in `internal/` - and `Geometry.hpp`'s `revision()` note said
  "see `StreamKey`'s revision" from the vsg era, which only became a finding once `internal/StreamKey.hpp` existed. The SDK sentence now states
  the contract ("an upload's identity includes that revision") instead of naming the unit.
- **Counts**: `test_vk` 292/292, `test_graphics` 740/740, eleven gates green, `clang-format-diff` empty. T74 is deleted from the backlog; `T67`
  keeps its own trigger and now has ONE seam to change (`Impl::upload`).

## R42-2 batch (2026-12-03): the sampler limits are read, clamped and refused

- **Finding** (review 42 F2): `ContentImages::samplerFor` copied `Sampler::lod_bias` into `mipLodBias` unchanged
  (`VUID-VkSamplerCreateInfo-mipLodBias-01069`) and grew one `VkSampler` per distinct value with no cap (the spec's note
  on `maxSamplerAllocationCount`: exceeding it is undefined behaviour), while `vk-backend.md` 2.27 claimed every
  `VkPhysicalDeviceLimits` field the backend consumes is read in `Device::initialize`. Neither field was read anywhere.
- **Contract**: `Capabilities::Limits` gained `max_sampler_lod_bias` (2.0 = Vulkan's floor; a QUALITY value, CLAMPED)
  and `max_sampler_count` (4000 = the floor; a CEILING, REFUSED with both numbers in `DiagnosticLimit`). The by-value
  `Limits` moved `VN_RENDER_BACKEND_ABI_VERSION` `7u` -> `8u` and appended the baseline line.
- **One mapping point** (`ContentImages::samplerFor`): a non-finite field or `min_lod > max_lod` is refused (a shape no
  driver can be handed; a NaN would also miss the cache every frame and grow it); a state past the count is refused;
  otherwise `lod_bias` is clamped to ±`max_sampler_lod_bias` (anisotropy keeps its own clamp). The refused slot keeps the
  default sampler - the texture's pixels are untouched - and the cause is its own code `vk.content.sampler_skipped`
  (reported through the pass' `ContentRefusal` in the material path, the import path and the internal shadow sampler).
- **The census is a gate now**: new `scripts/check_vk_limits.py` (ctest `check_vk_limits`) fails when
  `properties.limits.` appears outside `Device::initialize` and prints the census (15 fields). Mutation: a stray read in
  the plugin -> 1 finding, exit 1.
- **Witnesses** (each turns red when its check is removed): `ALodBiasAboveTheReportedCeilingIsClampedNotRefused` (the
  validation layer is the oracle - the raw field reports `-01069`), `AnInvertedLodRangeIsRefusedAndTheSlotKeepsTheDefaultSampler`
  and `TheSamplerCeilingRefusesTheNextStateInsteadOfCreatingIt` (a 2 x 2 texel quad reads the default LINEAR grey instead
  of the authored NEAREST white). `BackendTest` asserts both floors. The cap is reached through
  `Device::limitSamplerCountForTest` (authoring 4000 states is not a test).
- **Residual cost (`G8`)**: samplers are never evicted - a cached descriptor set and an in-flight frame may still name
  one - so the ceiling is a session-long budget and a host that animates a sampler field keeps its distinct values
  bounded.
- **Counts**: `test_vk` 295/295 (three new cases, validation on), 20 ctest gate entries green, `clang-format-diff` empty.

## R42-3 batch (2026-12-03): the interval owns the engine, a handle may be released by its own thread

- **Finding** (review 42 F3 / F4): `~RenderEngine` called `shutdown()`, which REFUSES from the frame thread with
  `engine.shutdown.refused_from_frame`; the destructor then released the driver, removed the diagnostics route and
  destroyed the pump under the frame's engine half, and the process died on a joinable `~std::thread`. And
  `PassTable::deferTakeBack` claimed `noexcept` while appending to a `std::vector`.
- **The two framework rules** (`graphics-threading.md` 2.21 / C26): (1) `frame()` / `prepare()` hold an
  `intrusive_ptr<RenderEngine>` for the interval (taken BEFORE the build guard so it is released after it) and the
  submitted job holds one, so a host may release its last reference from a hook or a sink - destruction lands at the
  end of that half; (2) `~RenderEngine` calls the private `teardown()` (the body `shutdown()` also calls), never the
  refusable public verb - a destructor cannot be retried; (3) `FrameRunner`'s handshake lives in a `Loop` block the
  loop and the handle share, and `~FrameRunner` released on the runner's own thread DETACHES (every other thread still
  joins). One-order rule in the loop: the caller's closure is released OUTSIDE the handshake lock, because it may run
  the teardown that asks `stop()` (that deadlock was the first version's bug).
- **F4**: `deferTakeBack` / `removePassesOwnedBy` / `removeOwnedPasses` lost their `noexcept`; the record count is the
  host's number of dead owners per frame, so no fixed cap could be stated - the allocation is the stated cost of never
  dropping a take-back (review 19 `Z22`).
- **Witnesses** (`T47`): `RenderEngineTest.AnEngineReleasedFromItsOwnFrameIsTornDownAfterTheFrame` (sink on the frame
  thread; a `shared_ptr` probe whose death is awaited proves the engine's destruction), `...InlineIsTornDownWhenThe
  CallReturns` (the failure answer is still published after the sink returned), `FrameRunnerReentryTest.AHandleReleased
  OnTheFrameThreadDetachesInsteadOfTerminating`, plus two `static_assert`s in `ChainRegistrationTest` for F4.
- **Mutations**: no interval reference -> segfault (threaded) / segfault after the sink (inline); no self-detach ->
  "terminate called without an active exception"; re-added `noexcept` -> static_assert error.
- **Counts**: `test_graphics` 743/743, `test_vk` 295/295, ASan + TSan on the new cases clean, 20 gate entries green.
- **Closed 2026-12-03 (backlog T91 retired)**: EVERY entry that can run host code holds the engine - `initialize`,
  `setDevice`, `applyPlan`/`bindPassContent`, `shutdown`, `setFrameThreading`, `publish`, `removePassesOwnedBy`,
  `setDefaultContentProgram` each start with `const auto keep = self();`. `self()` answers an EMPTY reference when
  `useCount() == 0`: a stack-built engine is unowned, and an unconditional `intrusive_ptr(this)` deletes it (measured:
  "double free or corruption" in `AnEngineBorrowsADriver...`). Value getters take none; `teardown`/`~RenderEngine` must
  NOT (the count is already zero - a reference would resurrect a dying object).

## R42-4 (statements) batch (2026-12-03): counts dropped, D32 stated, two gaps owned

- `.ai/README.md` no longer prints any count (62/130 were wrong: 64/131); the page states that membership is the gate's
  job and `check_design_docs.py` prints the totals. Do not add a count back - nothing recomputes it.
- `RenderTarget::DepthFormat` documents what was only a backend comment: `D24` is depth+stencil on the shipped backend
  (`readDepthImage` -> `Unsupported`), and `D32` renders as the 32-bit FLOAT format there, which is why
  `decodeDepth`'s 4-byte path memcpys floats. `graphics-rendering.md` F2 says the same at the feature.
- Backlog `T90` = no importer reports a source's up axis (glTF +Y in a Z-up world). `T91` (only the frame's entries
  hold the engine alive) was closed the same day - see the R42-3 section's last bullet.
- `F6` landed on a go and now covers the camera's whole domain: `setPerspective` (fov strictly inside (0, 180) degrees,
  `0 < zNear < zFar`), `setOrthographic` (width, height and a non-degenerate depth range; a MIRRORED window and
  `zNear = 0` stay legal), `lookAt` (finite vectors, eye != target, up with a length). All throw `std::invalid_argument`
  and store NOTHING. The tests are EXACT boundaries, never magnitude thresholds - a direction is scale-invariant, so
  `(0, 1e-12, 0)` is `(0, 1, 0)`; the repo's 1e-9/1e-6 constants are for COMPUTED lengths, a different question.
- Found on the way: `math::lookAt` tests "up parallel to the view" as `isZero((up x f).length2(), 1e-8)`, a SCALED
  quantity, so with a raw short up it fell back to a reference axis and rolled the picture. `Camera::lookAt` hands it
  the NORMALISED up (pinned by `CameraTest.AViewThatCannotExist...`); do not "simplify" that back to the raw vector.
- `ChainPresets::directionalShadowMatrix` floors the fitted radius at 1e-3, because a degenerate box asked for a
  zero-width window the camera now refuses.

## 2026-12-03 — a chain states a whole style in one plan

- `PassChain::commit(std::span<const PassDesc>)` is the ONE commit: `apply()` passes an empty set, `restate(desc)` /
  `restate(descs)` pass the edited rows, `restyle(mode, rows)` adds the picture row the mode means. Every candidate
  name is checked against the chain's rows BEFORE the plan is built, so a partly-foreign set changes nothing; the
  table is written only after the engine took the shape (`G4`).
- `restyle` is where a mode's mapping lives (`pictureDeclaration`, file-scope in `PassChain.cpp`): the caller names
  `ShadingMode`, never `program_override` + `polygon_mode`. `setShadingMode` is `restyle(mode)`; a chain with no
  picture pass now reports its own sentence instead of the "full-screen triangle" one.
- `BuiltinPipeline::canExpress(desc, mode)` is the description-side ask (`mode == Lit || path == Forward`), the
  counterpart of `PassChain::canExpress` (which reads `DrawKind::Scene` off the built picture pass). One rule, two
  doors; a test builds both paths and requires every mode's answers to agree.
- 2026-12-03, later the same day: both asks take the PATH - `canExpress(path, mode)` and `canSample(path, samples)` -
  because a caller (a viewer, a ribbon button) holds a request, never a `BuiltinPipelineDesc`, and the path is the
  whole answer for either capability. `canSample` is what `buildDeferredPath`'s
  `samples_refused_on_deferred_path` refusal calls, so the two cannot drift.
- The header carried the doc block of the deleted `effectivePath` until this batch: a deleted declaration leaves its
  `/** ... */` behind when only the prototype is removed. Read the block after a deletion.



## 2026-12-03 — a refused surface change states nothing; two gates learn their rule

- `PassChain::resize()` and `rebindContent()` now state their edit as `restate(candidates)`: the rows are written only
  when the engine took the whole shape. `resize` used to write `row.declaration.viewport` first and `(void)apply()`
  afterwards, so a refused resize left the chain stating rectangles the engine never took, and the next unrelated
  `apply()` (a switch, a mode, a rebuild) published them. Witness
  `PassChainTest.ARefusedSurfaceChangeStatesNothing` (red on the old body: 400 vs 100). `rebindContent`'s hand-rolled
  rollback is gone too - `commit` is the one "the table follows only a taken shape" implementation
  (`graphics-architecture.md` 2.21).
- `check_comment_blocks.py` rule 3: a doc block that names no entity is followed by the declaration it documents,
  never by another doc block - the orphan class the previous section's last bullet describes. An ENTITY tag
  (`@file` / `@namespace` / `@class` / `@defgroup`, ...) may open a block with `@brief` after it; the old exception
  knew only `@file`. Seven orphans left the tree (`AxisGizmo::onFrame` and `AttachmentPolicy::depthOnly` each carried
  a second brief, `SharedTask::await_suspend`, two test briefs for tests that no longer exist, and the `.cpp` copy of
  BuiltinShaders' ONE-OBJECT note); three floating notes became `@file` / `@namespace` blocks.
- `check_design_docs.py` rule R8: a stable ID is defined in ONE feature area (a child subsection may elaborate its
  parent's index). `graphics-architecture.md` defined `F14` twice - Composition in 3.3, Compilation in 3.4 - and no
  gate failed, so every later reference to F14 was ambiguous. Composition is now `F22`, the next free number.

## 2026-12-04 — the view's input is a tool protocol (P1)

- `Tool` / `ToolContext` (`Tool.hpp`) and `Picker` (`Picker.hpp`) land. `InputRouter` gains press arbitration
  (`Claim::None` / `OnPress` / `OnRelease`), exactly one terminal per gesture, `kClickSlopPixels`, `activateTool` /
  `deactivateTool` / `cancelGesture`; `SceneView` gains `activateTool` / `deactivateTool` / `tool()` /
  `cancelGesture` and a private `ToolAdapter` that answers `ToolContext` from `areaWidth()` / `areaHeight()`.
- TRAP (a pick's unit): the Qt host pushes `QMouseEvent::position()` — LOGICAL pixels — although `InputEvent.hpp`
  says "device (pixel) units". `ToolContext::pixelExtent()` therefore returns the same `areaWidth()` / `areaHeight()`
  the manipulator is given (`applySurfaceGeometry`), never a ratio-scaled number: mixing the two puts a pick one DPR
  off the element under the cursor, which is exactly design `P1`. `PickerTest.ThePixelExtentIsTheEventsOwnUnit`
  pins the rule (double both the extent and the pixel, same hit).
- TRAP (teardown): `~InputRouter` / `~SceneView` report NOTHING to a tool (the router borrows it). An owner with an
  activation to end calls `deactivateTool()` itself while everything is whole — `MeshRenderView::~MeshRenderView`
  does, and `SceneViewToolTest.TeardownNeverCallsTheTool` pins that the view's own destruction calls nothing.
- A release whose press a tool claimed never reaches the manipulator: `navigating_buttons_` records the buttons the
  manipulator was actually told about, so an unmatched release is dropped (no phantom `onMouseRelease`).
- A pending (`Claim::OnRelease`) press sees NO moves: the router alone decides from travel whether it was a click,
  and hands the drag to navigation replayed from the press pixel (the orbit manipulator reads absolute positions).
  `onCancel(Abandoned)` arrives before that replay, so a tool that painted nothing cannot paint a drag.
- `SurfaceWindow::focusOutEvent` calls `view->cancelGesture(FocusLost)`; with no tool gesture the router hands the
  manipulator a synthetic release at the last pointer position, or it keeps steering the camera on hover (`Z17`).
- MeshStudio: `ModelPickManipulator` is deleted. ONE `MeshPickTool` (header-only, `Claim::OnRelease`, left button
  only, `kOverlayLayer` mask) reads the Ctrl chord itself — a router holds ONE active tool and the product has no
  mode switch, so "two tools" became one tool with two selection targets and today's UX is unchanged. It is named
  for the act (it reports a pick); "selection" stays the view's word. `MeshRenderView::selectAt` now takes the
  `RayIntersectionResult`, and `frameNode` casts the default `OrbitCameraManipulator` for `fitToBox`.
- REVIEW (same day): "hover" is a move while NO BUTTON IS DOWN (`buttons_down_`), not "navigation is idle". A press
  nobody owns — no manipulator, or one the tool declined with no fallback — is still a drag, and the first version
  (gated on `navigating_buttons_`) offered its motion to the tool as hover (`AButtonDownIsNeverHover`).
- REVIEW (same day): `ToolContext` also answers `presentedCamera()`, so a tool that builds its own `Picker` (a second
  mask, a handle query first) can state all four facts; without it the second picker silently aimed with the LIVE
  camera — the one-frame-off defect `Picker` exists to prevent. `picker()` stays the convenience for the usual case.
- REVIEW (same day): `cancelGesture` clears BOTH `navigating_buttons_` and `buttons_down_`, because a lost surface
  is the host saying it no longer knows what the pointer is doing; keeping the bits leaves hover switched off until
  a press that may never come.
- REVIEW (same day): SWITCHING DOCUMENTS is a focus loss for the hidden page. `CentralDocumentHost` calls exactly one
  `activate()` / `deactivate()` pair per switch, so MeshStudio's `MeshRenderView::deactivate()` now calls
  `view_->cancelGesture(FocusLost)`; without it a gesture armed on the hidden view stays armed (the release lands on
  the page that replaced it), and the next press on that document is swallowed by "a gesture is already running".
  The activation is NOT dropped: the tool stays the view's, only the gesture ends
  (`MeshStudioTest.SwitchingDocumentsCancelsTheGestureTheHiddenViewWasHolding`).
- Tests: `test_graphics` gained `InputRouterTest` (17 cases), `PickerTest` (5), `SceneViewToolTest` (6); the two
  MeshStudio selection tests now push through `SceneView::pushEvent`. Full ctest 64/64.

## 2026-12-10 - the router's state is one owner per button

- The review found two real defects in `InputRouter`: (1) a navigation drag's release was swallowed while a tool
  gesture was in flight (`onRelease` returned early on "another button's release"), so `navigating_buttons_` stayed
  set and the camera kept steering on hover after the user let go; (2) `cancelGesture()` returned after ending the
  tool's gesture and never ended navigation's drag, so a lost surface left the camera steering. Both were products
  of four fields describing one fact: `gesture_`, `gesture_button_`, `navigating_buttons_`, `buttons_down_`.
- Fix (same day): the state is ONE per-button ownership table - `ButtonOwner { Up, Nobody, Navigation, ToolPending,
  ToolCaptured }` in a `std::array` indexed by `MouseButton`. Ownership is assigned at the press and a release goes
  back to it, so the invariant "the release reaches whoever was told about the press" is structural, not remembered
  per branch. `Gesture`, `gesture_button_`, `navigating_buttons_` and `buttons_down_` are deleted. Consequences kept
  on purpose: a press nobody accepted is `Nobody` (still down, so never hover); a press of another button during a
  tool gesture is `Nobody` (the tool holds one gesture); `Replaced` / `Deactivated` leave the armed button `Nobody`
  (still down), while `cancelGesture()` clears every slot to `Up` and hands navigation a synthetic release at the
  last pointer position.
- `InputRouter::activateTool` / `SceneView::activateTool` were `bool` here; **superseded 2026-12-31**: both are now
  `void` (null tool deactivates; a non-null tool with null context throws `std::invalid_argument` leaving the active tool
  alone). See `ADR-2026-12-31-tool-activation-is-a-void-command.md`.
- Tests: `InputRouterTest` 21 cases - new `NavigationsReleaseArrivesWhileAToolClickIsArmed`,
  `NavigationsReleaseArrivesWhileAToolGestureIsCaptured`, `FocusLossEndsBothAToolGestureAndANavigationDrag`,
  `APressOfAnotherButtonDuringAToolGestureBelongsToNobody`; `RecordingTool` gained an optional `claims_button`
  (a real tool names its button; the old helper claimed every button, which is why the coexistence case had to be
  written with a left-only tool). `test_graphics` and `test_gui` green.
- Docs: `graphics-interaction.md` 2.3 now states ownership per button and the per-button state diagram; the two
  remaining gaps are backlog `T95` (no click count in `MouseEvent`) and `T96` (no hover-leave terminal).

## 2026-12-10 - a key names an identity (B4-B7 of the residency-lifetime plan)

- **What landed**: the identity half of the backend's residency tables. A row is keyed by the value's OWN
  `ContentRef` where the value has one - `GeometryDescription::ref()` (the `NodeId` `Geometry` inherits + the revision;
  `revision()` now reads the ref, so the two cannot disagree), `ShaderProgramDescription::ref()`, `Texture::ref()`
  (`Texture` mints the one `TextureId` that was missing, on the constructor's last line and released right after the
  destructor's first statement) - and `ResidencyClaims::Key` is that ref. The upload table keeps `StreamKey{address,
  revision}`: a `Buffer` names no identity, and its lease is what keeps the address honest. `ProgramKey` is
  `{ContentRef, variant}` and `ProgramEntry::program` is gone (the key carries it); `FrameBuilds::resolved_` and
  `ContentImages::textures` are `ContentRef`-keyed.
- **What was DELETED**: the "is this row really my value, or a predecessor at my address?" guard at `ensureGeometry`,
  `ensureProgram` and `viewFor`, and `sweepUnheldGeometries`' unreachable null-share probe. `C8` is now the key itself:
  the registry moves a released slot's generation and retires a wrapped one, so a recycled address is a different
  identity. A row found under a live identity RE-LEASES it, which covers the one case the registry cannot separate: a
  host that sets a geometry's revision back to an older number builds a second description object for one identity.
- **The two smaller defects**: `~RenderEngine` announces `announceDead()` as the destructor body's FIRST statement
  (it announced after `teardown()` under a comment that claimed the opposite), and the placement is now a rule with a
  gate - `scripts/check_lease_announcement.py` (ctest `check_lease_announcement`) reads every `LeaseCell` owner under
  `src/` and fails when `announceAlive` is not a constructor's last statement or `announceDead()` is not a destructor
  body's first. `TargetTable::Lease` became `TargetTable::Claims` (`lease(driver)` -> `claim(driver)`): `Lease` means
  liveness in this tree and that type means mutual exclusion, the opposite promise (`G6`).
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` `11u` - `GeometryDescription` and `Texture` each gained a data member;
  baseline line appended (`0d15444c...`).
- **Where the rule lives now**: `ADR-2026-12-10-a-key-is-the-identity-the-value-carries.md` (decision, the nine rejected
  options, the four settle-questions and their answers), `vk-backend.md` 2.5 / 2.18 / 2.25 / `N11`,
  `graphics-architecture.md` 2.21's backend bullet, `graphics-sessions.md` 2.4 / 3.1.5, `graphics-threading.md` 2.22 /
  `C27`, `graphics-content-lifecycle.md` 2.10. The research page
  `graphics-2026-12-10-a-key-names-an-identity.md` was converted and deleted (git holds it); backlog `T104` / `T105`
  retired.
- **Tests**: `test_vk` 305 (304 passed, 1 allocator-dependent skip), `test_graphics` 795, `test_core` 178;
  `ResidencyClaimsTest` names a key by value (`testKey()`), `ResidenceWireTest` asks `description->ref()`.
  Mutation that proves the gate: a statement moved above `announceDead()` in `~Texture` reddens
  `check_lease_announcement`.

## 2026-12-10 - a row proves the ref (the follow-up audit of B4-B7)

- **What was wrong**: `bindingsCurrent` returned TRUE for a description whose SHAPE the row was not built from (it
  called that "a shape edit, answered by a new description"), while `ensureGeometry` re-leased the row for exactly that
  case - two answers to one question in one file. It was also only half a check: the upload half compares
  `StreamKey{address, revision}`, and the SLICE is not in that key (deliberately - one arena serves many segments), so a
  re-sliced geometry whose ref a host reports again drew the PREVIOUS segment with no refusal anywhere.
- **The rule now**: a row is `bindingsCurrent` when it is shaped for this description AND every binding names the upload
  at the offset and count this description states - "what `fillStreams` would write", computed by one shared arithmetic
  (`channelShapeOf` / `indexShapeOf`) so the resolve and the probe cannot disagree (`G6`). `republish` shapes its
  replacement FROM the description (`shapedFor`) instead of copying the row it replaces, which also re-leases the live
  value. `fillStreams` lost its two unreachable "wider than the row" guards: being shaped for the description is a
  stated precondition (`shapedFor` is every caller's first step).
- **The second defect found while writing the witness**: `failGeometry(..., vn::String why)` took the reason BY VALUE and
  did `(void)why`, so the caller's `why` was moved out and the refusal reached the host as
  "vk: the geometry's streams could not be uploaded" - the specific cause ("an index stream could not be uploaded", "a
  component count Vulkan has no format for") never got there. The parameter is gone: the reason stays the caller's.
- **The witness**: `VkResidencyTest.AReferenceReportedAgainWithAnotherSliceDrawsTheSegmentItNames` - one six-vertex
  buffer, non-indexed, sliced to three vertices and back under an old ref: the frame must draw the three-vertex segment
  (one half of the target red, not two), and a channel the row never held must be uploaded (1 stream).
  Mutations verified: dropping the offset/count comparison reddens the picture half (2 halves red); returning true for
  the slot-count branch reddens the upload half (0 uploads).
- **Trap found**: `Geometry::description()`'s `DescriptionCache` compares the REVISION, so once a value exists for a ref
  it keeps answering it - a second value for one ref only appears when the cache moved on to another revision first.
  That is how a test can produce the "one ref, two shapes" case at all (describe revision 4 without drawing, then
  report revision 1).
- **Docs**: `vk-backend.md` 2.5's new bullet ("a row proves the ref where proving it is free") also states the
  asymmetry - the PROGRAM table takes the ref at its word, because a program's shape is its TEXT and comparing text is
  per-frame work (`G10`); the ADR-2026-12-10 gained a dated Addition. Three headers stopped saying a cache "keys a row
  by this value's ADDRESS" (`GeometryDescription`, its `lease()`, `ShaderProgramDescription`), and `GeometryId`'s line
  now says a `Geometry` is a `Node` that names itself with a `NodeId`.
- **Numbers**: `test_vk` 306 (305 passed, 1 allocator-dependent skip); every gate green (comment blocks, api style,
  include hygiene, doc symbols, public docs, header symbols, export annotations, ai docs --strict, design docs, cross
  refs, backend abi 11u, lease announcement).

## 2026-12-10 - the row takes the ref at its word, and the gate stops accepting a guard

- **Withdrawn**: yesterday's "a row proves the ref" repair in `bindingsCurrent` (it compared the row's shape and its
  offset/count against the live description and re-shaped on a mismatch). Reasons: (a) it cannot be completed - the VALUE
  half (a program's text, a buffer's contents) is compared nowhere, so a byte rewrite under a rolled-back revision keeps
  drawing the first value; (b) it made one contract answered two ways across five tables (`G1`) and paid one live read
  per binding per frame (`G10`); (c) `Geometry::setRevision`'s @warning is the contract, and the repo's Contract-First
  rule says a branch that only fires for a contract-violating caller is noise. What stays: the BOUNDS answer (`false`
  when a description has more channel slots than the row - it cannot be indexed, so resolve) and `republish` shaping its
  replacement from the description (one shape source, and the lease is the LIVE value's).
- **Where the finding lives now**: `vk-backend.md` 2.5 says "a table takes the ref at its word" for all five tables;
  §7 gains `D16` (the rejected repair and why); backlog `T106` (make a revision report always move forward - the only
  place the hazard can be removed, and a documented answer change of a public verb). `graphics-content-lifecycle.md`
  2.10 stays the SDK-side statement.
- **The engine's guard**: `~RenderEngine` wrapped `announceDead()` in `if (lease_cell_ != nullptr)`, which the lease gate
  accepted because `first_statement` reads up to the next depth-0 `;` and the guard's text was glued to the statement
  after it. The cell is now minted by the constructor's INITIALISER LIST (so a constructed engine always has one), the
  destructor states death as a plain first statement, and the gate requires the announcement to be the WHOLE statement
  (`is_the_announcement`: no `{`, call at the end). Mutation: guarding `~Texture`'s announcement now reddens the gate;
  before this it passed.
- **`ContentRegistry::allocateHandle` is not `noexcept` any more**: it allocates a slot, so an OOM must reach the content
  object's constructor and be refused there, not terminate the process inside a `noexcept` promise (the public
  `allocate<Tag>()` never claimed more).
- **Numbers**: `test_vk` 305 (304 + 1 allocator skip; the withdrawn witness is deleted, git keeps it), `test_graphics`
  795, `test_core` 178; gates 17/17; TSan `VkResidencyTest.*:StreamSharingTest.*:ResidencyClaimsTest.*:TargetTableTest.*`
  0 warnings; clang-format clean.

## 2026-12-14 - a pass states its attachments as ONE value (`AttachmentPolicy` gets its own header)

- **What was wrong**: `PassDesc` kept SIX fields for one fact - `clear_enabled`, `clear_color`, `clear_extra_colors`,
  `clear_depth`, `color_ops`, `depth_op` - whose interaction was a precedence rule in prose (`color_ops` EMPTY means
  "the group flag decides"), and `RenderPass::attachmentPolicy()` then TRANSLATED them into the `AttachmentPolicy` the
  frame value carries. So one concept had two homes with an identity-plus-defaults function between them, and the
  declaration and the resolved value could drift by a field the translation forgot. The same shape `Target` and
  `Output` had already outgrown (B14 for the fields, and `Output::whole_target` + `Output::image` could still both be
  set, refused only at runtime as `InvalidOutput`).
- **The rule now** (`graphics-architecture.md` 2.22): a declaration states one fact as one VALUE whose `Kind` (or
  whose absence) says which form is live. `PassDesc::attachments` is `std::optional<AttachmentPolicy>` and
  `PassDesc::output` is an `Output` whose `Kind` is `None` / `WholeTarget` / `Image`; the attachment policy is the
  SAME type `PassDraw::attachment_policy` carries, so nothing is translated.
- **The three named policies** exist because the two dimensions are independent: `depthOnly()` (keep the picture, own
  the depth - a HUD), `colorOnly(color)` (clear the colour, keep the depth - a composite presenting over a G-buffer's
  depth), `drawOver()` (clear nothing). `AttachmentPolicy::statesAnything()` answers "does this announce an attachment
  fact" (a per-attachment op counts even with both flags false), and `defaultClearColor()` is the ONE spelling of the
  #333333 grey that used to be a file-static `kDefaultClearColor` in `RenderPass.cpp` (a doc reference in
  `RenderPass.hpp` pointed at a constant no reader could reach).
- **"States nothing" vs "states clear-nothing"**: the ABSENCE of the policy means "the kind's policy" (Scene clears
  both to the grey, Fullscreen clears neither); `drawOver()` states clear-nothing and is carried as NO policy. A Scene
  pass that says nothing therefore CLEARS - the pair is the reason `drawOver()` had to be named rather than inferred
  from two false flags.
- **Contract changes a host sees**: `PassDesc`'s six attachment fields are deleted (a host writes one
  `AttachmentPolicy`, or writes nothing at all for the kind's policy); `Output::whole_target` / `Output::image`
  are replaced by `Output::wholeTarget(name)` / `wholeTarget()` / `oneImage(image)` / `oneImage(name, image)` /
  `nameOnly(name)`, and `Output::isValid()` is deleted. `PlanProblemCode::InvalidOutput`, its `planCodeText` token and
  `engine.pass.output_invalid` are DELETED (no producer can exist); `InvalidTarget` stays because `Target`'s form
  fields are public data. `AttachmentPolicy` is now a host-written type, so 2.18's rule put it in its own header
  (`AttachmentPolicy.hpp`, included by `FrameDescription.hpp` and `PassDesc.hpp`).
- **Default-colour change, stated**: `AttachmentPolicy::color` used to default to `Colorf{}` (transparent black) with a
  note explaining that the initialiser "does not describe a clearing frame"; it now defaults to the module's grey, so
  "states the default" and "states nothing" answer the same colour. The in-tree sites that relied on the old default
  all set the colour explicitly.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` `12u`, baseline line appended. **No layout moved** - the contract surface
  hash moved because a type left `FrameDescription.hpp` and one data member's initialiser changed; the bump is the
  gate's textual freeze asking, and the baseline comment says exactly that.
- **Tests**: new suite `AttachmentPolicyTest` (5 cases) - the default is the grey, the three named policies say their
  dimensions, a silent Scene pass clears and announces its kind's policy while `drawOver()` does not, a stated policy
  reaches `PassDraw` field for field, and a draw-over policy is carried as no policy. Mutation-verified: rebuilding the
  value from its flags in `attachmentPolicy()` reddens the round-trip case; returning `nullopt` for a silent Scene pass
  reddens the kind-policy case (the FIRST version of that case passed under that mutation - it asserted the public
  accessors only, which do not go through `attachmentPolicy()`; the `PassDraw` assertion was added because the probe
  found the hole).
- **Numbers**: `test_graphics` 804 (797 + the 5 `AttachmentPolicyTest` cases + 2 `PlanTest` `Target` cases), `test_vk`
  305 (304 + 1 allocator skip), `test_core` 178, full build exit 0, **17** static gates green. `test_gui`'s 22 red
  cases are the environment's missing translation catalogs (`lrelease` is not installed; `find build -name '*.qm'`
  is empty) and every one of them compares a translated literal - unrelated to this batch and red before it.
- **ABI, both halves**: `VN_RENDER_BACKEND_ABI_VERSION` `12u` for the attachment batch, then `13u` for the closed
  `Target`; two baseline lines appended. NEITHER moved a byte offset - a type left `FrameDescription.hpp`, one data
  member's initialiser changed, and five members were renamed to `_` - but the gate freezes DECLARATIONS, so the
  number moves with them and the baseline comment says exactly which thing the human checked.
- **Trap for the next batch**: `Output`'s NAME and its CLAIM are two independent facts on purpose (the built-in shadow
  map claims its whole target and publishes no key, because consumers sample it by identity). Do not "unify" them into
  one field - `publishes()` is about the name, `kind` is about the claim.
- **`Target` is CLOSED in the same batch** (the second half of 2.22): its five form fields are private, the three
  factories (`window()` / `explicitTarget(target)` / `transient(identity, shape, extent)`) are the only way to build
  one, and read-only accessors (`kind()` / `isWindow()` / `isExplicit()` / `isTransient()` / `target()` // `name()` /
  `extent()` / `shape()`) are the only way to read one. `ImageInput` was already closed, `Output` closed with the
  attachment batch, so all four "which form is live" members of `PassDesc` now agree (`G6`). The state that vanished
  is "two forms at once" (`InvalidTarget` used to report it); what survives is a MISSING PAYLOAD, and
  `explicitTarget(nullptr)` deliberately KEEPS the null explicit form so the plan refuses it - folding it into the
  window would draw a bake into the surface (`validatePlan` now names both arms in one sentence).
  **`target()` is a borrowed `rptr`** (the declaration's owner keeps the target alive), so a reader that outlives
  the pass takes its own `intrusive_ptr`: `PlanTest`'s orphan-target case does exactly that and would dangle otherwise.
  Witnesses: `PlanTest.AnExplicitTargetThatNamesNothingIsRefused` (mutation `isValid() -> true` reddens it) and
  `PlanTest.ThePlanReadsBackTheFormEachPassWasDeclaredWith` (mutation `PassTable::plan()` rewriting `desc.target =
  Target{}` reddens it - and note the read-back is the ENGINE's order, so a case must find its row by NAME, not by
  declaration index: the first version of that case failed on precisely that).

## 2026-12-15 - a pass states its draw program as one field

- **What was wrong**: `PassDesc` kept two fields for one question - `program` (Fullscreen) and `program_override`
  (Scene's per-command override) - and `Plan.cpp` refused each on the other kind with `FieldUnusedByKind`. That is
  two declarations plus a refusal rule for a fact whose meaning is decided by `DrawKind`, beside `content` which is
  already one field with two readings by kind; and `RenderPass::programOverride()` / `FullscreenPass::program()`
  gave two accessor spellings for the one declaration member.
- **What landed**: `PassDesc::program` is ONE field for both kinds (Scene: per-command override; Fullscreen: the
  program it draws through) with docs saying so; `PassDesc::program_override` deleted; `RenderPass::program()`
  reads `desc_.program` and `FullscreenPass::program()` is inherited; `Plan.cpp` drops both program arms of
  `FieldUnusedByKind` (layer mask and topology remain); `RenderPass::fillPassFacts` maps `desc_.program` to
  `PassDraw::program_override` only for Scene (Fullscreen keeps `DrawPacket::program`); all in-tree callers migrated
  (`BuiltinPipeline`, `PassChain`, demo scene, tests, guide, design docs).
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 14u -> 15u; `PassDesc` layout moved (two `intrusive_ptr` members
  collapsed into one); baseline line appended. The old accessor name is recorded in the 15u revision list with
  `[drift-ok]`.
- **Tests**: `test_graphics` 807/807, `test_vk` 305 (304 passed + 1 allocator skip), all 14 static gates green.
  Updated witnesses: `PlanTest.AFieldTheKindDoesNotReadIsRefused` now accepts a Scene pass with `program` and checks
  it applied; `PassDrawTest.WhatAFullscreenPassDescribesIsWhatItAnnounces` asserts the full-screen pass keeps its
  program on the packet and leaves `PassDraw::program_override` null.
- **Truth sweep**: `AttachmentPolicy` class note now states absence = the kind's policy (it still said absence
  draws over); `StateResolution` "two items" -> "items"; `FullscreenPass.hpp`, `graphics-frame-pipeline.md`,
  `appfw-render-view.md`, `ViewerOptions.hpp` and the guide updated from `program_override` to `program`.

## 2026-12-15 - a surface target answer is one value (`SurfaceTargetStatus` + target)

- **What was wrong**: `RenderDevice::createSurfaceTarget` answered one question with two values - the returned
  `rptr<WindowPresentTarget>` and an optional out-parameter `SurfaceTargetResult* why`. Every caller declared and
  pre-initialized a `why`, passed `&why`, and then matched the pointer against the code; a caller that passed null got
  no reason, and an implementation could hand out a target with a status that disagreed. It was the last graphics
  verb still violating the readback family's rule (`graphics-rendering.md` 2.9): a verb with a product returns ONE
  `*Result` carrying its `Status`; `createSurfaceTarget` HAS a product yet used the no-product spelling.
- **What landed**: `SurfaceTargetStatus : std::uint8_t { Ok, NoPresentation, UnsupportedSurface, WindowOccupied }` is
  the code, and `SurfaceTargetResult { SurfaceTargetStatus status; rptr<WindowPresentTarget> target; ok(); explicit
  operator bool(); }` is the answer `createSurfaceTarget()` returns. The constructor takes both, so there is no
  default-constructed answer and the target is non-null exactly on `Ok`. The out-parameter is deleted; the vk device,
  `SurfaceLedger`, appfw's `SurfaceWindow`, test doubles and guide snippets migrated (`answer.ok()` /
  `answer.status` / `answer.target`).
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 15u -> 16u; the virtual re-signed and the by-value layout changed;
  baseline line appended. `SurfaceTargetStatus` states `std::uint8_t` because the enum crosses the boundary inside
  the answer; `Readback.hpp`'s naming note now points at `SurfaceTargetStatus`. `graphics-rendering.md` 2.9 and
  `vk-backend.md` updated. `SurfaceLedger` now reads `own.ok()` / `own.target`; `SurfaceWindow` switches on
  `answer.status`.
- **Tests**: strengthened witnesses in `HeadlessBackendTest` (a refusal carries no target, `ok()` and the explicit bool
  agree), `VkProbeTest`, `VkWindowPresentTest`; `GraphicsTest`, `PlanTest`, `PassScheduleTest` and
  `RenderControlTest` doubles return the answer; `test_graphics` 807/807, `test_vk` 305 (304 passed + 1 allocator
  skip), all static gates green.

## 2026-12-15 - an off-screen preview is a pair of rows on its PassChain (T107)

- **What was wrong**: `addOffscreenToScreen` registered its scene source pass and PiP fullscreen pass under the
  engine's own identity and answered only a borrowed `FullscreenPass`; no host handle could drop the pair, so a
  returned chain did not own the preview rows it had just built (`GuideExamplePasses.cpp`) and a second preview with
  a different output name left its rows and target behind.
- **What landed**: `addOffscreenToScreen(PassChain&, Camera&, intrusive_ptr<Scene>, output_name, ...)` returns
  `bool` and only DECLARES the two rows on the caller's chain: the Geometry-stage source pass
  (`<output_name>_source`) and the Preview-stage fullscreen PiP (`<output_name>_pip`), with the PiP row stated under
  the role `output_name`. The host commits with `PassChain::apply()` and re-anchors the PiP through
  `PassChain::restate(desc)`; `DemoScene`, `GuideExamplePasses`, tests, guide and the architecture table migrated.
  The role-bearing PiP row is declared first, so an empty `output_name` or a role conflict answers false with
  neither row declared; the source row cannot be refused after it. No backend ABI change: `ChainPresets.hpp` is not
  in the backend contract closure.
- **Tests**: `test_graphics` 808/808 (new `TwoOffscreenPreviewsShareAChainWithoutLeakingRows`; updated
  `OffscreenToScreenBuildsExpectedChain` proves both rows leave when the chain drops, and
  `OffscreenToScreenReanchorAnswersTheChainCommit` proves a refused `restate` inside a frame keeps the row and the
  engine declaration), `vn_plugin_demo_plugin` built, all static gates green; `backend_abi` remains 16u.

## 2026-12-15 - a pass node is one class whose kind decides what it is

- **What was wrong**: `RenderPass` and its public `FullscreenPass` subclass carried the old class-per-kind
  model after the declaration became a value (`PassDesc`): `RenderPass` documented `describe()` as "the extension
  point" and exposed virtual `describe` / `writesTarget` / `resolveInputTextures`, while `Plan` refused every
  subclass as unregistrable, and `PassTable::makePassNode` had to pick between two node classes by `DrawKind`.
  A declaration whose kind decided its reading had a second, class-shaped answer to the same question (`G1`,
  `G4`).
- **What landed**: `RenderPass` is `final` and the ONE node type; `DrawKind` selects its reading inside
  `describe()` / `writesTarget()` / `resolveInputTextures()`; the full-screen source (`source_`) and
  `sourceTarget()` live on the one node (cleared when a declaration is adopted); `FullscreenPass.hpp/.cpp` are
  deleted and `RenderPass.cpp`/`EngineCompile`/`PassTable`/tests/demo/guide/design docs migrated. The pass
  extension point is the declaration's data (architecture 2.11/2.22), not a subclass.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 16u -> 17u (`RenderPass` is in the backend contract closure through
  `RenderDevice.hpp`; its vtable and the deleted subclass declaration moved). Baseline line appended.
- **Tests**: `test_graphics` / `test_vk` green; `RenderPassTest.ExecuteIsSugarOverDescribeAndHandsOverAOnePassFrame`
  rewritten to a plain node (the old subclass-only test removed with `DescribeOnlyPass`; the unused `CustomPass`
  test helper removed); `vn_plugin_demo_plugin` built; all static gates green (`backend_abi` 17u).

## 2026-12-15 - a frame carries program values, and the owned frame keeps its whole shape

- **What was wrong**: `DrawPacket` and `PassDraw` carried each program twice - a live `intrusive_ptr<const ShaderProgram>`
  next to its `ShaderProgramDescriptionPtr`, with a fallback rule in `packetDraws` and the vk recorder deciding which
  field won. The frame value channel says "no live objects"; a description already holds the text, identity and revision
  the backend reads. `OwnedFrame` mirrored the borrowed shape by hand and had already drifted: `OwnedPassDraw` dropped
  `depth_range` and `selection`, and `OwnedDrawPacket` dropped the program description, so an owned frame silently lost
  those facts when borrowed.
- **What landed**: removed `DrawPacket::program` and `PassDraw::program_override`; `program_description` /
  `program_override_description` are the one program values (`packetDraws` checks the description only, the vk
  fullscreen plan no longer falls back to an object). `OwnedPassDraw` gained `depth_range` and `selection`,
  `OwnedDrawPacket` gained `program_description`, and `OwnedFrame::borrow` copies them. ABI 17u -> 18u (FrameDescription
  seed layout shrank; baseline line appended).
- **Tests**: `OwnedFrameTest.TheOwnedFrameKeepsWhatItsProducersReleased` now witnesses depth range, selection and both
  program descriptions surviving their producers (including the stage text); `test_vk` fixtures migrated to assign the
  description value only; `test_graphics` / `test_vk` / `vn_plugin_demo_plugin` green and all static gates green.

## 2026-12-15 - a light names itself with a handle, and its type says which payload is live

- **What was wrong**: `LightValue` named its light by its raw address (`const void* identity`) while every other
  content fact carried a `ContentId` handle, and it carried `has_direction` / `has_position` booleans derived from
  `LightType` - two answers to "which fields are live", with `has_position` silently dropping a hand-built point
  light and `has_direction` doing the opposite for a directional one.
- **What landed**: added `LightTag` / `LightId` in `ContentId.hpp`; `Light` mints `id()` at construction and releases it
  at destruction; `LightValue::id` replaces `identity`; `Scene::lightSet` keys by `(LightId, revision)`;
  `RenderTarget::shadowOf` -> vk `ShadowSource::light` keeps a `LightId`; `packedSlotOf` takes `LightId`. Removed
  `LightValue::has_direction` / `has_position`; `lightTypeHasDirection` / `lightTypeHasPosition` are the one answer,
  used by `Light::value()`, the packer and tests. A disabled light is the only non-ambient light that takes no slot.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 18u -> 19u (LightValue layout: handle replaces pointer, two bools removed).
- **Tests**: new `LightBlockTest.ALightValueNamesItsLightAndItsTypeSaysWhichPayloadIsLive`; `LightBlockTest` slot test
  migrated to `LightId`; `test_graphics` / `test_vk` green; demo built; all static gates green (`backend_abi` 19u).

## 2026-12-15 - a texture's kind is stored once, and an unset projection is absence

- **What was wrong**: `Texture::kind()` was virtual while the base already stored `kind_`, so `Texture2D` and `CubeMap`
  each returned a second constant for the same fact (the subclass answer could disagree with the stored kind).
  `RenderTarget` kept `producer_view_projection_` plus `producer_view_projection_stated_`, and returned the identity
  matrix when unset - "unset" and "a producer stated the identity projection" were one value plus a bool.
- **What landed**: `Texture::kind()` is non-virtual and returns the stored kind (the named subclasses pass it to the
  protected constructor and no longer override); `RenderTarget::producerViewProjection()` returns
  `const std::optional<Mat4d>&`, `hasProducerViewProjection()` is gone, and the vk shadow resolver / tests ask the
  optional. Also corrected the stale `DrawListSource` header note (the frame source is the internal snapshot source;
  `Scene::collectDrawItems` is the content-side query, not a second frame source).
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 19u -> 20u (Texture's virtual list and RenderTarget's layout/declarations
  are in the backend contract closure).
- **Tests**: new `RenderTargetTest.AStatedProjectionIsOptionalAndIdentityIsAValue`; `test_graphics` / `test_vk` green;
  demo built; all static gates green (`backend_abi` 20u).

## 2026-12-15 - every public graphics enum states its underlying type

- **What was wrong**: the 28 public `enum class` declarations in the graphics SDK left the underlying type to the
  implementation, so a value's width was a compiler choice rather than part of the API's layout (the rule is that a
  public enum appearing in a value field or crossing the seam states its width; appfw's batch did the same).
- **What landed**: every public enum states `std::uint8_t` (small vocabularies: `LightType`, `AlphaMode`,
  `TextureSlot`, `PassStage`, `PolygonMode`, `DepthPolicy`, `Topology`, `CompareOp`, `CullMode`, `BlendFactor`,
  `RenderTarget::ColorFormat` / `DepthFormat`, `ShaderStageType`, `ShaderAbi::VertexAttribute`, `Texture::Kind` /
  `CubeMap::Face`, `ImageRef::Kind`, `DevicePresentation`, `Camera::ProjectionType`, `CameraManipulator::Mode` /
  `DragAction`, `MirrorMode`, `ShadingMode`, `ShadingPath`, `ViewDependence`, `AutoRotateMode`,
  `FullscreenCopyChannels`, `RayIntersection::Mode`); headers that lacked `<cstdint>` include it.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 20u -> 21u. The values in the contract closure that store one shrink
  (`LightValue::type`, `PassDesc::stage`, `PassRenderState`, `Primitive::topology`, `RenderState`,
  `MaterialParameters::alpha_mode`, `RenderTarget`'s attachment formats, `Texture::kind_`,
  `DeviceDesc::presentation`, `Camera::projection_type_`), so the following members move; baseline line appended.
- **Tests**: `test_graphics` / `test_vk` green; static gates green (`backend_abi` 21u).

## 2026-12-15 - borrowed graphics references are spelled rptr in the public API

- **What was wrong**: the public graphics signatures mixed bare object pointers with the ownership vocabulary: newer
  headers said `rptr<T>` while `RenderDevice` (`createFrameDriver` / `setRenderTarget` / `releaseRenderTarget` /
  `readColorImage` / `readDepthImage` / `makeReadbackImage`), `RenderFrameExecutor` (`executeFrame` / `prepareFrame`),
  `Scene::collectDrawItems`, `Geometry::buffer` / `primitive` / `bvh`, `DrawItem::primitive`,
  `ShaderProgram::stage` and `variantOf` spelled a borrowed reference `T*` - so a reader could not tell borrowed
  from owned from the declaration alone (`graphics_global.hpp` names `rptr` as the one borrowed spelling).
- **What landed**: those signatures spell `rptr<T>` / `rptr<const T>` (no type, layout or vtable slot changed -
  `rptr` is a `T*` alias); headers that lacked `<vine/rptr.hpp>` include it. Added the missing `[drift-ok]`
  hatch on the 18u `DrawPacket::program` / `PassDraw::program_override` names in `BackendAbi.hpp` (a pre-existing
  `check_header_symbols` finding).
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 21u -> 22u: no layout or vtable slot moved, the frozen declaration text
  did; baseline line appended.
- **Tests**: `test_graphics` / `test_vk` green; static gates green (`backend_abi` 22u, `header_symbols`).

## 2026-12-15 - the pass node's absence is optional, and a final class has no protected surface

- **What was wrong**: `RenderPass` is `final` (one node type whose `DrawKind` selects the reading), yet it still
  exposed `protected` `fillPassFacts` / `attachmentPolicy` / `desc_` - a subclass surface that cannot exist (`G12`).
  And each optional declaration fact was answered as a default value beside a boolean (`hasViewport()` +
  `viewport()` returning `Viewport{}`; `depthView()` returning an invalid `DepthView` for both "no statement" and an
  engaged invalid view), unlike `depthRange()` and the just-changed `RenderTarget::producerViewProjection()`.
- **What landed**: `RenderPass::viewport()` returns `std::optional<Viewport>` (`hasViewport()` deleted);
  `RenderPass::depthView()` returns `std::optional<DepthView>` (exactly the declaration's own value, so an engaged
  invalid view - the explicit "no borrowed depth" statement - stays distinguishable from unset). Callers migrated:
  `EngineCompile`, `PassTable`, `RenderEngine`, tests. The protected block is private; the `attachmentPolicy`
  doc says why (the node's own describe/writesTarget read it).
- **Docs**: `PassDesc::depth_view`'s comment states the engaged-invalid meaning; the guide's `depthViewOf()` sentence
  now says it takes an owning `intrusive_ptr` (it was wrong about a raw pointer).
- **ABI**: unchanged at 22u (no data member or virtual moved; the ABI gate hashes layout, not non-virtual accessors).
- **Tests**: new witness assertion in `RenderPassTest.ViewportObjectDefaultsAndRoundTrip` (`depthView()` absence);
  updated `ViewportObjectDefaultsAndRoundTrip`, `RenderAreaTest`, `ChainRegistrationTest`, `GraphicsTest` and
  `DepthViewTest`; `test_graphics` / `test_vk` green.

## 2026-12-15 - a query with a product answers one value

- **What was wrong**: three public query verbs still answered `bool` plus an out-parameter -
  `CameraSnapshot::screenRay(screen01, Vec3d&, Vec3d&)`, `OrbitCameraManipulator::pickAt(x, y, Vec3d&)` and the
  virtual `Node::subtreeBounds(Aabbd&)` (overridden by `Geometry`) - so a caller pre-initialised outputs and could not
  read "is there an answer" from the return value alone (the one-answer rule `graphics-rendering.md` 2.9 states for
  readback and surface-target answers).
- **What landed**: `CameraSnapshot::screenRay(const Vec2d&)` returns `std::optional<vn::geom::spatial::Rayd>`,
  `OrbitCameraManipulator::pickAt(double, double)` returns `std::optional<Vec3d>`, and the virtual
  `Node::subtreeBounds()` / `Geometry::subtreeBounds()` returns `std::optional<Aabbd>` (nullopt = the node cannot
  state its bound in its own frame; the walk falls back to world space). Call sites migrated: `Picker`,
  `OrbitCameraManipulator`, `Node`, `Geometry`, `DrawListBake`, `AutoTransform`, tests.
- **Deliberately left**: `RenderPass::describe(scene, PassDraw& out)` stays an out-parameter because `EngineCompile`
  reuses the frame's `PassDraw` buffer across frames (`fillPassFacts` clears but does not free its draw list).
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 22u -> 23u (the `subtreeBounds` virtual slot moved; the other two are
  non-virtual declarations in the closure); baseline line appended.
- **Tests**: `test_graphics` / `test_vk` green; static gates green (`backend_abi` 23u).

## 2026-12-15 - Output is a closed value like Target and ImageInput

- **What was wrong**: `Output` states that its `Kind` says which promise is live and that "promises both" is not
  a shape it can hold, yet its `kind` / `name` / `image` fields were public. Readers used the fields independently
  (`RenderPass::output()` returned `image` without checking `kind`, `EngineCompile` checked `kind` separately from
  `output()`), so one declaration could publish a name while claiming a whole target and one image at once - and a
  test could claim an image with `Kind::None` by assigning the field directly.
- **What landed**: `Output` is closed: fields are private, `kind()` / `name()` / `image()` answer them, and the
  factories (`wholeTarget`, `nameOnly`, `oneImage`) are the only construction. `RenderPass`, `EngineCompile`, `Plan`
  and the tests/DemoScene state factory values or read accessors instead of assigning fields.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 23u -> 24u (no layout moved - same three members in the same order; the
  frozen declaration surface changed); baseline line appended.
- **Tests**: `RenderPassTest.ObjectTypedOutputAndInputImages` checks the factory accessors; `test_graphics` /
  `test_vk` green; all static gates green (`backend_abi` 24u).

## 2026-12-15 - a target's attachment format is optional; absence is not D24

- **What was wrong**: `RenderTarget::depthFormat()` returned `D24` when the target had no depth attachment, and
  `colorFormat(index)` returned `RGBA8` for an index that named no attachment - two plausible default formats that
  hid an absent attachment. The target also stored `depth_format_` beside a `has_depth_` bool: two fields for one
  fact.
- **What landed**: the depth format is one `std::optional<DepthFormat>` (`has_depth_` is deleted), and
  `depthFormat()` / `colorFormat(index)` return `std::optional` (`nullopt` = no such attachment; a borrowed depth
  belongs to its lender, not to the borrower's own field). `hasDepth()` / `isValid()` read the optional, and
  `isValid()` still requires an own attachment so a borrowed depth alone does not make a target renderable. vk
  `TargetTable` dereferences the optionals and still takes a borrower's shape depth format from the lender; tests
  assert the optional answers and out-of-range absence.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 24u -> 25u (`RenderTarget` layout moved: the depth format and its presence
  collapsed into one optional; declarations moved). Baseline line appended; `public_docs_baseline.txt` retired the
  now-documented `depthFormat` return row.
- **Tests**: `test_graphics` / `test_vk` green; all static gates green (`backend_abi` 25u).

## 2026-12-15 - a camera stores one live projection, and the other form's getters are absent

- **What was wrong**: `Camera` stored `projection_type_` beside both parameter sets (`fov_` and the four
  orthographic bounds), so an orthographic camera answered `fieldOfView()` = 45 and a perspective camera answered
  `orthographicHeight()` = 10 - stale parameters from the inactive form, documented "perspective only" rather than
  absent.
- **What landed**: the projection is one `std::variant<PerspectiveState, OrthographicState>` (constructed in place:
  libstdc++'s `variant{}` default-ctor constraint evaluates `is_default_constructible` on a private nested type from
  `std` context and fails), with near / far / aspect common. `projectionType()` derives from the alternative,
  `setPerspective` / `setOrthographic` replace it, and `fieldOfView()`, `orthographicHeight()` and
  `orthographicLeft/Right/Bottom/Top()` return `std::optional<double>` (`nullopt` = the camera has the other form).
  `OrbitCameraManipulator`, `EngineCompile::orthographicShape` and the tests dereference under their projection
  checks; the camera tests witness the inactive form is `nullopt`.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 25u -> 26u (`Camera` layout moved and the declaration surface changed);
  baseline line appended; the 21u history line names the removed `Camera::projection_type_` with `[drift-ok]`.
- **Tests**: `test_graphics` / `test_vk` green; all static gates green (`backend_abi` 26u).

## 2026-12-15 - a camera states its view, derives its view matrix and uses the snapshot's ray

- **What was wrong**: `Camera` cached a `Mat4d view_` beside the stated eye / target / up even though its own doc
  promised the view matrix was rebuilt on demand, and `screenToWorldRay()` implemented a second ray construction
  with an ORTHOGRAPHIC origin on the eye plane while `CameraSnapshot::screenRay()` starts it on the near plane -
  two answers for one pixel (the snapshot test asserted "same line, different starting point").
- **What landed**: the view is the stated eye / target / up (target naming used consistently); `viewMatrix()` calls
  `vn::math::lookAt` per call like `projectionMatrix()`, and `screenToWorldRay()` is
  `CameraSnapshot::of(*this).screenRay(screenPos)` (one implementation; the orthographic origin is on the near
  plane in both). Tests assert the origin agrees; `graphics-scene.md` F24 / `graphics-interaction.md` 2.5 state one
  implementation.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 26u -> 27u (`Camera` layout moved: `view_` removed, `center_` renamed
  `target_`; baseline line appended).
- **Tests**: `test_graphics` / `test_vk` green; all static gates green (`backend_abi` 27u).

## 2026-12-15 - a camera's aspect is a projection parameter and is refused when invalid

- **What was wrong**: `Camera::setAspect` silently ignored a non-positive shape (and did not even reject
  `+infinity`, which passed `aspect > 0` and collapsed the horizontal projection scale to zero), while
  `setPerspective`, `setOrthographic` and `lookAt` refused every state their operation cannot represent.
  `Node::setOpacity` and two docs cited `setAspect` as the precedent for clamping.
- **What landed**: `setAspect(double)` is no longer `noexcept` and throws `std::invalid_argument` for a
  non-finite or non-positive shape, storing nothing (C7's domain rule); the in-tree callers (`SceneView`,
  `FpsOverlay`, `AxisGizmo`) already pass positive shapes (the first two guard non-positive sizes). Updated
  the Camera docs, navigation C7 / T12, scene F7, module guide and the Node opacity comment.
- **ABI**: unchanged at 27u (no layout moved; a non-virtual declaration changed only).
- **Tests**: new `CameraTest.AnAspectThatCannotExistIsRefusedInsteadOfStretchingThePicture`; `test_graphics` /
  `test_vk` green; all static gates green.

## 2026-12-15 - the orthographic window is one value

- **What was wrong**: `Camera` answered its orthographic window through five independent optional getters
  (`orthographicHeight()`, `orthographicLeft/Right/Bottom/Top()`); callers checked one and dereferenced the
  other four, so the invariant that all four are engaged together lived only in the caller, and the private
  `OrthographicState` was a second definition of the same four bounds.
- **What landed**: nested public `Camera::OrthographicWindow` (`left` / `right` / `bottom` / `top` plus signed
  `width()` / `height()`), returned by `std::optional<OrthographicWindow> orthographicWindow()`; the private
  projection variant stores that public value itself and the five getters are gone. `EngineCompile`,
  `OrbitCameraManipulator` and the tests read the window once. Docs: navigation F6 / interface / D4 and the
  module guide.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 27u -> 28u (`Camera`'s variant alternative changed and the nested
  type joins the frozen closure; baseline line appended).
- **Tests**: `test_graphics` / `test_vk` green; all static gates green (`backend_abi` 28u).

## 2026-12-15 - review 45 3D semantics/API fixes (F1, F3-F9; F2/T109 open)

- **What landed**: material slot kind/format validation in `ContentCaches::resolveTextures` (Cube in non-BaseColor or wrong
  sRGB/linear span clears the presence bit and reports `vk.content.material_texture_skipped`); `imaging::generateMipChain`
  (box filter, linear-light sRGB average, odd footprints, float/half support); mirrored pick normal sign; vertex-colour alpha
  through Mask/Blend/depth coverage; additive ambient packing (summed radiance + alpha 1); spot domain [0,90] with strict
  cone setters, `kMaxSpotShadowConeDegrees` = 88, wide spots lit/unshadowed/reported; material `normal_scale` / `occlusion_strength`
  (new `params2` block row), optional `double_sided` resolved by `DrawItem::applyMaterialSides()`; light loop bound pinned
  to `kMaxLights` in `EmbeddedShadersTest`.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 28u -> 29u (`VineMaterialBlock` 64 -> 80 B, `MaterialParameters` grew; baseline
  line appended).
- **Tests**: `test_imaging` / `test_graphics` / `test_vk` green; `backend_abi`, `vk_bindings` (enum-with-underlying-type
  parser fix), and the AI/design/API gates green.

## 2026-12-20 - materials are values bound, not a polymorphic content base

- **What landed**: `MaterialValues` (and its `vn::Object` base) and `MaterialItem` are removed. The material
  vocabulary is `MaterialParameters` (the one value payload), `MaterialDescription` (immutable `ContentRef` +
  values per revision), `Material` (asset content node), `MaterialInstance` (sparse overlay over one asset),
  and `MaterialBinding` (a value naming either, held by `DrawItem` / `Geometry` / `Primitive` / `StateNode`
  and returned by `effectiveMaterial`). `MaterialParameterId` (stable bits) and `MaterialParameterMask` replace
  the bit helpers; `applyMaterialOverrides` copies masked items. The 13 forwarding getters and
  `MaterialDescription::isTransparent` are gone (use `resolved().<field>` and `alphaModeSortsTransparent`).
- **Object and release**: `Material` / `MaterialInstance` no longer derive `Object`; the typed
  `releaseContent(const Material&)` / `(const MaterialInstance&)` overloads added here were later removed by
  `ADR-2026-12-31-graphics-identity-and-outcome-unification` (they were documented no-ops returning a success-shaped
  bool; materials keep no per-material GPU state). `ObjectFamilyTest` pins the non-Object status.
- **ABI / tests**: `VN_RENDER_BACKEND_ABI_VERSION` 36u -> 37u (baseline line appended); `test_graphics`,
  `test_vk`, `test_gui`, `test_robotstudio`, `test_meshstudio` green; `backend_abi`, `header_symbols`,
  `public_docs`, `include_hygiene`, `api_style` clean. ADR:
  `.ai/decisions/ADR-2026-12-20-a-material-binding-is-a-value.md`.

## 2026-12-20 - backend_vk steady-frame allocations and FrameBuilds extraction

- **Steady-frame allocation**: `FrameBuilds` moved out of `ContentCaches` to top-level
  `internal/FrameBuilds.hpp/.cpp`; its `begin()`/`clear()` reuse the resolved-geometry memo and the claim / copy /
  borrow vectors across frames, and `FrameDriver` holds one book for both frame verbs. The pipeline cache lookup
  reuses `pipeline_key_scratch` (compatibility lists assigned in place) and skips vertex-input vector construction
  on a hit; `buildPipeline` takes the key by const reference.
- **Tests/gates**: `test_vk` green; `include_hygiene`, `vk_exposure`, `comment_blocks`, `api_style`,
  `header_symbols`, `public_docs`, `diagnostic_formats`, `vk_layout_literals`, `vk_buffer_creation`, `vk_bindings`
  clean (0 findings). Design docs updated (`vk-backend.md` 2.17/2.21/4.3, `graphics-sessions.md`).

## 2026-12-20 - DeviceCore and first-class FrameDriver (Stage A of the vk backend structure split)

- **What landed**: `Device::Impl` is now `DeviceCore` (`include/vine/backend_vk/internal/DeviceCore.hpp` +
  `src/internal/DeviceCore.cpp`): the shared device state (Vulkan handles, allocator, caches, target table, window state,
  clock + park queue, locks, report episodes, the driver pool) with the clock/queue/retirement and diagnostic verbs
  (`addFrameDriver` / `removeFrameDriver` / `beginFrame` / `finishFrame` / `noteSubmission` / `noteCompletion` /
  `noteDeviceWait` / `retirementNumbers` / `releaseAllParked`, `report` / `reportHostReentry` / `noteDeviceLost` /
  `noteMemoryRefusal`). `Device::FrameDriver` is now the top-level `FrameDriver` (`internal/FrameDriver.hpp` +
  `src/internal/FrameDriver.cpp`), borrowing `DeviceCore`; `FrameBooks` lives in `FrameDriver.hpp` and `FrameRecording` /
  `MovedLayout` in `internal/FrameRecording.hpp`. `Device` is the `RenderBackend` facade: `Device.cpp` keeps lifecycle,
  host verbs and the frame-driver seam, `DeviceReadback.cpp` holds the colour/depth readbacks and `copyImageToHost`, and
  `DeviceReport.cpp` holds frame/diagnostic reporting and the test doors. No public SDK/ABI change (ABI stays 37u).
- **Why**: one owner per concept (`G1` / `G2`): the device's shared state is one explicitly named object the drivers borrow,
  and a driver is no longer a nested class reaching into `Device`'s private members (`P9`); the device facade no longer
  carries the driver or the readback implementations.
- **Tests/gates**: build `vn_plugin_gfx_backend_vk` + `test_vk`; `ctest -R test_vk` green (final run 12.18 s); all static gates green
  (`include_hygiene`, `vk_exposure`, `comment_blocks`, `api_style`, `header_symbols`, `public_docs`, `diagnostic_formats`,
  `vk_layout_literals`, `vk_buffer_creation`, `vk_bindings`, `ai_docs`, `design_docs`, `cross_refs`, `doc_symbols`); changed
  lines and new files clang-format clean. Docs: `vk-backend.md` §2.11 / §4.3, `graphics-sessions.md` §2.7 / §3.1.2 /
  §3.1.9 / §6.9 / §10.1, `graphics-frame-pipeline.md`.

## 2026-12-20 - ContentCaches split into ContentLock / ContentPrograms / ContentGeometry / ContentPlanner (Stage B)

- **What landed**: `ContentCaches` is now the coordinator (one `ContentLock`, the three units `ContentPrograms` /
  `ContentGeometry` / `ContentImages`, the line-width limit and the uniform alignment; forwards release, `endFrame`,
  `numbers` and the layout getters). `ContentPrograms` owns compiled programs (revision × variant), pipelines (shared
  handles), the content / draw / fullscreen set layouts and two pipeline layouts, the pipeline cache and the
  full-screen vertex stage (`ContentPrograms.hpp/.cpp`); `ContentGeometry` owns geometry entries, the
  `(Buffer, revision)` stream table and the `ResidencyClaims` table (`ContentGeometry.hpp/.cpp`); `ContentImages`
  keeps textures / samplers / stand-ins and takes the `ContentLock::Lock` proof on every table verb; `ContentLock`
  (header-only lock + `Lock` proof guard) and `ContentPark.hpp` (`ContentParkFn` seam) are shared; `ContentPlanner`
  (held by `FrameDriver` beside `ContentDraw`) is the frame-head resolver: `planCommand` / `planFullscreen` /
  `resolveTextures` / `resolveImports`. `FrameBuilds` uses `ContentGeometry::GeometryEntry`; `DeviceCore`
  `contentNumbers` / `noteResidency` read `Numbers{programs, geometry, images}`. No public SDK/ABI change (ABI stays 37u).
- **Why**: one owner per concept (`G1` / `G2`): the monolith held four independent kinds of tables plus the planner;
  each unit now owns only its tables, and the planner borrows the three through `ContentCaches`' accessors.
- **Tests/gates**: build `vn_plugin_gfx_backend_vk` + `test_vk`; ctest `test_vk` green; static gates green
  (`include_hygiene`, `vk_exposure`, `comment_blocks`, `api_style`, `header_symbols`, `public_docs`, `diagnostic_formats`,
  `vk_layout_literals`, `vk_buffer_creation`, `vk_bindings`, `vk_limits`, `ai_docs --strict`, `design_docs`, `cross_refs`,
  `doc_symbols`); new files and changed lines clang-format clean. Docs: `vk-backend.md` §2.11 / §2.16 / §2.17 / §2.25 /
  §2.26 / §4.3 / §6.5 / §9.3, `graphics-sessions.md` §2.3 / §2.4 / §3.1.3 / §3.1.4 / §3.1.9 / §4.3,
  `graphics-frame-pipeline.md` F7 / §3.7, `graphics-threading.md`, `graphics-content-lifecycle.md`, `graphics-material.md`,
  `graphics-rendering.md`.

## 2026-12-20 - Stage B follow-up review: sweep naming, create contracts, DeviceCore header slimmed

- **What landed**: `ContentGeometry::sweepUnheld` -> `sweepUnheldGeometries` (matching
  `ContentPrograms::sweepUnheldPrograms` and `ContentImages::sweepUnheldTextures`; `vk-backend.md` /
  `graphics-content-lifecycle.md` and the `BuiltinProgramTest` comment updated). `ContentPrograms::create` now calls
  `destroyAll()` when the engine's built-in full-screen vertex program is missing, and `ContentImages::create` calls
  `destroy()` when the fallback sampler cannot be created: a failed create leaves nothing behind in every unit.
  `DeviceCore`'s heavy inline bodies (`releaseAllParked`, both `releaseLater` overloads, `beginLabel` / `endLabel`,
  `contentNumbers`, `resolveShadowSource`, `noteResidency`) moved to `DeviceCore.cpp`; `parkRelease` is now private.
  `ContentImages`' duplicated `@return` and the `ProgramEntry` "A STAGE MAY BE ABSENT" bullet formatting were fixed,
  and missing direct standard includes were added across the touched files (`<algorithm>`, `<unordered_map>`,
  `<memory>`, `<cstdint>`, `<mutex>`, `<cstddef>`, `<utility>`, `<span>`); `Device.hpp` / `TargetObjects.hpp` now put
  the module global header first.
- **Why**: one naming pattern for the three frame-end sweeps, self-contained failure contracts on the extracted units,
  and a `DeviceCore` header that declares state and verbs instead of carrying their implementations (`G1` / `G4` /
  `G12`).
- **Tests/gates**: `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 errors); ctest `test_vk` green (7.97 s); all
  static gates green (`include_hygiene`, `vk_exposure`, `comment_blocks`, `api_style`, `header_symbols`,
  `diagnostic_formats`, `vk_layout_literals`, `vk_buffer_creation`, `vk_bindings`, `vk_limits`, `cross_refs`,
  `doc_symbols`, `geom_layering`, `lease_announcement`, `export_annotations`, `backend_abi` 37u, `design_docs`,
  `translations`, `public_docs --strict`, `ai_docs --strict`); untracked files and tracked changed lines
  clang-format clean.

## 2026-12-20 - Backend follow-up: stale stream leases, texture revisions, stand-in shares

- **What landed**: `ContentGeometry` stream withdrawal is now one body (`withdrawStream`) that clears every binding naming
  the entry copy-on-write (`clearBindings`) before parking, and `bindingsCurrent` rejects a stale upload lease
  (`StreamEntry::sourceIsStale`) even when its address + revision key is recycled; `ensureGeometry` files the build slot
  before `republish` and the dead frame-copy `failGeometry` overload is gone. `ContentImages` keeps ONE resident texture
  row per texture id across revisions (`batchCompleted` retires the superseded row, parks an older late copy instead of
  replacing a newer one; `releaseTexture` drops every revision and returns dropped entries), resets limits / fallback
  sampler on destroy, reports a `vkCreateSampler` refusal through `why`, and `ensureFallback` returns `FallbackViews` so
  `ContentPlanner::resolveTextures` borrows both 2D and cube stand-in shares for the frame. `ContentPrograms` destroys
  modules of a failed compile before caching the failed row, resets `creation_feedback` on teardown, and fails create when
  the pipeline cache cannot be created (matching its contract). `ContentCaches::destroyAll` resets line-width / uniform
  alignment defaults; `Device::releaseContent` counts a texture release from the cache's dropped count (one lock, no
  before/after progress read). New test: `VkResidencyTest.ANewTextureRevisionReplacesTheResidentImage`.
- **Why**: `G1` / `G4` / `G10` - stale address/revision reuse must never serve old bytes, one texture owns one resident
  image, a frame that can bind either stand-in must hold its share, and failure/teardown contracts match what the types
  state.
- **Tests/gates**: `vn_plugin_gfx_backend_vk` + `test_vk` build clean; `ctest test_vk` green (9.11 s); 20 static gates
  green (ABI 37u, `ai_docs --strict`, `design_docs`); changed lines + new files clang-format clean. Docs: `vk-backend.md`
  §2.5 / §2.21 / §3.1.7.

## 2026-12-20 — 3D/Vulkan practice audit: sampled stages, texel alignment, borrow rewind, completion proof

- **Shader-read barriers covered both graphics stages**: `BarrierPlan::stateOf(ShaderReadOnly)` used only
  `FRAGMENT_SHADER_BIT`, while the content and full-screen descriptor layouts declare their sampler bindings for
  `VERTEX | FRAGMENT`; a vertex-stage fetch could race the transition. It now states both stages.
- **Upload copy offsets use the format's texel block size**: `ContentImages::prepareUpload` rounded every mip's
  `VkBufferImageCopy::bufferOffset` to a hardcoded four bytes, which violates
  `VUID-vkCmdCopyBufferToImage-dstImage-07975` for `Rgb8` (3) / `Rgba16Float` (8) / `Rgba32Float` (16). The sizing
  and writing walks now use `bytesPerPixel(texture.format())`.
- **Borrowed-depth rewind does not write the lender**: `TargetObjects::resetLayouts()` reset borrowed depth through
  the lender's record to `Undefined`; `FrameDriver` now logs the lender's previous layout before a borrowing pass,
  restores `MovedLayout` entries in reverse order, and the borrower resets only its own records.
- **Warm-up completion proof waits for the fence**: `FrameDriver::prepareFrame` called `noteCompletion` whenever
  `noteSubmission` had minted a number, even if the queue accepted the submit and the fence failed. It now proves
  only a completed submit or a never-submitted number; a failed fence leaves the submission pending for teardown.
- **Full-screen ABI validation**: a source with more than `kFullscreenSamplerBindings` colours is refused as
  `vk.content.screen_source_too_wide` (new cause/code) instead of silently recording a truncated source and blaming
  an import; a source whose single-sampled depth is declared unread is not bound as a depth picture. The scratch pool
  now reserves the draw-set slot (`kMaxCachedSets + 1`).
- **Tests/gates**: added `BarrierPlanTest.ShaderReadOnlyCoversBothGraphicsStages` and two `VkDeferredTest` cases;
  `vn_plugin_gfx_backend_vk` + `test_vk` build clean, `ctest test_vk` green; all static scripts (`check_ai_docs.py
  --strict`, diagnostic, ABI, exposure, layout and header gates) pass. Docs: `graphics-rendering.md` F14,
  `vk-backend.md` §2.7 / §2.15 / §3.1.6 / §3.1.7 / §6.17.

## 2026-12-20 — resource-management audit: texture revision sweep, init-failure teardown, fence reset

- **Superseded texture revisions leave at the frame end**: `ContentImages::sweepUnheldTextures` probed only the weak
  handle, but `Texture::setImage` bumps `ref()` on the SAME object, so an edited-and-never-redrawn texture kept its old
  image and device memory resident for the session and the residency row lied. The probe now also requires the row's
  key to equal the live texture's current `ref()` (the stream table's `sourceIsStale` revision arm); a superseded row is
  parked and counted, and the next sample uploads the current revision once.
  `VkResidencyTest.AnEditNoFrameDrawsLeavesTheSupersededTextureBehindAtOnce` is red with the revision arm removed.
- **A failed bring-up destroys surfaces before the instance**: `Device::shutdown` cleared `surfaces` only inside the
  `device != VK_NULL_HANDLE` block, so a failure between `vkCreateInstance`/`createArea` and `vkCreateDevice` destroyed
  the `VkInstance` while its `VkSurfaceKHR` children lived (`VUID-vkDestroyInstance-instance-00629`), then called
  `vkDestroySurfaceKHR` with a destroyed instance (loader abort, `VUID-vkDestroySurfaceKHR-instance-parameter`). The
  no-device path now clears surfaces while the instance is valid too. New door `Device::refuseNextInitializeAfterInstance()`
  makes the failure reachable; `VkBackendTest.AFailedInitializationReleasesItsSurfacesBeforeTheInstance` crashes before
  the fix and re-initializes cleanly after it.
- **Instance-resolved entry points are cleared with the instance**: `debug_label_begin` / `debug_label_end` /
  `debug_object_name` stayed non-null after `shutdown()`, so `debugMarkers()` claimed a gone session could label and a
  later no-debug-utils session would call a dead instance's dispatch. `shutdown` now nulls them after `vkDestroyInstance`;
  `debugMarkers()` false after shutdown is asserted in `TheDeviceComesUpAndGoesDownCleanly` and the failed-init case.
- **Fences are reset only after a signaled wait**: `FrameDriver::executeFrame` / `prepareFrame` and
  `ReadbackStaging::run` called `vkResetFences` unconditionally. A refused submission leaves the fence unassociated
  (reset is harmless there), but a failed fence wait (`VK_ERROR_DEVICE_LOST`) leaves it on an unfinished queue command,
  which `VUID-vkResetFences-pFences-01123` forbids; the reset now lives under the success/completion branch.
- **Tests/gates**: `vn_plugin_gfx_backend_vk` + `test_vk` build clean; `ctest test_vk` passes (8.4 s); all 22 static
  gates pass; docs: `vk-backend.md` §2.25 / §4.1 / §6.14 / §6.23 / §8 T33–T34.

## 2026-12-20 — architecture/partition audit: include graph, E2 classification, scratch constants

- **Stale includes after the Stage A/B split**: `ContentAbi.hpp` included `HostBuffer.hpp` + `MemoryAllocator.hpp`
  unused (`FrameScratch.cpp` got `detail::createHostBuffer` only transitively), `ContentDraw.hpp` included
  `ContentCaches.hpp` beside its own forward declaration, `FrameHead.hpp` included `ContentId.hpp` unused, and
  `ContentPlanner.hpp` included `ContentGeometry.hpp`/`ContentPrograms.hpp` only for reference members. Removed /
  replaced by forward declarations; `FrameScratch.cpp` includes `HostBuffer.hpp` directly. Measured: `FrameDriver.hpp`
  closure 26 -> 23 of 35 internal headers, `ContentDraw.hpp` 18 -> 8, `ContentPlanner.hpp` 16 -> 11.
- **FrameScratch policy constants moved**: `kMaxCachedSets`, `kInitialRingBytes`, `kSetRetentionFrames`,
  `kSetSweepIntervalFrames` were in `ContentAbi.hpp` but read only by `FrameScratch.cpp`; moved to `FrameScratch.hpp`
  `detail`. `kDefaultUniformAlignment` stays in `ContentAbi.hpp` (shared by `ContentCaches` and `FrameScratch`).
- **C10 / E2 gate named HostBuffer**: `HostBuffer.hpp` (low-level buffer factory unit, review 33) was transitively
  seam-free but absent from `check_vk_exposure.py`'s `VK_GRAPHICS_FREE_UNITS`, so a seam include there stayed green.
  Added; E2 now scans 10 files; mutation (adding a `vine/graphics/DrawState.hpp` include to `HostBuffer.hpp`) turns
  E2 red (verified), restored green. Docs `vk-backend.md` §2.1 / C10 and the script docstring updated.
- **Recorded (backlog T117)**: `Device::initialize()` (801 lines, 19 failure exits) and `FrameDriver::executeFrame()`
  (642 lines) remain single functions after the unit split; the rest of the partition held (three content units
  independent, `ContentLock::Lock` proof, six seam-free low-level units).
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build; `ctest -R test_vk` green (12.70 s); all 22 static gates
  pass; `git diff --check` clean. Review: `.ai/research/graphics-2026-12-20-review-46-architecture-and-partition.md`.

## 2026-12-20 — vk backend refactor plan landed in research (batches B1-B7)

- **Plan**: `.ai/research/graphics-2026-12-20-vk-backend-refactor-plan.md` — the final target design
  (session lifecycle `DeviceCore::open()`/`close()` with a TU-local `SessionOpen` step sequence;
  `DeviceCore::submitAndWait()` + `runStaging()` with `queue_submit` private; `FrameDriver` phases
  through a private nested `Run` plus private state, witness getters and `destroyScratch()`; new
  `DeviceWindows` unit and a single-source `capabilities().presentation`; `ContentImages`-minted
  upload batches) and batches `B1`–`B7` with per-batch files, acceptance and mutations. The plan's
  §3 table is the status owner; the review-46 batch in the working tree is its prerequisite.
- **Not started**: no code changed by this landing; it supersedes T117's helper-only fix shape.
- **Docs**: `.ai/README.md` lists the plan; backlog `T117` points at it; review 46 links forward.

## 2026-12-20 — vk backend refactor B1: DeviceCore::submitAndWait + runStaging

- **One submit verb**: `DeviceCore::SubmissionOutcome` + `DeviceCore::submitAndWait(commands, fence, wait, wait_stage, signal)` owns the
  1.3 submit form, the now-private `queue_submit` lock, the `refuseNextSubmit` door (consumed before numbering, so an armed door answers
  with `submission == 0`), the completion evidence rule `submission != 0 && (completed || !submitted)`, the completed-only fence reset
  and the `noteDeviceLost` classification; `runStaging(ReadbackStaging&)` is the readback's only queue-submit path.
- **Callers**: `FrameDriver::executeFrame` / `prepareFrame` and `DeviceReadback.cpp` call it; no code outside `DeviceCore.cpp` touches
  `queue_submit`. `graphics-sessions.md` §3.1.7 and the §3.1.9 lock table row updated.
- **Mutation note**: dropping the `!submitted` evidence arm turns nothing red - the door answers before numbering (`submission == 0`),
  so that arm is reachable only when a real `vkQueueSubmit2` fails after numbering (no door injects that). Dropping door consumption
  turns `VkPrepareUploadTest.APrepareWhoseSubmitFailsPublishesNothingAndTheNextFrameUploadsAgain` and
  `VkWindowPresentTest.AFrameWhoseSubmitIsRefusedAnswersLostAndTheNextOnePresents` red; dropping the `completed` evidence arm turns
  `VkMultiSessionTest.APassHandleKeepsItsTargetAliveAfterARelease`,
  `VkMultiSessionTest.AFrameKeepsTheSourceItReadsUntilTheFrameEnds` and
  `VkResidencyTest.AReleaseIsHandedOverParkedAndDestroyedAfterTheFramesThatCouldNameIt` red.
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build; `ctest -R test_vk` green (8.33 s); all 22 static gates pass;
  `git diff --check` clean. Batch plan: `.ai/research/graphics-2026-12-20-vk-backend-refactor-plan.md` §3.1.

## 2026-12-20 — vk backend refactor B2: FrameDriver frame phases

- **Composition**: `executeFrame` is now gates (`reportReentry`) → device check → `Run run{ *this, frame }` → `claimPasses`
  switch → `recordFrame` → `submitFrame` → `presentFrame`. `Run` (private nested, defined in FrameDriver.cpp) opens the
  frame token, books + `books.timing.reset()`, builds, head/recording and target claims in order and closes them in
  reverse (claims → head/recording → builds → books → token); `run.submitted` carries `SubmissionOutcome::submitted`.
- **Phases**: `recordFrame` (begin buffer, label, clock, scratch/recorder, `resolveFrameHead`, pass loop, rearm, present
  transition, end buffer), `transitionSampleSources` (sampled colour/depth/shadow moves with their `MovedLayout` log),
  `recordPass` (label → `transitionSampleSources` → attachment ops, lender log, `target.begin`, draw scope, packet loop,
  `target.end`, timestamp, label close), `submitFrame` (+ `readPassTimings`), `presentFrame`, `rewindUnrunFrame`.
- **Claim split**: `claimPasses` is one walker; `claimWindowPass` (presenter/acquire/`reportWindowState`) and
  `claimTargetPass` (target/sampled/lender claims, `ensure`) open the pass slot; helpers `claimSampled`,
  `claimPassSamples`, `reportWindowState`, `markLaterWriters`. `prepareFrame`'s submit block is `submitWarmupBatch`.
- **Finding**: `ensureTimestampQueries` stays public in B2 — `Device.cpp:759` (`Device::initialize` timestamp probe)
  calls it and writes `session->timestamps`; step 1's move to private breaks that caller outside this batch's files
  (recorded in the plan B2 status). B3 privatises `timestamps`, so the seam needs a decision before/at B3/B6.
- **Mutation**: dropping `frame_head.clear()` from `Run`'s destructor turns
  `VkMultiSessionTest.AFrameKeepsTheSourceItReadsUntilTheFrameEnds` red (restored).
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build; `ctest -R test_vk` green (8.08 s, 314 tests); all 22
  static gates pass; `git diff --check` clean. Plan: `.ai/research/graphics-2026-12-20-vk-backend-refactor-plan.md` §3.2.

## 2026-12-20 — vk backend refactor B3: FrameDriver encapsulation

- **Surface**: every `FrameDriver` state field is private with the trailing underscore (command pool / commands /
  completion, timestamp pool / flags / counters, `books_`, `answered_books_`, `books_mutex_`, `default_program_`,
  `program_mutex_`, the four report episodes, `frames_`, `claim_conflicts_`, `clock_window_` / `clock_window_live_`,
  `scratch_`, `recorder_`, `planner_`, `frame_head_`, `recording_`, `barrier_tally_`, `frame_builds_`); the public
  surface adds `destroyScratch()`, `frameHeadStorageGrows()`, `recordingNumbers()` (`RecordingNumbers`) and
  `scratchNumbers()` (`ScratchNumbers`). `uploadBatch()` stays `clock_window_ + 1` until B4.
- **Witnesses**: `DeviceReport.cpp` builds `frameHeadStorageGrows` / `recordingNumbers` / `contentCacheCounters` from
  the getters; `Device::shutdown()` calls `session->destroyScratch()`; `destroy()` calls `destroyScratch()` first.
- **Timestamp seam decision**: `ensureTimestampQueries` stays public (B2 finding; B6's `probeCapabilities` still needs
  the seam). It now sets `timestamps_` itself on a successful pool creation, so `Device.cpp` calls it without touching
  the field; B6 decides whether the verb stays or becomes a `DeviceCore` path.
- **Mutation**: zeroing `state_commands` in `recordingNumbers()` turns
  `VkContentDrawTest.ARepeatedStateIsNotARepeatedCommand` and `VkContentDrawTest.TwoAlternatingPipelinesRestateNoState`
  red (restored).
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build; `ctest -R test_vk` green (8.06 s, 314 tests); all 22
  static gates pass; `git diff --check` clean. Plan: `.ai/research/graphics-2026-12-20-vk-backend-refactor-plan.md` §3.3.

## 2026-12-20 — vk backend refactor B4: upload batch identity owned by ContentImages

- **Owner**: `ContentImages::openBatch(held)` mints ids from 1 (`Impl::next_batch_{ 1 }`, never reused) and
  `closeBatch(batch, held)` erases the book; `ContentCaches::openUploadBatch()` returns the `ContentBatchHandle` and its destructor closes it; those are the
  locking forwarders.
- **Driver**: `FrameDriver` holds `upload_batch_{ 0 }`; `createScratch()` opens it after `scratch_.create` succeeds,
  `destroyScratch()` closes it before `scratch_.destroy()`; `uploadBatch()` returns it (0 when no scratch). The
  `clock_window_ + 1` arithmetic is deleted; `clock_window_` stays purely the clock-window id.
- **Docs**: `graphics-sessions.md` §2.3 and `vk-backend.md` §2.16/§2.21 name `ContentImages::openBatch()` as the id's
  source.
- **Mutation**: making `openBatch` return the constant 1 turns `VkMultiSessionTest.TwoDriversOnTwoThreadsEachKeepTheirOwnPicture`
  red (SIGSEGV: two drivers share one batch book and free the other's staging) (restored).
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build; `ctest -R test_vk` green (8.23 s, 314 tests); all 22
  static gates pass; `git diff --check` clean.

## 2026-12-20 — vk backend refactor B5: DeviceWindows and the presentation single source

- **Unit**: new `DeviceWindows.hpp` / `DeviceWindows.cpp` owns the window system, Probe own window + close
  subscription, `WindowTarget` list, creation intent (`mode_`), `presenting_` (the ONE source
  `capabilities().presentation` answers from), `Reports` (was `DeviceCore::WindowReports`) and `prepare` /
  `createSurfaces` / `attachSurfaces` / `createTarget` / `presenter` / `presentationSurface` / `pump` /
  `releaseOwnWindow` / `releaseTargets` / `close`.
- **DeviceCore / Device**: `DeviceCore` holds `DeviceWindows windows{ *this };` + `windowDevice()` and loses the
  window fields/verbs/`WindowReports`/`kProbeWindow*`; `Device::capabilities()` merges `windows.presenting()`;
  every `caps.presentation` assignment is gone; `createSurfaceTarget()` keeps the gate and delegates to
  `createTarget()`; `initialize()` / `shutdown()` call `prepare` / `createSurfaces` / `attachSurfaces` /
  `presentationSurface` / `stopPresenting` / `releaseTargets` / `close`.
- **FrameDriver**: `resolvePresenter` → `owner.windows.presenter`, reports → `owner.windows.reports()`, presenting
  frame → `owner.windows.pump()`.
- **Findings**: §2.6 omits the surface read the physical-device selection needs → added
  `DeviceWindows::presentationSurface()`; `windowDevice()` is non-const (allocator pointer); `DeviceWindows.hpp`
  includes `RenderDevice.hpp` per §2.6 → `SEAM_SHARED_HEADERS` gains it in `scripts/check_include_hygiene.py`;
  `createSurfaces`/`attachSurfaces` early-return when `!presenting_` to keep the old skip behaviour.
- **Mutation**: dropping `presenting_ = false` from `pump()` turns
  `VkProbeTest.ACloseRequestOnTheProbeWindowEndsThePresentation` red (restored); dropping
  `reports_.rearmCreation()` from `createTarget` turns no existing case red (recorded).
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build; `ctest -R test_vk` green (7.99 s, 314 tests); all 22
  static gates pass; `git diff --check` clean.

## 2026-12-20 — vk backend refactor B6: DeviceCore::open() / close() and SessionOpen

- **Unit**: `src/internal/DeviceLifecycle.cpp` holds `SessionOpen` (the 18 ordered steps of plan §2.2, verbatim blocks
  from `Device.cpp`), `bool DeviceCore::open()` (`SessionOpen{ *this }.run()`), `void DeviceCore::close()` (today's
  `Device::shutdown()` body with `windows.releaseTargets()` / `windows.close()` in the §2.2 positions) and
  `debugCallback` (user_data `DeviceCore*`).
- **DeviceCore / Device**: `DeviceCore.hpp` declares `open()`, `close()`, `reportDriverMessage()`; `~DeviceCore()` calls
  `close()` (idempotent); `Device::initialize()` keeps only the two SDK rules (`device_lost` → rebuild; up → true) plus
  the single failure exit `if (!impl->open()) { shutdown(); return false; }`; `Device::shutdown()` is `impl->close()`;
  `reportDriverMessage` moved out of `Device` / `DeviceReport.cpp` into `DeviceCore.cpp` (same severity mapping, code
  `vk.driver.message`, category `InitFailed`).
- **Findings**: `SessionOpen` is a temporary, so the three long-lived callbacks (allocator failure sink, cache park
  seam, target table sinks) capture `DeviceCore*` instead of `this` (the old `Device*` capture would dangle after
  `open()`); the transient properties member is `properties_` and each limit-reading step binds
  `const VkPhysicalDeviceProperties& properties = properties_;` so the gate's `properties.limits.` spelling holds.
- **Timestamp seam**: `FrameDriver::ensureTimestampQueries` stays public (B3 decision) — §2.5 names no replacement verb
  and `SessionOpen::probeCapabilities()` calls it; `timestamps` stays private.
- **Gate**: `scripts/check_vk_limits.py` scans `DeviceLifecycle.cpp` for `bool DeviceCore::open()` and accepts
  `properties.limits.` anywhere in that TU; docs `vk-backend.md` §2.27 / §2.29 / §4.3 / §6.14 / §6.23 updated.
- **Mutations**: `consumeInitializeDoor` returning true →
  `VkBackendTest.AFailedInitializationReleasesItsSurfacesBeforeTheInstance` red; `Device::initialize` returning false
  without `shutdown()` → same case red (`failed.instance` non-null, validation and `debugMarkers()` still true) — both
  restored. Limits gate: stray `properties.limits.maxImageDimension2D` in `DeviceCore.cpp` red, in `DeviceLifecycle.cpp`
  green — reverted.
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build; `ctest -R test_vk` green (8.17 s, 314 tests); all 22
  static gates pass; `git diff --check` clean.

## 2026-12-20 — vk backend refactor B7: documentation closure (B1–B7 landed)

- **What landed**: the approved refactor (plan page and its README bullet retired; git keeps them) is in the tree:
  `35ec2ccd` (B1 `DeviceCore::submitAndWait()` + private `queue_submit`), `ed361da0` (B2 frame phases), `52ce0b24`
  (B3 `FrameDriver` encapsulation + witness getters), `89398677` (B4 upload batch minted by `ContentImages::openBatch()`
  / `closeBatch()`), `112d39bf` (B5 `DeviceWindows` + one presentation source), `6100bb3f` (B6 `DeviceCore::open()` /
  `close()` + `SessionOpen`, `reportDriverMessage` moved to `DeviceCore`, limits gate anchored on `DeviceLifecycle.cpp`),
  and this docs-closure commit (B7): `vk-backend.md` §2.11 / §2.20 / §4.3 and `graphics-sessions.md` §3.1.9 / §4.3 state
  the final units (`Device`, `DeviceCore` + `DeviceLifecycle.cpp`, `DeviceWindows`, `FrameDriver` private phases and
  getters), the batch id owner, the lock table and the phase order; backlog `T117` and the plan page are deleted.
- **Size (before `fce60db6` → after)**: `Device.cpp` 1436 → 384 lines, `DeviceCore.cpp` 513 → 559, `DeviceReport.cpp`
  193 → 160, `FrameDriver.cpp` 1598 → 1607, `Device.hpp` 744 → 732, `DeviceCore.hpp` 801 → 792, `FrameDriver.hpp`
  372 → 630; new units: `DeviceLifecycle.cpp` 1077, `DeviceWindows.cpp` 339, `DeviceWindows.hpp` 332.
- **Finding (fixed here)**: the comment above `DeviceCore::desc` / `caps` still described a lock over the surface
  list that no longer exists (the list moved to `DeviceWindows` in B5 and is reached only under `body_gate`); it now
  states that and names `windows.presenting()` as where the presentation bit answers from.
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build; `ctest -R test_vk` green (314 tests); all 22 static gates
  pass (`check_ai_docs.py --strict` included; every unit file under `src/plugins/gfx_backend_vk` is named by
  `vk-backend.md`); `git diff --check` clean.

## 2026-12-20 — vk backend closure audit (post-B7; doc/comment sweep only)

- **Scope**: re-ran build + `test_vk` + all 22 gates, then swept the vk backend and its design pages
  for stale owner names and file references left by the Stage A/B split and B1–B7.
- **Doc drift fixed**: `graphics-threading.md` (`DeviceCore::submitAndWait()` nests `queue_submit`
  before `noteSubmission()`'s `clock_mutex`); `vk-backend.md` N10 (`FrameDriver::recordFrame`),
  §2.12 / C11 (`DeviceCore::noteMemoryRefusal`), §2.11 window half (`DeviceWindows` is reached
  under `body_gate` by frames / host verbs; its bring-up is `initialize()`'s;
  `capabilities().presentation` reads `DeviceWindows::presenting()`); `windowing-design.md` 3 ×
  `Device.cpp` → `DeviceWindows.cpp`; `graphics-sessions.md` sources + §10.1 now name
  `DeviceLifecycle.cpp` / `DeviceWindows.cpp`; `graphics-content-lifecycle.md` F5 / F16 / F18 /
  F19 / F20 / §9.1 now state the current batch API (`openBatch` / `batchCompleted` /
  `batchAbandoned`, warm-up shares the driver's batch) instead of the retired
  `releaseUploadStaging` / `releaseFrame` / warm-up batch 0.
- **Code comments fixed** (`Device::` → `DeviceCore::`): `noteDeviceLost` (MemoryAllocator,
  ReadbackStaging ×2, WindowTarget.hpp/.cpp, WindowPresentTest), `noteMemoryRefusal`
  (MemoryAllocator, Device.hpp), `noteResidency` (ResidencyTest), `resolveShadow` →
  `resolveShadowSource` (ContentDraw, TargetObjects); `lights_report` → `lights_report_`
  (FrameRecording); `ContentImages::recordUpload` → `ContentImages::Impl::recordUpload`
  (ContentDrawTest); FrameDriver.cpp 2 × `releaseFrame` comments; DeviceCore.hpp /
  DeviceWindows.hpp body-gate wording.
- **Records**: review-46 gets a closure status line (F1 fixed by B1–B7, T117 + plan page deleted)
  and the `.ai/README.md` review-46 bullet notes T117 fixed. **Correction to the B7 entry above**:
  `DeviceCore.hpp` ended at **789** lines after the final B7 comment fix (801 → 792 was written
  before it).
- **Open (reported, not changed)**: `graphics-content-lifecycle.md` §2.8 / §6.3 / §7 still carry
  vsg-era staging wording (`DataToCopy`, `minimumStagingBufferSize`, ADR-2026-11-13) that no vk
  code implements; `capabilities()`'s read of `DeviceWindows::presenting()` is an unlocked bool
  read (pre-existing before B5); remaining big units: FrameDriver.cpp 1607, ContentImages.cpp
  1307, ContentPrograms.cpp 1267, DeviceLifecycle.cpp 1077.
- **Verified**: build + `test_vk` + all 22 static gates green; `git diff --check` clean.


## 2026-12-20 — vsg-era upload-staging wording cleaned from graphics-content-lifecycle.md

- **What**: the content-lifecycle page's upload-staging prose still described the retired vsg backend
  (`DataToCopy` / `_transferData()` / `fence->status()` / `minimumStagingBufferSize` / a reusable
  minimum block, a `2 × slots + 1` park expiry, and links to deleted vsg-only ADRs
  `ADR-2026-11-10-upload-staging-is-not-retained.md` and
  `ADR-2026-11-13-staging-keeps-the-reusable-block.md`).
- **Now**: §2.8, §5.2 R2, §5.3 N7–N9, §6.3, §7 D6/D7/D8/D13/D14/D15/D16 and §9.1 state the vk design:
  one staging buffer per upload (every layer and mip), recorded into the driver's command buffer and
  handed to `ContentImages::BatchId`; the frame tail calls `ContentCaches::endFrame(batch, completed)`
  → `ContentImages::batchCompleted` (destroys the staging once the driver's fence was waited) or
  `batchAbandoned` (parks it); there is no retained reusable staging block (the device memory pool
  makes the next upload cheap) and no host verb; the evidence is the driver's fence
  (`DeviceCore::submitAndWait`), never a timeline window or an extra device idle; the sweep runs under
  the content lock and touches only that driver's batch.
- **Left in tree on purpose**: the vsg-only ADRs (e.g. `ADR-2026-11-13-staging-keeps-the-reusable-block.md`)
  and `vsg-backend.md` / `vsg-pitfalls.md` stay as records (`.ai/decisions/`, `.ai/bugs/`,
  `.ai/memory/`, `.ai/research/` are exempt from name resolution; ADR-2026-11-23 D4 step 4).
- **Verified**: `.ai/design/graphics-content-lifecycle.md` only (doc); all 22 static gates green;
  `git diff --check` clean.

## 2026-12-20 — backend mechanisms moved from the SDK into gfx_backend_vk (`ADR-2026-12-20-backend-mechanisms-belong-to-the-backend.md`)

- **What**: the frame gate, device clock/timeline, retirement queue, target plan, refusal draft and the pipeline-key half of `DrawState` moved out of `src/viz/graphics/{sdk,src}` into `src/plugins/gfx_backend_vk/{include/vine/backend_vk/internal,src/internal}` (namespace `vn::backend_vk`, `VN_BACKEND_VK_API`); `LoadOp`/`StoreOp`/`AttachmentOps` stayed in the SDK in `AttachmentPolicy.hpp`. The mechanisms are this backend's device state; the host contract keeps the promises in headers and report values. The old promise rule was the placement half of `ADR-2026-11-23` D1 (amended 2026-12-20).
- **Tests**: the mechanism cases moved from `tests/BackendSeamTest.cpp` into `tests/test_vk/BackendMechanismTest.cpp`; `BackendSeamTest.cpp` keeps `CoreReadbackTest` (SDK contract values). `tests/test_vk/CMakeLists.txt` lists the new plugin sources.
- **ABI/gates**: `VN_RENDER_BACKEND_ABI_VERSION` 37u → 38u; `check_backend_abi.py` seeds lost `DrawState.hpp` and the baseline gained 38u; `check_include_hygiene.py` lost `SEAM_HEADERS`/`SEAM_DOCS` and `SEAM_SHARED_HEADERS` is the 39-header contract set the shipped backend includes; `check_export_annotations.py` lists only `Readback`; SDK prose that named the moved types was reworded (V6).
- **Verified**: build of `test_graphics`, `test_vk`, `vn_plugin_gfx_backend_vk`.

## 2026-12-20 — review 47: the day's graphics and vk-backend changes audited (semantics / framework / ownership)

- **Scope**: `757a7226` (material-value model), `b1736116` (vk split + lifetime audits), `fce60db6` + B1–B7
  (`35ec2ccd` … `6100bb3f`, `12eadf6d`), `f4ed3a14` (mechanisms moved to the backend), `2972bd2e`, `5e9c970f`,
  and the uncommitted `ShadowSource` / `FrameDriverId` alias removal. Record:
  `.ai/research/graphics-2026-12-20-review-47-semantics-framework-and-ownership.md` (registered in `.ai/README.md`).
- **What held**: five-name material vocabulary (`MaterialParameters` / `MaterialDescription` / `Material` /
  `MaterialInstance` / `MaterialBinding`), one owner per device state (device / core / windows / driver), one
  `ContentLock::Lock` proof over the three content units, `DeviceCore::submitAndWait` as the single submit
  protocol, SDK contract restored at ABI 38u. Re-measured: build clean, `test_vk` 314 (312 pass / 2 skip),
  `test_graphics` 798/798, 18 static gates green.
- **Findings** (P2/P3, none fixed by the review): F1 `FrameDriver.cpp:1026` message typo `completion_` from
  `52ce0b24`'s rename sweep; F2 review-46 cites unreachable B7 hash `85a84a2f` (branch has `753a8b5c`);
  F3 `DeviceWindows` takes `mode` as parameter in `prepare`/`createTarget` while owning `mode_`; F4 uncommitted
  alias removal makes `FrameBuilds.hpp` use `FrameDriverId` without including `DeviceClock.hpp` (transitive
  via `ResidencyClaims.hpp`; `FrameDriver.hpp:591` same); F5 `presenting_` is a plain bool read by
  `Device::capabilities()` without a gate (pre-existing, N6 says askable at any time); F6 `vk.window.handle_missing`
  is Error in `prepare()` (bypassing `reports_.handle_missing`) and Warning via the episode in `createTarget()`;
  F7 M0-era comments in `Device.hpp` / `DeviceCore.cpp` / `DeviceLifecycle.cpp`; F8 stale references in
  `check_backend_abi.py` docstring, `vine_params.glsl:58` (`MaterialValues.hpp`), `vk-backend.md:321` ("three overloads").

## 2026-12-21 — review 47 findings fixed (F1–F8)

- **F1**: `FrameDriver.cpp` frame-failure sentence back to `... did not run to completion` (the stray `_` was
  `52ce0b24`'s field-rename sweep).
- **F2**: review 46 cites the branch B7 commit `753a8b5c` instead of the reflog-only `85a84a2f`.
- **F3**: `DeviceWindows` owns the creation intent once — `prepare(handle, surfaces_available)` and
  `createTarget(handle, device)` read `mode_`; callers pass only `DeviceDesc::native_handle`.
- **F4**: `FrameBuilds.hpp` and `FrameDriver.hpp` include `DeviceClock.hpp` directly for `FrameDriverId` (the
  alias removal in the working tree had made it transitive via `ResidencyClaims.hpp`).
- **F5**: `DeviceWindows::presenting_` is `std::atomic<bool>` (relaxed load/store), so `Device::capabilities()`
  reading it from any thread (`graphics-sessions.md` N6) no longer races a frame or host verb; `vk-backend.md`
  §2.20 states the atomic.
- **F6**: `prepare()`'s `vk.window.handle_missing` goes through `reports_.handle_missing` as a `Warning` like
  `createTarget()` (one code, one episode, one severity; a Handle device keeps its session and runs off-screen);
  `diagnostic_codes.txt` meaning covers both sites; `VkWindowPresentTest.AHandleDeviceWithoutAHandleWarnsOnceAndRunsOffScreen`
  pins it.
- **F7**: M0-era comments rewritten: `Device.hpp` brief + ctor `@param` + "all five" release overloads;
  `DeviceCore.hpp`/`.cpp` `reportDriverMessage()` says messages arrive at any point and `InitFailed` is the
  device-level class the validation guard counts; `DeviceLifecycle.cpp` debug-callback `types` and
  `choosePhysicalDevice()`'s surface rule.
- **F8**: `check_backend_abi.py` docstring drops `DrawState`'s keys; `vine_params.glsl` names
  `MaterialParameters.hpp`; `vk-backend.md` §2.20 says five `releaseContent` overloads.
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build clean; `ctest -R test_vk` green (315 cases);
  all 21 `scripts/check_*.py` gates green; `git diff --check` clean. Review:
  `.ai/research/graphics-2026-12-20-review-47-semantics-framework-and-ownership.md`.

## 2026-12-21 — review 48: the wrap-up pass (publication, window episodes, dynamic-state gate)

- **Scope**: the vk backend after review 47's fix batch (`f9e066fa`, `8ddb23f1`) plus the living pages/headers it cites.
  Page: `.ai/research/graphics-2026-12-21-review-48-publication-window-and-dynamic-state-parity.md`.
- **F1**: `Device::capabilities()` copied `impl->caps` unlocked while `probeCapabilities()` wrote it field by field and
  `close()` cleared it (N6 says askable any time). `DeviceCore::publishCapabilities(value)` / `capabilities()` now hold
  `caps_mutex`; bring-up assembles a local and publishes once; `openContentCaches` / `openTargetTable` read the
  snapshot; `Device::capabilities()` merges `windows.presenting()`.
- **F2**: `SessionOpen::createDevice()` reads `core_.windows.ownsWindow()` (new accessor, `mode_ == Probe`) instead of
  `desc.presentation`; the window half's Probe branches call it too.
- **F3**: `attachSurfaces()` gates `vk.window.attach_failed` through `reports_.attach` (same episode as `createTarget`);
  the fallback sentences for `handle_missing` / `own_window_failed` / `attach_failed` are one string each;
  `Reports::attach` doc states surface/attach/present-support (not swapchain).
- **F4**: stale names swept: `Device.hpp` (`ContentPlanner::planCommand`, `FrameDriver::ScratchNumbers` +
  `ContentCaches::Numbers`), `Device.cpp` (`ContentCaches::releaseStreams`), `ContentImages.cpp`
  (`ContentCaches::setRetirement`), `vk-backend.md` §2.11 / §3.1.5, `graphics-rendering.md` 2.8 (`ContentPrograms`'s
  `buildPipeline`, `ContentDraw::recordCallState`), `graphics-shader-params.md` (`foldToDeviceClip` in
  `ContentDraw.cpp`), `graphics-sessions.md` (`FrameHead` / `FrameHead::DrawPlan`, 4 places), and
  `DeviceWindows::close()` doc (creation intent survives).
- **F5**: new `VkWindowPresentTest.AHandleDeviceAskedBeforeBringUpWarnsOnce` (the ask-before-initialize order: one
  Warning, bring-up reads the consumed episode).
- **F6**: new gate `scripts/check_vk_dynamic_states.py` (ctest `vk_dynamic_states`): writer `vkCmdSet*` sites vs
  declared `ContentPrograms.cpp` `dynamic_states` (+ `dynamicStateCount`), required equal; mutation (drop
  `VK_DYNAMIC_STATE_FRONT_FACE`) -> 4 findings, restored green. Registered in `tests/test_vk/CMakeLists.txt`; design
  refs in `graphics-rendering.md` 2.8 and `vk-backend.md` §10.1.
- **Verified**: build `vn_plugin_gfx_backend_vk` + `test_vk` clean; `ctest -R test_vk` green (316 cases, 49 suites);
  the 22 `scripts/check_*.py` gates green; doc gates 0 findings. No public API; ABI stays 38u.


## 2026-12-21 — T67: content streams moved to device-local memory (MeshStudio STL measurement)

- **Trigger (measurement)**: MeshStudio on `F:\parts\dvsxcv.stl` (ASCII STL, 2,105,036 facets = 2.1M triangles,
  6,315,108 per-corner vertices: 151 MB positions+normals + 25 MB indices) ran ~50 fps with the GPU at 90% (forward and
  deferred alike; wireframe + no lighting 90 fps, GPU still 90%), MeshLab 120 fps at 15% GPU on the same file. Host:
  RTX 3050 + Intel UHD 770. The streams lived in HOST_VISIBLE memory (system RAM over PCIe): ~176 MB read per frame.
- **Change**: `MemoryUsage::Stream` (the device's LARGEST device-local heap - not a small BAR-exposed host-visible
  window such as the RTX 3050's 224 MiB one beside its 8 GiB heap - preferring a HOST_VISIBLE|HOST_COHERENT type inside
  that heap: integrated / unified devices write directly, no copy; a discrete GPU takes the staged copy). Otherwise a host-visible staging buffer + two `BarrierPlan` buffer barriers
  (transfer-write -> vertex-input read) around one `vkCmdCopyBuffer` recorded on the frame command buffer at the frame
  head (`ContentGeometry::upload` / `recordCopy`), PENDING per driver batch until `batchCompleted`
  (`ContentGeometry::batchCompleted` / `batchAbandoned`; `ContentCaches::hasPendingUploads` ORs both units).
  `MemoryAllocator::hostVisible(slice)` says whether `map()` may write a slice; `map()` now requires
  HOST_VISIBLE|HOST_COHERENT (it never flushes).
- **Tests updated**: `VkResidenceWireTest` block-size lever 20 MiB -> 80 MiB (a device-local first-fill block is 64 MiB);
  `VkPrepareUploadTest` failed-prepare expects `stream_uploads == 2` (streams are pending now). New:
  `VkMemoryAllocatorTest.AStreamLandsInDeviceLocalMemoryAndIsWritableOnlyWhereATypeIsBoth`.
- **Verified**: `test_vk` 316 cases, 314 passed + 2 pre-existing skips; `vn_plugin_gfx_backend_vk` and MeshStudio built.

## 2026-12-21 — design landed: draw-block normal matrix and backface culling as a view switch (specs only)

- **What**: two decisions recorded, no code changed - `ADR-2026-12-21-normal-matrix-is-packed-per-draw.md` (the draw
  placement's `transpose(inverse(mat3(view * model)))` is packed per draw into `VineDrawBlock::normal`, block 80 -> 128 B,
  `packDrawBlock(model, model_view, opacity, point_size, out)`, the instance factor stays in `vine_normal.glsl`; supersedes
  and deletes `ADR-2026-11-28-the-normal-transform-is-the-inverse-transpose.md`) and
  `ADR-2026-12-21-backface-culling-is-a-view-switch.md` (`PassRenderState::cullMode` optional override +
  `ViewStyle::cull_backfaces` mapped to the picture pass' `state.cullMode`; the vk backend already reads the resolved value).
  Design pages: `graphics-shader-params.md` §2.9, `graphics-material.md` §2.12 / §3.8 F12, `graphics-scene.md` §2.13 / §4.2,
  `appfw-render-view.md` §2.5 / §2.8.
- **Next session**: backlog `T118` (normal matrix), `T119` (culling view switch; measure first by wrapping the MeshStudio root
  in a `StateNode(CullMode::Back)`), `T120` (`vnEvaluateLight` drops its two redundant `normalize`s - `packLightBlock` already
  normalises the direction); `S33` is the trigger-gated per-instance normal matrix attribute.
- **ABI**: both changes move the frozen closure (`ShaderAbi.hpp` / `StateResolution.hpp`), so `VN_RENDER_BACKEND_ABI_VERSION`
  bumps and the baseline line is appended when they land.

## 2026-12-21 — T118/T119/T120 landed (draw-block normal matrix, culling view switch, light-block unit directions)

- **T118**: `VineDrawBlock` 80 -> 128 B (`normal` std140 `mat3` at 80; `model` @0, `params` @64 unchanged); `packDrawBlock(model, model_view, opacity, point_size, out)` packs `transpose(inverse(mat3(model_view)))` (zero det -> the raw upper 3x3); `vine_normal.glsl` has `vnTransformNormal(mat3, vec3)` + `vnTransformInstanceNormal(mat3, vec3)` (under `VN_INSTANCED`, composed instance-first); `ContentDraw.cpp` computes `model_view = camera.view * command.model_matrix` once for `packDrawBlock` and `pushConstantsOf`.
- **T119**: `PassRenderState::cullMode` folds at the override end of `resolveRenderState`; `ViewStyle::cull_backfaces`; `PassChain::restyle(mode, cull_backfaces, rows)` (private `restylePicture`; `setShadingMode` passes `nullopt` so the cull state survives); `PassChain::cullBackfaces()`; `Viewer::styleChain` diffs it; `ToggleBackfaceCullingCommand` (`toggle_backface_culling`) + `isBackfaceCullingEnabled()` + `backface_culling.svg`.
- **TRAP (deferred)**: the deferred picture pass is FULL SCREEN and `recordFullscreen` applies `resolved.state.cullMode` to its generated triangle, which is a BACK face under `StateMapping::kFrontFace` - a cull override there would drop the whole deferred picture. So the cull switch lands on the picture's GEOMETRY passes: `picturePass()` when `DrawKind::Scene`, else the chain's `PassStage::Geometry` Scene passes (the G-buffer); `Plan` refuses `cullMode` on a Fullscreen pass (`FieldUnusedByKind`, like `topology`).
- **TRAP (`base/math`)**: `Matrix3x3::invert()` was storing the cofactor matrix instead of its transpose - it returned the inverse TRANSPOSE (a diagonal-only test could not see it). Fixed in `Matrix3x3.cpp`, pinned by `Matrix3x3Test.invertIsTheTrueInverseNotItsTranspose`; `packDrawBlock` relies on the true inverse + `.transposed()`.
- **T120**: `vnEvaluateLight` reads `direction_range[i].xyz` without `normalize` (unit length by contract: `packLightBlock`'s `toViewDirection`), zero-length guards stay; contract stated in `vine_params.glsl` / `LightAbi.hpp`.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 38u -> 39u; baseline `39 58751b19...` appended.
- **Verified**: `test_math` (Matrix3x3), `test_graphics` (801 pass / 1 skip), `test_vk` (315 pass / 3 skip), `test_gui` (new style + command cases), `vn_plugin_app_shell` + `meshstudio` built; 22 `scripts/check_*.py` gates + doc gates green.
- **Not done**: MeshStudio interactive fps A/B on `F:\parts\dvsxcv.stl` (needs a window) - the switch is in the ribbon's Render tab beside Wireframe.

## 2026-12-21 — review round of the draw-block / culling batch

- **DEFECT FIXED (deferred restyle wiped the picture program)**: `PassChain::pictureDeclaration` cleared `program` + `polygonMode` for `Lit` even when the picture pass is `DrawKind::Fullscreen` (`deferred_lighting` / `present`) - the pass' `program` is its only shading, so the deferred picture answered `engine.screen.no_program` and drew nothing. Now a non-`Scene` picture row is returned unchanged (the only expressible mode there is `Lit`, see `canExpress`). Witness: `PassChainTest.ACullSwitchOnAFullScreenPictureCullsTheGeometryAndKeepsThePictureProgram`.
- **One style value**: `vn::graphics::PictureStyle` (`PictureStyle.hpp`: `mode` + `cull_backfaces` + `background` linear clear colour, value-equal); `PassChain::restyle(const PictureStyle&, rows)`; `PassChain::style()` replaces `PassChain::cullBackfaces()`; the restyle maps `background` to `attachments.color` on `picturePass()` (the deferred composite's `picturePass()` is `deferred_lighting`, not its present copy); `PassChain::cullTargets()` is the one resolved target list (null rows excluded - the old name lookup skipped a missing node as "already culled"); `Viewer::styleChain` diffs `style() != wanted_picture`.
- **Pass-cost witness de-flaked**: `RenderEngineTest.ARecycledPassAddressDoesNotInheritTheRemovedPassesCost` asserted the allocator recycled the removed node's block (it stopped once `PassDesc` grew with `cullMode`); the replacement is now retried up to 64 rounds and the case GTEST_SKIPs when the allocator never recycles (mirroring `VkResidencyTest` / `VkBuiltinProgramTest`), while every replacement must answer `record_micros == 0`.

## 2026-12-22 — review 49: vk backend structure / concepts / boundaries

- **Page**: `.ai/research/graphics-2026-12-22-review-49-structure-concepts-and-boundaries.md`. All seven findings fixed;
  no public API, no ABI change; `test_vk` 318 cases / 49 suites (316 pass, 2 skips), 18 static gates green.
- **F1** `TargetTable::ensure`: ten copies of the `if (episode.shouldReport()) { if (report_) report_(targetDiagnostic(...)); }`
  block replaced by a file-local `refuseTarget` template (`TargetTable.cpp` anonymous namespace) that owns both gates;
  the sentence is a lambda called only when the episode reports (lazy, like the original). `ensure()` 347 -> 303 lines.
  The gate's `CODE_BUILDER_NAMES` in `scripts/check_diagnostic_formats.py` gained `refuseTarget`.
- **F2** `DeviceReadback.cpp`: the two verbs' shared ritual (kind/same-thread/initialized guards, pre-gate `peek`, counted
  exclusive gate, post-gate `lookup`, `ReadbackStaging` open, copy, size check) is one file-local `readImage<T>` template;
  each verb passes `peek_check` / `record_pick` / `decode` / `copy` lambdas with its own refusal order unchanged.
- **F3** `internal/DeviceReports.hpp` now defines `ContentCacheCounters`, `RetirementNumbers`, `RecordingNumbers`,
  `PipelineCacheReport` once; `Device` keeps member aliases, `FrameDriver` aliases `RecordingNumbers`, `DeviceCore` uses
  `RetirementNumbers` / `PipelineCacheReport` directly (`CacheBooks` / `RetirementSnapshot` gone). `DeviceReport.cpp`
  160 -> 139 lines.
- **F4** `internal/ContentBatch.hpp` declares `ContentBatchId`; `ContentImages::BatchId` is an alias of it;
  `ContentGeometry`'s five batch verbs and internal functions take `ContentBatchId` (was raw `std::uint64_t`);
  `ContentCaches` / `ContentPlanner` / `FrameDriver` updated. Design pages now name `ContentBatchId`.
- **F5** removed unused includes: `DeviceCore.hpp` (`ImageLayout`, `ResidencyClaims`, `RenderBackend`, `Matrix4x4`;
  `FrameReport.hpp` is KEPT - `ResidencyLedger` needs it), `Device.hpp` (`FrameGate`), `WindowTarget.hpp`
  (`TargetPlan.hpp` -> `DrawState.hpp`, where `RenderPassCompatibility` lives); `BarrierPlan.hpp` / `DynamicRendering.hpp`
  quoted includes normalised to `<vine/backend_vk/internal/...>`.
- **F6** `DeviceCore::enterHostVerb(verb)` = exclusive gate + one `vk.device.reentry` report; 12 host-verb call sites
  (Device.cpp 6, DeviceReport.cpp 5, close() 1) use it. Readbacks keep their direct gate (no report) - documented.
- **F7** 34 stale lines swept (`grep -rnE 'M[0-9]\b|reference backend|BC-09' src/plugins/gfx_backend_vk` -> 0): milestone
  narration, retired-backend comparisons, and `ShaderCompiler.cpp`'s diagnostic sentence no longer says "(M2 uses the first two)".
- **Gate traps met**: new headers must be named in a living design doc (`check_doc_symbols`); a file-level `/**` block needs
  `@file` when followed by another doc block (`check_comment_blocks`); a new diagnostic-builder name must be listed in
  `CODE_BUILDER_NAMES` or every code it passes looks unused (`check_diagnostic_formats`).

## 2026-12-22 — review 50: vk backend naming / semantics / structure / performance / conventions

- **Page**: `.ai/research/graphics-2026-12-22-review-50-naming-semantics-structure-performance-conventions.md`. All six
  findings fixed; no public API, no ABI change; `test_vk` 319 cases / 49 suites (317 pass, 2 skips), 18 static gates
  green.
- **F1** `FrameHead`: `Pass::clear()` / `Packet::clear()` called `packets.clear()` / `plans.clear()`, which destroys the
  `Packet` and `DrawPlan` elements (and their `vertex_streams` buffers) every frame. Measured with a standalone probe:
  **2 heap allocations per steady frame** (1 plan array + 1 stream-binding reserve) while `storageGrows()` stayed flat
  (it counted only `packets.capacity()`). Now `Packet` owns `plan_slots_` + `plan_count_` (`plans()`, `beginPlans`,
  `clear()`), `Pass` owns `packet_slots_` + `packet_count_` (`packets()`, `beginPackets`, `clear()`), and
  `FrameHead::beginPlans(Packet&, count)` / `beginPass` count growth in `storage_grows_`; probe now shows **0**
  allocations. New test `VkFrameHeadTest.AFrameHeadKeepsItsPacketAndPlanStorageAcrossFrames` compares pointers across
  cleared frames.
- **F2** `ContentDraw::record`: `foldToDeviceClip(camera.projection)` (a 4x4 double matmul) ran per command though the
  camera is the packet's - now folded once per packet into `pushConstantsOf(folded_projection, model_view)`; and
  `resolveDynamicState(resolved)` ran twice per command (`record` + `recordCallState`) - `recordCallState` now takes
  the caller's `DynamicState` and both callers resolve once.
- **F3** `FrameGate`: `Shared` / `Exclusive` collapsed into one private `Lease<bool shared_side>` template; the public
  `Shared` / `Exclusive` names remain as aliases (`FrameGate.hpp` 374 → 339 lines).
- **F4** naming: `residence()` / "residence table" (module + `ResidenceWireTest` call sites + `vk-backend.md` §4.3,
  `graphics-sessions.md` §3.1.3 / §4.3) renamed to the SDK's `residency()` / "residency table"; the test file/suite
  names stay historical.
- **F5** conventions: private fields gained `_` (`ContentDraw::{caches_, scratch_, recorded_}`, `DeviceWindows::owner_`,
  `FrameDriver::owner_`, `DeviceCore::queue_submit_`); `[[nodiscard]]` removed from pure queries
  (`DeviceCore::retirementNumbers`, `DeviceWindows::presenter`, `FrameDriver::resolvePresenter`) and from
  `ContentCaches::releaseTexture` (its three sibling release verbs carry none).
- **F6** semantics: dropped the dead `FrameDescription` parameter of `FrameDriver::recordFrame` and the dead `Run&` of
  `presentFrame`; `FrameScratch::uniformSize()` doc corrected (1232 bytes of blocks vs a 1280-byte slice at the
  256-byte alignment); fixed a malformed `Device.hpp` `@brief` line and "three numbers" → "numbers" in
  `contentCacheCounters()`'s doc.

## 2026-12-23 — BarrierPlan: unit name and member subjects

- **Moved by subject (`G14`)**: `loadOpOf` / `storeOpOf` from `BarrierPlan.hpp` to `DynamicRendering.hpp` (their only
  consumer, which writes the result into `VkRenderingAttachmentInfo`), and `kPassClockBoundaryStage` /
  `kFrameClockStartStage` to `FrameDriver.hpp` (the timestamp writer). The cases moved with them:
  `AttachmentOpsTest.LoadAndStoreOperationsMapOneToOne` and `VkPassTimingTest.APassClockBoundaryWaitsForEveryCommand`.
  `BarrierPlan.{hpp,cpp}` now include no `vine/graphics` header and joined `VK_GRAPHICS_FREE_UNITS` (E2, C10).
- **Naming**: `RecordingTally` -> `BarrierTally` (it counts only barrier dependencies / barriers; the field was
  already `barrier_tally_`); `requiresTransition` -> `transitionsLayout` (states what it answers: `from != to`, never
  the dependency half); `barrierFor` (usages) folded into a `barrierBetween` overload.
- **Doc subject**: the unit-level block was attached to `struct ImageState`; it is now `@file BarrierPlan.hpp`, with
  `ImageState` owning its own brief (and `///<` fields). `vk-backend.md` §2.1 / C10 / §2.7 / §4.3 / P18 updated and
  the `BarrierPlan.hpp` / `StateMapping` row split into two rows.
- **Verified**: build clean, `test_vk` pass, static gates green.

## 2026-12-23 — FrameBuilds -> FrameAdmissions (file name / member subject)

- **Rename**: `FrameBuilds.hpp/.cpp` -> `FrameAdmissions.hpp/.cpp`, class `FrameBuilds` -> `FrameAdmissions`,
  `FrameDriver::frame_builds_` -> `frame_admissions_`, parameter `builds` -> `admissions`. The members are the three
  answers of `ResidencyClaims::admit` (`resolved_` = the `Use` memo, `claimed_` = `Build` claims, `copies_` = `Copy`
  temporaries) plus the borrowed shares, and every call site doc already said "this frame's admissions". Field
  comments added in `///` form (`session_`, `claimed_`, `copies_`, `borrowed_`). `tests/test_vk/CMakeLists.txt` and
  the living docs (`vk-backend.md` §4.3 rows, `graphics-sessions.md`, `graphics-threading.md`, `.ai/README.md`)
  updated; memory/research/ADR history keeps the old name.
- **Verified**: build clean, `test_vk` pass, static gates green.

## 2026-12-23 — doc subject and naming pass over the remaining internal headers

- **Doc subject (`DynamicRendering.hpp`)**: the attachment-set description ("What ONE dynamic-rendering pass draws
  into ...") was attached to `struct PassImage`, and `struct PassAttachmentSet` had no brief at all. `PassAttachmentSet`
  now owns that block (extent + the four roles); `PassImage` has its own brief (one role naming one image: image,
  view, `from`); `PassRole` keeps the three-span form.
- **Statements corrected against the code**: `BarrierTally`'s brief said "one recording pass" while it is the
  driver's running count (see `Device::recordingNumbers`); `RecordingNumbers::barriers` said "Image barriers" while
  `recordBufferBarrier` counts into it too (image and buffer barriers alike); `DrawState.hpp` cited the retired
  `RenderStateMapper::mapCompareOp` (now `StateMapping::compareOp`); `BarrierPlan.hpp`'s `@file` brief no longer calls
  the `ImageLayout` input "neutral" (the details say it is this module's own type, not the SDK's).
- **Brief added**: `ResidencyClaims::Decision::Kind` was undocumented.
- **Formatting**: continuation columns of `resolveAttachmentOps`, `PipelineCacheFile::decode` / `read` and
  `DrawScope::forPass` aligned; `ContentDraw::record`'s `lights  = nullptr` spacing.
- **Verified**: build clean, `test_vk` pass, static gates green.

## 2026-12-23 — review 51: vk backend code structure / main body / clarity / framework level

- **Page**: `.ai/research/graphics-2026-12-23-review-51-code-structure-main-body-clarity-framework.md`. All eight
  findings fixed; no public SDK API or ABI change; `test_vk` 320 cases / 49 suites (319 pass, 1 skip), 18 static
  gates green.
- **F1** P2 bug: `TargetTable::open()` re-armed nine of ten refusal episodes and omitted `borrow_unreadable_report_`;
  counts said eight (header) / nine (cpp) / seven (design). Episodes moved into `TargetTable::Episodes` with one
  `rearmAll()` (including `borrow_unreadable`); docs name the aggregate; new regression
  `VkContentTargetTest.ATargetRefusalEpisodeRearmsInTheNextSession`.
- **F2** `DeviceCore::noteMemoryRefusal`: eight copies of episode gate + report + sentence became one file-local
  `reportMemoryEpisode` helper (and `CODE_BUILDER_NAMES` in `scripts/check_diagnostic_formats.py` gained its name);
  switch states episode/severity/category/code only.
- **F3** `FrameDriver`: three claim-conflict report blocks -> private `reportClaimConflict(target, recording,
  sentence)`; three packet/recorder refusal report blocks -> private `reportContentRefusal(refusal)`.
- **F4** `FrameHead`: `Packet` / `Pass` duplicated retained slot storage (spans, grow-or-resize + clear, fields) ->
  private `SlotStorage<T>` template; storage and `storageGrows()` witness unchanged.
- **F5** framework shell: metadata in `BackendFactory::info()` and `Plugin.cpp` called `vk` a learning / non-production
  backend -> `vk (直连 Vulkan)` / `直接调用 Vulkan 的渲染后端`; `Plugin.hpp::load` doc now says it consumes
  `PluginLoadContext::ensureDataDirectory()`; removed the duplicate static `Registrar` from `BackendFactory.cpp`
  (now `Plugin::load` is the one registration; `tests/test_vk/BackendTest.cpp` registers its own); design §4.2 says
  `load` registers and `unload` tears nothing down.
- **F6** `Device::releaseContent(Buffer<float>/Buffer<uint32_t>)` duplicate bodies -> one private
  `releaseStreams(const void*)`.
- **F7** removed dead `ContentCaches::imageProgress()`; corrected `DeviceWindows::Reports`' nonexistent `rearmFrames`
  reference, `FrameDriver.cpp`'s retired reference-backend wording and the "three kinds" residency note (four rows).
- **F8** sorted the `<vine/...>` include block of `FrameDriver.cpp` / `DeviceLifecycle.cpp` / `DeviceReadback.cpp`
  and realigned continuation columns in `ContentPlanner.hpp`, `WindowTarget.hpp`, `FrameScratch.hpp`,
  `ContentImages.hpp`, `TargetTable.cpp`, `FrameScratch.cpp`, `Device.hpp`, `BackendFactory.hpp`.

## 2026-12-23 — review 52: vk backend naming, concepts, code structure against 3D conventions

- **Page**: `.ai/research/graphics-2026-12-23-review-52-naming-concepts-code-structure-3d-conventions.md`. All eight
  findings fixed; no public SDK API or ABI change; `test_vk` 322 cases / 49 suites (320 pass, 2 environment skips),
  18 static gates green.
- **F1** P2 diagnostic: `memoryRefusalSentence` printed "host-visible memory" for `MemoryPurpose::Stream` (a
  device-local policy); added exhaustive `memoryPurposeClause(MemoryPurpose)` (`device-local memory`,
  `host-visible memory`, `device-local stream memory`) and `VkMemoryAllocatorTest.EveryMemoryPurposeHasItsOwnClauseAndStreamNamesDeviceLocalMemory` (walks clauses and drives `DeviceCore`).
- **F2** naming: `DeviceClock` -> `SubmissionTimeline` (`SubmissionTimeline.hpp/.cpp`), `clock` -> `timeline`,
  `clock_mutex` -> `timeline_mutex`, `clock_window_` -> `driver_id_`, `clock_window_live_` -> `driver_id_live_`;
  removed unused `timeline()`; `RetirementQueue` signatures/params take `SubmissionTimeline`; `CoreDeviceClockTest`
  -> `CoreSubmissionTimelineTest`; `VkDeviceClockTest` kept for GPU timestamps; living design pages updated.
- **F3** concept/structure: `DynamicState` now faithful (`DepthState depth`, no `compare` duplicate, no topology) and
  is the sole input to `ContentDraw::recordCallState`; `resolveDynamicState` copies the SDK state whole; full-screen
  zeroes polygon offset; `PipelineKey` keeps exact topology; audit table/docs corrected; new
  `CoreKeysTest.TheDynamicSnapshotCarriesEveryCommandStateAndNoTopology`.
- **F4** naming: `WindowSystem::createArea` / `WindowTarget::createArea` -> `createSurface` (`createXcbSurface` /
  `createXlibSurface`), `DeviceWindows::surfaces_` -> `targets_` with loop variables `target`.
- **F5** naming: `MemoryUsage` -> `MemoryPurpose`, `MemoryKind` -> `MemoryTiling`; `MemoryRefusalReport::usage` /
  `kind` -> `purpose` / `tiling`; allocator and `HostBuffer` params/docs/tests/design updated.
- **F6** naming: `PassAttachmentOps` param `load` -> `ops` (`beginRendering`, `beginPass` x2, `PassTarget::begin`,
  `FrameDriver` local) and `AttachmentPolicy` param `clear` -> `policy` (`resolveAttachmentOps`).
- **F7** naming: stand-in vocabulary unified (`FallbackViews` -> `StandInViews`, `ensureFallback` -> `ensureStandIns`,
  `fallback{View,CubeView,Sampler}` -> `standIn*`, `FrameHead::fallback_*` -> `stand_in_*`, internal
  `fallback_sampler`, error strings), frozen `vk.content.stand_in_missing` unchanged.
- **F8** clarity: corrected stale framebuffer/render-pass comments in `TargetPlan`, `TargetTable`, `TargetObjects`,
  `RetirementQueue`, `ContentPrograms` (sample count = attachment sample count, not subpass colour count), the
  `planTarget` fresh/Bootstrap note, `DeviceLifecycle`'s "six episodes", `ContentCaches`' "three clocks", design
  upload-before-render-pass wording, and the allocator's malformed lock comment.

## 2026-12-23 — review 53: vk backend class structure, main body and industry design discipline

- **Page**: `.ai/research/graphics-2026-12-23-review-53-class-structure-main-body-and-best-design.md`. All eight
  findings fixed; no public SDK API or ABI change; `test_vk` 324 cases / 49 suites (322 pass, 2 environment skips);
  18 static gates green.
- **F1** callback-without-lock: `MemoryAllocator::allocate` / `acceptsBufferSize` called their failure sink under
  `impl->lock`, and `TargetTable::ensure` called its report sink under `map_mutex_`; a host diagnostic route may call
  back into the pool/table, so it could self-deadlock. Both build the report under the lock, copy the sink and invoke
  it after unlocking; `TargetTable::ensure` wraps `ensureLocked(target, sink, pending)`. Allocator note now states its
  internal mutex and callback-outside-lock rule. Tests: deadline-bounded `VkMemoryAllocatorTest.AFailureSinkMayCallBackIntoThePoolWithoutDeadlocking`,
  `TargetTableTest.AReportSinkMayReadTheTableWithoutDeadlocking`.
- **F2** buffer factory: `HostBuffer::createBuffer` forwarded `refusal` only to `acceptsBufferSize`, not to
  `allocator.allocate`; a permanent `BeyondAllocationLimit` / `NoType` from allocation read as `Ok` and
  `ReadbackStaging` answered `Failed` instead of `Unsupported`. Refusal now flows from both pool steps; test
  `TheFactoryCarriesAnAllocationsRefusalAndAReadbackReadsItAsUnsupported`.
- **F3** frame run: `FrameDriver::Run` + `FrameTokenCloser` and `prepareFrame`'s three local guards were one lifetime
  rule twice. One private `FrameDriver::FrameRun` opens/releases token, admissions, head/recording and target claims
  for both verbs (`publishes_books` separates a recorded frame's `FrameBooks` from a warm-up); dead `recordFrame(Run&)`
  parameter removed; §2.20 updated.
- **F4** dead model: removed `TargetPlan`'s unused `DepthFacts` / `DepthPlan` / `depthPlan()` and
  `TargetInstance::{generation, attachments_invalidated}` (production used `TargetDesc::sampled_depth` and the
  lender's record); `CoreTargetPlanTest` keeps the real decision table; §4.3 row updated.
- **F5** window swapchain failure body: failures after `vkCreateSwapchainKHR` (image count/list, short listing) now
  destroy the new chain; `acquire`'s out-of-date retry preserves `createSwapchain`'s cause instead of overwriting it
  with the generic acquire sentence. `WindowPresentTest.ARebuildThatFailsIsRetriedByTheNextFrame` asserts the
  `vk.window.acquire_failed` message names the pool's refusal.
- **F6** bring-up main body: `choosePhysicalDevice` extracted file-local `Candidate` / `CandidateProbe` /
  `probeCandidate` (queue family, feature queries, extension scan, floor refusal) and `reportFloorRefusal`; loop now
  reads filter-then-rank. Behaviour neutral (`DeviceChoice`/backend cases).
- **F7** diagnostic-reader gate: `Device::handles`, `debugMarkers`, `recordingNumbers`, `frameHeadStorageGrows` now take
  `enterHostVerb` and return empty/zero on in-frame re-entry; `frameReport` is documented and kept as the one
  concurrent-safe read (closed `answered_books_` + owner locks), as `VkMultiSessionTest` requires. Extended
  `VkConcurrentFrameTest.AHostVerbCalledFromInsideAFrameIsRefusedInsteadOfHanging`.
- **F8** planner context: `ContentPlanner::ResolveContext` bundles lock proof, command buffer, batch, admissions and
  barrier tally once for `planCommand` / `planFullscreen` / `resolveTextures` / `resolveImports`; `resolveFrameHead`
  constructs it once; design §4.3/§2.16 updated.
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build clean; `test_vk` 324 cases / 49 suites (322 pass, 2 skips);
  the 18 listed static gates green; wider `ctest` gate selection 21/22 (`check_translations` red on pre-existing
  untouched app catalog drift).

## 2026-12-23 — review 54: vk backend performance, bugs and 3D graphics standards compliance

- **Page**: `.ai/research/graphics-2026-12-23-review-54-performance-bugs-and-3d-standards.md`. All seven findings
  fixed (six P2, one P3); no public SDK API or ABI change; `test_vk` 331 cases / 50 suites (330 pass, 1 environment
  skip); 18 static gates green.
- **F1** target plan invalidation: `planTarget` compared the shape only, so `RenderTarget::setDepthPromotion` after a
  build was ignored (`sampled_depth` is a build input). New `planTarget(const TargetDesc&, bool, const TargetDesc&)`
  rebuilds when `shape` or `sampled_depth` differs; old `TargetInstance` overload forwards. `TargetTable::ensureLocked`
  calls it directly. Tests: `CoreTargetPlanTest.ADepthPromotionChangeRebuildsTheTarget`,
  `VkDeferredTest.ADepthPromotionChangeAfterTheBuildRebuildsThePicture`.
- **F2** stand-in publication: 1x1 stand-ins were published on record, so a second concurrent driver could bind a view
  filled only in the first driver's unsubmitted command buffer. Pending copies now live in `Batch::stand_ins[2]`;
  `ensureStandIn` returns the driver's own pending copy; the shared table is filled on `batchCompleted` (competing copy
  retired); `batchAbandoned` parks only that batch's pending stand-ins; `ContentPlanner::resolveTextures` uses the
  returned per-batch `StandInViews` for the head. Test: `VkStandInTest.ADriverGetsItsOwnPendingStandInUntilTheFirstCopyCompletes`
  (`StandInTest.cpp` added to `tests/test_vk/CMakeLists.txt`).
- **F3** sampler compliance: `VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE` requires `samplerMirrorClampToEdge`
  (`VUID-VkSamplerCreateInfo-addressModeU-01079`). `probeCandidate` queries the Vulkan 1.2 bit; `createDevice` chains
  `VkPhysicalDeviceVulkan12Features` with it only when offered; `DeviceFacts::sampler_mirror_clamp_to_edge` and `SamplerCache` carry
  to the cache; `samplerFor` refuses mirror-clamp in any axis when absent (existing skipped-sampler path). Test:
  `VkContentDrawTest.AMirrorClampSamplerIsServedOnlyWhenTheFeatureIsEnabled`.
- **F4** polygon-mode compliance: `PolygonMode::Line/Point` emitted without `fillModeNonSolid`
  (`VUID-vkCmdSetPolygonModeEXT-fillModeNonSolid-07424`). `StateMapping::polygonMode(PolygonMode, bool)` clamps to
  `FILL`; `DeviceFacts::fill_mode_non_solid` (from `Feature::Wireframe`) carries the fact and `ContentDraw` uses the gated
  overload. Test: `VkStateMappingTest.PolygonModesAndTopologiesMapOneToOne` extended.
- **F5** texture format features: image creation never checked `SAMPLED_IMAGE` / `TRANSFER_DST`
  (`VUID-vkCmdCopyBufferToImage-dstImage-01997`, `VUID-VkImageViewCreateInfo-usage-02274`). Added
  `textureFormatFeatures()` / `supportsTextureFormat()`; `ContentImages::create` (and `ContentCaches::create`) take
  `VkPhysicalDevice`; `createImageEntry` queries format properties and refuses through the upload-failure path. Test:
  `VkBackendTest.ATextureFormatIsUploadableOnlyWhenTheDeviceBacksSamplingAndTransfer`.
- **F6** recording-path copies: `PassTarget` copies `RenderPassCompatibility` per pass, `TargetTable::ensureLocked`
  rebuilt `TargetDesc` vectors per claim, `TargetInstance::desc` copied per call. `TargetObjects::compatibility()`
  returns a const ref; `PassTarget` borrows a pointer to the record's `desc.shape` or `WindowTarget`'s cached
  compatibility (refreshed on swapchain format change); `TargetTable` reuses `wanted_scratch_` under `map_mutex_` and
  calls `planTarget(images.desc, images.built(), wanted)`. Test:
  `VkContentTargetTest.APassTargetBorrowsTheRecordsCompatibilityInsteadOfCopyingIt`.
- **F7** buffer bind shadow: vertex/index buffer binds were reissued every draw though the command buffer retains them.
  `ContentDraw` shadows bound vertex buffers/offsets and index buffer, resets in `beginFrame`; added
  `ContentDraw::bufferBinds()` and `RecordingNumbers::buffer_binds`. Test:
  `VkContentDrawTest.ARepeatedBufferBindingIsNotIssuedTwice`.
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build clean; `test_vk` 331 cases / 50 suites (330 pass, 1 skip);
  the 18 listed static gates green; validation layer active in device cases.

## 2026-12-23 — review 55: vk backend performance, maintainability and extensibility

- **Page**: `.ai/research/graphics-2026-12-23-review-55-performance-maintainability-extensibility.md`. All six
  findings fixed (five P2, one P3); no public SDK API or ABI change; `test_vk` 336 cases / 53 suites (335 pass, 1
  environment skip); 18 static gates green.
- **F1** geometry live totals: `ContentGeometry::progressLocked` walked every resident stream on every
  `contentNumbers()` call (twice per frame under the content lock). Added incremental `streams_live_` /
  `stream_bytes_live_` updated at `batchCompleted` / `withdrawStream` / teardown; `progressLocked` is O(1). Test:
  `VkResidencyTest.AFrameWithManyDistinctStreamsUploadsEachOnceAndCountsThem`.
- **F2** sampler cache: `ContentImages::samplerFor` linearly scanned a vector of `(Sampler, VkSampler)` pairs.
  Replaced with `std::unordered_map<Sampler, VkSampler, SamplerHash>`; `SamplerHash` mixes the equality fields and
  normalizes `-0.0F` to `+0.0F`. Added `ContentImages::Progress::sampler_lookups`. Test:
  `VkContentImagesTest.SamplerCacheReusesEqualStatesAndRefusesInvalidOnes`.
- **F3** pending uploads: both caches' per-batch `pending` lists were vectors scanned per draw (`viewFor` /
  `ensureStream`), quadratic in uploads per frame. Both are now `std::unordered_map` keyed by `ContentRef` /
  `StreamKey`; stale pending streams are retired before refiling. Tests:
  `VkContentImagesTest.TwoTexturesInOneBatchAreBothPendingAndPublished`,
  `VkResidencyTest.AFrameWithManyDistinctStreamsUploadsEachOnceAndCountsThem`.
- **F4** descriptor-set cache (T69): `FrameScratch::Impl::sets` was `std::map` with no eviction at capacity. Now
  `std::unordered_map<SetKey, SetEntry, SetKeyHash>`; `FrameScratch::create` takes `max_cached_sets` (default
  `detail::kMaxCachedSets`, 0 selects default) that sizes the pool and triggers eviction; a miss at capacity evicts
  the least-recently-used entry with `last_frame < frame_index`, never a set used in the current frame. Test:
  `VkFrameScratchTest.AFullSetCacheEvictsAStaleSetButNeverOneUsedThisFrame`.
- **F5** frame-level texture facts: `ContentPlanner::resolveTextures` asked for stand-ins and the shadow sampler per
  draw packet. `FrameHead` now records `texture_facts_resolved` and `shadow_sampler_refusal`; later packets reuse the
  resolved facts while still reporting the same refusal. Added `ContentImages::Progress::stand_in_requests`. Test:
  `VkContentPlannerTest.FrameLevelTextureFactsAreResolvedOncePerHead`.
- **F6** record-verb prologue: `ContentDraw::record` / `recordFullscreen` duplicated sampled-layout, shadow fallback,
  light/shadow packing and aliases. Extracted private `CallSetup` + `setupCall(scope, draw)`; both verbs use it.
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build clean; `test_vk` 336 cases / 53 suites (335 pass, 1
  skip); the 18 listed static gates green; validation layer active in device cases.

## 2026-12-23 — review 56: vk backend indexed cache withdrawals and allocation hot paths

- **Page**: `.ai/research/graphics-2026-12-23-review-56-indexed-caches-and-allocation-hot-paths.md`. All six findings
  fixed (five P2, one P3); no public SDK API or ABI change; `test_vk` 342 cases / 53 suites (340 pass, 2 environment
  skips on the last run: the two allocator-address-recycling preconditions); 18 static gates green.
- **F1** program withdrawal: `ContentPrograms::withdrawProgram` walked every resident program and pipeline per identity
  and `sweepUnheldPrograms` deduplicated ended identities linearly. Added `program_variants` / `program_pipelines`
  identity indexes; withdrawal and sweep touch only one identity's rows. Test:
  `VkResidencyTest.ReleasingAProgramWithSeveralVariantsDropsEveryVariantAndPipeline`.
- **F2** image pending totals: `ContentImages::progress` walked every batch's pending map on every `contentNumbers()`
  call. Added incremental `pending_count_` / `pending_bytes_` updated at pending book sites; `progress` is O(1). Test:
  `VkContentImagesTest.PendingTotalsFollowCompletedAbandonedReleasedUploads`.
- **F3** texture promotion lookup: `batchCompleted` scanned every resident texture to find the row with the same id on
  first-time uploads (O(N^2) per batch). Added `resident_by_id` (`Handle -> ContentRef`) used by promotion, release
  and sweep. Test: `VkContentImagesTest.ManyTexturesInOneBatchPromoteAndReplaceByIdentity`.
- **F4** memory range split: `MemoryAllocator::takeAt` built a temporary `std::vector<Range>` per allocation. Rewritten
  to split the free range in place, inserting at most a two-element stack array. Test:
  `VkMemoryAllocatorTest.ExactFitAndLeadingSplitsKeepOneBlockAndReleaseCleanly`.
- **F5** block lookup: `MemoryAllocator::blockOf` linearly scanned blocks on each map/release/hostVisible. Added
  `blocks_by_id` index maintained on create/destroy/close. Test:
  `VkMemoryAllocatorTest.BlocksAreFoundByIdAfterGrowthAndRelease`.
- **F6** geometry stream withdrawal: every stale stream or released shape buffer rescanned all geometries. Split
  `eraseStream` from `withdrawStream`; `sweepUnheldStreams` clears bindings once for all stale streams, and
  `dropUploads(span)` lets `releaseGeometry` drop all shape buffers in one pass. Test:
  `VkResidencyTest.SweepingDeletedGeometriesWithdrawsEveryStreamAndBinding`.
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build clean; `test_vk` 342 cases / 53 suites (340 pass, 2
  environment skips); the 18 listed static gates green; validation layer active in device cases.

## 2026-12-23 — review 57: vk backend bug, lifetime and design-defect audit

- **Page**: `.ai/research/graphics-2026-12-23-review-57-bug-and-design-defect-audit.md`. All ten findings fixed (nine
  P2, one P3); no public SDK API or ABI change; `test_vk` 365 cases / 54 suites (363 pass, 2 environment skips); 18
  static gates green.
- **F1** target borrow graph/lifetime: `TargetObjects::depth_lender` is a `weak_ptr` observation with a `PassTarget`
  frame hold (`TargetTable::ensure`'s `lender_out` written only on a non-null answer); self/chained borrows are refused;
  extent checks use the built lender; `planTarget` answers `Rebuild` for a never-built record (`RepairReason::Bootstrap`
  removed, no TargetTable override). Tests: `ABorrowChainAndASelfBorrowAreRefused`,
  `ABorrowExtentIsCheckedAgainstTheBuiltLender`, `ReleasingALenderTargetDoesNotPinItsImagesBehindABorrower`,
  `ATargetWithNoAttachmentsIsNeverHandedBackAsABootstrapRecord`, updated `CoreTargetPlanTest`.
- **F2** depth readback: `TargetTable::Peek::borrowed_depth` / `TargetObjects::borrowsDepth()` decide borrowed depth,
  with a null-picture `Unsupported` guard. Test: `DepthReadbackFollowsTheBuiltRecordNotTheCurrentBorrowDeclaration`.
- **F3** allocation-report re-entry: thread-local `MemoryFailureBatch` captures reports under the target map lock;
  `MemoryAllocator::deliverFailure` delivers after unlock. Test:
  `AnAllocationReportMayReadAndReleaseTheTableWithoutDeadlocking`.
- **F4** memory slice identity: `MemorySlice::token` and a per-live-range generation (reset with the pool) make a stale
  copy match no range, so it cannot free a reallocated range. Test:
  `AStaleCopyOfAReleasedSliceCannotFreeTheNextAllocation`.
- **F5** frame protocol/draw paths: effect-less passes skipped before claims, sampled claims before window acquire,
  `window_refused` stops retry, camera-less packets skipped in resolve/record, fullscreen path refuses scene packets,
  depth-only source accepted, lights reported only for issued draws. Tests:
  `APassWhoseDrawAnnouncesNoEffectIsNotClaimedOrBuilt`, `APacketWithoutACameraIsNotPreparedOrCompiled`,
  `ADepthOnlyTargetIsAFullscreenSource`, `AScenePacketReachingTheFullscreenRecorderIsRefused`, extended
  `ARebuildThatFailsIsRetriedByTheNextFrame`.
- **F6** content release/publication: pending stream copies cancelled and parked on release; `released += dropped`;
  pending texture revision retired when source ref moved; failed geometry republish forgets its residency key. Tests:
  `ReleasingABufferCancelsItsPendingStreamCopy`, `ReleasingResidentAndPendingRevisionsCountsEveryEntry`,
  `APendingRevisionSupersededBeforeCompletionIsRetired`,
  `AFailedRepublishDoesNotLeaveTheGeometryKeyResident`.
- **F7** program/compiler/pipelines: duplicate stages refused before module creation; refused pipelines cached per key;
  compiler metadata reset at entry and vertex-only input locations. Tests:
  `ADuplicateStageIsRefusedRatherThanOverwritingItsModule`,
  `ANonVertexStageDeclaresNoInputsAndAFailedCompileClearsMetadata`,
  `ADriverRefusedPipelineIsRememberedOncePerKey`.
- **F8** bounds: rejected ring slices advance demand cursor; sample counts above 64 refused. Tests:
  `AFrameThatOverflowsTheRingGrowsItToTheFramesWholeDemand`, `APowerOfTwoAboveSixtyFourIsNotASampleCount`.
- **F9** window/session: surface capability and swapchain enablement tracked independently of creation handle; dead XCB
  reconnects; present transition tallied. Test: `AValidWindowAfterAnInvalidHandleCanStillPresent`.
- **F10** pipeline cache file: unique per-write temp name; `exists` error is `Unreadable`. Tests:
  `TwoWritersToOneDirectoryKeepOneWholeBlob`, `AnUnreadableDirectoryIsNotMissing`.
- **Verified**: `vn_plugin_gfx_backend_vk` + `test_vk` build clean; `test_vk` 365 cases / 54 suites (363 pass, 2 skips);
  the 18 listed static gates green; validation layer active in device cases.


## 2026-12-23 — review 58: graphics module contracts, caches and frame lifetime

- **Page**: `.ai/research/graphics-2026-12-23-review-58-module-contracts-and-lifetime-audit.md`. All findings in the
  accepted batch fixed; no public SDK API/ABI change; no `gfx_backend_vk` change; `test_graphics` 826 cases (826 pass),
  12 static gates green.
- **F1** frame expansion: `EngineFrame::engine_order` now stores `OrderedPass{slot, entry}` so no-op passes do not
  shift later drawing-pass expansion (`ADrawingPassAfterAPassThatIssuesNothingStillExpands`).
- **F2** publication lifetime: `FramePublication` stores the output name and `clearPublications()` runs on shape
  changes / owner take-backs (`ARemovedPassStopsResolvingItsPublicationBeforeTheNextFrame`).
- **F3** plan scope: sibling pass names are no longer valid external inputs (only output names); header corrected to
  the `(owner, name)` identity rule (`AScopedPlanReadsASiblingsOutputNameNotItsPassName`).
- **F4** device swap: `setDevice` releases transients, detaches the old surface target and clears `initialized_`
  (`ADeviceChangeDetachesTheOldSurfaceAndNeedsAnotherInitialize`).
- **F5** view/surface lifecycle: dropping a view's chain takes its rows back; `RenderArea::hasPresentation()` follows
  the live presenting pass; `SurfaceLedger` keys applied size by target and repeated `initialize()` does not re-ask
  for the no-area target (`ADroppedChainStopsPresentingAndTakesItsRowsBack`,
  `ANewlyBoundTargetAtTheSameSizeReceivesTheFramesSize`, `ARepeatedInitializeKeepsTheDeviceTargetItWasGiven`).
- **F6** atomic mutations: `PassChain::resize` and `BuiltinPipeline::setBackgroundMap` commit first, mutate targets /
  material only on success (`ARefusedResizeLeavesEveryNamedTargetAtItsSize`,
  `ARefusedBackgroundSwitchLeavesTheMaterialUntouched`).
- **F7** routing/layout/caches: InputRouter pending release cancels once and per-owner motion routing; AxisGizmo
  width clamp and FpsOverlay zero box; hidden-root publication steady; scene opacity predicate rebuild; setRoot
  reattach and rooted pick; whole-viewport memo key; Geometry local-bounds components; DrawListDiff program
  description; same-value setter guards; orthographic near-plane ray; transient depth-view compile application;
  `FrameContext` truncates like `toDeviceSize`.
- **Docs**: corrected stale SDK contracts in RenderFrameExecutor/FrameTable/RenderDevice/BuiltinShaders/Texture/
  ImageInput/Sampler/RenderPass/AxisGizmo/Plan/Readback/Topology and internal ScenePublisher/SceneRows/
  SnapshotSource/DrawListBake descriptions; removed dead `buildContentHalf()` declaration.

## 2026-12-23 — review 59: framework invariants, scope ownership and the frame interval

- **Page**: `.ai/research/graphics-2026-12-23-review-59-framework-invariants-scope-and-interval.md`. All accepted
  findings fixed; no function signature/type layout change; no `gfx_backend_vk` change; one new registered diagnostic
  code `engine.device.refused_from_frame`; `test_graphics` 832 cases (832 pass); 12 static gates green.
- **F1** session-wide shape validation: `PassTable::applyPlan` calls `appendSurvivingTransientConflicts` after
  `validatePlan` for scoped plans, refusing a transient row that contradicts a surviving sibling row with
  `TransientConflict` before mutation (`PlanTest.AScopedPlanCannotContradictASurvivingTransientDeclaration`).
- **F2** one commit, one declaration: `PassChain::commit` takes the LAST replacement per name in both the plan and
  the row table (`ChainRegistrationTest.ADuplicateRowInOneRestatementStatesTheLastOneEverywhere`).
- **F3** one diagnostic home: `PassChain::commit` no longer re-reports refused plan problems; the engine route's
  `engine.compile.plan_refused` is the one message (`ChainRegistrationTest.AnInvalidChainCommitIsReportedOnceOnTheOneRoute`).
- **F4** view scope release: `SceneView::setChain` (friend of `PassChain`) clears view-owned rows when the incoming
  chain has another scope, while a same-scope rebuild already replaced them in its commit
  (`SceneViewTest.ReplacingAViewScopedChainWithAnotherScopeTakesTheViewsRowsBack`).
- **F5** interval lifecycle: `FramePump::beginLifecycle()` waits under `phase_mutex_` for compiling/answering clear and
  claims the interval; `releaseInterval` / `publishAnswer` / `stop` notify `interval_cv_`; `setDevice` holds the lease
  across teardown/rebind and refuses a re-entrant caller with `engine.device.refused_from_frame`
  (`RenderEngineTest.ADeviceSwapFromInsideTheFrameIntervalChangesNothingAndSaysSoOnce`,
  `ADeviceSwapWaitsForTheContentHalfOfAFrameBeingBuilt`).
- **Docs**: fixed `engine.pass.target_invalid` wording (closed `Target` can only miss a payload), `recordPublication`
  row description, and updated `graphics-architecture.md` 2.21 / `graphics-frame-pipeline.md` 2.8, 3.6 /
  `graphics-threading.md` 2.6.

## 2026-12-24 — vk backend: episode sets indexed by cause, review-history refs removed

- **Episode sets (`.ai/design/vk-backend.md` §2.31)**: `ReportEpisodes<Cause>` (`internal/ReportEpisodes.hpp`) stores one
  `ReportOnce` per `Cause` value in an array and derives `rearmAll()` by walking it. `DeviceCore::MemoryReports` =
  `ReportEpisodes<MemoryRefusal>` (`MemoryRefusal::Count` is the sentinel; `memoryRefusalClause` / `noteMemoryRefusal`
  stay exhaustive switches), `TargetTable` = `ReportEpisodes<TargetRefusalCause>`, `FrameDriver` = `ReportEpisodes<FrameCause>`, `DeviceWindows::Reports` splits `Creation`
  and `Window` cause sets (`rearmCreation` ends only creation episodes, `rearmAll` ends both). Cases:
  `CoreReportEpisodesTest.EveryCauseHasOneEpisodeAndRearmAllCoversTheWholeSet`,
  `CoreReportEpisodesTest.WindowCreationAndWindowEpisodesRearmApart`.
- **Arguments recorded**: design §2.31 (G1 / G6 / G11), rejected options D17 (cause-indexed set instead of hand-written
  `rearmAll`), D18 (one generic `Content*` table template - shared helpers already exist; pipeline publication differs),
  D19 (`DeviceCore` PImpl/per-subsystem header split - one owner by design; fan-out is compile-time only).
- **History removed**: `review N` / `audit A#` citations deleted from `src/plugins/gfx_backend_vk` and
  `tests/test_vk` comments and `.ai/design/vk-backend.md` (the rationale sentences stay; git and `.ai/research` keep the
  history). Stale test counts updated: `test_vk` 368 cases / 55 suites (366 pass, 2 skips), `test_graphics` 832 / 85
  (2026-12-24, `scripts/measure_graphics_claims.py`); design T1 and §2.20 no longer quote the old 283/48/197 numbers.
- **ABI repair**: `scripts/check_backend_abi.py` failed at revision 39 because `0148098c` added
  `Geometry::LocalBoundsCache::components` without a bump (a private member of a contract class, so `Geometry`'s
  layout changed). `VN_RENDER_BACKEND_ABI_VERSION` is 40u (`BackendAbi.hpp`), `scripts/backend_abi_baseline.txt` carries
  `40 4b7e7086...`, and the gate is green.
- **Image factory**: `internal/ImageResource.hpp` (`detail::createImage` / `destroyImage` and `createImageView` /
  `destroyImageView`) is the one place `VkImageCreateInfo` / `VkImageViewCreateInfo` are spelled; `TargetObjects`,
  `ContentImages` and `WindowTarget` call it, and a failed create/memory/bind leaves a null image and invalid slice.
  New gate `scripts/check_vk_image_creation.py` (ctest `vk_image_creation`) registered in `tests/test_vk/CMakeLists.txt`;
  `ImageResource.hpp` added to E2 low-level units; new case
  `VkImageResourceTest.ImageFactoryBindsASliceAndCleansUpARefusedAllocation`; design §2.32 / D20 / T36.
- **Verified**: `test_vk` 369 cases / 56 suites (367 pass, 2 environment skips); static gates green: `check_ai_docs
  --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`, `check_public_docs`, `check_comment_blocks`,
  `check_export_annotations`, `check_header_symbols`, `check_api_style`, `check_include_hygiene`, `check_backend_abi`,
  `vk_exposure`, `vk_layout_literals`, `vk_buffer_creation`, `vk_image_creation`, `vk_bindings`, `vk_dynamic_states`,
  `check_vk_limits`, `check_diagnostic_formats`.


## 2026-12-24 — review 60: quality conventions, copy semantics and one-row recipes

- **Page**: `.ai/research/graphics-2026-12-24-review-60-elegance-conventions-clarity-maintainability-extensibility.md`.
  No public signature/layout change; `test_graphics` 833 cases / 85 suites (833 pass); 12 static gates green; `vnAppfw`
  and `vn_plugin_gfx_backend_vk` build clean.
- **Conventions**: `[[nodiscard]]` is now only on misuse guards (removed from `ImageInput::texture`,
  `PassChain::pass`, `PassRegistry::find/findFor`, `RenderArea::presentingPass`, `RenderEngine::diagnostics/pass/passFor`).
  The six hand-written equality pairs (`DepthRange`, `DepthState`, `BlendState`, `PolygonOffset`, `RenderState`,
  `ResolvedRenderState`) are defaulted `noexcept`; `ProgramVariant::operator==` compares `bits()`; internal row/value
  comparisons are `noexcept`; `OutputIdentity::operator==` is defaulted. `PassStateTest` static_asserts their
  `noexcept`.
- **Handles**: `PassChain` and `RenderArea` delete copy construction/assignment (destructors own scope/view
  side-effects); `PassChain::commit`'s unreachable `scope_ == nullptr` belt is deleted; static_asserted in
  `ChainRegistrationTest` / `RenderAreaTest`.
- **Recipes**: `BuiltinPipelineBuilder` shares `presentPassDesc` / `transparentPassDesc` / `lightingPassDesc` between
  the forward and deferred paths (one home per row).
- **Registry**: `RenderBackendRegistry::create` and `entries` snapshot under `d->mutex` and call virtual factory
  methods after releasing it; `RenderBackendRegistryTest.AFactoryMayQueryTheRegistryWhileItsVirtualCallsRun` pins it.
- **Comments/includes**: review/audit/batch identifiers removed from SDK/src/shaders/tests comments (rationale kept);
  unused standard includes removed from `RenderEngine.hpp`, `SceneView.hpp`, `PassDesc.hpp`, `ShaderProgram.hpp`,
  `Primitive.hpp`.
- **Carried into review 61**: the missing `self` guard on `RenderEngine::initialize()` / `reportEngineProblem` (and
  the same gap on `releaseContent` / `createArea`) was completed there, with attach/refusal/release/host witnesses
  and the route/destructor cleanup.


## 2026-12-24 — review 61: self guards, shared diagnostic routes and callback boundaries

- **Page**: `.ai/research/graphics-2026-12-24-review-61-lifetime-routes-and-callback-boundaries.md`.
  Public API changed where the C26 rule required it; `VN_RENDER_BACKEND_ABI_VERSION` 40u -> 41u (`scripts/backend_abi_baseline.txt`
  appended 41u); `test_graphics` 843 cases / 85 suites (843 pass); `test_vk` 369 cases / 56 suites (367 pass, 2 environment
  skips); full `build-rel` clean; static gates green; targeted ASan PASS.
- **Self guards**: `RenderEngine::initialize(self)`, both `reportEngineProblem(..., self)`, all five
  `releaseContent(..., self)` overloads and `createArea(self)` copy `const auto keep = self;` first; engine-internal
  helpers under an entry's guard report through `Diagnostics::report` directly. All in-tree call sites, guide example,
  appfw integration and tests updated; review 60 §4 closed.
- **Host callbacks**: `Diagnostics` holds shared `detail::DiagnosticsState`; `RenderDevice` stores an immutable
  lock-guarded snapshot of shared route states and copies it before invoking routes; `setSink` destroys the replaced
  sink outside the lock; `~RenderEngine` clears its sink and detaches its route before teardown's device releases.
  Witnesses: attach-path / createArea / host-report / content-release self-release tests, destructor sink test and
  shared-device sink-destroys-other-engine test.
- **Pass-table gate**: `PassTable::PendingEffects` collects plan/depth refusals and removed pass/target releases; the
  engine releases `phaseGate` before `flushPendingEffects`. `APlanRefusalSinkMayApplyAPassTableChangeWithoutDeadlocking`
  pins re-entry.
- **Design consolidation**: `SurfaceLedger` reads the single size owner `RenderArea` (second copy and
  `announceAreaSize` removed); `applyStateDefaults` delegates to `resolveRenderState`; `SceneView::setScene(nullptr)`
  clears to a non-null empty scene and `CameraManipulator::setScene` is the base hook for scene-aware manipulators;
  `ResizeParticipant` ignores empty steps and dispatches a snapshot; `PassChain::update`/`resize` copy callbacks out;
  `RenderArea` gives each refusal cause its own `ReportOnce`; dead `role` field removed.
- **Remaining (reported, not fixed)**: borrowed overlay content/worker lifetime in `PassChain`, per-handler resize
  removal token, `DiagnosticsHandle` coded-report overload, `EngineCompile` subject metadata, `PassTable` stale
  pointer-keyed episodes, `BuiltinPipeline` background RTTI, `MaterialBinding` accessor asymmetry and
  `ShaderProgram::setName()` cached description name; details in the review page §3.

## 2026-12-25 — a heavy STEP model: pass-table refusal on resize and the ring's first frame

- **Symptom** (user's run of MeshStudio opening a STEP solid): after `open_document` succeeded the log carried
  `engine.pass.changed_during_frame` twice (applyPlan refused) and once `vk.content.uniform_ring_full` ("this draw
  was skipped").
- **Cause 1 (resize during a slow frame)**: `SceneView::applySurfaceGeometry` waited only 250 ms and then called
  `PassChain::resize` anyway, which is a pass-table change - refused while the engine thread was answering the model's
  multi-second frame, AND reported as a host protocol violation. The queued `SurfaceWindow::handleUpdate` runs right
  after `activate()` returns while the frame it just submitted is in flight, so the 250 ms wait timed out and the chain
  was never re-laid out (HUD boxes / off-screen targets stale). The design's sentence "a timeout costs a deferred
  resize" was not implemented: the code still attempted the plan.
- **Fix 1**: `applySurfaceGeometry` checks the wait's answer (`frameNumber() == 0 || waitForFrame(250ms)`) and skips
  `pipeline_->resize` when the frame did not answer (camera aspect / manipulator / host steps still apply);
  `SurfaceWindow::handleUpdate` waits the in-flight frame out before `feedSurfaceSize` - the same wait
  `renderFrame()`'s `frame()` takes a moment later inside `FramePump::beginFrame`, so no extra blocking.
  Witness: `RenderEngineTest.AViewResizeThatTimesOutDefersTheChainAndReportsNothing`.
- **Cause 2 (ring full on the first full-view frame)**: the uniform ring starts at 256 KiB (`kInitialRingBytes`), which
  is ~170 slices with today's content ABI (one slice is 1536 B with 256 alignment: material + lights + draw + shadow),
  so any frame with more drawables discovers the shortage mid-record: `reserveSlice` refuses, the rest of the picture is
  skipped, `vk.content.uniform_ring_full` is reported once and the ring only grows at the NEXT `beginFrame`. The default
  camera culled most of the model on frame 1; `fitToScreen` put the whole solid in view on frame 2 and that is the
  frame that overflowed.
- **Fix 2**: `FrameScratch::beginFrame(std::size_t slices = 0)` grows the ring to `max(demand, slices * sliceSize())`
  before anything records; `FrameDriver::recordFrame` counts the claimed passes' camera-present packets (one slice per
  content command, one per full-screen packet) and passes the count. The old demand fallback stays for a frame whose
  count was not stated. Witnesses: `VkUniformRingTest.AFrameWithMoreDrawsThanTheInitialRingSizesItBeforeRecording`
  (300 commands, zero ContentSkipped, steady second frame builds no ring) and
  `VkFrameScratchTest.AStatedSliceCountGrowsTheRingBeforeRecording`.
- **Notes**: `kInitialRingBytes`'s "~650 draws" comment was stale (that was the pre-shadow-block slice); it now states
  no count. The ring-full diagnostic was never a per-frame flood (ReportOnce per driver), so the log showed it once.

## 2026-12-25 — waiting is the engine's, not a timeout per caller

- **Change of rule** (supersedes the two bounded waits in the entry above; the ring half stands): a pass-table change
  states what it does while a frame records (`PlanWait`): `Refuse` (default, `Refused{Busy}` + one report) or
  `Wait` - waits for the frame in flight inside the same critical section (`FramePump::waitPhaseGate`, the phase gate
  held across the wait and the change) and applies between frames. A call from the frame's own thread is still
  refused (it cannot wait for itself). `PassChain`'s commits take `Wait` (the chain is the UI's picture object), so
  `SceneView::applySurfaceGeometry` / `setScene`, `Viewer`'s recipe and style verbs and host UI edits carry no wait
  code and no 250 ms timeout; `ChainOutcome::Refused{Busy}` now means "asked from inside the frame".
- **Lifecycle waits have no bound**: `RenderEngine::waitBetweenFrames()` (the pump's `waitPhaseGate`, dropped at
  once) is the wait for "nothing recording" - `SurfaceWindow::init` before an attach and `renderFrame`'s first
  picture use it; the old `(void)waitForFrame()` (5 s default, answer ignored) is gone. `handleUpdate` no longer
  waits before `feedSurfaceSize`: the chain's own commit waits.
- **Ring count definition**: `FrameDriver::recordFrame` sums the SDK's `drawItemsOf(packet)` (== `FrameCounts::draws`:
  one slice per draw item) instead of re-deriving the kind / commands / camera checks.
- **Checked, left alone**: `DescriptorSetCache`'s `kMaxCachedSets` (1024, evicts stale sets) is a deliberate memory cap
  (vk-backend §2.16), not a first-frame growth bug; `FrameHead` / `FrameAdmissions` storage grows in place.
- **Witnesses**: `PlanTest.APlanAskedToWaitLandsAfterTheFrameInFlight`,
  `PlanTest.APlanAskedToWaitFromInsideTheFrameIsStillRefused`, `PlanTest.AChainCommitDuringAFrameWaitsForItAndApplies`,
  `SceneViewTest.ASetSceneDuringAFrameWaitsForItAndRebinds`,
  `RenderEngineTest.AViewResizeWaitsForTheFrameBeforeItRestatesItsChain` (now asserts the box moved),
  `RenderEngineTest.WaitingBetweenFramesWaitsForTheAnswerInFlight`,
  `RenderControlTest.AResizeWaitsForTheFrameInFlightBeforeItRestatesItsChain`.

## 2026-12-25 — pass-table readers, depth-edge admission and episode lifetimes

- **Pass-table read/write rule**: `detail::PassTable` now owns `table_mutex_`. Every host reader (`passCount` / `pass` /
  `passFor` / `passOrder` / `plan` / `planFor` / `frameTable` / `contentOf` / `firstEnabledPassWithATarget`) and every
  write (plan diff, content bind, immediate/deferred take-back, compile's transient/resolution updates and the content
  token walk) takes it; `entries()` is deleted so no `span` escapes the lock. `compile()` holds it around `compileFrame`
  only, releases it, then calls `FrameResources::releaseTargets` (a device callback) and `reportCompileProblems` (a sink
  callback); a deferred take-back locks per removal and flushes releases/reports after unlocking. Lock order:
  `phaseGate` -> `table_mutex_` -> `tables_mutex` / publication store. Witness:
  `PlanTest.ReadersSeeThePassTableWholeWhileFramesCompileAndPlansSwapIt` (run under TSan).
- **Deferred transient release**: `FrameResources::resolveTransient` returns `TransientResolution{target, retired, fresh}`
  and `retireUndeclared()` returns the retired targets; it no longer calls the backend itself. `PassTable::compile`
  collects them in `CompileContext::retired_transients` and releases after the table lock is dropped (so a device sink
  may read pass-table getters). `FrameResourcesTest.AHostSwappingBindingsWhileAFrameCompilesNeverTearsTheTables` updated
  to the new signatures.
- **Depth-edge admission**: `makePassNode`, the in-place update branch of `applyValidatedPlan` and `bindPassContent` all
  call `PassTable::admitExplicitDepthView`; an in-place update previously called `PassNode::adopt` directly and bypassed
  both the layered-view and conflicting-edge refusals (silently re-pointing a target's shared depth). A conflict episode
  is `DepthViewConflict{target, DepthView}` (the view holds its image alive) and `pruneDepthViewConflicts` drops any
  whose target is no longer declared by a row (called after removal/plan apply/compile); a fresh transient target clears
  episodes for its address before applying its edge. Transient conflict reports now travel through `compileProblem` /
  `reportCompileProblems` with the pass subject, so they are emitted outside the table lock.
- **Witnesses**: `DepthViewTest.AnInPlaceUpdateRunsTheSameDepthEdgeRulesAsRegistration` (conflict/layered update refused,
  first edge stands, replay not reported twice), `DepthViewTest.ADepthConflictEpisodeEndsWhenItsTargetLeavesTheTable`
  (allocator reuse of target address reports the new target's conflict), `PlanTest.ReadersSeeThePassTableWholeWhileFramesCompileAndPlansSwapIt`.
- **Background cast follows the Object rule**: `detail::Backdrop` (private `Scene` subclass in `BuiltinPipeline.cpp`) gained
  `VN_OBJECT_META(Backdrop, Scene)` and `BuiltinPipeline::setBackgroundMap` uses `vn::obj_cast<Backdrop>` instead of
  `dynamic_cast` (`graphics-architecture.md` 2.24: Object-derived runtime queries go through the meta chain).
- **Docs**: `graphics-threading.md` 2.18 / 2.19 / C20 / C23 / T50-T51 and `graphics-rendering.md` F3 / T14 updated.

## 2026-12-25 — engine root contract, self-guard removal and boundary hardening

- **Contract**: `graphics-threading.md` 2.21 rewritten and 2.23 added (ownership/callbacks/threads/diagnostics boundary);
  C26 and T47 updated. `RenderEngine` is the host-owned root destroyed last; synchronous callbacks are borrowed and
  must not destroy the engine/callback host or release its last owning handle. Public engine verbs no longer take
  `const sptr<RenderEngine>& self` (no per-call keep-guard, no job keep reference): the host's own reference is the
  contract. `passes(self)` / `outputs(self)` / `diagnostics(self)` / `createArea(self)` keep `self` only because they
  mint a `wptr` weak observer (core C6); weak handles may outlive the engine and answer invalid/empty/no-op.
- **Async lifetime**: in `EngineThread` mode `~RenderEngine` waits for a submitted frame to be answered and joins the
  engine thread (`teardown`), so the last owning handle is released on any non-frame host thread. Releasing it from a
  frame-thread hook/sink is out of contract. Out-of-contract self-release tests removed; new witness
  `RenderEngineTest.AnEngineReleasedOnAHostThreadWaitsForASubmittedFrameAndJoins`; kept destructor-sink, shared-route
  sink-destroys-other-engine, throwing-sink and plan-refusal-sink tests. `FrameRunner` detail detach stays.
- **Real fixes**: `FrameResources::resolveTransient` builds the replacement target and shape copy before mutating
  the row (strong exception guarantee on allocation failure); layered depth-view report is an episode that re-arms
  when a later plan declares no layered view (extended `DepthViewTest.ALayeredDepthViewIsRefused...`);
  `MaterialBinding::instance()` returns an owning `sptr<MaterialInstance>` like `asset()`; `DiagnosticsHandle` gained
  `report(const RenderDiagnostic&)` (keeps code/subject, origin is Engine); `ResizeParticipant` has per-step
  `StepId` tokens + `removeStep` (monotonic across `clearSteps`), `SceneView::addSurfaceResizeHandler` returns the
  token and `removeSurfaceResizeHandler` removes one.
- **Doc updates**: `RenderPass.hpp` node accessors are content-thread-only (table lock protects rows, not node
  fields); `Scene.hpp` single-content-thread rule (`setContentFrame`/publish/collect); `PassChain.hpp` callback
  borrowing/reentrancy rule (callbacks may restate rows or add/remove resize steps for the next event, may not
  destroy the chain/worker/engine last handle); `PassDesc::depth_view` restatement rule; `ShaderProgram::setName`
  revision note; `docs/guides/graphics.md` examples and root-ownership paragraph; `base-shared-ownership.md` reference
  updated; `scripts/check_diagnostic_formats.py` forwarding rule updated to the one-argument API.
- **Verification**: `test_graphics` 854/854, `test_gui` RenderControlTest 31/31, full `cmake --build build -j 8`
  clean, targeted TSan/ASan (13/12 cases including new teardown + depth/resize/diagnostics/material cases) clean, all
  static gates green.

## 2026-12-25 — lifecycle state under the interval, content-side target binding token

- **Contract**: `graphics-threading.md` 2.24 / C28 added; 2.6 / 2.12 / 2.21 / 2.23 / F9 / T52 updated. Lifecycle verbs
  (`setDevice`, `initialize`, `shutdown`, `setFrameThreading`) take the frame interval. `initialize()` now reports
  `engine.initialize.refused_from_frame` once per episode and returns false when called from the interval's own holder;
  another host thread waits for the frame in flight. Composition state (`device_`, `session_`, `initialized_`,
  `default_content_program_`) is guarded by `state_mutex_` for any-thread snapshots (`frameReport` holds it across the
  backend's published-books read; `device` / `capabilities` / `defaultContentProgram` copy a value). Frame/prepare take a
  fast readiness snapshot, claim the interval (`FramePump::claimFrame` / `beginBuild`), re-check readiness, and only a
  ready frame calls `Build::number()`; a `NotReady` call consumes no frame id and advances no clock. Pass-table pending
  effects capture `deviceSnapshot()` under the phase gate before flushing; `setDevice` clears `session_` under the state
  lock before returning the old driver; `teardown` holds a strong device snapshot across releases.
- **Surface binding**: `RenderArea` owns a content-side `target_generation_` token (incremented on `bindTarget`);
  `RenderArea::bindTarget` no longer writes `SurfaceLedger::applied_*` (fixes a host/engine-thread race). `EngineFrame`
  carries `target_generation`; `SurfaceLedger::frameTarget()` returns target + token; `applyFrameSize` is engine-half
  only and compares target + token + extent. A target bound while a frame is answered affects the next frame.
- **Docs**: `RenderArea.hpp` now states content-thread ownership and that a chain relayout triggered by `resize` uses the
  frame interval (`PlanWait::Wait`, R8), not a device verb; corrected the old "resize does not wait for the device" claim.
  `RenderEngine.hpp` shutdown destructor note fixed (root contract, no frame-owned reference) and class thread-read list
  narrowed to published answers + composition snapshots. `graphics-architecture.md` 2.8 / F3 and `docs/guides/graphics.md`
  updated.
- **Tests**: new `RenderEngineTest.AnInitializeFromTheFrameThreadIsRefusedAndLeavesTheEngineReady`,
  `RenderEngineTest.AnInitializeFromAnotherThreadWaitsForTheFrameInFlight`,
  `RenderEngineTest.TheCompositionStateIsReadSafelyWhileAnotherThreadSwapsTheDevice`,
  `RenderEngineTest.ATargetBoundWhileAFrameIsAnsweredTakesEffectOnTheNextFrame`,
  `FramePumpTest.AClaimedFrameIsNumberedOnlyWhenTheFrameStarts`.

- **Verification**: `test_graphics` 859/859, `test_gui` 649 passed / 2 skipped, full `cmake --build build -j 8` clean;
  targeted TSan 11/11 (new lifecycle/surface tests + async teardown, device swap, shutdown, pass-table readers) 0 reports;
  targeted ASan 9/9; all static gates green (128/128 diagnostic codes registered); `git diff --check` clean;
  `VN_RENDER_BACKEND_ABI_VERSION` remains 41u.

## 2026-12-25 — public thread-safety vocabulary and method-level THREAD tags

- `graphics-threading.md` 2.23 now defines the canonical vocabulary used by public headers: `ANY-THREAD VALUE`,
  `ANY-THREAD LOCKED`, `ANY-THREAD WAIT`, `CONTENT THREAD`, `INTERVAL ENTRY`, `HOST SERIALIZED`, and
  `BORROWED CALLBACK`. Headers state a type-level default and add a `THREAD [...]` bullet only where a method
  differs, waits, or serializes; no public header claims bare "thread-safe" without one of these consequences.
- Tagged core SDK headers: `RenderEngine` (default `HOST SERIALIZED`, 64 tags), `RenderArea` (content-thread default),
  `SceneView`, `Scene`, `RenderPass`, `PassChain`, `DiagnosticsHandle`, `PassRegistry`, `OutputRegistry`,
  `RenderDevice`, and `RenderFrameExecutor`. Comments/docs only: no signatures, layouts, behavior or
  `VN_RENDER_BACKEND_ABI_VERSION` changed (still 41u).
- Verification: `test_graphics` 859/859; all static gates green; `git diff --check` clean.

## 2026-12-25 — refusal attribution, phase-gate invariant, lifecycle lease re-check and thread-contract gate

- **Caller-identity refusal**: `FramePump::takeInterval` now decides `Reentrant` / `Concurrent` from the CALLING
  thread before claiming (`s_building_ == this || onEngineThread()`): a callback on the engine thread is `Reentrant`
  even while the next frame's content thread has claimed `compiling_` and is blocked in `claimFrame`'s `waitIdle`
  for that answer. `frame()` / `prepare()` / `setFrameThreading()` / `shutdown()` therefore answer `Reentrant` /
  `RefusedFromFrame` / `refused_from_frame` instead of misreporting `Concurrent` / `RefusedInFlight` in that overlap.
  Witnesses: `FramePumpTest.ARefusalNamesTheCallersThreadEvenWhileAnotherWaitsForItsAnswer`,
  `RenderEngineTest.AFrameThreadCallbackIsRefusedAsReentrantWhileAnotherThreadWaitsForItsAnswer`.
- **Phase invariant**: every write to `compiling_` / `answering_` happens under `phase_mutex_` via
  `FramePump::setAnswering` (or the claim/release helpers), every close notifies `interval_cv_` after the store.
  `publishAnswer` now stores the answer/costs/present word under `mutex_`, closes the phase outside that lock, then
  stores `completed_` under `mutex_` and notifies `answer_cv_` — so `mutex_` is a leaf (no `mutex_ -> phase_mutex_`
  nesting), and a wait that returns observes the interval already open. `publishAnswer` doc updated.
- **Lifecycle linearizability**: `RenderEngine::setDevice` re-checks the same-device no-op under the acquired
  lifecycle lease (the fast pre-lease check can go stale while waiting); a second concurrent setter of the device the
  first just applied returns without releasing/creating another driver. Witness:
  `RenderEngineTest.ASecondSetterOfTheSameDeviceFindsItAppliedAndTearsNothingDown`.
- **Thread vocabulary completed + gated**: all core cross-thread SDK headers now carry canonical `THREAD [...]`
  defaults/tags (`Diagnostics`, `RenderTarget`, `PresentTarget`, `WindowPresentTarget`, `RenderBackend`,
  `SceneSnapshotRef`, `ResizeParticipant`, `FrameUpdate`, `ContentId`, `ReportOnce`, plus description/immutable
  value tags in Geometry/Material/MaterialInstance/ShaderProgram). Bare "thread-safe" wording removed. New gate
  `scripts/check_thread_contracts.py` (with `--self-test`) rejects bare claims, invented labels, and core headers
  without a tag: 102 headers scanned, 21 core headers, 0 findings.
- **Docs**: `graphics-threading.md` 2.17 / 2.20 / 2.21 / 2.24 updated; new 2.25 synchronization map (state/guard
  table, lock-order diagram, wait/liveness table) and expanded external references (Vulkan external sync, D3D12
  command lists/queues, Metal queues, WebGPU, Chromium compositor); C29 / T53 / T54 / T55 added; stale `setDevice(backend,
  engine)` example and "describe hook" references corrected (callbacks are diagnostic sink, overlay update/layout,
  resize steps, device route).
- **Verification**: `test_graphics` 862/862; `test_gui` 649 passed / 2 skipped; full `cmake --build build -j 8`
  clean; targeted TSan 7/7 0 warnings (new refusal/idempotence cases + phase/async/teardown/shutdown cases);
  all static gates green including `check_thread_contracts.py --self-test`; `VN_RENDER_BACKEND_ABI_VERSION` stays 41u;
  `git diff --check` clean.

## 2026-12-25 — frame-start update callback and content-thread-only live bytes

- **Decision kept simple**: no changes to `Buffer` / `Texture` / snapshotting of bytes. Scene content (including live
  `Buffer::Edit` / `Texture::setLayer`) is written on the content thread only; other threads queue requests and the
  content thread drains them at a frame boundary.
- **New API**: `RenderEngine::addFrameUpdate(rptr<FrameUpdate>)` / `removeFrameUpdate`; `frame()` invokes the borrowed
  callbacks, in registration order over a snapshot of the list, on the content thread after the frame interval is
  claimed and the previous answer is complete (`claimFrame` -> `waitIdle`), with the frame's `FrameContext`, before
  `build.number()` / `advanceFrameClock()` / `buildContentHalf`. `prepare()` does not run them; an update that throws
  leaves the interval released and consumes no frame id or clock tick; null ignored, duplicate pointer deduped.
  Registration/removal and invocation are `CONTENT THREAD`; callbacks must publish edits for them to reach that frame.
  This orders live byte edits after the previous engine half and before the next build, so no Buffer copy/lock was
  added.
- **Docs**: `graphics-threading.md` 2.4 rewritten (byte content updated on the content thread at the frame boundary;
  no worker writer thread; revision atomics order announcement, not concurrent writes), 2.12 ownership/frame overlap,
  2.15 publication granularity, 2.23 callbacks/threads, 2.25 map row, new 2.26 + C30 + R19 + T56; `FrameUpdate.hpp`
  and `RenderEngine.hpp` documented; `ADR-2026-11-26-buffer-bytes-are-caller-managed.md` amended (decision stands:
  no lock/no snapshot; content-thread writer + frame-start update rule replaces worker-writer wording);
  `graphics-geometry.md` F18 aligned; `docs/guides/graphics.md` added Chinese host guidance.
- **Tests**: `RenderEngineTest.AFrameUpdateRunsAtFrameStartOnTheContentThreadAndItsEditReachesThatFrame` (content
  thread, frame context id, transform/camera/position-byte edits reach that frame, `prepare()` skips, duplicate/null,
  remove stops), `RenderEngineTest.AFrameUpdateWaitsForThePreviousAnswerBeforeItRuns` (EngineThread + gated backend),
  `RenderEngineTest.AThrowingFrameUpdateConsumesNoFrameNumberOrClock`.
- **Reverted earlier experiment**: removed temporary frozen-`Buffer` / frozen-geometry-description / backend
  identity-stream changes and tests; `Buffer.hpp`, geometry description cache, `DrawListBake`, vk StreamCache /
  ContentGeometry and ValueChannelTest returned to their prior state.
- **Verification**: rebuild and targeted new tests green; docs/gates and full test runs recorded in the final batch.

## 2026-12-28 — hierarchical picking, shared-entry cloning and B-rep bulk selection lookup

- **Picking walk**: `RayIntersection` scene queries share one `walkPickableGeometry` carrying the visibility,
  opacity, layer, top-down transform (`parent_world * localTransformMatrix()`) and container-bounds gates; geometry
  leaves keep their per-placement local-bounds reject inside the geometry query. Container pruning tests cached
  `subtreeBounds()` only; the line walk uses a tolerance-inflated transformed box at container and geometry level
  instead of a bounding sphere. A node with unknown/empty subtree bounds stays conservative (no prune). Witnesses:
  `PickerTest.APickPrunesASubtreeWhoseCachedBoxMissesTheRay`,
  `ALinePickPrunesASubtreeWhoseCachedBoxMissesTheTolerance`, `APickAccumulatesNestedTransforms`.
- **SceneBuild**: converts each model entry once per `sceneFromModel()` call and clones the configured leaf's streams
  (`addBuffer` + primitive copy, metadata included) for additional placements; an invalid shared entry is remembered
  and counted per placement. Leaves now share validated derived bounds/tree caches through `DerivedStreamCache` (2026-12-29). Witnesses:
  `SceneBuildTest.ASharedEntryIsConvertedOnceAndClonedForEachPlacement`, `ASharedRefusedEntryIsCountedForEveryPlacement`.
- **BrepStudio display map**: placements are indexed per node in placement order and in entry order (binary search
  per element); one `resolveOwnerContext()` serves body placement visits, element lookup and element counts, bulk
  visits resolve it once per owner/kind, and the highlight planner samples placement visibility once per placement;
  `BrepSelection::selectedElementIds()` exposes the stored sorted span for that path. Hidden pruning uses the same
  bulk visit; witnesses `BrepStudioTest.PruneHiddenKeepsElementsWithAVisiblePlacementThroughTheBulkLookup`,
  `BrepStudioTest.HighlightPlanSamplesPlacementVisibilityOncePerPlacement`.

## 2026-12-28 — vk backend large-B-rep frame path: indexed admissions and split constant slices

- **FrameAdmissions**: the resolved-geometry `Use` memo and borrow set are reusable open-addressing indexes
  (`FrameAdmissions.cpp`, SplitMix64-mixed `ContentRef` / entry-address keys, 70% growth, epoch-retired in O(1) by
  `begin`/`clear` while keeping storage; `Impl` is lazily allocated so constructors stay noexcept). One frame with N
  distinct chunk geometry leaves / repeated part occurrences no longer pays O(N^2) in `entryOf` / `noteUsed` /
  `noteCopy` / `borrow`. `FrameAdmissions::numbers()` exposes cumulative `resolved_probes` / `borrow_probes`; the
  witness `VkContentPlannerTest.FrameAdmissionsIndexesManyGeometriesAndBorrows` inserts and looks up 4096 of each
  with probes bounded under 8 per lookup (and checks updates, misses, copies, `use_count` dedupe and `begin` reset).
- **FrameScratch**: the constant ring has two owned slice scopes instead of one combined four-block slice per draw.
  A draw slice (material + draw; 512 B at 256-byte alignment) is reserved per content DrawItem, and a packet slice
  (lights + shadow; 1024 B) once per DrawPacket and shared by its commands through the four dynamic offsets; a
  full-screen packet reserves only its packet slice. `FrameDriver::recordFrame` counts both scopes
  (`beginFrame(draw_slices, packet_slices)`); `ContentDraw` writes via `writeDrawSlice` / `writePacketSlice`. This
  removes per-command copies/ring bytes of the 528 B light block and 80 B shadow block (400 draws in one packet fit
  the 256 KiB initial ring at 205,824 B instead of growing past it at 614,400 B with the old 1536 B slice).
  Witnesses: `VkFrameScratchTest.AStatedSliceCountGrowsTheRingBeforeRecording` (exact aligned layouts),
  `VkUniformRingTest.AOnePacketOfManyDrawsSharesItsPacketConstants` (400 draws, `ring_builds` unchanged, picture
  verified), and the 600-draw heavy-frame case.
- **Scope kept honest**: no backend auto-merge/instancing or line-rasterisation rewrite (content/picture contracts);
  GPU raster/shadow/shading costs stay with the content benchmark (`backlog/brep.md` item 3). Remaining per-draw
  material-slice sharing and memory-pool range-scan costs are recorded as `backlog/graphics.md` `T124` / `T125`.
- **Verification**: `test_vk` 371 passed / 373 (2 environment skips); static and doc gates green.

## 2026-12-28 — BrepStudio display reconciliation, lazy range tables and cache seeding

- **The first edit re-tessellated the whole assembly**: `readBrepFile()` projected with a null cache and `BrepDocument`
  started with an empty `TessellationCache`, so even unchanged bodies missed on the first edit. `TessellationCache`
  gained additive `retain(assembly, display, options)`, which validates each body record, rebases its spans to local
  chunk slots and stores the per-body data; `BrepDocument` calls it when constructing from a valid pair and on
  `adoptSource()` (open/reload). Witness: `BrepStudioKitTest.RetainSeedsACacheFromAnAlreadyBuiltProjection`.
- **The view rebuilt every leaf and node on every revision**: `BrepScene::build()` now reconciles when the model node
  structure and source `(mesh, material)` placement identities match the previous build. Unchanged `Geometry` leaves
  and node groups are retained (local-bounds cache, lazy pick tree and material binding survive an edit); changed
  entries are converted once via `sceneFromModel()` and cloned for their placements; only affected groups are
  relinked; structural changes fall back to a full build. `BrepRenderView::onContentChanged()` no longer clears the
  scene/roots before `buildScene()`. Witness:
  `BrepStudioTest.SceneReusesUnchangedPlacementsAcrossARevisionAndDisplayMapBuildsRangesLazily`.
- **The display map eagerly copied every body's element rows**: `BrepDisplayMap::build()` now indexes placements,
  owners and node rows only; shared per-`(body, kind)` range tables are built lazily on first query and shared across
  all placements of a body definition. `BrepDisplayMap::numbers()` exposes cumulative `kind_tables_built` for the
  witness; the same GUI case checks zero tables after open/edit, one table per queried body/kind, and unchanged leaf
  identity/caches after editing another part.
- **Scope/residual**: no graphics SDK or framework plugin ABI change; `TessellationCache::retain()` is an additive
  `brep` method. Remaining costs recorded in `backlog/brep.md` items 3-4: one-time retain copy on open/reload, cache
  capacity 64 for very many bodies, and the fixed large-assembly benchmark.


## 2026-12-28 — vk backend large-STEP scale: reusable epoch index, shared material slices, free-run pool

- **`EpochTable` (`include/vine/backend_vk/internal/EpochTable.hpp`)**: the frame-scoped open-addressing index is now
  one reusable template (`Key`, `Value`, `Hash`): SplitMix64 mixing (`detail::mixHash`), power-of-two slots, 70% growth
  after a miss (updating an existing key never reallocates), O(1) epoch retirement in `clear()` with storage kept,
  64-bit epoch wrap handled once, and a `probes()` witness that does not count internal rehash. `FrameAdmissions`
  uses it for the resolved-geometry memo and borrow set (`numbers()`), `ContentDraw` for per-frame material slices and
  `FrameDriver` for the distinct-material key count used in ring sizing.
- **Material slices share by identity + texture flags**: `ContentDraw::materialKeyOf(plan)` is the one definition of
  the key (`MaterialKey`: `ContentRef` + resolved texture-presence bits + `has_material`); `FrameScratch` now has three
  own-scope slices: material (`VineMaterialBlock` at offset 0), draw (`VineDrawBlock` at offset 0) and packet
  (`VineLightsBlock` at 0 + `VineShadowBlock` at `shadowOffset()`). `FrameDriver::recordFrame` resolves the frame head
  before sizing and calls `beginFrame(FrameScratch::SliceCounts{...})` with named fields; a full-screen packet only
  reserves its packet slice. `RecordingNumbers::material_packs` is the one-pack-per-key-per-frame witness;
  1000 draws of one material fit the 256 KiB initial ring without a rebuild.
- **`MemoryAllocator` scales to thousands of chunk buffers**: each `Block` keeps live ranges (`offset -> Range`) and
  free runs (`offset -> size`) in separate ordered maps; placement walks free runs only in offset order (first fit,
  same deterministic offsets, alignment + `bufferImageGranularity` checks against the nearest live neighbours),
  release finds its live row and merges free neighbours in O(log R), and per-block `free_bytes` / `largest_free_run`
  are cached and recomputed only when `free_stats_dirty`. `MemoryStats::range_probes` is the placement witness (512
  sequential slices in one block stay under 1 probe per slice).
- **Witnesses**: `VkFrameScratchTest.AStatedSliceCountGrowsTheRingBeforeRecording`,
  `VkFrameScratchTest.APacketSliceOverflowGrowsTheRingToTheFramesWholeDemand`,
  `VkUniformRingTest.AManyDrawsOfOneMaterialShareOneMaterialSlice`,
  `VkUniformRingTest.AFrameWithMoreDrawsThanTheInitialRingSizesItBeforeRecording` (now 1200 draws),
  `VkMemoryAllocatorTest.PlacingManySlicesWalksFreeRunsNotLiveSlices`,
  `VkContentPlannerTest.FrameAdmissionsIndexesManyGeometriesAndBorrows`.
- **Scope kept honest**: no public SDK/ABI/core change; `backlog/graphics.md` `T124` / `T125` are closed and removed.
  **Verification**: `test_vk` 374 passed / 376 (2 environment skips); static/doc gates green after this batch.

## 2026-12-28 — BrepStudio reconciliation hardening

- **One-kind projections never reconciled**: `BrepScene::validatePlan()` rejected a null kind node table whenever a
  model node had children, which is every absent face or edge partition; face-only and edge-only projections fell
  back to a full rebuild on every edit. Validation now accepts an absent partition when its rows are empty while still
  requiring every child of a present node to have a scene node. Witness:
  `BrepStudioTest.SceneReusesUnchangedPlacementsWhenTheProjectionHasOneKind`.
- **Changed-node reuse was quadratic**: `planKind()` scanned the whole old leaf row for every new entry in a changed
  node. It now indexes old rows by source `(mesh, material)` identity with ordered chains (O(old + new)), and
  `collectMaterialBindings` only scans retained leaves when a changed entry actually carries a source material.
  Missing entries convert through one synthetic root node with the requested entry list, not one node per placement.
- **Incremental conversion split converted material identity**: a synthetic `sceneFromModel()` call created a new
  `graphics::Material` object for a source material retained leaves already converted. `BrepScene` now records the
  per-partition converted bindings from retained leaves and reuses them for new leaves of the same source material.
  Witness: `BrepStudioTest.SceneReconcileKeepsConvertedMaterialIdentityPerPartition`.
- **`TessellationCache::retain()` validation and cost**: it now also validates requested mesh kinds, non-null entry
  meshes and span range fit against local mesh triangle/segment counts, finds source bodies by binary search, moves
  the validated records into the cache (one copy, not two), and walks body records backwards to retain only the newest
  valid records that fit `capacity()`. Witness:
  `BrepStudioKitTest.RetainRejectsInconsistentRecordsMismatchedOptionsAndOverflow`.
- **`BrepDocument::recount()` rescanned every occurrence**: counts now aggregate per-part body/face/edge/triangle
  totals once from topology body records and entries, then add them per placed occurrence.
- **Clarity/cleanup**: `BrepDisplayMap::Numbers::kind_tables_built` replaces the per-body misnamed counter,
  `entryTableForPlacement()` is the one placement-table validation path, dead `OwnerContext::body_table` is removed,
  and the class states its application-thread affinity for lazy tables. `BrepRenderView::onContentChanged()` no longer
  clears highlights twice.
- **Scope/verification**: no graphics SDK/framework plugin ABI change; additive `TessellationCache::retain()` only.
  `test_brepstudio` 24/24, `test_brep` 44/46 (2 environment skips), targeted B-rep `test_gui` 52/52,
  `test_graphics` 907/907; static/doc gates green.

## 2026-12-29 — frame-level material entries and per-frame content-set reuse

- **`FrameHead` owns frame-resolved materials**: `FrameHead::Material` stores one `MaterialDescription` lease, its
  five resolved `SlotBinding`s, `texture_flags` (presence bits) and the material's own first `ContentRefusal`; a
  `FrameHead::DrawPlan` names it by `material_entry` (4-byte index; `kNoMaterial` for full-screen) instead of copying
  a 120-byte slot array and a material `sptr` per plan. The material list is a retained vector cleared per frame, so
  a steady frame allocates nothing for it and `storageGrows()` counts its growth.
- **`ContentPlanner` resolves each material declaration once per head**: `resolveFrameTextures` is the frame-level
  stand-in/shadow-sampler half (and retires the material memo by epoch when a new head starts); `resolveTextures` is
  the material half, looks up `(ContentRef, has_material)` in a reusable `EpochTable`, appends a `FrameHead::Material`
  on a miss and assigns `plan.material_entry` on hit. `planCommand` now takes `FrameHead&` and resolves the material
  before returning, so `FrameDriver` no longer calls `resolveTextures` per command; `materialResolutions()` is the
  witness (one per distinct declaration per head). Full-screen packets call `resolveFrameTextures` and create no
  material entry, so `frame_head_.materials().size()` is exactly the frame's MATERIAL slice count (no per-frame
  material-key memo or `MaterialKey` hash table remains).
- **`ContentDraw` indexes material state by entry**: `beginFrame(material_count)` assigns a vector of `MaterialState`
  parallel to `FrameHead::materials()` (slice offset / reserved flag, last shadow pair, cached `VkDescriptorSet`).
  Repeated draws of one material build the five-slot descriptor key and ask `DescriptorSetCache` only when the pass'
  shadow pair changes; `contentSetReuses()` / `RecordingNumbers::content_set_reuses` count the reuse. The 1000-draw
  ring case asserts 999 reuses per frame and one `material_packs`.
- **Witnesses**: `VkContentPlannerTest.MaterialSlotsAreResolvedOncePerHeadAndReusedByCommands`,
  `VkUniformRingTest.AManyDrawsOfOneMaterialShareOneMaterialSlice` (now checks `content_set_reuses`).
  **Scope kept honest**: no public SDK/ABI change; `test_vk` 377 cases / 56 suites (375 passed, 2 environment skips in
  the last run); static/doc gates green.

## 2026-12-29 — BrepStudio display structure cleanup

- **Scene partitions**: `BrepScene` now owns two `BrepScenePartition` values (face and edge, in that order) instead of
  parallel `face_nodes_`/`edge_nodes_`/`face_node_leaves_`/`edge_node_leaves_`/`face_material_`/`edge_material_`
  fields. A partition owns its node table, retained leaf rows, final (wrapped) root, entry presence and base
  material; its reconciliation methods live in `BrepScenePartition.cpp`, while `BrepScene.hpp` keeps only the public
  API, structure signature, root state wrapping, display mode and display map. `BrepScenePartition.cpp` is listed in
  `tests/test_gui/CMakeLists.txt` and picked up automatically by the plugin's source glob; any new consumer compiling
  `BrepScene.hpp` outside the plugin/test_gui must compile or link that TU.
- **`BrepDisplayMap`**: a not-yet-materialized body/kind table is an empty `std::optional<KindTable>` (no separate
  built flag), `OwnerContext` carries the resolved `BodyTable*` plus body index/node/ids instead of duplicating the
  topology/map pointers, and `isDisplayedElementKind()` is the one Face/Edge predicate used by the bulk and lazy
  lookups. `resolveOwnerContext()` computes the body index once from the topology record.
- **View/document helpers**: `BrepRenderView` has named helpers for viewer-recipe setup, scene clearing/installation,
  hidden-occurrence reapplication, selection reconciliation, shared edge-scene selection (`edgeDrawScene()` /
  `placementScene()`) and per-domain picking (`pickBody`/`pickElement`/`pickOccurrence`). `BrepDocument` shares
  `restoreSnapshot()` between undo/redo and `noSourceRefusal()` between inline edits; `adoptSource()` moves its
  snapshot handles into install.
- **`Tessellation::retain()`**: validation/rebase moved into `findSourceBody()`, `elementSpansFit()` and
  `retainedBodyData()` in `Tessellation.cpp`; `retain()` is a bounded reverse walk that stores validated records.
- **Incremental material conversion**: `BrepScenePartition::convertMissing()` clears a synthetic entry's material
  when its source material already has a retained binding (avoiding a throwaway material conversion), then applies
  that binding; a new source material stays on the synthetic entry and is converted normally. Witness:
  `BrepStudioTest.SceneReconcileConvertsANewSourceMaterialForChangedEntries`.
- **Scope**: no graphics SDK, `brep` SDK or framework plugin ABI change. Existing BrepStudio core headers stay
  header-only inline; only the new partition implementation has a `.cpp`. Targeted B-rep `test_gui` 53/53,
  `test_brep` 44/46 (2 environment skips), `test_brepstudio` 24/24, `test_graphics` 907/907; static/doc gates green.

## 2026-12-29 — per-head program/pipeline memos and the frame-scoped multisampled load

- **`ContentPlanner` memoizes programs and content pipelines per head**: `planCommand` calls `openHead(head)` before
  any lookup; `openHead` compares `FrameHead::frameSerial()` (incremented by `beginFrame`) and retires the material,
  program and pipeline `EpochTable`s by epoch in O(1) while keeping their storage. `resolveProgram` memoizes
  `(program ContentRef, variant bits)` -> `ProgramEntry*`; `resolveContentPipeline` memoizes a recipe key
  `(program identity, variant, instanced, topology, compatibility pointer)` -> a `PipelineMemoEntry` holding the raw
  `VkPipeline`, a snapshot of the geometry's `VertexLayoutKey` and the compat shape, a weak handle and the
  `FrameAdmissions*` that already borrowed it. A memo hit verifies the geometry layout channels and the compatibility
  snapshot, copies only the raw handle, and skips both `ensureContentPipeline`'s pipeline-key rebuild/hash and the
  per-command admissions borrow; a miss borrows the handle once into the frame's admissions. `programResolutions()` /
  `pipelineResolutions()` count actual `ensureProgram` / `ensureContentPipeline` calls and reach `Device` through
  `RecordingNumbers::program_resolutions` / `pipeline_resolutions`. Witnesses:
  `VkUniformRingTest.AManyDrawsOfOneMaterialShareOneMaterialSlice` (1000 draws: 1 program + 1 pipeline resolution per
  frame), `VkUniformRingTest.ManyDistinctChunkGeometriesResolveOneProgramAndPipeline` (64 distinct chunk `Geometry`
  objects, one layout: 1 + 1), `VkUniformRingTest.DistinctTopologiesResolveSeparatePipelinesInOneHead` (two topologies:
  1 program, 2 pipelines).
- **A multisampled target no longer loads samples an earlier frame discarded** (backlog `T89` closed): each pass records
  its off-screen record identity in `FrameRecording::written_targets` (`noteTargetWritten` / `targetWritten`, cleared by
  `clearFrameRecords`); `FrameDriver::recordPass` computes `preserve` as `written_this_frame` for a multisampled set
  (`PassTarget::isMultisampled` / `targetRecord`) and keeps `holdsPicture()` / `window_written` for single-sampled and
  window sets. A first pass of a frame with `depthOnly`/`Load` therefore clears samples, while a later pass of the same
  frame still loads what the first stored. Witness:
  `VkMsaaTest.AFirstPassOfAFrameDoesNotLoadSamplesAnEarlierFrameDiscarded` (plus the existing second-pass case).
- **Verification**: `test_vk` 380 cases / 56 suites (379 passed, 1 environment skip in the last run); `vn_plugin_gfx_backend_vk` builds;
  static/doc gates green. No public SDK or backend ABI change.

## 2026-12-29 — the huge STEP open crash is not a far-from-origin camera case

- **Report**: `brepstudio` opening the 2.7 GB vehicle STEP (`整车.stp`) logged
  `document event handler threw: Camera: the eye and the target must differ (a zero direction has no view)` in
  `open_document`, and only the HUD/ViewCube stayed visible (clicking the ViewCube never restored the model).
- **The model is NOT far from the origin**: FreeCAD AABB `(-16, -951.8, -12)..(5279.75, 951.8, 2193.2)` mm, and a
  scan of all 25,789,499 `CARTESIAN_POINT` entities found max |coordinate| 5279.75 with no non-finite value (the only
  numeric literal above 1e5 is a layer name). A ~1e18 `lookAt(eye, eye + forward)` / world-space frustum theory for
  THIS report was wrong and its uncommitted `Camera::lookAlong` / view-space `Frustum` change was discarded — none of
  it is in the tree, and `lookAt(eye, eye + forward)` call sites were reverted with it.
- **Actual cause is in brep, not graphics**: OCCT 8.0.2 `BRepMesh` leaves uninitialized `Poly_Triangulation` node
  slots; one garbage node stretches the scene bounding box and breaks shadow-camera framing / view fitting. Fix and
  witnesses: `FaceSanitizer.hpp`, `.ai/design/brep-operations.md` P11, `.ai/memory/loaders.md` (2026-12-29).

## 2026-12-29 — review 68: vk memo identity, failed uploads, batch books, rewind

- **Per-head pipeline memo key**: `ContentPlanner::PipelineLookupKey` now includes draw kind, program `ContentRef`,
  compatibility pointer, variant, topology, instanced bit and the full `VertexLayoutKey` (geometry channels plus the
  instance columns; empty for full-screen). The old key omitted the layout and kept one snapshot, so alternating
  layouts overwrote the entry every command and every lookup reached `ensureContentPipeline`; the layout is now in the
  key, built in one reused scratch key (`pipeline_key_scratch_`) with no per-command vector allocation. A failed
  recipe is memoized too (`PipelineMemoEntry::failure/why`).
- **Program failures**: `ProgramEntry::failure` stores the failed compile's sentence and `ensureProgram` writes it on
  every later lookup; `buildPipeline` remembers `StageMissing` and `DriverRefused` through one `rememberRefusal` body
  (both joined into `program_pipelines`, cleared on program withdrawal). `resolveProgram` memoizes both success and
  failure per head (`ProgramMemoEntry`).
- **Full-screen memo**: `planFullscreen` now takes `FrameHead&` and calls `openHead(head)`; both the caller's fragment
  program and the engine full-screen vertex stage go through `resolveProgram`, and `resolveFullscreenPipeline` uses the
  same per-head pipeline memo (key has draw kind Fullscreen).
- **Dead `PipelineKey` fields removed**: `depth_sampleable`, `sampled_color_count`, `sampled_depth_count` were always
  false/0 and never read; removed from header, equality/hash and audit text.
- **Upload batch books persist**: `ContentImages` and `StreamCache` keep a driver's batch book across frames
  (`batchCompleted`/`batchAbandoned` clear contents, not the map entry). Destroying `ContentBatchHandle` drops
  both units (`ContentGeometry::closeBatch` -> `StreamCache::closeBatch`) and `Progress::batch_books` counts books.
  This fixes the docs/code contradiction that a batch is a driver book opened on scratch creation, not per frame.
- **T71 closed — refused texture upload is remembered per revision**: `ContentImages::Impl::FailedUpload` holds a weak
  source and the sentence keyed by `ContentRef`; `viewFor` checks it before any allocation and returns the same `why`
  without building image/memory/view/staging. A new revision, `releaseTexture` (the explicit retry door) or
  `sweepUnheldTextures` clears the row. `ARefusedTextureUploadRecordsNothing...` now expects the refused revision to
  stay refused until `releaseContent(texture)`; `VkContentImagesTest.ARefusedUploadIsRememberedUntilReleaseOrNewRevision`
  pins new-revision and release retries.
- **Failed-frame rewind order**: `FrameDriver::rewindUnrunFrame` restores `moved_layouts` in reverse FIRST, then resets
  this frame's own targets, so a target written and later sampled in the same failed frame stays `Undefined` (the old
  order restored the logged intermediate attachment layout over it). Witness:
  `VkContentDrawTest.AFailedFrameThatSamplesItsOwnTargetLeavesItUndefined`.
- **Tests**: `test_vk` **388 cases / 56 suites** (386 passed, 2 environment skips in the last run: allocator did not
  hand a withdrawn address back), `cmake --build build --target test_vk` clean; no public SDK or backend ABI change.

## 2026-12-29 — review 69: vk geometry refusals, one vertex-layout recipe, failed-screen uploads, unparked target release

- **Geometry refusals keep their cause**: `GeometryEntry::failure` stores the fill refusal's sentence; `failGeometry`
  copies it and `ensureGeometry` returns the same `why` on a later frame's `Build` lookup. `FrameAdmissions` now
  holds `GeometryAnswer{entry, failure}` in its resolved-geometry memo (`failureOf` / `noteRefused`), and every
  refusal path (Use repair, Build, Copy) stores it, so later commands of one head neither ask the residency table nor
  lose the sentence. `VkResidencyTest.AFailedRepublishDoesNotLeaveTheGeometryKeyResident` pins the sentence and the
  no-second-claim repeat; backlog `T101`'s cause half is landed, the retry-on-pool-move half stays trigger-gated.
- **One vertex-layout recipe**: `fillVertexLayout(geometry, instanced, out)` in `DrawState` owns the channel and
  instance-column rule. `ContentPlanner::resolveContentPipeline` fills its memo key with it, and
  `ContentPrograms::ensureContentPipeline` now takes that `VertexLayoutKey` (no `GeometryDescription` dependency)
  instead of deriving the layout a second time; `ContentProgramsTest.TheVertexLayoutRecipeCarriesGeometryChannelsAndInstanceColumns`
  pins the slots and the in-place clear.
- **Failed full-screen recipes upload nothing**: `FrameDriver::resolveFrameHead` no longer calls
  `resolveFrameTextures` / `resolveImports` when `planFullscreen` returned false, and `ContentDraw::recordFullscreen`
  checks `plan.pipeline == VK_NULL_HANDLE` before its source/stand-in checks, so a refused recipe does not upload
  stand-ins or imported textures or emit a spurious `StandInMissing`. Witness:
  `VkContentDrawTest.AFailedFullscreenRecipeUploadsNoImportsOrStandIns`.
- **Unparked target table release**: `TargetTable::release` with no park seam now calls `destroyTarget` on the
  removed record instead of only dropping its `shared_ptr`, matching the `open` contract and freeing its images/views
  and pool slices. Witness: `VkContentDrawTest.AnUnparkedTargetTableDestroysAReleasedRecordAtOnce`.
- **Tests**: `test_vk` **391 cases / 56 suites** (389 passed, 2 environment skips in the last run), `test_vk` target
  rebuilt clean; no public SDK API or backend ABI change (internal headers only).

## 2026-12-29 — review 70: vk backend keys, resolve bounds and window edges

- **Pipeline memo compatibility is a value**: `ContentPlanner::PipelineLookupKey` stores `RenderPassCompatibility` by
  value (hashed by value) and `PipelineMemoEntry` no longer keeps a second compatibility snapshot; two target records
  with the same attachment shape share one per-head pipeline row, while a build for one shape cannot alias another.
  Witness: `VkUniformRingTest.TwoTargetsWithOneShapeShareOnePipelineMemoEntry`.
- **Full-screen imports are bounded before upload**: `ContentDraw::FullscreenSource::fromTarget` is the one target
  picture-set rule (colours plus readable depth while the ABI has a slot); `FrameDriver::resolveFrameHead` skips
  stand-ins/imports when the source is absent, unreadable or over-wide, and passes the free-binding count to
  `ContentPlanner::resolveImports(inputs, slot_capacity, ...)`. Import declarations past capacity report
  `vk.content.screen_import_skipped` without uploading a texture. Witnesses:
  `VkContentDrawTest.AFullscreenDrawWithoutABuiltSourceUploadsNoImports` and
  `AFullscreenImportTheSourceLeavesNoBindingForUploadsNothing`.
- **Cache-file writes are never delete-first**: `PipelineCacheFile::write` replaces the target with
  `MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)` on Windows and atomic `rename` on POSIX; a failed
  replacement removes only the temporary file, leaving any existing path intact. Witness:
  `VkPipelineCacheFileTest.AFailedReplacementLeavesTheExistingPathAlone`.
- **Descriptor-set cache keys name the whole value**: `SetKey` now includes each slot's `imageLayout` and the uniform
  `ring_buffer` beside views/samplers/shadow pair/layout kind. Witness:
  `VkFrameScratchTest.ASetKeyIncludesTheImageLayout`.
- **Resolve store policy is per attachment**: `DynamicRendering::beginRendering` downgrades a colour or depth
  attachment to `DontCare` only when that attachment's actual resolve view is non-null; a picture role with a null view
  still stores. Witnesses: `AttachmentOpsTest.AColourWithoutAResolveViewKeepsItsStore` and
  `ADepthWithoutAResolveViewKeepsItsStore`.
- **Borrowed drivers measure timestamps**: `FrameDriver::createScratch` creates a driver's `2`-query timestamp pool when
  `queueWritesTimestamps(owner_.timestamp_valid_bits, owner_.timestamp_period)`, so every borrowed driver answers the
  `GpuTimings` feature. Witness: `VkPassTimingTest.ABorrowedDriverReportsItsOwnFrameTiming`.
- **Target build/resize failures are episodes**: `TargetTable`'s `TargetRefusalCause` gains `BuildFailed` / `ResizeFailed`;
  failures go through `refuseTarget`'s `ReportOnce` episode and are re-armed by a successful build/resize, instead of
  emitting `vk.target.build_failed` / `vk.target.resize_failed` on every ensure. Witness:
  `VkMemoryFailureTest.ARepeatedTargetBuildFailureReportsOncePerEpisode`.
- **Contract docs corrected**: `ShaderCompiler` says `out` is cleared on failure (matching implementation and
  `VertexInputTest`); `FrameTimeline` no longer claims an open frame holds back the submission completion watermark
  (retirement is dated by `SubmissionTimeline` and named shares).
- **Probe bring-up failures are real failures**: `DeviceWindows::createSurfaces` / `attachSurfaces` return false for a
  Probe session whose promised surface cannot be created or attached (reporting `InitFailed` error and failing
  `initialize()`), while Handle sessions keep warning + off-screen degradation.
- **Pipeline cache loaded bytes mean handed over**: `DeviceCore::SessionOpen::finishBooks` records
  `loaded_bytes = preload_handed ? initial_pipeline_cache_.size() : 0`, so a session failing before
  `vkCreatePipelineCache` does not report loaded bytes beside `preload_handed == false`.
- **A live lender keeps its own attachable depth picture**: `TargetTable::ensureLocked` scans the live records'
  `depth_lender` edges under the map lock when a rebuild would stop this target owning an attachable picture
  (becoming a borrower, dropping its depth, or declaring a multisampled depth unread) and refuses with
  `vk.target.borrow_source_in_use` (one `ReportOnce` episode) when one points at it, so its borrower keeps a non-null
  attachment and no chain reaches a new source. Witnesses:
  `VkContentTargetTest.ALenderWithALiveBorrowerCannotBecomeABorrower` and
  `ALiveBorrowerKeepsItsLendersOwnedDepthPicture`.
- **Window/queue T125/T126 landed 2026-12-29**: `DeviceQueue` owns all queue/fence/swapchain calls, `PresentationDevice`
  maps typed outcomes, `WindowConnection` leases keep old XCB connections alive until their last surface drops, and
  `WindowTarget` uses typed presentation state; backlogs T125/T126 are closed and removed.
- **Tests**: `test_vk` **406 cases / 58 suites** (403 without `HostWindowReadTest.*`, the two X11 environment
  failures; 401 passed, 2 skips), all gates green; no public SDK API or backend ABI change (internal headers only).

## 2026-12-29 — vk backend structure refactor and large-scene companion wave

- **Connection/queue/presentation (F1/F2)**: `WindowConnection` keeps platform connections alive through leased
  `shared_ptr<Impl>` until the last `WindowSurface` drops; `Swapchain` owns its images/views/semaphores/depth;
  `PresentationDevice` maps acquire/present/surface/chain outcomes and destroys chains only after `DeviceQueue` proves
  wait-idle; `DeviceQueue` owns every raw queue/fence/swapchain call and the numbered submission protocol; `FrameClock`
  owns timestamp pool/cadence/readback and routes `VK_ERROR_DEVICE_LOST` from query reads to `noteDeviceLost`.
- **Facts/batches/arenas (F7/F8/F9)**: `DeviceFacts` is published whole under the facts guard and borrowed by allocator,
  caches, target table and frame driver; `ContentUploadBatches` owns batch IDs and `Completed`/`Refused`/`Unproven`
  verdicts behind `ContentBatchHandle` with staging quarantine; `StreamArena` suballocates stream slices and
  `StagingArena` serves one batch arena with one barrier over all touched blocks, preserving direct writes when stream
  memory is host-visible.
- **Keys/targets/plans (F5/F10/F11/F12)**: `ResourceTokens` mints device-scoped tokens for texture views, target views,
  samplers and ring buffers; `TargetObjects` carries colour/depth view tokens and borrowed-depth token revalidation;
  `VertexLayoutKey` carries complete bindings/attributes/active mask; `FrameHead` shares per-frame `GeometryPlan`s;
  `DynamicStateContract.hpp` is the single dynamic-state table; `DerivedStreamCache` shares validated bounds/triangle and
  segment BVHs across placements; brep tessellation sanitizes faces once, fills chunks directly with reusable task
  scratch and validates topology membership in linear time; `TessellationCache` keys by stable `BodyId` and replaces
  superseded revisions/options in place; BrepStudio shares highlight bindings and sizes its cache to the assembly.
- **Review hardening**: `SurfaceSwapchain` now carries the surface's `currentTransform`, so `Swapchain::create` fills
  `VkSwapchainCreateInfoKHR` without re-querying capabilities (no unclassified device-loss path); `DeviceQueue` routes a
  `vkResetFences` device-loss result to `noteDeviceLost` even after a proved wait; B-rep chunk/direct extraction rejects
  a non-positive node count before writing. Follow-up hardening: full-screen `PipelineKey` clears `active_attributes`;
  shutdown, `releaseLater` and `releaseFrameDriver` refuse teardown on a non-device-lost wait-idle failure
  (`vk.session.device_wait_failed`); `ContentUploadBatches::destroy(held)` closes participant books before unit teardown;
  `FrameHead::geometryPlanFor` uses a stamped open-addressed hash index instead of a linear scan; dead declarations and
  stale setter references were removed.
- **Witnesses/gates**: `CoreFrameClockTest`, `CoreDynamicStateContractTest`,
  `VkWindowSurfaceTest.TheSurfaceTransformTravelsInTheResolvedShape`,
  `VkContentDrawTest.TargetViewsMintFreshTokensForEveryBuildAndResize`, `GraphicsDerivedCacheTest.*`,
  `BrepStudioKitTest.TessellationCache*`, `Tessellation.*`; `test_vk` 412 cases / 59 suites (409 cases / 407 pass /
  2 skips without `HostWindowReadTest.*`, which holds the two X11 environment failures), `test_graphics` 913 / 93,
  `test_brep` 53, `test_brepstudio` 32. Iteration 3 landed the residual structure: `ProgramStore` /
  `PipelineStore` split coordinated by `ContentPrograms`, `TargetRequest` / pure `TargetPolicy` with
  `ColorAttachments` / `DepthAttachment` values (borrowed depth uses token revalidation, no copied view),
  `FrameWorkspace` grouping driver-owned reusable per-frame storage, `FrameClock` stamp-buffer ownership and one
  `ReportEpisodes<FrameCause>` set. New witnesses: `TargetPolicyTest.*` and
  `VkContentTargetTest.ABorrowerRebuildsWhenItsLenderReplacesTheDepthPicture`.

## 2026-12-29 — B-rep large-model benchmark and projection path

- **Fixture/build**: 33,334 unit boxes in one compound body = 200,004 faces / 400,008 edges, 400,008 face
  triangles / 400,008 edge segments; 12th Gen Intel Core i9-12900K on WSL2, `build-rel` RelWithDebInfo project
  libraries linked to the workspace OCCT 8.0.2 debug libraries (absolute mesh/open times are conservative).
- **Observed**: box compound shape ~3.8 s, body/topology build ~3.5 s, cold tessellation ~19 s, max RSS ~4.8 GiB;
  displayed model after projection ~1.6 GiB. Warm cache projection was 42.7 ms before the fixes below and is
  ~3.4 ms after: (a) `TessellationCache` stores one shared immutable per-body projection, lookup/store move only
  that handle under the lock (no `ElementRecord` copy under the mutex) and retired entries are destroyed after the
  lock is released, (b) `validateAssembly` checks body element-id uniqueness with one reused dense byte-marker table
  (40 ms -> ~0.9 ms; sorted fallback for sparse/huge ids), and (c) projection copies/rebases each body's
  `TopologyMap` records in one pass (~2.4 ms for 600k records). The remaining structural copy needs a relative-span
  `TopologyMap` contract change (`backlog/brep.md` item 3).
- **Scene/pick** (BrepScene + generic Picker, 1024x768, 1000 random pixels = 910 face hits / 885 line hits):
  14 placements (7 face + 7 edge), full scene build 0.8 ms, reconcile 0.0 ms, hide/show <=0.002 ms, display-mode
  switch 0.025 ms, collect draw items 1.8 ms face / 1.6 ms edge. Triangle pick cold 50 ms / warm 6.7 ms per 1000-ray
  batch (~6.7 us/pick); line pick cold 84 ms / warm 33 ms per 1000-ray batch (~33 us/pick) through the lazy per-chunk
  segment BVH. No further line-tree change is triggered.
- **Chunk budget sweep** (both budgets equal, one body; 65,536 kept):
  - 8,192: 98 entries (49 face + 49 edge), face pick 53.9/18.7 ms cold/warm, line pick 77.5/37.5 ms.
  - 16,384: 50 entries (25 + 25), face pick 50.9/13.0 ms, line pick 76.4/33.8 ms.
  - 32,768: 26 entries (13 + 13), face pick 51.0/9.5 ms, line pick 78.6/33.2 ms.
  - 65,536: 14 entries (7 + 7), face pick 49.9/6.6 ms, line pick 78.4/28.2 ms.
  - 131,072: 8 entries (4 + 4), face pick 52.5/5.4 ms, line pick 83.0/29.6 ms.
- **Witnesses/verification**: `BrepSourceTest.ValidateAssemblyRefusesInvalidAndDuplicateElementIds`; existing
  `TessellationCache*` / `BrepStudioKitTest.TessellationCache*`; `test_brep` 54 (52 pass, 2 backend-conditional skips),
  `test_brepstudio` 32, `test_brepio` 28. No public SDK or ABI change.

## 2026-12-29 — hardening: cache retirement, batch-handle lifetime, arena failure cleanup

- **B-rep cache retirement and single-pass rebase**: `TessellationCache` now drops replaced/evicted entries only after
  releasing its mutex (`clear()` swaps the map out, `store()` keeps the one retired entry in an optional and destroys
  it after the lock, `setCapacity()` collects evictions outside); `tessellateToAssembly()` materializes each body's
  face/edge records through one `rebaseBodyRecords()` copy-and-offset pass. Warm 200,004-face/400,008-edge projection
  measured 4.8 ms -> ~3.4 ms (validation ~0.9 ms + rebase ~2.4 ms).
- **Batch handle lifetime**: `ContentBatchHandle` now holds a weak lifetime token of `ContentUploadBatches`; a handle
  whose coordinator was destroyed first answers `valid() == false` / `id() == 0` and destroys without touching freed
  state or the borrowed lock, closing the fallback-teardown use-after-free. Witness:
  `VkContentUploadBatchesTest.AHandleClosesItsBatchOnceAndSurvivesAnEarlierDestroyedCoordinator`.
- **Arena allocation failure**: `StreamArena::addBlock` / `StagingArena::addBlock` catch container-allocation failure
  after creating a VkBuffer, destroy that block and return false; `StreamArena::allocate` carves a fresh block's only
  free range in place (no second allocation). No public SDK or backend ABI change.
- **Verification**: `test_vk` 413 cases / 60 suites (excluding `HostWindowReadTest.*` 410 cases, 407 pass, 3
  environment skips in the last run), `test_brep` 54 (52 pass, 2 backend-conditional skips), `test_brepstudio` 32,
  `test_brepio` 28, `test_graphics` 913/913; all doc/static gates green.

## 2026-12-29 — review 71: vk ownership seams, single batch-id authority, frame-driver ownership

- **Single batch-id authority**: removed `ContentImages::openBatch()` and `Impl::next_batch_`; `ContentUploadBatches::open()`
  (through `ContentCaches::openUploadBatch()`) is now the only minter of `ContentBatchId` in production and tests.
  `open()` catches `std::bad_alloc` and answers an empty handle; `FrameDriver::createScratch()` refuses that empty handle
  and tears down the scratch it just created. Standalone `ContentImages` tests mint their own ids through a test-local
  counter (one case uses an arbitrary id 41 as the witness that the cache accepts caller-supplied ids).
- **Frame-driver ownership**: added `~FrameDriver()` calling `destroy()`; `DeviceCore` declares `session` /
  `extra_sessions` after every borrowed resource (device, queue, pool, caches, targets), so reverse member destruction
  releases drivers before their borrows. `ContentCaches` declares `batches_` after its participant units and clears each
  unit's park seam before closing open batch books in `destroyAll()`.
- **DeviceCore responsibility**: moved `resolveShadowSource`, `contentNumbers` and `noteResidency` from `DeviceCore`
  into `FrameDriver` (the only consumer): DeviceCore now owns shared device state/services and loss/memory
  classification; FrameDriver owns frame read-set resolution and frame-report composition.
- **Two-index consistency**: `ProgramStore::ensureProgram` and `PipelineStore` (`rememberRefusal` / `buildPipeline`) now
  roll back the primary row and destroy any already-created shader module / pipeline / counter on a failed reverse-index
  insert, so a program release or frame-end sweep can always find every owned row.
- **Verification**: `test_vk` 413 cases / 60 suites (excluding `HostWindowReadTest.*` 410 cases, 408 pass, 2 environment
  skips in Debug and 407 pass, 3 environment skips in RelWithDebInfo), `test_brep` 54 (52 pass, 2 backend-conditional
  skips), `test_graphics` 913/913; plugin, tests and all doc/static gates green.

## 2026-12-29 — review 72: target-claim transaction, repair pollution and clear-path costs

- **Claim transaction**: `TargetTable::Claims::claim` now records its held-target entry before taking the table claim
  and rolls it back on a refusal or map-allocation exception, so a claim can never exist without an owning claim set
  (which would pin the target forever); `TargetTable::tryClaim` no longer claims `noexcept` while allocating its map row.
- **Refused repair leaves no row**: `TargetTable::ensureLocked` returns on `TargetAction::Repair` before inserting into
  the target map, so a refused zero-extent target no longer leaves an empty record (`lookup` stays null, `release`
  answers false). Witness: `TargetTableTest.ARefusedZeroExtentTargetLeavesNoRecord`.
- **Clear path and recorder projection**: `FrameHead::clear()` clears only the live pass slots (slots beyond `used_`
  were cleared when their frame ended), and `DrawPlan::clear()` resets `import_count` without zeroing the unused import
  array; `ContentDraw::record` / `recordFullscreen` fetch the immutable device table and pipeline layout once per call
  instead of repeating the cache/program/pipeline accessor chain per command.
- **Verification**: `test_vk` 414 cases / 60 suites (excluding `HostWindowReadTest.*` 411 cases: 408 pass, 3
  environment skips in the clean Debug and RelWithDebInfo runs; one earlier RelWithDebInfo run hit the known
  load-sensitive `VkPassTimingTest` flake and passed on rerun), `test_graphics` 913/913, `test_brep` 54 (52 pass, 2
  backend-conditional skips); plugin Debug/RelWithDebInfo builds and all doc/static gates green.

## 2026-12-29 — review 73: transactional rows, cache ownership and ABI occupancy

- **TargetTable row transaction**: `ensureLocked` builds `TargetObjects` before inserting the map row, so a failed
  allocation leaves no empty record (same rule as refused `Repair`); `tryClaim` resolves one holder lookup with
  `try_emplace`, and a stale claim set re-claiming a target another driver now owns is refused and drops its obsolete
  held row. Witness: `TargetTableTest.ClearingTheDeviceMakesLiveClaimSetsHarmless` (now asserts the refused stale
  claim leaves `size() == 0`).
- **Tessellation cache consistency**: `TessellationCache::store` rolls back its LRU row when the table insert throws,
  builds a replacement before moving the old entry out, and `setCapacity` reserves retirement storage before changing
  the bound; one `takeOverflow` helper drives both eviction paths and `lookup` drops any previous caller share after
  releasing the cache mutex.
- **ABI occupancy and teardown order**: `ContentDraw::FullscreenSource::samplerBindingCount()` is the one full-screen
  binding occupancy rule used by both the planner's import capacity and `recordFullscreen`; `ContentUploadBatches`
  closes a batch's participants before erasing its open row in `destroy(held)` too (witness
  `VkContentUploadBatchesTest.DestroyUnderTheLockClosesOpenBatchesBeforeQuarantine`). `StreamArena::release` no longer
  terminates on a free-list allocation failure (drops the range until block destroy); `PipelineStore::buildPipeline`
  shares one rollback path and handles a duplicate-key insert without leaking the just-built pipeline.
- **Docs and cleanup**: reconciled the B-rep benchmark numbers in `backlog/brep.md` / `design/brep-display.md`
  (warm projection ~3.4 ms, record copy/rebase ~2.4 ms), replaced stale `FrameRecording::read_records` references with
  `FrameHead::Pass::sources` / `shadow_map`, and removed stray blank-line gaps and an empty doc reference.
- **Verification**: `test_vk` 415 cases / 60 suites (excluding `HostWindowReadTest.*` 412 cases: Debug 409 pass, 3
  environment skips; RelWithDebInfo 410 pass, 2 environment skips), `test_graphics` 913/913, `test_brep` 54 (52 pass,
  2 backend-conditional skips) in Debug and RelWithDebInfo, `test_brepstudio` 32/32, `test_brepio` 28/28; plugin
  Debug/RelWithDebInfo builds and all doc/static gates green. No public SDK, plugin ABI or value-layout change.

## 2026-12-29 — base-zero topology-map sharing and one-pass dense validation

- **Shared local `TopologyMap`**: `TessellationCache` entries now own one shared immutable `TopologyMap` with body-local
  entry indices (instead of two loose record vectors). `tessellateToAssembly()` shares that map directly when the
  body sits at model entry base zero, so a single-body or first-body projection copies no `ElementRecord`; a body
  placed after another still copies and rebases both vectors once outside the cache lock. `retain()` builds the same
  local map from a prebuilt projection.
- **Measured** (same 33,334-box / 200,004-face / 400,008-edge fixture and `build-rel` OCCT debug link):
  warm cache projection dropped from ~3.4 ms to ~0.5 ms (best/steady runs 0.5-0.8 ms), with display memory down
  ~32 MB (no duplicated record vectors). `multi_bench` 1024 small bodies remained ~1.0 ms single-body / ~1.7 ms
  many-parts, unchanged; cache reuse and rebasing checks stay covered by
  `BrepStudioKitTest.TessellationCacheHitsShareImmutableRecordsAcrossSnapshotsAndThreads`,
  `BrepStudioKitTest.RetainRejectsInconsistentRecordsMismatchedOptionsAndOverflow`, and
  `BrepSourceTest.TessellationCacheIsBoundedAndEvictsLeastRecentlyUsed` (now also asserts the base-zero map share).
- **Dense validation in one pass**: `validateAssembly()` now starts its byte-marker table from the element count
  instead of scanning ids for a maximum first, grows it only for small gaps in edited bodies, and keeps the sorted
  fallback beyond the same `2^26` / `8x+1024` bounds. On the 200,004-face fixture validation dropped from ~0.8 ms to
  ~0.5 ms.
- **Verification**: `test_brep` 54 (52 pass, 2 backend-conditional skips) in Debug and RelWithDebInfo,
  `test_brepstudio` 32/32, `test_brepio` 28/28, `test_graphics` 913/913, `test_vk` 412 cases excluding
  `HostWindowReadTest.*` (Debug 409 pass + 3 environment skips, RelWithDebInfo 410 pass + 2 skips); doc/static gates
  green. No public SDK, plugin ABI or public value layout changed (`TopologyMap` and `TessellationCache` public
  headers changed comments only).

## 2026-12-30 — review 74: vk backend frame transaction ownership and boundary truth

- **Upload settlement is one transaction obligation**: `FrameDriver::FrameRun` arms and settles the driver's upload
  batch exactly once (`settleUploadBatch`), defaulting an armed early exit to `Refused`; `ContentCaches::abandonFrame`
  was removed, so every frame/warm-up path uses `ContentCaches::endFrame` with `Completed` / `Refused` / `Unproven`.
  A completion-fence acquisition failure now reports `vk.frame.fence_failed`, rewinds layouts, gives back the window
  image and refuses the batch (`Device::refuseNextCompletionFence()` test door).
- **One full-screen source predicate**: `ContentDraw::FullscreenSource::hasPicture()` / `fitsAbi()` are shared by the
  frame head and recorder; invalid or over-wide sources resolve no stand-ins/imports and the recorder reports
  `screen_source_too_wide` before `stand_in_missing`.
- **Frame/session boundaries**: `FrameDriver::create()` re-arms all frame episodes and clears claim conflicts;
  `FrameHead::storageGrows()` counts only capacity-short growth (including pass source slots); `ContentDraw::beginFrame`,
  `FrameHead::{beginPlans,geometryPlanFor}`, `FrameDriver::{claimPasses,resolveReadSet,resolveFrameHead}` dropped false
  `noexcept`.
- **Failure-state cleanliness**: `Swapchain::create` resets through `destroy()` on failure and empty chains report 0x0;
  lost-device `Device::initialize()` answers false when teardown is refused; `PipelineStore` allocates its handle before
  creating a pipeline and stores only the `creation_feedback` bool instead of borrowing `DeviceFacts` (ASan caught the
  temporary fixture's dangling pointer); `PipelineBuilder` allocation failures propagate instead of being mislabelled
  driver refusals; `SamplerCache` and `MemoryAllocator` roll back failed host allocations; `ReadbackStaging::open`
  releases a previous copy before reopening; the dead duplicate `FrameDriver::reportWindowState` was deleted.
- **Verification**: `test_vk` 422 cases / 60 suites (421 pass, 1 environment skip: withdrawn texture address not
  returned), ASan `test_vk` 420 pass / 2 environment skips with no finding, all static/doc gates green. No public SDK,
  plugin ABI or value-layout change.

## 2026-12-30 — review 75: vk backend value-owned facts, window state and no-throw boundaries

- **Value-owned device facts**: completed the review-74 `PipelineStore` fix across the remaining units. `ContentCaches`
  keeps the three scalar limits it uses, `ContentImages`/`SamplerCache`, `MemoryAllocator` and `TargetTable` keep a
  copied `DeviceFacts` value; no unit stores `const DeviceFacts*` or relies on a clear order in `DeviceCore::close`.
  Witnesses: `TargetTableTest.TheTableKeepsTheFactsItWasOpenedWith`,
  `VkContentImagesTest.TheCacheKeepsTheFactsItWasCreatedWith`,
  `VkMemoryAllocatorTest.ThePoolKeepsTheDeviceFactsItWasOpenedWith`,
  `VkContentDrawTest.ContentCachesKeepTheFactsTheyWereCreatedWith` (temporary facts + later answer under ASan).
- **Single window state**: removed `WindowTarget`'s duplicate `detached` mirror; window presence is
  `handle.isValid()`, device binding stays an explicit `attached` bit (a failed move detaches presentation while keeping
  the device binding so re-announcing the window recreates its surface), and `PresentationState` records the rest.
- **Lifecycle cleanup**: removed the unreachable `ContentUploadBatches::abandon` callback; `FrameHead::frameSerial`
  advances only in `beginFrame`; `FrameDriver::prepareFrame` arms the upload batch only after its command buffer
  opens; `FrameDriver::destroy` clears claims/head/recording/admissions; removed unused `DeviceCore::debug_object_name`
  and stale `WindowTarget` friendship; `Device::initialized()` uses `DeviceCore::deviceUp()`.
- **No-throw truth**: dropped false `noexcept` from timeline/queue/readback/image-factory/target-policy/window-report
  and window-lifecycle helpers that allocate or call allocating helpers; teardown/destructor paths remain no-throw.
- **Verification**: `test_vk` 426 cases / 60 suites (424 pass, 2 environment skips) and ASan `test_vk` 424 pass / 2
  environment skips with no finding; all static/doc gates green. No public SDK, plugin ABI or value-layout change.

## 2026-12-30 — large-geometry scaling (S1–S4): chunked publication, draw batches and vk indirect runs

- **Scene publication**: `SceneChangeFeed` holds one root-scoped `NodeSubscription`, a changed-`NodeId` inbox, the
  material/program value clock and watched position/instance buffers; `ScenePublisher` pulls it and refreshes only
  touched rows/ancestors/chunks. Rows hold compact values/slot indices; immutable descriptions and primitive bindings
  live in chunk-shared `SceneContent` tables (`GeometrySlot` / `DrawBinding` / `MaterialSlot` / `ProgramSlot`).
  `SceneSnapshot` carries dirty-chunk sharing and split `selection_revision` / `content_revision`; a material alpha-mode
  change moves selection (transparent sort boundary), other value edits rebind content only. `ensureRows` steady state
  is O(1) (no row walk). Keep `SceneBake::dirtyChunks` accurate when mutating rows directly in a new refresh path -
  `makeSceneSnapshot` 4-arg trusts the dirty set. `SceneChangeFeed` deduplicates its node inbox and catches a failed
  allocation into an overflow flag (the callback runs inside `noexcept` mutators); a rebuild re-arms the inbox/value
  clock, and `RowLinks::child_count` is the total direct child count while the row walk skips invisible children.
- **Batch derivation/seam**: `DrawBatch.hpp` defines `DrawBatchRecipe` / `DrawBatchRecord` / `DrawBatch` / `DrawBatchList`;
  `DrawListSource::collectDrawBatches` (default null) and `DrawPacket::batches` are additive; `Capabilities::BatchedDraws`
  is negotiated before expansion. Batch grouping preserves `(draw_order, layer, transparent)` segments; only
  `isOpaqueOrderIndependent` opaque draws regroup by recipe, and `expandPass` allows batches only for
  `DepthPolicy::TestAndWrite` (`Disabled` and `TestOnly` fall back to legacy commands). `DrawBatchList::requiresDepthTestAndWrite`
  records whether opaque grouping relied on the default `TestAndWrite` policy; the vk planner refuses such a list under
  another policy with `vk.content.batch_depth_policy` (no silent reordering). `SnapshotSource` memoises by
  `selection_revision`; `PublicationStore` shares a per-scene `BatchSelectionCache` across value-only publications, and a
  source-memo hit touches the shared payload's retirement stamp so idle frames cannot evict it. `PublicationStore::memoHits`
  / `memoStores` include the batch counters so `RenderEngine` host metrics cover batch frames. `DrawBatchHash` normalizes
  signed zero in float fields to match `RenderState::operator==`.
- **vk batch ABI/recording**: `VineBatchView` (128 B push) + `VineDrawRecords` (set 1 binding 0 std430, 128 B
  `VineDrawBlock` stride) with `#ifdef VN_BATCH_DRAW` in built-in shaders; reflection reads the vertex stage's SPIR-V
  declaration (`batch_abi`), and a host program without it falls back per recipe. A batch-defined compile failure retries
  the legacy program compile and uses legacy fallback when it succeeds; only both failures refuse the recipe.
  `planBatchPacket` resolves each recipe once, runs split on pipeline/geometry plan/index buffer/offset/indexed/winding key
  and dynamic record-chunk boundary, and `FrameScratch` batch data stages/copies records+indirect commands before the passes
  (`bufferBatchRead` barrier). `DeviceFacts::batchRecordBufferLayout` derives a chunk multiple of `lcm(minStorageBufferOffsetAlignment, 128)`
  under `maxStorageBufferRange`; set 1 binding 0 is `VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC`, each run binds four dynamic
  offsets (material, lights, shadow block, record chunk) and `firstInstance = slot % records_per_chunk`. `FrameScratch`
  pads a multi-chunk record region to whole chunks and clamps a single-chunk descriptor range to its buffer capacity, so
  exceeding `maxStorageBufferRange` splits chunks instead of failing the frame without padding small frames to a chunk.
  `recordBatchPacket` preserves derived order when a packet mixes batch and fallback recipes and re-pushes `VineBatchView`
  after a legacy push. Diagnostics: `vk.frame.batch_failed` only when staging cannot allocate or the chunk layout cannot
  be represented; `RecordingNumbers` counters are `batches` / `batch_runs` / `indirect_draws` / `batch_records` /
  `fallback_draws` / `batch_buffer_bytes`.
- **Residency/dense table**: `ResidencyClaims::admitMany` does one table lock for a batch, but **must clear/withdraw the
  output vector BEFORE locking** - a `Claim` destructor calls `withdraw()` and locks the same non-recursive mutex
  (the trap that hung the first `AdmitMany*` test). `ContentGeometry` uses an open-addressed `GeometryTable` and
  `ensureGeometryBatch` admits unique refs; `ContentPlanner` pre-admits active batch geometries (skipping transparent
  batches for an opaque-only pass). A batch packet on a device without `batchedDrawsSupported` falls back to legacy
  recording instead of recording invalid indirect commands.
- **Gates/ABI/docs**: `VN_RENDER_BACKEND_ABI_VERSION` is 42u with baseline digest `3a7025...`; `SEAM_SHARED_HEADERS`
  gained `DrawBatch.hpp`; `check_vk_bindings.py` checks both `VineDrawBlock` and `VineDrawRecords`;
  `vn_shader_check.sh` compiles every `VN_BATCH_DRAW` combination. Witnesses: `DrawBatchTest.*` (11 cases in
  `test_graphics`), `VkBatchDrawTest.*` (9 cases in `test_vk`), `ResidencyClaimsTest.AdmitMany*`,
  `VkResidencyTest.AGeometryBatch*`, `TargetPolicyTest.BatchedDrawsRequiresBothIndirectFeaturesAndStorageRange`.

## 2026-12-31 — review hardening of the batch/publication landing

- **Owned-frame mirror deleted**: `OwnedFrame.hpp` (`OwnedFrame`, `OwnedPass`, `OwnedPassDraw`, `OwnedDrawPacket`) and
  `OwnedFrameTest` are removed. The frame value already carries immutable content tables and copied descriptions; the
  hand-mirrored owned shape had no consumer and silently dropped `DrawPacket::batches`. No graphics ABI revision moved
  (`check_backend_abi.py` stays 42u: frozen closure unchanged).
- **Scene change feed**: `SceneChangeFeed` keeps watched position/instance buffers in a compact flat table with row
  dependency links (`FlatIndex.hpp` is the shared open-addressed map); `unwatchRow` prunes a geometry's old dependencies
  before refreshing it, and `beginWatchingRows` rebuilds the table per row count. `ScenePublisher::applyRowRefreshes` is
  the one incremental refresh path for subscription and epoch fallback: it re-reads world-only leaves under a moved
  ancestor, updates watches, epochs and split `selection`/`content` revisions precisely, and rebuilds when content slots
  need compaction. `row_of_node_` uses `FlatIndex`. No graphics flag was added to core `Buffer` (the edit epoch idea was
  rejected and reverted).
- **Content tables**: `SceneContent::ChunkedTable::replaceRange` reuses a geometry's draw range copy-on-write when its
  primitive count is unchanged; primitive-count changes append and count wasted slots, and `contentCompactionNeeded`
  triggers a full table rebuild past `max(4096, live_draw_slots)` wasted draw ranges or `2 * (live_draw_slots + rows) + 4096`
  material/program slots.
- **Batch path**: chunked dynamic storage buffer (above), depth-policy refusal `vk.content.batch_depth_policy`, legacy
  compile retry, shared batch-cache touch on idle source memo hits, host batch metrics included; witnesses
  `DrawListBakeTest.AContentSlotEditReusesItsDrawRangeAndKeepsOldSnapshots`,
  `DrawListBakeTest.ContentCompactionIsBoundedByLiveSlotsAndWaste`,
  `SnapshotTest.MovingAnAncestorReReadsAWorldOnlyLeaf`,
  `SnapshotTest.ABufferEditRefreshesOnlyDependentRowsAndSharesUntouchedChunks`,
  `SceneChangeFeedTest.WatchesReportOnlyDependentRowsAndPruneOnUnwatch`,
  `VkBatchDrawTest.PreGroupedOpaqueBatchesAreRefusedUnderAnotherDepthPolicy`,
  `VkBatchDrawTest.ABatchCompileFailureFallsBackToTheLegacyProgram`,
  `VkBatchDeviceFactsTest.BatchRecordChunksFitStorageRangeAndAlignment`. `test_graphics` 934 / 94; `test_vk` 439 / 62
  (excluding `HostWindowReadTest.*` 436 / 61, 434 pass / 2 environment skips).
- **Verification**: `test_graphics` 934/934; `test_vk` 436 cases / 61 suites excluding `HostWindowReadTest.*` (434 pass,
  2 environment skips); all doc/static gates green (unrelated parallel meshstudio/translation worktree files untouched).

## 2026-12-31 — single/multi-geometry recording path: singleton fallback, descriptor shadow, preparation scratch

- **Singleton recipe fallback**: `ContentPlanner::planBatchPacket` plans a recipe with one record through
  `emit_legacy_fallback()` (no batch staging/indirect/SSBO vertex ABI overhead) and skips that batch in the packet's
  batch geometry-admission scan, so its geometry is admitted once by the fallback command. Multi-record recipes keep the
  indirect path; batches with records of unknown program still resolve through the fallback program lookup.
  Witness: `VkBatchDrawTest.SingleRecordBatchUsesLegacyRecording` (pixels, zero `batch_runs`/`indirect_draws`/
  `batch_buffer_bytes`, one `fallback_draws`).
- **Descriptor bind shadow**: `ContentDraw` caches the last layout/sets/dynamic offsets (`BoundDescriptors`, two sets /
  four offsets maximum) and resets it in `beginFrame`; the layout handle is part of the key, so a pipeline bind does
  not clear it. Repeated binds in the same recipe/packet/chunk are skipped; `RecordingNumbers::descriptor_binds` is the
  witness.
  Test: `VkBatchDrawTest.DistinctStreamRunsReuseTheBoundDescriptorState` (four own-buffer runs -> four `batch_runs`, one
  `descriptor_binds`).
- **Preparation scratch**: `ContentPlanner` keeps `BatchAdmissionScratch batch_admission_` (`record_geometries` /
  `unique` / epoch-stable `seen`) for per-packet geometry dedup, scanned by `admitBatchGeometries`; `ContentGeometry::
  ensureGeometryBatch` reuses `batch_pending` (indices) / `batch_refs` / `batch_decisions`; `DrawBatchPayload` stores
  records (inline 8) and batches (inline 4) in `vn::SmallVector`, `LayoutTable` hashes linearly, `RecipeTable` is a flat
  open-addressed table, `OpaqueGroups` encapsulates opaque multi-recipe bucketing, and a one-record selection emits its
  batch without sorting or grouping.
- **Measured** (`/tmp/opencode/gui_bench`, lavapipe 1200x800, 5 passes, shadows + 3 overlays, against `bbe19cbc`, two
  alternating rounds): N=1 static 5.35–5.44 -> 5.17–5.20 ms (184–187 -> 192–193 fps); N=1 moving 5.78–5.80 -> 5.40–5.43 ms
  (172–173 -> 184–185 fps); N=50 shared static 34.1–35.3 -> 32.3–33.5 ms; N=50 shared moving 36.5–36.8 -> 33.1–33.7 ms;
  N=50 own-buffer static 35.3–36.1 -> 33.4 ms; N=50 own-buffer moving 35.9–37.3 -> 33.7–34.1 ms. Content-side time fell
  ~12–23%; `wait_ms` still dominates (llvmpipe ~5 ms single, ~32 ms for N=50).
- **Witnesses**: `DrawBatchTest.*` (11 cases), `VkBatchDrawTest.*` (11 cases), `VkBatchDeviceFactsTest.*`; all doc/static
  gates green; `VkBatchDrawTest` 11/11; `test_graphics` 934/934; `test_vk` 436 pass / 2 environment skips excluding
  `HostWindowReadTest.*` (438 cases / 61 suites; full 441 / 62).

## 2026-12-31 — batch admission and recorder iteration

- **Batch geometry admission**: `FrameAdmissions` now stores compact pointer answers (`GeometryEntry*` + a refusal
  pointer into a stable deque) and exposes `hasResolved()` for the planner's scan; `ContentGeometry` keeps description
  addresses instead of copying shared handles, refreshes a live `GeometryEntry::source` lease only when the
  description address changed or the weak lease expired, and checks each shared `StreamEntry` once per admission scope
  through a scope-local checked-upload table (`sourceIsStale()` locks a buffer weak handle, so checking it once per
  shared upload instead of once per channel of every geometry removes hundreds of atomic refcount ops on a
  shared-stream batch). `ensureGeometryBatch` reuses pointer/identity/decision vectors across frames.
- **Planner/recorder**: `ContentPlanner::planBatchPacket` uses one `hasResolved` probe per scanned record; the
  recorder resolves a material entry's slice and content set through shared helpers (`ensureMaterialSlice` /
  `ensureContentSet`) backed by the per-frame `MaterialState`, so later runs of the same entry reuse the set
  (`content_set_reuses`; pinned by `VkBatchDrawTest.DistinctStreamRunsReuseTheBoundDescriptorState` expecting 3 reuses
  over 4 runs), while `bindVertexStreams` / `bindIndexStream` / `bindDescriptorSets` give both content loops one
  shadowed binding rule.
- **Selection**: opaque multi-recipe runs in `buildDrawBatchPayload` bucket with flat reusable vectors instead of an
  `unordered_map` plus vector-per-recipe (single-recipe runs already took the fast path); `LayoutTable` interns vertex
  layouts through hash buckets chained over an index vector, avoiding per-bucket vector allocations.
- **Verified**: `VkBatchDrawTest`/`VkBatchDeviceFactsTest`/`VkContentDrawTest` 57 passed, 1 environment skip;
  `test_graphics` DrawBatchTest 11/11; Debug vector backend bench keeps the single-record legacy fallback counters and
  improves N=50 shared ~1.09–1.10 ms -> ~1.04–1.05 ms, while N=200 own-buffer remains ~1.33–1.56 ms against the
  head baseline's ~5.43 ms (descriptor bind shadow + admission/recorder changes).

## 2026-12-31 — direct batch writes, per-head geometry plans and scratch reuse

- **Direct batch buffer**: `FrameScratch::FrameBatchData` now allocates its device buffer with `MemoryPurpose::Stream`
  and maps it when the largest device-local heap offers a host-coherent type (unified/integrated, lavapipe). A
  host-writable buffer is written in place (`BatchFrameLayout::writable` points at the device mapping) and
  `commitBatchData()` records no copy and no `bufferBatchRead` barrier; otherwise the existing host staging -> device
  copy + barrier path runs. On lavapipe this removes one `vkCmdCopyBuffer` + one buffer barrier from every batch frame
  (barriers 3 -> 2) and saves the staging allocation; witness
  `VkBatchDrawTest.BatchBufferIsWrittenInPlaceWhenDeviceMemoryIsHostWritable` and
  `RecordingNumbers::batch_buffer_direct`.
- **Planner scratch and per-head memo**: `ContentPlanner` fills the pipeline key's vertex layout directly in
  `pipeline_key_scratch_` for both legacy and batch pipelines (`resolveContentPipeline` / `resolveBatchPipeline`
  through `resolvePipelineKey`), removing the per-draw local layout allocation and the deep copy in the old
  `resolveContentPipelineLayout`. `geometryPlanForEntry()` memoizes a live geometry entry's binding plan per head
  (cleared in `openHead`) across passes and records for the same geometry; the packet keeps raw borrowed description
  pointers for its record loop instead of copying a `sptr` per record, and the admission scan relies on
  `ensureGeometryBatch`'s own resolved check instead of probing `hasResolved` twice.
- **Verified**: Debug `test_vk` 442 cases / 440 passed / 2 skipped, `test_graphics` 934/934; Release `test_vk`
  excluding `HostWindowReadTest.*` 439 cases / 436 passed / 3 skipped (one allocator-address skip), `test_graphics`
  934/934; all doc/static/ABI gates green.

## 2026-12-31 — structure cleanup of batch recording and planning

- **Recorder structure**: `ContentDraw`'s legacy and batch loops now share `ensureMaterialSlice` (material packet +
  slice, stand-in check), `ensureContentSet` (per-material/per-shadow content-set lookup and reuse), `bindVertexStreams`
  (with optional instance stream) and `bindIndexStream`; `bindDescriptorSets` drops the unused `first_set` parameter
  and unexpected-shape fallback (all recorder call sites are set 0, at most 2 sets / 4 offsets) and keeps the shadow
  comparison keyed on layout, sets and offsets. The batch loop no longer keeps a separate per-plan material/dynamic
  cache: `ensureMaterialSlice` / `ensureContentSet` already hit per-frame `MaterialState`, and `resolveDynamicState`
  is a six-field copy; counters (`descriptor_binds`, `content_set_reuses`, `material_packs`) are unchanged.
- **Planner structure**: `ContentPlanner::admitBatchGeometries` owns the per-packet geometry admission scan and uses
  `BatchAdmissionScratch` (`record_geometries` / `unique` / epoch `seen`); the per-head geometry-plan memo is keyed
  by `const GeometryEntry*`; `detail::PointerHash` / `ContentRefHash` / `mixContentRef` live in `EpochTable.hpp` and
  are shared by `FrameAdmissions`, `ContentGeometry` and `ContentPlanner` instead of three local hashers.
  `ContentGeometry::ensureGeometryBatch` stores indices in `batch_pending` (no dangling pointers) and starts its
  upload-check scope in the public entry points; `uploadMatches` deduplicates the liveness/key predicate.
- **Other structure**: `FrameDriver::packBatchFrame` traverses passes/packets/runs through one `for_each_batch_run`
  helper for both counting and packing; `DrawBatchSelection`'s opaque grouping moved into `OpaqueGroups`, and the
  one-record path reuses `emit_batch`; `FrameScratch::commitBatchData` guards on `staging == VK_NULL_HANDLE` (the
  direct-write buffer is already the device buffer) and `FrameBatchData::direct()` is folded into `batchDataDirect()`.
- **Verified**: Debug `test_vk` 442 / 440 passed / 2 skipped, `test_graphics` 934/934; Release `test_vk` excluding
  `HostWindowReadTest.*` 439 / 437 passed / 2 skipped, `test_graphics` 934/934; all doc/static/ABI gates green. The
  vector backend bench keeps identical counters (N=1 fallback, N=50/200 batch runs, descriptor binds 1,
  `batch_buffer_direct` path barriers 2) with no measurable frame-time change against the pre-cleanup build.

## 2026-12-31 — shared flat indexes, in-place batch ordering and single geometry-plan bindings

- **Shared `FlatIndex` expansion**: `SceneBake::material_slots` / `program_slots`, `SceneBuild`'s conversion material
  cache and `DerivedStreamCache`'s bounds / triangle-tree / segment-tree tables now use the existing
  `detail::FlatIndex` instead of node-allocating `std::unordered_map`s. `FlatIndex` gained `eraseIf` for the stale-lease
  sweep; the content tables reuse capacity across scene rebuilds and avoid one heap node per cached geometry/material.
  `SceneChangeFeed` drops its duplicate pointer-hash functor and uses `std::hash<const void*>`.
- **Batch selection**: `buildDrawBatchPayload` fills `payload->records` directly during the walk and permutes it in
  place into derived batch order, removing the second full record array and copy; a culled selection shrinks the
  scene-sized capacity before batches take their spans, and `LayoutTable` interns layouts through `FlatIndex` instead of
  a per-selection `unordered_map`. `EpochTable::rehash` moves live slots instead of copying them;
  `ResidencyClaims::admitLocked` uses one `try_emplace` per key instead of find+emplace.
- **Geometry plan and recording**: `FrameHead::GeometryPlan` stores only its `GeometryBinding` vector (key facts plus
  the recorder's `VkBuffer`/offset); the duplicate `DrawPlan::VertexBinding` vector is deleted.
  `ContentDraw::bindVertexStreams` compares a repeated binding against its shadow before filling scratch vectors and
  swaps them instead of copying; slice writers and `bindIndexStream` rely on their callers' ready/reserved/non-null
  contract, and the batch recorder relies on the frame head's range and pack-time dynamic-offset invariants instead of
  re-checking them per run. The raster state family is read once per call. `ContentGeometry` reuses
  `detail::mixContentRef` for its geometry-table hash.
- **Verified**: Debug `test_graphics` 934/934, `test_vk` 442 cases / 440 passed / 2 skipped; Release `test_vk` excluding
  `HostWindowReadTest.*` 439 cases / 437 passed / 2 skipped, `test_graphics` 934/934; all doc/static/ABI gates green.

## 2026-12-31 — batch geometry mapping and one-row sampler cache

- **Batch packet geometry mapping**: `BatchAdmissionScratch` records a unique-identity index per record
  (`record_geometry`) using the existing per-packet `seen` identity table; the admission fills each unique row's
  primitive count, and `resolvedBatchGeometry` fills the admitted entry, refusal and shared head geometry plan once
  per unique on first valid use. A packet's records no longer call `FrameAdmissions::entryOf` / `failureOf` and
  `geometryPlanForEntry` per placement. Host-program fallback recipes still pay no plan lookup because they never
  reach the batch record loop. Witness: `RecordingNumbers::geometry_memo_probes` across a 32-record / one-geometry
  frame stays within 8 probes (`VkBatchDrawTest.BatchRecordsShareOneGeometryResolutionLookup`).
- **Sampler cache one row**: `SamplerCache` stores `{VkSampler, ResourceToken}` in its single value-keyed hash table
  instead of a second reverse handle table; `SamplerCache::tokenOf` is replaced by `standInToken()` for the one
  stand-in caller, and a sampler hit answers the token in the same probe. Behavior and refusal paths unchanged.
- **Verified**: Debug `test_vk` 443 cases / 62 suites (full run 441 passed / 2 environment skips this run; excluding
  `HostWindowReadTest.*` 440 cases / 61 suites, 438 passed / 2 environment skips in the recorded run), focused 24/24
  (`VkBatchDrawTest` / `VkContentPlannerTest` / `VkContentImagesTest`); `test_graphics` 934/934; all doc/static/ABI
  gates green.

## 2026-12-31 — Geometry shape setters announce their own revision

- **Change**: `Geometry`'s shape setters now bump `revision()` themselves once per accepted change of what `description()`
  builds — `addBuffer` / `removeBuffer` (and the canonical channel setters through them), `addPrimitive` / `setPrimitive` /
  `clearPrimitives`, `setInstanceTransforms` (only when the slice changes) and the instance-count setters. No-op calls
  (same channel, same primitive, absent channel, same slice/count, empty clear) announce nothing. Geometry-level
  `setMaterial` / `setProgram` defaults and Node properties still move only `Node::contentEpoch()`; bytes stay on
  `Buffer::revision()`. `Geometry::setRevision()` / `bumpRevision()` remain the explicit out-of-band report
  (`GeometryTest.RevisionCanBeReportedByHand`, `GeometryTest.BumpRevisionMovesForwardFromWhereverItIs`).
- **No new abstraction**: a common `IRevision` interface and a unified `EditScope` were rejected (`G1` / `G4` / `G8` /
  `G10`): revision means different things per type and no generic consumer exists; `Buffer::Edit` stays because raw writes
  are unobservable; `Scene::Edit` stays the publication batch. See
  `../decisions/ADR-2026-12-31-geometry-shape-setters-announce-their-revision.md`.
- **Derived cache**: `detail::DerivedStreamCache` dropped `geometry_revision` from its bounds and tree keys. It counted
  edits of one leaf, so cloned placements with identical streams (same buffers/slices/topology) missed each other once
  their construction sequences differed; the key is exact stream identity now. Witnesses:
  `GraphicsDerivedCacheTest.SharedBoundsAndTriangleTreeAcrossModelPlacements` /
  `SegmentTreeBuildsOnceAcrossClonedPlacements`.
- **Tests**: `GeometryTest.NormalsChannelAndRevision`, `GeometryTest.PrimitiveAndInstanceEditsAnnounceTheShapeChange`,
  `GeometryTest.MaterialAndProgramAreGeometryDefaultsNotBatchWrites`, `GeometryTest.TexcoordChannelUsesTheCanonicalLocation`,
  `GeometryTest.OpenAttributeChannelList` updated; vk test helpers no longer call `Geometry::bumpRevision()` after setters.
  `FpsOverlay::writePattern` relies on `setPositions()`; its explicit bump is gone.

## 2026-12-31 — Live scene rows for picking, monotonic revisions and throwing edit contracts

- **One derived table for scene queries**: `ScenePublisher::liveRows()` / `detail::SceneRows::liveRows()` expose the
  live baked rows to `RayIntersection::intersectScene` / `intersectSceneAll` / `intersectSceneLine` and
  `Picker::pickRegion`; `detail::walkPickableRows()` walks them (folded opacity, resolved layers, world matrix, world
  box). `ScenePublisher::ensureRows()` catches rows up after an in-batch query without republishing on an epoch-only
  hidden-subtree edit. The per-node container bounds cache (`Node::cached_bounds_`, `bounds_stamp_`, `cached_stamp_`,
  `cached_known_`) and `Node::invalidateBounds()` are deleted; `Node::announceContentChange()` is the one node edit
  announcement and `Node::subtreeBounds()` computes the current union on demand. `NodeCacheStats` keeps only
  `layer_union_recomputes`. Witness: `PickerTest.AVertexBufferEditMovesThePickWithoutANodeEdit`,
  `PrimitiveInstancingTest.ABufferEditReachesSceneBoundsAndPickingWithoutAnEditCall`.
- **Monotonic revisions**: `Geometry::setRevision`, `Buffer::setRevision` and `Shape::setRevision` throw
  `std::invalid_argument` for a lower value; reporting the current value is a no-op (`GeometryTest` /
  `BufferTest.SetRevisionStaysForBytesWrittenOutsideTheBuffer` / `MeshShapeTest`). Backlog T106 is closed. The geometry
  `setRevision` / `bumpRevision` call `announceContentChange()`; `Buffer::setRevision` no longer `noexcept`.
- **Throwing edits, no bool/counter side channel**: `Geometry::setPrimitive`, `setInstanceTransforms`, `setInstanceCount`,
  `clearInstanceCount`, `clearInstanceTransforms` return `void` and throw `std::out_of_range` for a missing primitive;
  `Primitive::setInstanceTransforms` and `Geometry::setInstanceTransforms` throw `std::invalid_argument` for a slice not
  covering whole 16-scalar matrices. `ignoredPrimitiveEdits()` is deleted, and an unchanged instance slice is a true no-op.
  `Geometry::addBuffer` treats an empty channel (null buffer, zero scalars or zero components) as removal;
  `AttributeChannel::empty()` includes zero components.
- **Exact stream identity everywhere**: `Geometry`'s per-object `LocalBoundsCache` / `TriangleIndexKey` dropped
  `geometry_revision` (it no longer invalidates on unrelated shape edits); `DerivedStreamCache`'s keys dropped derived
  duplicate fields (`first_vertex` / `vertex_count` / `first_index` / `index_count`), keeping raw slice + buffer revision.
- **Outcome rule**: layout commits (`PassChain::resize`, `SceneView::resize` / `setChain` / `applySurfaceGeometry`,
  `RenderArea::resize`) return `PlanResult` (`Applied` / `Invalid` + problems / `Refused` + refusal) instead of the
  five-state `ChainOutcome`; chain edit verbs that can express a style or name a row keep `ChainOutcome`. A caller that
  cannot act on a reason receives no reason; host contract violations throw at the boundary, and `bool` is not the shape
  of a multi-reason refusal.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` is 44u (`BackendAbi.hpp`), with baseline line `44 baedabb3...`.
- **Docs/ADR**: `ADR-2026-12-31-graphics-live-rows-and-explicit-edit-contracts.md` (and amendments on the two prior
  2026-12-31 ADRs), `graphics-scene.md`, `graphics-geometry.md`, `graphics-content-lifecycle.md`,
  `graphics-architecture.md`, `vk-backend.md`, `docs/guides/graphics.md`, backlog T106 removed.

## 2026-12-31 — model shape revisions, defaulted value equality and host boundary validation

- **Model shape revisions**: `Box` / `Cone` / `Cylinder` / `Sphere` / `Ellipsoid` compare dimensions before writing;
  `Mesh` / `PointCloud` array setters compare packed bytes (equal array keeps the buffer handle and caches, changed
  positions clears `aabb`, changed positions/indices/topology clears `bvh`); `MixedMesh::setFaceOffsets()` follows both
  overloads. `Mesh::set*Buffer()` is now `void` + `std::invalid_argument` on null/mis-sized input; adopting the same
  handle is a no-op, a different handle is a change even with equal bytes. Cache writes (`setAabb` / `computeAabb` /
  `setBvh` / `buildBvh` / `restoreBvh` / `clearBvh`) and `setName()` never bump revision. `BrepShape` remains the
  explicit producer-reported exception. Witnesses: `MeshShapeTest.ChannelSettersAnnounceTheirOwnRevision`,
  `MeshShapeTest.BufferAdoptionIsValidatedAndAnnouncesItself`,
  `MeshShapeTest.MixedMeshOffsetsAnnounceTheirOwnRevision`,
  `MeshShapeTest.PrimitiveAndPointCloudSettersAnnounceTheirOwnRevision`,
  `PointCloudTest.ChannelSettersAnnounceTheirOwnRevision`,
  `MeshBvhTest.ASetterThatMovesGeometryDropsTheTreeAndASetterThatDoesNotKeepsIt`,
  `PkgIOTest.EditedMeshIsRefusedWhenThePackageIsFinallyWritten` (manual bump removed).
- **Defaulted equality and validation**: `BufferSlice`, `AttributeChannel`, `GeometryChannel`, `Primitive` and
  `ShaderStage` compare with defaulted `operator==`; `sameChannel()` / `samePrimitive()` are deleted.
  `AttributeChannel::kMaxComponents = 4` and `Geometry::addBuffer()` throws `std::invalid_argument` above it.
  `ShaderProgram::setStage()` returns `void`, throws `std::out_of_range`, and `addStage` / `setStage` / `clearStages`
  / `replaceStages` bump only on real changes (`ShaderProgramTest.StageEditsAnnounceOnlyRealChanges`).
  `Primitive::instance_count` is documented as the authored limit clamped at read time.
- **Naming / witness**: `NodeCacheStats` and `Node::cacheStats()` are deleted in favor of the scalar
  `Node::layerUnionRecomputeCount()` (`SceneTest.TheLayerUnionCounterReadingItDisturbsNothing`); the Node layout size
  is unchanged (one `uint32_t`), but the declaration change in the backend contract closure moves
  `VN_RENDER_BACKEND_ABI_VERSION` to 45u (baseline hash `c5a4608b...`).
- **Docs/ADR**: `ADR-2026-12-31-models-shape-setters-announce-their-revision.md`,
  `ADR-2026-12-31-value-equality-and-host-boundary-validation.md`, amendments on the two prior 2026-12-31 ADRs,
  `graphics-geometry.md`, `graphics-scene.md`, `graphics-rendering.md`, `geometry-parametric.md`,
  `meshstudio-editing.md`, `brep-operations.md`, `docs/guides/graphics.md`; backlog T122 removed.

## 2026-12-31 — Scene box reads rows, one stream identity, node layer cache deleted

- **Scene box on live rows**: `Scene::boundingBox()` now reads `SceneRows::liveRows()` and unions the selected leaves'
  row boxes (`layers_union` prunes subtrees; view-dependent placements contribute their conservative `world_box`; an
  exact `Geometry` leaf uses the shared-cache row box, other leaves their own `boundingBox()`). `visibleWorldBox()`'s
  node recursion is deleted. `Node::subtreeLayerUnion()`, `Node::layerUnionRecomputeCount()`, the per-node layer
  cache fields, `LayerEpoch.hpp` and every `announceLayerChange()` call are deleted: layer/structure edits already
  call `announceContentChange()`, and the rows are the one layer fold. Witnesses:
  `SceneTest.TheSceneBoxFollowsTheLayerMask`,
  `SceneTest.TheSceneBoxFollowsLayerDeclarationAndStructureChanges`,
  `SceneTest.TheSceneBoxIsUnaffectedByNonLayerEditsButTracksVisibility`,
  `PrimitiveInstancingTest.ABufferEditReachesSceneBoundsAndPickingWithoutAnEditCall`.
- **One stream identity**: `detail::ChannelStreamIdentity` / `detail::IndexStreamIdentity` /
  `detail::DrawStreamIdentity` (plus `positionStreamIdentity()` / `indexStreamIdentity()` / `drawStreamIdentity()`)
  live in `Geometry.hpp` and key both `Geometry`'s per-object bounds/tree caches and `DerivedStreamCache`; the old
  nested `LocalBoundsCache` field list, `TriangleIndexKey`, `DerivedStreamCache`'s `LocalBoundsKey` / `StreamTreeKey`
  and `make*Key` builders are gone. Only the scene cache's hash functors stay local.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` is 46u (`BackendAbi.hpp`), baseline `46 7eb2d857...`.
- **Docs/ADR**: `ADR-2026-12-31-scene-box-reads-live-rows.md`,
  `ADR-2026-12-31-stream-identity-is-one-value.md`, amendments on the 45u ADR and the live-rows ADR,
  `graphics-scene.md`, `graphics-geometry.md`, `graphics-rendering.md`; `.ai/backlog/graphics.md` unchanged.

## 2026-12-31 — typed content release without an outcome

- `RenderDevice::releaseContent` / `RenderEngine::releaseContent` now have five typed `void` overloads
  (`const Geometry&`, `const ShaderProgram&`, `const Texture&`, `const Buffer<float>&`,
  `const Buffer<std::uint32_t>&`); the `rptr<const Object> -> bool` overload is gone. Null/non-content no longer
  compile, a device not initialized or an engine with no device accepts release as a no-op, and the vk `Device`
  overrides the three content kinds directly without `obj_cast` dispatch. `Device::releaseStreams` and the buffer
  overloads return `void`.
- Tests updated: `HeadlessBackendTest.TheEngineForwardsAContentReleaseToItsDevice` covers all three typed overloads and
  the no-device no-op; vk release assertions became plain calls; the Scene/null refusal case is deleted (`ResidencyTest`).
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` is 47u (`BackendAbi.hpp`), baseline `47 ac40e8e6...` (one Object vtable slot
  replaced by three typed slots).
- **Docs/ADR**: `ADR-2026-12-31-typed-content-release-has-no-outcome.md`, `graphics-content-lifecycle.md`,
  `graphics-architecture.md` 2.24, `vk-backend.md`, `docs/guides/graphics.md`, `docs/guides/graphics-backends.md`.

## 2026-12-31 — scene-box regressions, BVH adoption, one chain commit and background outcome

- **Scene box regression witnesses**: `SceneTest.TheSceneBoxUsesTheConservativeBoxOfAViewDependentPlacement`,
  `SceneTest.TheSceneBoxUsesAWorldOnlyLeafsOwnBox`, `SceneTest.TheSceneBoxReadsLiveRowsInsideAnEditBatch`,
  `SceneTest.APositionBufferEditMovesTheSceneBoxWithoutAnEditCall` pin the live-row path added by
  `ADR-2026-12-31-scene-box-reads-live-rows.md` (view-independent conservative box, custom leaf escape hatch, batch
  publication hold, `Buffer::edit()` reach).
- **BVH adoption**: `Mesh::setBvh()` / `Geometry::adoptBvh()` are `void` + throw (`std::invalid_argument`, plus
  `std::out_of_range` for the draw index) and keep the previous cache on rejection; `buildBvh()` / `restoreBvh()` /
  `prepareBvh()` keep `bool` as the data-result "tree cached". `geometryFromMesh()` guards `hasBvh()`,
  `RayIntersection` adopts without discarding the answer.
- **One chain commit path**: private `PassChain::commitShape()` is removed; `apply` / `restate` / `restyle` /
  `rebindContent` / `resize` all pass through `commit()` (replacement names -> engine lease -> apply -> row write), and
  `resize()` maps the answer back to `PlanResult` (and checks `EngineGone` before invoking host layout callbacks).
- **Background outcome**: `BuiltinPipeline::setBackgroundMap()` returns `ChainOutcome` (`NotStated` for no recipe
  background/foreign row, otherwise the commit's `Invalid` / `Refused`). Declaration-time `addPass`/`addOverlay`/
  `setOverlayUpdater` bools remain as documented table-conflict answers.
- **Docs/ADR**: `ADR-2026-12-31-bvh-adoption-is-a-checked-cache-write.md`,
  `ADR-2026-12-31-chain-commit-and-background-switch-answer-by-outcome.md`, amendments in `graphics-geometry.md`,
  `graphics-scene.md`, `graphics-architecture.md`, `graphics-rendering.md`; no backend ABI change (47u).

## 2026-12-31 — presentation outcomes and void tool activation

- **Presentation declarations answer by outcome**: `RenderArea::present(SceneView&)` / `present(sptr<RenderPass>)`
  return `PresentationOutcome` (`Declared` / `AlreadyPresented` / `Refused` + `Refusal`: `EngineGone`, `ForeignArea`,
  `ForeignView`, `NoChain`, `NoPresentingPass`, `UnregisteredPass`, `NoPass`, `AnotherPresentation`). Preconditions are
  checked before the idempotent same-picture check, so a chain with no window pass is refused as `NoPresentingPass` and
  reported once via the new `engine.present.no_window_pass` code (`RenderAreaTest.AViewWhoseChainNamesNoWindowPassIsRefusedOutLoud`).
- **Tool activation is void**: `InputRouter::activateTool` / `SceneView::activateTool` return `void`; null tool
  deactivates, non-null tool with null context throws `std::invalid_argument` and leaves the previous activation
  untouched (`InputRouterTest.AContextIsRequiredForAnActivation`), same pair is a no-op.
- **Chain diagnostics coded**: `PassChain`'s four refusal reports now carry stable codes
  (`engine.chain.no_picture_pass`, `engine.chain.mode_not_expressible`, `engine.chain.unknown_role`,
  `engine.chain.role_conflict`); `check_diagnostic_formats.py` reports 139 used/registered codes and zero uncoded
  reports.
- **Docs/ADR**: `ADR-2026-12-31-presentation-declarations-answer-by-outcome.md`,
  `ADR-2026-12-31-tool-activation-is-a-void-command.md`, updates in `graphics-architecture.md`,
  `graphics-interaction.md`, `appfw-render-view.md`, `docs/guides/graphics.md`, `docs/guides/render-views.md`,
  `scripts/diagnostic_codes.txt`. No backend ABI change (47u).

## 2026-12-31 — the picture's shape has one answer on Camera (`pictureAspect()`), mirrored windows included

- **What was wrong**: `EngineCompile`'s picture-shape check re-derived "the shape the camera projects" from
  `orthographicWindow()` and `aspect()` with a local helper that required a POSITIVE window height; a legal MIRRORED
  orthographic window (bottom > top - how a logical-pixel HUD overlay makes y grow downward) fell back to 1:1 and the
  engine reported `engine.compile.picture_shape_mismatch` on every run (MeshStudio `meshstudio.region_overlay`, a
  752x432 rectangle against a "1:1" picture in the log). The derivation was a second answer to a Camera question
  (`G1`) and drifted from Camera's own signed-extent rule.
- **What landed**: `Camera::pictureAspect()` - the shape the live projection produces: `aspect_` for perspective,
  `|window.width() / window.height()|` for orthographic (a flip is not a stretch, so magnitudes; no dead fallback -
  the setters refuse degenerate windows and non-positive aspects). `collectPictureMismatches` asks
  `camera.pictureAspect()`; the local helper is deleted; the mismatch hint names the per-form way to state the shape
  (`setAspect` for perspective, the window for orthographic). Tests:
  `CameraTest.ThePictureAspectIsTheShapeTheLiveProjectionProduces`,
  `RenderEngineTest.AMirroredOrthographicWindowHasTheShapeOfItsExtentsAndIsNotReported`.
- **ABI**: unchanged (47u; a non-virtual member declaration, no layout moved).
