# Review 61 — graphics module: lifetime guards, shared diagnostic routes and callback boundaries

Dated: 2026-12-24. Non-authoritative: this page records the round and the fix shapes; the normative text is
`.ai/design/graphics-*.md` and each public header.

Status (2026-12-24): completed. This is the follow-up to review 60 §4 and a design-consolidation pass over the
graphics SDK, its source, shaders and tests (no Vulkan backend source was edited; the backend module was rebuilt
against the 41u ABI). Public API signatures and the backend contract moved where required and were re-frozen.
`test_graphics` is 843 cases / 85 suites (843 pass); `test_vk` is 369 cases / 56 suites (367 pass, 2 environment
skips); the full `build-rel` tree builds clean; all static gates pass.

## 1. Method

1. Finished the explicit API batch review 60 deferred: added the caller's `self` handle to the remaining
   host-code entry points, and audited every public `RenderEngine` entry against the class note / C26 rule.
2. Re-read the engine's destructor, route installation and shape-change gate for host code running under a lock or
   from a destructor. Traced every `Diagnostics` / `RenderDevice` route access across two engines sharing one device.
3. Walked the places a value's ownership was spelled twice (`SurfaceLedger` announced size vs `RenderArea`, and the
   two state-default algorithms) and the callback dispatchers (`ResizeParticipant`, `PassChain::update` / `resize`,
   `SceneView` scene changes) for mutation during iteration.
4. Verified with the full build, `test_graphics`, `test_vk`, the static gates, and an AddressSanitizer run of the
   lifetime/callback witnesses.

## 2. What changed

### 2.1 The C26 self guard is complete on `RenderEngine`

- `RenderEngine::initialize(self)` and both `RenderEngine::reportEngineProblem(..., self)` overloads now copy the
  caller's `self` into `const auto keep = self;` as their first statement; `RenderEngine::releaseContent(..., self)` and
  `RenderEngine::createArea(self)` do the same (all five release overloads included).
- Public and internal call sites were updated (the appfw `Viewer` / `SurfaceWindow` integration, the guide example,
  tests and docs). Internal engine helpers whose public entry already holds the guard (`buildContentHalf`,
  `beginShapeChange`) hand their diagnostics to `Diagnostics::report` directly; their report no longer needs an
  unguarded public call.
- The new attach-path witness is
  `RenderEngineTest.AnEngineReleasedFromASinkDuringInitializeAttachIsTornDownWhenTheCallReturns`; the same shape pins
  the second-area refusal (`...DuringCreateAreaRefusal...`), the host report (`...DuringAHostReport...`) and the
  release forward (`...DuringAContentRelease...`).
- `DiagnosticsHandle` / `RenderEngine` docs now say what is true: compile checks collect problems in the session
  shape and emit once per episode (`SessionShape::reportPlanProblems`), while the public report doors report when
  called. `scripts/check_diagnostic_formats.py` recognizes the diagnostic overload's trailing `self` handle (its
  uncoded severity/category/message overload keeps four arguments), so the ratchet stays empty.

### 2.2 Host callbacks no longer run under a route lock or from the engine destructor

- `Diagnostics` now holds one shared `detail::DiagnosticsState` (counters, sink lock, sink) instead of owning the
  counter/sink members inline (private `src/DiagnosticsState.hpp`). `Diagnostics` stays the public handle; its
  operations forward to the shared state. This moves the `Diagnostics` layout and the `RenderDevice` layout, so
  `VN_RENDER_BACKEND_ABI_VERSION` moved 40u -> 41u and `scripts/backend_abi_baseline.txt` gained the frozen 41u line.
- `RenderDevice` keeps its borrowed routes as a lock-guarded immutable snapshot of shared route states. Adding or
  removing a route replaces the snapshot under the device's route lock; a report copies the snapshot and invokes each
  state after releasing it. A sink may destroy another engine (or remove its route) during the walk, and an in-flight
  report keeps its route state alive.
- `Diagnostics::setSink` moves the previous sink into a local and destroys it after unlocking, so capture destructors
  may re-enter the route/engine without deadlocking.
- `~RenderEngine` clears its sink and detaches its route BEFORE its teardown's device releases and frame-driver
  release, so no host callback runs from its destructor body. `RenderEngineTest.AnEngineDestructorDoesNotDeliverDeviceReportsToTheSink`
  and `RenderEngineTest.ADiagnosticSinkMayDestroyAnotherEngineSharingTheDevice` pin both paths.

### 2.3 Shape changes collect effects; the phase gate protects the table, not host callbacks

- `SessionShape` plan validation/refusals, depth-edge refusals and removed-pass/target releases are collected in
  `detail::SessionShape::PendingEffects` while the engine holds `FramePump::phaseGate()`. `RenderEngine::applyPlan`
  (both forms) and the immediate take-back in `removePassesOwnedBy` release the gate before
  `SessionShape::flushShapeChange` runs them. Removed passes stay alive in the effects until the backend release is
  announced.
- This closes the self-deadlock where a diagnostic sink called a shape-change verb during a plan refusal or a backend
  release report. `RenderEngineTest.APlanRefusalSinkMayApplyAShapeChangeWithoutDeadlocking` is the witness.

### 2.4 Design consolidations

- **One owner for the surface size:** `SurfaceLedger` no longer stores a second copy of the announced width/height or
  exposes `announce()`; its `width()` / `height()` read the engine's `RenderArea`. `RenderEngine::announceAreaSize`
  is gone and `RenderArea::resize` only updates its own fields and fans out to its view.
- **One implementation of state defaults:** `applyStateDefaults()` delegates to
  `resolveRenderState(state, PassRenderState{}, Topology::Triangles, transparent).state`; the duplicate default table
  and floors are deleted.
- **SceneView scene contract:** `setScene(nullptr)` clears to a fresh empty scene, so `scene()` remains non-null and
  a later `setScene` re-binds the chain cleanly. `CameraManipulator` gained a virtual `setScene(rptr<Scene>)` hook
  (default no-op; `OrbitCameraManipulator` overrides it), and `SceneView` calls it on attach and scene change instead
  of downcasting to `OrbitCameraManipulator`. Tests: `ANullSceneClearsToAnEmptySceneAndCanBeRebound`,
  `AManipulatorReceivesTheViewsSceneThroughTheBaseHook`.
- **Callback-safe dispatch:** `ResizeParticipant` ignores empty steps and runs a snapshot of the steps taken when a
  resize event begins; `PassChain::update` and `PassChain::resize` copy each worker/layout out before invoking it and
  walk by index, so a callback that edits rows cannot invalidate the iterated storage.
- **Per-cause refusal episodes:** `RenderArea` uses separate `ReportOnce` state for second presentation, missing
  chain, foreign view and unregistered pass; a refusal cannot suppress a different refusal.
- Dead `SessionShape::Slot::role` field removed.

## 3. Reported, not changed in this round

These are real design findings from the same audit that need an API/ownership decision or a larger batch; they are
recorded here rather than hidden:

- **Overlay ownership / callback lifetime in `PassChain`:** `addOverlay` content and `setOverlayUpdater` workers are
  borrowed `rptr`s, and a callback that releases the chain's last handle can still destroy the chain while
  `update()` / `resize()` is on the stack. Owning content/worker handles (or a registration lease) changes the
  public model and should be decided with its consumers.
- **Per-handler resize removal:** `ResizeParticipant` still only offers `clearSteps()`; a host cannot remove one
  handler without removing every handler. The dispatch is now snapshot-safe, but a token/connection API is still
  absent.
- **`DiagnosticsHandle` coded report:** the handle exposes only the uncoded severity/category/message form; its docs
  now state that instead of promising a `RenderDiagnostic` overload. Adding the coded overload and migrating recipe
  reports should come with a diagnostic-code batch.
- **`EngineCompile` subject metadata:** several single-pass compile diagnostics still omit the pass `subject` that
  sibling checks set; filling them affects diagnostic assertions and should be done as one metadata pass.
- **Stale identity keys in `SessionShape`:** shape-mismatch episodes and `depth_view_conflicts_` are keyed by raw
  `rptr` identity, so allocator address reuse can suppress a report or grow the conflict set; ticket-keying / pruning
  remains open.
- **`BuiltinPipeline` background downcast:** `setBackgroundMap` still requires the recipe's private `Backdrop`
  subclass of `Scene`; an explicit recipe handle or association would remove that RTTI dependency.
- **`MaterialBinding::asset()` / `instance()` ownership asymmetry** and **`ShaderProgram::setName()` leaving a cached
  description's name stale** remain as reported API/contract questions.

## 4. Verified

- `cmake --build build-rel -j12`: full tree builds clean.
- `test_graphics`: 843 cases / 85 suites, 843 pass; `test_vk`: 369 cases / 56 suites, 367 pass / 2 environment skips.
- Static gates green: `check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`, `check_doc_symbols.py`,
  `check_public_docs.py`, `check_comment_blocks.py`, `check_include_hygiene.py`, `check_api_style.py`,
  `check_export_annotations.py`, `check_header_symbols.py`, `check_diagnostic_formats.py`, `check_vk_exposure.py`,
  `check_backend_abi.py` (revision 41u, 699 declarations).
- Targeted AddressSanitizer run of the new lifetime/destructor/route/shape-reentry/resize witnesses: PASS
  (`scripts/asan_check.sh`).
