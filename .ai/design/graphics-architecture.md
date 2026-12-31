# graphics architecture: device, engine, chain, one frame

> **Status**: current
> **Last verified**: 2026-12-21
> **Scope**: the layering of device/window/area/view/engine, and one frame's compilation and scheduling.
> **Sources**: `RenderEngine.hpp` / `PassChain.hpp` / `PassRegistry.hpp` / `OutputRegistry.hpp` /
> `DiagnosticsHandle.hpp` / `SceneView.hpp` / `RenderArea.hpp` / `RenderBackend.hpp`.
> **Backlog**: `../backlog/graphics.md`

## 1. Overview

### 1.1 Problem and background

This file defines the current design of the graphics architecture: device, engine, chain, one frame: first the objects and their boundaries, then features, interfaces, constraints and acceptance.

### 1.2 Goals

- Turn §2's design points into §3's features, §4's interfaces and §8's acceptance.
- Keep "what it is now" separate from "why it was decided that way": the reasons are in §2/§7, history is in git.

### 1.3 Non-goals

- This file does not repeat the full signatures from the headers; an interface gives the contract and a pointer only.
- This file keeps no closed history or per-round review records.
- A new capability gets a design first, then a backlog entry, then a signature (`G8`); the migration window of "add only, change nothing" closed with 5b-2c.

### 1.4 One-paragraph conclusion

> A device is not a window; the engine owns the lifetime and one frame; `PassChain` is one picture's recipe and registration home;  scheduling happens in one place, the engine, and the backend only materialises.

## 2. Design Points

2.1 **Mechanisms go into the SDK, composition belongs to the application layer**: split-screen layout, several transients borrowing depth, and the boundaries of convenience objects are not made engine policy.
2.2 **Declaration and execution separated**: a pass is a declaration, the frame compiles into values (`FrameDescription` / `FrameTable`), the backend only consumes values.
2.3 **One fact, one home**: pass registration lives in `detail::PassTable` behind the `PassRegistry` handle and the
    `RenderEngine` facade (same verb names and outcomes; the handle is the narrow weak-lifetime view a recipe depends on,
    the engine facade the host's direct entry); named outputs use `OutputRegistry` / `RenderEngine` the same way;
    diagnostics use `DiagnosticsHandle` / `RenderEngine`; presentation is only `RenderArea`'s present table. The two
    reach levels forward to one implementation and one vocabulary - no second rule lives in the facade.
2.4 **A device is not a window**: `RenderDevice` owns the GPU device and queues and can serve several windows; window targets are issued by the device.
2.5 **There is one scheduler implementation, and it schedules PASSES**: the engine's `detail::PassScheduler` sorts the frame's passes by declared dependency (`PassSchedule`); the backend no longer reorders by dependency and no longer reports cycles. The noun is the pass, not the frame: this class never decides when a frame may run, and `FrameScheduler` is the name the industry gives to that other job (frame pacing).
Its producer half is the PASS' OWN answer - `RenderPass::writesTarget()` (`graphics-rendering.md` 2.16): the same
predicate the produced table and the wiring's filler check read, so the order cannot disagree with them about who writes a target.

2.6 **Content belongs to the pass's declaration**: `PassDesc::content` is the only storage; the engine's table entry holds only order / scope / transient / ticket. A contributor scope is a `PassScope` token minted once and never reused (not an address), and a deferred take-back still keeps its registration ticket so a later row under a reused scope survives the older take-back.
Why: a pass is one declaration (`RenderPass.hpp`'s "ONE FACT, ONE STORAGE"), the content is written by the declarer and read by the compiler; a second copy in the engine
would immediately become two writable values. Boundary: the same pass instance registered with two engines shares its content — a direct consequence of "one declaration"; for two pictures use two passes.
`applyPlan(plan, scope, mode)` only writes declarations (the overload without a scope is the whole-session form; an invalid `PassScope` is refused with `PlanRefusal::InvalidScope`); clearing uses `bindPassContent(pass, nullptr)` (or the plan no longer names that row) -
and both doors take the same gate, because the declaration is what a compile walks (see `graphics-threading.md` 2.18 / C20).
The TAKE-BACK is the one ask that gate never refuses: `removePassesOwnedBy` is reached from a destructor, which cannot
retry, so a take-back that meets a frame is applied at the next frame head instead (`graphics-threading.md` 2.19 / C24).
It satisfies `G1` / `G4`; for `G1` it gives up "one instance, several contents".

2.7 **A change that can fail is visible from the return value**: `applyPlan` returns the three-state `PlanResult` (`Applied` / `Invalid` + problems /
`Refused` + `PlanRefusal`), `bindPassContent` / `PassRegistry::bindPassContent` return the three-state `ContentBindOutcome` (bound / not registered /
refused while a frame records - the same gate `applyPlan` takes, see `graphics-threading.md` 2.18),
`frame()`'s `FrameCallOutcome` answers only Ran / Submitted (`NotReady` + `EngineNotReadyReason` is a precondition, not a frame ending),
`prepare()` reuses the same `EngineNotReadyReason`. `setDevice` / `initialize` / `shutdown` return
`EngineLifecycleOutcome` (`Applied` or `Refused` + `EngineLifecycleRefusal::Reentrant / Concurrent / NoDevice / DeviceNotUp`)
instead of `void` / `bool` with diagnostic-only reasons; `PassChain::resize`, `SceneView::resize` / `setChain` and
`RenderArea::resize` answer the layout commit with `PlanResult` (`Applied` / `Invalid` + problems / `Refused` + refusal),
the exact states a layout can return. Outcome structs have no default success: a default-constructed `PlanResult`,
`ChainOutcome`, `ContentBindOutcome`, `SceneBindOutcome` or `FrameThreadingOutcome` does not exist, and the preconditions
have a value reason. `bool` is not the shape of a negative with more than one move; an expected runtime refusal that the
caller must act on gets its own named outcome, a violated host contract (out-of-range index, malformed stream, backwards
revision) throws at the boundary, and a call the caller cannot act on returns `void` or its value (`Geometry` shape
setters, `Buffer::edit()` / `setRevision()`, `removePass`).
`PassChain`'s commit verbs (`apply` / `restate` / `rebindContent` / `restyle` / `setShadingMode` / `setPassEnabled`) return the five-state
`ChainOutcome` (`Applied` / `NotStated` / `CannotExpress` / `Invalid` + problems / `Refused` + `PlanRefusal`), so a chain edit answers the
same question at the level the host called it; `SceneView::setScene` returns `SceneBindOutcome` (`Bound` / `NotBound` + the chain's
`ChainOutcome`), because the view commits the scene only after its chain took it. `BuiltinPipeline::setBackgroundMap()` returns
`ChainOutcome` too: `NotStated` says this chain has no recipe background (absent role or a foreign row), while `Invalid` / `Refused` carry
the commit's own answer, so configuration absence cannot be mistaken for a retryable or fixable commit refusal.
`RenderArea::present(view/pass)` returns `PresentationOutcome` (`Declared` / `AlreadyPresented` / `Refused` + `Refusal`), so the
idempotent same picture is not reported as a refusal and a missing window pass / chain / registration names the caller move.
THE SHAPE IS ONE CONVENTION, NOT ONE TYPE (`G6`): a fallible command returns a named value whose closed `Status` / `Outcome` enum
carries one state per action the caller can take, a positive predicate named after the success (`applied` / `bound` / `ok` /
`ran`), and the reason as a payload (`problems` / `refusal` / `reason` / `values`); `bool` stays for asks and for the
declaration-time table edits (`addPass` / `addOverlay` / `setOverlayUpdater`), whose only negative is "the table already says
otherwise". A wrapper adds its own subject's states and CARRIES the inner answer (`SceneBindOutcome::chain`) instead of copying
its fields. A single repository-wide outcome type is deliberately not built: each subject's negative states ask for a different
move, and a shared enum would expose states a call can never return (`G4` / `G8`).
Why: a silent no-op lets the host take "did not take effect" for "took effect"; the return value is the only answer the call site can judge by. Boundary: `removePass` stays idempotent and returns nothing —
removing an unregistered pass and removing an already removed pass are the same result. The take-back answers nothing either, and it NEVER fails: a
take-back that meets a recording frame is accepted and deferred (`graphics-threading.md` 2.19 / C24), because its caller
is a destructor and a refusal would be a silent drop. It satisfies `G4` / `G6`; the price is one ignorable return value per call site.

2.8 **`RenderEngine` is the composition root, not a home for features**: it owns and composes three mechanisms — the frame pump (`detail::FramePump`: frame number, one frame in flight,
    `waitForFrame`, `presentRecord`), the pass table (`detail::PassTable`: pass declarations, `plan` / `applyPlan`, frame compilation and wiring checks),
    the surface ledger (`detail::SurfaceLedger`: the one area, its window target and the last applied size; the announced size lives on the area) — and keeps only composition and lifetime (`initialize` /
    `shutdown` / `device` / `createArea` and the forwarding of reports). Every lifecycle verb enters the frame interval (`graphics-threading.md` 2.24): a frame re-checks readiness after claiming the
    interval before taking an id, and composition snapshots (`device`, `capabilities`, `frameReport`, `defaultContentProgram`) read under the engine's state lock. The area itself is content-thread state
    (size, presentation, target binding): the frame head captures its size and binding token, and the applied-size cache is engine-half state only. The engine is also the host-owned ROOT (`graphics-threading.md` 2.21 / 2.23): dependent objects and callbacks are released before it, its public verbs carry no `self` keep-guard, and only the handle/area factories take the caller's handle to mint a weak observer (C6). Why: these mechanisms each have their own state and failure modes; inside the composition root,
    changing the threading policy touched 9 files and adding one wiring check meant a paragraph in a 1500-line header (`G5` / `G12`). Boundary: a new **mechanism** belongs to `detail::`,
    not to `RenderEngine`; `FramePump` only answers "where does the other half run, when does it answer", `PassTable` only "what does this frame run, in what order,
    where is it wired wrong", `SurfaceLedger` only "which target does this frame land on, what is the size" — each has a consumer today (two threading modes, the
    plan's diff and the frame's compile, one engine one surface), none is a pre-built abstraction (`G8`).
    One terminology discipline comes with it: `PlanRefusal::Busy` means "**a frame is recording in the engine**"; the SDK has **no** `Session` type today,
    and needs none: **one engine drives one surface** ([ADR-2026-11-13](ADR-2026-11-13-one-engine-one-surface.md)), `Session` only names the execution side of one engine as a design
    term. Documentation and new interfaces no longer refer to a type that does not exist.

2.9 **The SDK defines the contract; the backend owns the mechanism implementations**: `sdk/vine/graphics/` holds the
    interfaces a host drives and a backend implements (`RenderBackend` / `RenderDevice` / `RenderFrameExecutor` /
    `PresentTarget` / `WindowPresentTarget`), the values that cross the seam, the host model and the readback layout
    contract (`Readback.hpp`). One criterion decides every candidate: a type or function belongs to the SDK when its
    fact is the host's or the model's (the compiled frame, `resolveRenderState`'s effective state, the bytes a readback
    returns, the layout of the SDK's own GLSL blocks); a mechanism that computes one backend's device state belongs to the
    backend that owns that state ([ADR-2026-12-20](ADR-2026-12-20-backend-mechanisms-belong-to-the-backend.md), superseding
    the placement half of ADR-2026-11-23 D1). The frame gate, submission clock and timeline, retirement queue, target
    plan, refusal draft and pipeline-key vocabulary therefore live in `gfx_backend_vk/internal` today; they once sat in
    the SDK flat as "shared mechanisms" (ADR-2026-11-16 deleted the "backend half" directory and ADR-2026-11-23 kept
    them by a promise rule). Why the move: sharing is not a promise a host reads (`G8`), the state they compute is the
    backend's (`G13` / `G14`), and their policies must not be public ABI (`G5` / `G10`). The host-observable promises
    stay in the contract headers and in host-readable report values:
    - one frame at a time per executor, a re-entrant host verb refused rather than deadlocked (`RenderDevice.hpp`,
      `RenderFrameExecutor.hpp`);
    - a frame reported complete is provably complete (`FrameReport::progress`, `FrameProgress`);
    - a release is scheduled, not synchronous, and the frame path does not idle the device (`RetentionStats::device_waits`);
    - a refusal is classified before any wait (`ReadbackStatus`);
    - one refusal shape and one stable code identity per module (`RenderDiagnostic`);
    - identity is what a pipeline is keyed by, a per-draw value never recompiles, and a resize does not recompile a
      pipeline (`PrepareReport::pipelines`, `RenderArea.hpp`).
    Boundary: the graphics module (`sdk/vine/graphics` and `src/`) includes no render API and no concrete backend
    (`check_include_hygiene.py`, `check_vk_exposure.py` V2); `check_include_hygiene.py`'s `SEAM_SHARED_HEADERS` records
    the SDK contract headers the shipped backend includes directly, so a change to what a backend binds to is a
    decision; the SDK's exported contract helpers (`Readback.hpp`) carry `VN_GRAPHICS_API` (`check_export_annotations.py`).
    A second CONSUMER (a host reading a mechanism's fact through a public value) is what would move a candidate back
    into the SDK — not a second backend that happens to need the same routine.
    The seam has no namespace of its own
    ([ADR-2026-11-18](ADR-2026-11-18-seam-identity-is-a-property-not-a-namespace.md)): the backend reaches the SDK's
    contract headers directly and `SEAM_SHARED_HEADERS` is the measured fact; a group alias would give one contract two
    names (`G1` / `G4`). The contract carries no Vulkan semantics: the device format a backend compares is its own opaque
    code and its pass structure its own key (both inside the backend), so a third backend need not learn Vulkan's
    formats and subpass first; `ImageLayout` and `LoadOpVariantKey` left the SDK for the backends that build pass
    objects (T15 closed - review 8 §4.7/§4.8). C6's "no new spellings" stays the rule and `check_vk_exposure.py` V2 is
    its gate.
2.10 **The migration APIs are closed**: the `addPass` family is gone, `Plan` is the only form of a pass declaration;
    `applyPlan` / `plan` / `bindSnapshot` / `unbindSnapshot` / `prepare` are host contracts rather than migration entries. `FrameTable` is the compiled frame table (not the
    plan), `frame()` answers only Ran / Submitted, `applyPlan` is three-state, `SessionBusy` is no longer a plan problem code.
    Reason: changing during migration in two passes would leave three forms alive; now there is one plan and the public signatures match the documentation (`G1` / `G6`).
2.11 **An extension point's cost is a row: one DECISION SITE and a grep, never a file list** (audit `A12`): saying
    "easy to extend" without saying "which places a new one touches" cannot be falsified, and a list of propagation
    files cannot stay true - the pass-kind row named `RenderPass.cpp`'s kind → node mapping for the weeks after that
    mapping moved to `PassTable.cpp`. So a row names the ONE place the decision is written (a closed enum, a
    struct, or "none - the host subclasses") and the rule that finds the rest; read it before adding something.
    Criterion: a row whose decision site is a closed SDK enum is an **ordinary batch** - the compiler usually finds
    no other site, which is exactly why the propagation rule is a grep - and the batch bumps
    `VN_RENDER_BACKEND_ABI_VERSION` when a value crossing the seam changes layout. Touching the **core model**
    itself (`FrameDescription`'s shape, the engine's compilation, the scheduling) is not an extension but a
    refactor, and that step needs an ADR (`G9`'s reverse is exactly "every addition touches the core"). Which sets
    are closed on purpose, and which are the host's to extend, is 2.17.

| Extension point | Decision site (the one place the new value is written) | Propagation rule |
|---|---|---|
| A **pass kind** | `DrawKind.hpp`'s `DrawKind` | `grep -rn 'DrawKind::' src` - the plan's validation and describe, the frame value's expansion, the one node's kind branch (`RenderPass.cpp`), and the backend's frame compiler and recorder; one node type serves every kind (no class per kind) |
| A **pass stage** | `PassStage.hpp` (and `passStageOrder`'s switch) | the preset recipes that place passes (`BuiltinPipeline.cpp`), and the pass whose stage it is |
| A **topology** | `Topology.hpp` (and `isTriangleTopology`) | `TriangleStream.hpp`'s `triangleCountOf` / `triangleAt`, each backend's mapping (vk `StateMapping.hpp`), and "one pipeline per enum value" |
| A **built-in view mode** | `ShadingMode.hpp` | the switch in `PassChain::setShadingMode`, and the program it selects in `BuiltinShaders.cpp` (a new GLSL text is registered there) |
| A **pixel format** | `RenderTarget.hpp`'s `ColorFormat` / `DepthFormat` | `grep -rn 'ColorFormat::\|DepthFormat::' src` - each backend's format table (vk `TargetObjects.cpp` and its support mask), `Readback.cpp`'s two width tables, vk `ContentImages.cpp`'s `formatOf` |
| A **pass declaration field** | `PassDesc.hpp` | `Plan.cpp` (diff, validation, `describe`), `FrameDescription.hpp`'s `PassDraw`, each backend's recorder |
| A **content channel** (vertex attribute) | `Geometry.hpp`'s `GeometryDescription` channel table | `ShaderAbi.hpp`'s block layout, vk `ContentDraw.cpp`'s channel → location and vertex format, a new backend's own binding |
| A **content node type** | **none - the host subclasses** `Node` / `Group` / `StateNode` (`Material` and `MaterialInstance` are closed content nodes) | nothing in the engine: the `obj_cast` dispatch and the fold recognise a subclass; the host's own tests carry it (2.17's open axis) |
| A **diagnostic code** | the report site (a `u8"module.name"` literal) | `scripts/diagnostic_codes.txt` (the registry, checked in both directions), and - in a backend - the refusal switch that names its codes (vk `ContentRefusalCause`) |
| A **backend** (and, for a second API FAMILY such as D3D12 or Metal, also its `check_<family>_exposure` gate over the SDK's family spelling and its own shader translation - the SDK keeps ONE shader source language, review 8 `P4`) | a new plugin (`Plugin.cpp` + `BackendFactory.cpp`) | implement `RenderBackend`'s two halves, state the ABI handshake, add its own `test_*`, a `check_*_exposure` gate, and its registration |

2.12 **`Content*` names only the content model and identity** (naming, `G12`): the `Content*` prefix belongs to **content objects themselves** — `ContentId` /
    `ContentRef` / `ContentRegistry` — and to the backend units that handle content by definition (`ContentCaches` / `ContentDraw` / `ContentImages`).
    GPU objects themselves are named by **what they are**, without the `Content` prefix: `FrameScratch` (the frame's constant ring), `RetirementQueue`
    (the park), `TargetTable` (a target's objects), `ResidencyClaims` (who may build a key).
    Why: a prefix used on "descriptor set", "compiled half" or "the frame's ring" stops saying anything (`G12`) - the name states the fact the unit owns
    (a target's objects, who may build a key, the park). Boundary: the names that say they handle content keep the prefix
    (`ContentCaches` / `ContentDraw` / `ContentImages` / `ContentRefusalCause`) - renaming them item by item is churn (`G8`); new names follow this rule.

2.13 **`SceneView` is a per-window controller, not a `View` value** (naming, `G12`): the class owns one window's view state - camera, content scene,
    manipulator, input, the surface size it follows and the `PassChain` it ADOPTS - and answers "which pass draws me" for the area that presents it.
    Why: the name states half of what the object is (it is also the chain's adopter and the surface layout's host), and a reader arriving from Filament
    reads `View` as the per-frame camera + viewport value. Boundary: the `View` VALUE in a frame description is the camera snapshot + device-pixel area +
    layer mask and lives for one derivation; `SceneView` lives as long as its window, owns no passes (the chain does), and does not decide presentation -
    that is the AREA's declaration (`RenderArea::present`), never the view's guess. Renaming it is a public-API batch, not a doc edit (the reader-facing
    table is `docs/guides/graphics.md` §5.6).

2.14 **A public name says what the caller is handed** (naming, `G4`): three spellings changed on 2026-11-18 because each described a
    neighbouring thing rather than the thing in the caller's hand; the migration notes are `BC-22` (`DiagnosticsRoute` →
    `DiagnosticsHandle`), `BC-23` (the `MaterialPtr` alias deleted from `Geometry.hpp` - `Material.hpp` is its home) and `BC-24`
    (the one-argument `resolveRenderState` → `applyStateDefaults`). Reasons and rejected options:
    [ADR-2026-11-18](ADR-2026-11-18-names-state-what-is-handed-over.md).
    * `Diagnostics` is the ROUTE (counting plus the host's sink) and is what a DEVICE is handed (`RenderDevice::setDiagnosticsRoute`);
      `DiagnosticsHandle` is a borrowed handle onto the engine's route (`wptr<RenderEngine>`), which is what the ENGINE hands out (`RenderEngine::diagnostics()`,
      and what a chain holds). The old name made the handle read as the route itself (`G1`).
    * A pointer alias declared in two headers, one of which never uses it, teaches the wrong owner; deleting the copy costs a host one
      include it already needed (`G1`).
    * `applyStateDefaults(state)` fills what nobody stated and takes no context, so under the derivation rule of
      `graphics-scene.md` 2.12 it was never a `resolve*`; the arity rule that separated it from the pass-aware overload is one a reader
      cannot see at the call site (`G4`).
    Boundary: this is a vocabulary batch, not a behaviour one - no signature changed shape, no default changed, and the in-tree call sites
    are the whole migration.

    The same rule covers **verbs**, because two spellings were doing one job: a **driver** is spelled `update`
    (`PassChain::update` / `SceneView::update` - its job is to walk its objects and call them), while a **reaction** is
    spelled `on<Event>` (`onSurfaceResized`, `onResize`, `onKeyDown`, `onScroll`, and - since 2026-11-18 - `FrameUpdate::onFrame`).
    The former `FrameUpdate::update()` was the reaction side wearing the driver's verb, and the pair read as a stutter;
    it is the one rename of that batch that changes no type (`BC-25`).

2.15 **A fact earns a place on the public surface when the host must decide on it, never because a backend can**
    (public surface, `G1` / `G8` / `G13`): "should this backend capability be exposed?" has been asked twice about GPU
    resources, and both times the answer was decidable by a test rather than by argument (`../backlog/graphics.md` T30).
    * **Three questions.** For a candidate member: (a) without it, would a host have to GUESS? (b) without it, would a host
      have to open a backend header? (c) is it only "this backend has the ability"? Answers (a) or (b) admit it; (c) alone
      excludes it.
    * **Three admissions, each a host decision.** Something to BRANCH on before drawing (`Capabilities::features.supports`,
      `Limits::max_samples`); something to REQUEST whose refusal is classified (`ReadbackOutcome::Unsupported` means "this
      device never will", and a host gates its feature on it); something to READ and act on (`FrameReport::retention` for
      trimming, `FrameReport`, `PrepareReport`).
    * **Three exclusions.** A resource TYPE or handle - a host never names a GPU object, and the SDK's only `void*` members
      name content identities (`Geometry::Facts::buffer`, a material identity) or carry a window (`DeviceDesc::native_handle`, a `NativeWindowHandle`);
      a SEMANTIC only one API family has (an image layout used to be this example: T15 moved it into
      each backend on 2026-11-23, which is the exclusion APPLIED rather than an exception to it); an
      internal POLICY (a cache, a barrier, a table - T10).
    * **A feature is the DEVICE's answer; a report part is the BACKEND's** (`K1`, `ADR-2026-11-23`): `Features::GpuTimings`
      says the device can write timestamps, `FrameReport::timing` says this backend measured them, and the two are not one
      claim - a backend that leaves the report part disengaged while the feature is true is honest, not broken. The pair is
      never collapsed into one flag, because a fourth feature for it would move a backend fact onto the public surface,
      which (c) excludes.
    * **The prose follows the same rule (`C4`)**: a header states what the contract requires, not which backend answers it
      today. A rule defined by comparing two implementations is rewritten as the rule, and the only backend-shaped string a
      header may quote is a diagnostic code's prefix, because a host matches on it.
    * **Three costs, all permanent.** A promoted fact is one more obligation on every future backend (`RenderDevice` carries
      19 virtuals today, 5 of them pure); a DEFAULTED one is a silent lie, because a backend that forgets to override reports
      the base default, which reads as an honest "no" while meaning "did not answer" - the distinction `ResidencyRow` states
      as "absent is not zero"; and a TYPE cannot be defaulted at all, so promoting one locks it into the ABI where a field
      would have stayed additive. When a VERB may carry a default is stated once, in `RenderDevice`'s class note (a default
      is legal only when its absence is a true statement about the device), because a forgotten override is the one thing no
      gate and no test can see.
    * **Applied to residency (`BC-26`)**: `ResidencyKind` speaks the host's content model - `Streams` → `Geometry`,
      `Images` → `Textures`, `MaterialBlocks` → `Materials`, `Halves` → `Programs` - and `Sets` is DELETED because it had no
      producer (one reference in the tree, its own name table). No deprecated aliases, for the reason `BC-17`…`BC-21`
      give. Every backend notes every kind, so a row's existence is the promise, a number inside it may stay absent, and a
      host writes one loop over `rows()` instead of asking which backend answered.
    * **Applied again (`BC-27`)**: `ResidencyTotals` is DELETED, and `ResidencyLedger::live()` is what remains - the one
      sum every row can answer. `bytes` could never be engaged: no GPU API reports the memory a compiled pipeline occupies
      (Vulkan has no query; D3D12's allocation info covers resources, not PSOs; Metal's `allocatedSize` likewise; WebGPU
      exposes neither), so a total would always have left `Programs` out while looking complete - and `unknown` existed
      only to explain that gap. Same rule as `Sets`: a promise no backend can keep does not stay on the public surface. The
      device-wide memory figure is therefore a capability plus a report part - `Features::Feature::MemoryUsage` and
      `FrameReport::memory` (`DeviceMemory`: used / reserved / peak / free / largest free run, every one a byte count the
      pool itself accounted) - landed 2026-11-23 **ahead of** its consumer on an explicit go, because the shape was
      already decided here and the reader the number serves (a HUD, a budget gate, a trim decision) reads it the same
      way on every backend.
    Boundary: this decides what may be PUBLIC, not what a backend may HAVE. A mechanism shared across backends is a fact
    about the backend side, and it lives flat in the SDK mainline (`ADR-2026-11-16`); this point does not reopen that - a
    second CONSUMER is what moves a mechanism there, which is a different trigger from "a second backend exists".

2.16 **A module that compiles against the SDK states the revision it was built against** (ABI, `G4` / `G6` / `G11`): the
    backend interfaces are virtual classes with no explicit ABI, so a change to one is invisible until a stale module's call
    lands in the wrong vtable slot. Measured 2026-11-23: a stale backend plugin registered, then segfaulted a registration
    case, and only a rebuild told it apart from a regression.
    * **The rule** (`BackendAbi.hpp`, `VN_RENDER_BACKEND_ABI_VERSION`): bump the revision for ANY change to a virtual set, to
      the layout of a value type that crosses the boundary, or to a signature; do not bump it for an added non-virtual
      member, a new header or a comment. A NEW virtual also ships a default implementation, so a backend that recompiles
      needs no edit - "not answering keeps the default" says what a recompiling backend gets, never that an old binary keeps
      working, which the bump is what prevents.
    * **How it is enforced**: the module answers `vineRenderBackendAbi()` (one definition per module,
      `VN_DECLARE_RENDER_BACKEND_ABI()`, next to its registration), and `RenderBackendRegistry::registerFactory` compares that
      number BEFORE it calls anything the module declares. `factory->name()` is already a virtual call into a possibly
      foreign vtable, so even the refusal's own message carries no backend name - `engine.backend.abi_mismatch` /
      `engine.backend.abi_missing` name the two revisions instead (report on the registry's `diagnostics()`, a load-time
      event that has no engine). The LOAD-TIME half can only refuse a module that states its OWN revision; the other
      direction - a host whose surface moved while the number did not - is what `scripts/check_backend_abi.py`
      (ctest `backend_abi`) closes: it hashes the contract headers' declarations (class heads, `virtual`s, data members
      at type scope, enum bodies), compares them with the append-only `scripts/backend_abi_baseline.txt`, and fails
      when the surface changed at an unchanged revision (measured 2026-11-28: `Capabilities::Limits` gained a field
      while the number stayed `3u`; `capabilities()` returns the struct by value, so a stale module hands back the
      shorter layout - the finding the gate now catches).
    * **Why the report is neither a virtual nor a field of `RenderBackendInfo`**: both are reads through the object the check
      has not vouched for yet, which makes the report itself the crash. The handshake is therefore a C entry point returning
      a standard-layout value whose first member is the revision - the shape `PluginAbi` already uses in appfw.
    * **Boundary**: this is about MODULES, not about the SDK's release (`VN_GRAPHICS_VERSION` is diagnostic only). A host that
      loads backends itself asks `isRenderBackendAbiCompatible`, the same function the registry uses, instead of inventing a
      second rule. The one-argument `registerFactory` overload is the compatibility shim for a module compiled before the
      rule: it must stay resolvable, because on Linux a missing symbol aborts the process where a refusal leaves a sentence.

2.17 **Two kinds of set, and which is which is stated** (`G9` / `G8` / `G12`): "can I add one?" is the first question an
    integrator asks, and the answer is a split, not a policy of "no".
    * **CLOSED** - edited by the framework, at the decision site 2.11 names: `DrawKind` (two values), `PassStage`,
      `Topology`, `ShadingMode`, the pixel-format table, `DiagnosticCategory`. A closed set is *why the model is small*
      and why its mapping fits in one place; adding a member is an ordinary batch (2.11's propagation rule, plus an
      ABI bump when a value crossing the seam changes), not a refactor.
    * **OPEN** - what a host extends without the framework changing: a pass is a declaration (`PassDesc`, whose target,
      inputs, program, viewport, state and hook are all data), a program is supplied (`PassDesc::program` - one field
      whose reading the pass' kind decides), a material selects or overlays `MaterialParameters` (`Material` / `MaterialInstance` held through `MaterialBinding`), a node type subclasses `Node` / `Group` /
      `StateNode`, a backend implements `RenderBackend`.
    * **NOT EXTENSIBLE, only configurable** - what the DEVICE answers and a host reads: `Capabilities`, `Limits`, the two
      report values. A host branches on these; it does not add to them.
    Why: every peer states this split and makes it part of its answer (WebGPU's closed `GPUPrimitiveTopology` beside an
    open pipeline descriptor; Filament's five shading models beside material data compiled offline). Here it was only
    inferable from four enum @notes, and 2.11's criterion read as a ban on ever adding a member. Boundary: closed is a
    decision about the MODEL, not about a backend, and the mapping lives where it is WRITTEN - vk maps `Topology` in one
    switch (`StateMapping.hpp`; no `default`, so a new value is a compiler warning), `PassStage`'s order is a constexpr
    switch beside the enum, `ShadingMode`'s program choice is `PassChain`'s - while `DrawKind` has none (name comparisons),
    which is why its row is a grep rather than "the compiler will tell you". A closed member's propagation is
    2.11's grep. An extension point that would need a new member of a closed set *and* a change
    to `FrameDescription`'s shape is a refactor and goes through an ADR (2.11's criterion).
2.18 **A public header is named after what a host writes** (`G12` / `G4`): the file takes the name of the value a host
    constructs or subclasses, not of the value the engine derives from it, and it holds one concept - unless its parts
    are only meaningful together, in which case its name says the cluster (`RenderState` is the state-resolution
    vocabulary, `FrameReport` is the frame's numbers, `FrameDescription` is the frame's value).
    Why: the 101 headers ARE the SDK's map, and the map is read by a host looking for a type (`G4`). A header named after
    the engine's half of a concept makes the reader learn which half the file is about: the host-written `ImageInput` used
    to live in a header named after the resolved `ImageSource` (`BC-44` moved it).
    Boundary: no umbrella header and no reorganisation of existing headers - moving 101 files is churn (`G8`), and the
    reader-facing index is `docs/guides/graphics.md` §5.1's translation table.
2.19 **A module's own test is INSIDE the module and holds no second definition of it** (`G1` / `G10` / `G12`): the
    module's sources compile once into an OBJECT SET; the shared library is the image its clients link, and the module's
    test links the object set instead. Why: the suite drives the private half (the frame pump, the publication store,
    the scene rows, the draw-list table), so it must call those definitions - but a binary that both loads the library
    and compiles the module's translation units holds two definitions of every private class, an out-of-line ODR
    violation that AddressSanitizer reports before the first case runs (measured 2026-11-27: `odr-violation ...
    typeinfo name for vn::graphics::detail::SnapshotSource`, one copy in `bin/test_graphics`, one in `libvnGraphics`).
    Boundary: the EXPORT TABLE does not change - the private half is still exported by nothing and declared in no
    installed header (`check_export_annotations.py`'s law), because the test's view of it is a BUILD fact, not an API.
    `cmake/VineLibraryHelper.cmake`'s `OBJECT_TARGET` owns the rule; a test that wants the private half names
    `vnGraphicsObjects` (a build-tree target, never installed, never `vn::`), never a file list, and the helper stops the
    configure if a setting on the shipping image is missing from the compiling one
    ([ADR-2026-11-27](../decisions/ADR-2026-11-27-a-module-test-links-the-modules-objects.md)).
    The module's export definition (`VN_GRAPHICS_LIB`) is PUBLIC on the object set, because its only consumer is
    another image of the module rather than an SDK consumer: a PRIVATE definition left the test's own translation
    units reading the API as `dllimport` while its definitions sat in the same link - 2063 LNK4217/LNK4286 warnings
    on Windows (measured 2026-12-21).

2.20 **A derived value names its input's IDENTITY, never a stand-in** (`G1` / `G10`): a cache, a baked table or a
    mirror may answer a later question from an older answer only while it can name the thing that answer was computed
    from. Five spellings cover the module, and a new table chooses one of them:
    - **a source-revision value**: the key is the source's own `revision()`, measured inside the same lock that builds
      the value (the rule behind `Geometry::description`, `Material::description` / `MaterialInstance::description` and `ShaderProgram::description`,
      one home in `detail::DescriptionCache`);
    - **a content-side table**: identity PLUS the clock the content moved on - the baked rows record their root's
      `NodeId` and compare its `contentEpoch`, because two trees built by one builder reach the same epoch (review 22
      `Z30`) - and a table whose input is a LIST ends when the list changes, because a freed member's address can be
      handed to the next one (the light set, census 2026-11-28 `Z32`);
    - **a key across the thread seam**: `(ContentId, revision)` (`ContentRef`) - a handle's generation makes a recycled
      address a different key (`../decisions/ADR-2026-11-11-content-identity-is-a-handle.md`);
    - **a backend table**: a content row is keyed by the value's OWN identity (`ContentRef` - the same `(id, revision)`
      shape the thread seam spells), and only an upload - whose value names none - keeps `(address, revision)`; the row
      NAMES the value through a `wptr` that keeps nothing alive, so a value nobody holds can be seen to have ended, and
      the entry ends at the frame end whose walk asks the weak handle and is answered nothing
      (`../decisions/ADR-2026-12-10-a-key-is-the-identity-the-value-carries.md`,
      `../decisions/ADR-2026-12-10-liveness-is-a-lease-the-value-states.md`, review 21 `Z25`);
    - **a row across frames**: the row's REGISTRATION TICKET (`detail::PassCost::ticket`,
      `PassTable::Entry::ticket`) - a whole-session plan removes a row before the replacement node is
      allocated, so the allocator often hands the removed node's block to its successor, and a join on the pass
      node's address reports the removed pass' cost for one that has never run (measured 2026-11-28: 2251 us
      inherited; the frame table's `record_micros` is the one cold path that reads such a join).
    Why: a counter or an address owned by the input's tree collides across inputs, and an address is recycled by the
    next object of the same size; both failures are silent - the picture is wrong and every counter reports health.
    Boundary: a per-instance number may be compared inside its own object (a `MaterialInstance`'s composite revision);
    what no table may do is compare one as if it named a value. The census that derived the four shapes from every table
    in the module is `../research/graphics-2026-11-28-derived-state-census.md` §3; the witnesses are
    `SceneTest.AReplacedRootIsNeverServedFromThePreviousTablesEpoch`,
    `SceneTest.AReplacedLightListDoesNotReuseTheOldAnswer` and the `VkResidencyTest` pair named in review 21 §2.3.

2.21 **A chain's declaration is one row table with one commit** (`G1` / `G3` / `G6` / `G10`): every pass a `PassChain`
    states is ONE row - its declaration (`PassDesc`), the role it is asked for by, and its overlay half (the content
    object, the per-frame worker, the layout) when it has one - and `apply()` projects that table into the single plan
    the engine takes.
    Why: the declarations, the roles and the overlays were three vectors keyed by the same thing and maintained by six
    verbs, so nothing kept them equal. A role could name two passes (`passByRole(role)` answered the first while `update()`
    ran both), `overlayPass(role)` was a verbatim alias of `passByRole(role)`, and the plan was copied into `apply()` and
    stored back for nothing (`PassRegistry::applyPlan` takes it by value). One table makes "a role names one pass" TRUE
    where it used to be a doc sentence - a second declaration under an existing role is refused and reported - and it
    is why the plan the caller stated and the table the engine holds cannot drift: the rows ARE the declaration.
    Boundary: a REGISTRATION is a declaration; `apply()` is the chain's only commit, and `addOverlay` follows the same
    rule (it applied on the spot only to hand back a node, which also meant an overlay could not read a name a later
    pass publishes). One commit is not a cost per edit: `apply()` is the plan diff the engine already computes, and a
    surface resize lays every overlay out in ONE apply instead of one per overlay. Every shape edit - `apply` / `restate` /
    `restyle` / `rebindContent` / `resize` - goes through the one private-level `commit()`: replacement names are checked
    against this chain's rows first (`NotStated`), then the engine lease (`Refused` / `EngineGone`), then the plan applies
    and only a taken shape writes the rows; `resize()` checks the engine lease before invoking host layout callbacks (they
    mutate host state and cannot be rolled back) and converts the commit answer back to `PlanResult`. A refused surface
    change therefore states NOTHING: the rows keep the rectangles the engine holds, instead of a layout a later, unrelated
    `apply()` would publish (`G4`).
    The rows belong to the scope the chain was built in (its own scope by default; a view rebuild passes the view), and
    a view that replaces its adopted chain with one of ANOTHER scope takes its own scope's rows back first - one view
    never keeps two chains' passes in the frame - while a chain of the same scope replaces them in its own commit.
    A duplicated row in one restatement states the LAST row to both the plan and the table, and a refused commit is
    reported once by the engine's own route (the chain carries the problems; it does not report them a second time).
    The role-keyed switch is
    `setPassEnabled(role, on)` - named for what it does, because the background (also a leaf pass, also switched at
    runtime) goes through the same verb; a STRUCTURAL pass is chosen by the recipe's request value and never switched
    (`G1` / `G10`; ADR-2026-12-02's rejected option E is about that case, not about this one).

2.22 **A declaration states one fact as one VALUE, and the value says which form is live** (`G1` / `G4` / `G12`):
    every "what / where / how much" a `PassDesc` carries is one member whose own `Kind` (or the absence of the value)
    says which spelling applies, so neither a writer nor a reader needs a precedence rule.
    Why: the shape this replaces stated one fact in two or three parallel fields that could disagree - `writes` /
    `writes_image` / `writes_shape` for a target, `output_name` / `output_target` / `output` for a publication, and
    six loose fields (`clear_enabled` / `clear_color` / `clear_extra_colors` / `clear_depth` / `color_ops` /
    `depth_op`) for the attachment state - each with a documented "which of these wins". The first two became `Target`
    and `Output` in the B14 batch (`../memory/graphics.md`, and `graphics-frame-pipeline.md` 9.1); the attachment state
    became `AttachmentPolicy` in the batch that also gave the resolved value its own header. The test is mechanical:
    **can a value hold two answers to the same question?** If
    yes, the pair belongs inside one value with a `Kind`, and the invalid combination stops being a runtime finding
    (`PlanProblemCode::InvalidTarget` still exists for `Target`, which keeps its `isValid()` because its fields are
    public data; `InvalidOutput` is DELETED because `Output::Kind` cannot express the pair it reported).
    Boundary: this is about the DECLARATION's own facts, not about grouping them. `PassDesc` stays one flat value - a
    GROUPING of unrelated members into nested blocks (`state`/`content`/`wiring` as three sub-structs) would make a
    host read three levels to say one pass (`G8`), and the five members that earned a type (`Target`, `Output`,
    `ImageInput`, `AttachmentPolicy`, `PassRenderState`) each answer a question a backend or the compile ASKS. A field
    that is only ever read beside its neighbour stays a field.
    The attachment half, stated because its two spellings are the subtle ones: `PassDesc::attachments` is
    `std::optional<AttachmentPolicy>`, `AttachmentPolicy` IS the type `PassDraw` carries (so the declaration is not
    translated into a frame value), and its three named policies are the dimensions a host can want alone -
    `depthOnly()` (keep the picture, own the depth), `colorOnly(color)` (clear the colour, keep the depth),
    `drawOver()` (clear nothing - the same announcement as stating no policy). "States nothing" is the ABSENCE of the
    value and means "the kind's policy" (a Scene pass clears both to the module's grey, a full-screen pass clears
    neither); "states clear-nothing" is `drawOver()`. `AttachmentPolicy::statesAnything()` is what tells the two apart
    where a backend needs one answer, and `AttachmentPolicy::defaultClearColor()` is the module's one spelling of the
    #333333 grey.
    The state half, for the same reason: `PassDesc::state` is one `PassRenderState` - the very type `PassDraw` carries -
    and it replaced four loose members (`depth_policy` plus the polygon-mode, point-size and line-width overrides) that
    `RenderPass::stateOverrides()` rebuilt into that value on every description. The items are read TOGETHER by one
    function (`resolveRenderState`), so they are one value; the narrow accessors (`depthPolicy()`,
    `polygonModeOverride()`, `pointSizeOverride()`, `lineWidthOverride()`) read that one member, which is what makes
    them views of a home rather than copies of it - and `RenderPass::state()` returns the member itself, so a backend
    folds what the host wrote. `cullMode` is the same kind of override added in the same value (`graphics-scene.md` §2.13,
    ADR-2026-12-21): unset = the content's authored cull mode, set = every command the pass draws.
    The program half, for the same reason: `PassDesc::program` is ONE field with TWO readings by kind - a Scene
    pass's program OVERRIDES every command's own program (null leaves each geometry's program), while a Fullscreen
    pass draws its one triangle through it (null draws nothing). The previous pair (`program` for Fullscreen,
    `program_override` for Scene) was two fields for one question and needed a `FieldUnusedByKind` refusal that
    said which kind may name which; with one field the reading is the kind's, as it already is for `content`
    (a Scene pass draws it, a Fullscreen pass takes its light set). The frame-side split stays, and both halves carry the
    program's VALUE, never a live `ShaderProgram`: a Scene pass carries `PassDraw::program_override_description`
    (per command), a Fullscreen pass carries `DrawPacket::program_description`, and `RenderPass::program()` reads
    the declaration's own member.

2.23 **A capability the contract documents must be STATABLE, or the contract is wrong** (`G4` / `G8` / `G1`): an item
    a value carries, a function folds and a note promises has to be reachable from the door a host writes through; an
    item with no door is a promise the code refuses.
    Why: `PassRenderState::topology` was documented at three places as the pass' "show me this scene as points" switch
    (`Topology.hpp`'s note, `StateResolution.hpp`'s contract and the fold inside `resolveRenderState`), and the only
    door a host has - a `PassDesc` - could not state it, because `RenderPass::stateOverrides()` copied four of the five
    items and left the fifth unset forever. Nothing failed, because every case that exercised the switch built the
    value by hand. Two answers were possible: delete the free-floating item, or let the declaration hand over the value
    it already is (2.22). The second was taken, and the price is stated - a FULLSCREEN pass must not state it
    (`PlanProblemCode::FieldUnusedByKind`), because it draws one triangle, so the override would select nothing while
    the effective assembly still enters the pipeline key and the full-screen pipeline would be compiled for a topology
    its three vertices never form.
    Boundary: this is not "every field of every value is a declaration field". A RESOLVED value (the compile's slots,
    a backend's plan) carries what no host writes, and a declaration states what a host decides. The test is the one
    this finding turned on: **can the thing the note promises be written down?** If not, either the note drops the
    promise or the declaration gains the value, and `G8` decides which by asking whether a host has a use for it
    today. Here the item already existed in the shipped value and was already folded, so making it reachable added no
    mechanism - what it added is the refusal that keeps the one kind which cannot use it from compiling for it.

2.24 **`vn::Object` is the metatype base, so only a type whose runtime type is queried (or that travels as `Object*`) derives it**
    (`G1` / `G8` / `G12`): the type-descriptor chain (`getType()` / `desc()` / `isKindOf()` / `obj_cast<T>`) and the generic
    `Object*` channels (`PassChain::addOverlay`, `DocumentManager::open`, `EventBus`) are the whole service `Object` adds;
    ownership is the `sptr` control block's and needs no base (`base-shared-ownership.md`). `RenderDevice::releaseContent`
    is no longer an `Object*` channel: it takes typed `Geometry` / `ShaderProgram` / `Texture` references.
    In the graphics SDK the `Object` family is therefore exactly the types whose runtime type is queried - the `Node`
    family (`Group`, `StateNode`, `Geometry`, `AutoTransform`), `Texture`, `ShaderProgram`, the overlays
    `AxisGizmo` / `FpsOverlay`, and `Scene` (subclassed by `detail::Backdrop` and reached by `dynamic_cast`) - while the
    closed concrete types with neither a dispatch site nor an `Object*` channel - `Camera`, `Light`, `RenderPass`,
    `RenderTarget`, `RenderEngine`, `PassChain`, `ImageRef`, `RenderBackend` - derive nothing.
    Why: `Object` was inherited by every content type by convention, so a reader assumed a `Camera` could be `obj_cast`'d
    or subclassed and each closed type paid a vtable and a `VN_OBJECT_META_DECL`/`IMPL` pair for a question nobody asks.
    The base is a contract, not a badge (`G12`); a class that becomes dispatchable or crosses an `Object*` channel adds it
    back in the batch that adds the consumer (`../decisions/ADR-2026-12-19-what-derives-object.md`).
    Boundary: virtual dispatch alone does not call for `Object` - `CameraManipulator`, `PresentTarget`,
    `RenderFrameExecutor` and `RenderBackendFactory` stay plain polymorphic classes.

## 3. Features

### 3.1 Device, window, area, view, engine

| # | Feature | Notes |
|---|---|---|
| F1 | Device | `RenderDevice` (`RenderBackend`): device + queues; owns no window. |
| F2 | Window target | `WindowPresentTarget`: window handle + swapchain; one target per window. |
| F3 | Area | `RenderArea`: size + present table + content-side target binding token; created by `RenderEngine::createArea()`; one area, one picture; the frame captures its size/binding at the head. |
| F4 | View | `SceneView`: camera + scene + manipulator + input + the adopted `PassChain`; answers "which pass draws me" (input ownership is in `appfw-render-view.md` §2.1 / §2.4). |
| F5 | Engine | `RenderEngine`: `initialize` / `shutdown` / `frame() → FrameCallOutcome`, device borrowing, size, capabilities, reports. |
| F21 | Backend module handshake | `BackendAbi.hpp`: a module states `VN_RENDER_BACKEND_ABI_VERSION` through `vineRenderBackendAbi()`, and `registerFactory` refuses another revision with `engine.backend.abi_mismatch` / `engine.backend.abi_missing` on the registry's `diagnostics()` route. |

### 3.2 The engine's three facades

| # | Feature | Notes |
|---|---|---|
| F6 | `PassRegistry` | The only pass registration table; `add` / `remove` / `count` / `orderOf` / `contentOf` / `bindContent(...) → ContentBindOutcome` (bound / not registered / refused while a frame records). |
| F7 | `OutputRegistry` | Named outputs and transients: `publish` / `resolve` / `unpublish` / `transientTarget` - usable from any thread, including during a frame (the table is locked; a swap lands on the next frame). |
| F8 | `DiagnosticsHandle` | Diagnostics: `setSink` / counts / `isClean`; the engine dies first ⇒ `isValid()` false. |

### 3.3 Chain (recipe + registration home)

| # | Feature | Notes |
|---|---|---|
| F9 | Building a chain | `BuiltinPipeline::build(engine, BuiltinPipelineDesc[, PassScope])`: the built-in recipe - it states its passes on a `PassChain` and returns the handle. The request carries the structural choice (`path`), the background, `shadows` (does this picture show them) and `samples` (forward only; see `graphics-rendering.md` 2.7 / 2.17). A shading mode is a STYLE, never a request field: what the built picture can express is asked of the description (`BuiltinPipeline::canExpress`) or of the chain (`PassChain::canExpress`) - one rule, two doors. `PassChain` itself is composed by the host. |
| F10 | Unregistration | Chain destruction hands the registered passes back to the engine; the engine dies first ⇒ the handle is invalid and the chain idles. |
| F11 | Picture facts | `draws(scene)` / `presentingPass()` / `picturePass()` / `target(name)` (a recipe's names are its public constants: `BuiltinPipeline::kGBufferTarget` / `kCompositeTarget`). |
| F12 | Runtime switches | `setShadingMode` / `restyle(style, rows)` (a whole style: the picture's `PictureStyle` - mode + backface-culling switch + background colour - and the rows stated beside it, ONE plan) / `setPassEnabled(role, on)` (a LEAF pass: an overlay, a background) / `resize`. A structural pass is chosen by the recipe's request value, never switched (`G1` / `G10`). |
| F13 | overlay | role + content object + pass, one row; `passByRole(role)` / `overlayContent(role)`; a third overlay changes no class. |
| F22 | Composition | `addPass` / `addOverlay` / `apply` / `setWindowPass` / `setPicturePass` / `addTarget` / `addOwnedScene` / `rebindContent`: a host builds and maintains its own chain without the recipe. Every registration is a DECLARATION and `apply()` is the chain's only commit. |

### 3.4 One frame

| # | Step | Notes |
|---|---|---|
| F14 | Compilation | `compileFrame()`: resolve inputs → build edges → stable topological sort → allocate transients → `FrameDescription`. |
| F15 | Recording | `beginFrame` → per pass (`beginPass` / `setPassOrder` / `setPassInputs` / `execute` / `endPass`) → `endFrame`. |
| F16 | Materialisation | The backend builds targets/subpass/barrier/clear from `FrameDescription.passes`, records commands, reports what it cannot serve. |
| F17 | Presentation | `RenderArea`'s present table resolves to a concrete pass; two layers, `PresentTarget` / `WindowPresentTarget`. |

### 3.5 Presentation and multiple windows

| # | Feature | Notes |
|---|---|---|
| F18 | Declarative presentation | `RenderArea::present(view)` / `present(pass)` answer `PresentationOutcome` (`Declared` / `AlreadyPresented` / `Refused` + `Refusal`); who draws this surface is answered once by the view/surface, and a chain with no presenting pass is refused (`NoPresentingPass`). |
| F19 | Multiple windows | **One device can serve several engines** (one engine / one area / one `Viewer` per window); destroying a window does not take the other windows with it. One engine driving several windows is rejected (one frame one surface, see §7 D2 and ADR-2026-11-13). |
| F20 | Size | The single owner of the surface size is `RenderArea`; views follow through `resize` / `addSurfaceResizeHandler`. |

## 4. Public Interface

### 4.1 `RenderEngine`

| Interface | Purpose |
|---|---|
| `initialize()` / `shutdown()` | Lifetime; both return `EngineLifecycleOutcome` (Applied / Refused + reason) |
| `frame()` | Compile and execute one frame; returns `FrameCallOutcome` (Ran / Submitted; `NotReady` + `EngineNotReadyReason`) |
| `passes()` / `outputs()` / `diagnostics()` | The three facades |
| `device()` / `setDevice()` | Borrow/install a device; `setDevice` returns `EngineLifecycleOutcome` (a frame-thread call refuses as `Reentrant`) |
| `createArea()` | Create the one area |
| `applyPlan()` / `applyPlan(plan, scope, mode)` / `plan()` / `planFor(scope)` | The host's whole-session plan and a contributor's `PassScope`-scoped plan (`PlanResult` three states; the `addPass` family is deleted) |
| `publish()` / `resolve()` / `unpublish()` | Named outputs (equivalent to `outputs()`, same verb vocabulary) |
| `transientTarget()` | Transient target |
| `releaseContent(const Geometry& / ShaderProgram& / Texture& / Buffer<...>&)` | Release content's GPU residency (typed, `void`) |
| `frameTable()` / `frameDescription()` | This frame's compiled products |
| `areaWidth()` / `areaHeight()` / `capabilities()` / `frameReport()` | Queries |

### 4.2 Registries and diagnostics

| Interface | Purpose |
|---|---|
| `PassRegistry::applyPlan(plan, scope, mode)` / `pass()` / `passFor()` / `passCount()` | The narrow pass-table handle; verb names and outcomes match the engine facade |
| `PassRegistry::passOrder()` / `contentOf()` / `bindPassContent()` / `clearOwnedBy(scope)` | A pass's order / content; `bindPassContent` answers `ContentBindOutcome` (the declaration changed / no such pass / a frame refused it) |
| `OutputRegistry::publish()` / `resolve()` / `unpublish()` | Named outputs |
| `OutputRegistry::transientTarget()` / `transientTargetCount()` | Transients |
| `DiagnosticsHandle::setDiagnosticSink()` / `diagnosticCount()` / `diagnosticsClean()` / `reportEngineProblem()` | Diagnostics; `RenderEngine::reportHostProblem` marks Host, `RenderEngine::reportDiagnostic` preserves the diagnostic's origin, and the handle's report marks Engine |
| `RenderBackendRegistry::registerFactory(factory, abi)` / `(factory)` | The gate: accepts only this module's SDK revision; the one-argument overload refuses when the module states nothing |
| `RenderBackendRegistry::diagnostics()` | The registry's own route: where a refused registration is reported (a load-time event has no engine) |
| `isRenderBackendAbiCompatible(abi)` / `vineRenderBackendAbi()` | The rule and the handshake a loader asks before it trusts a module (2.16) |

### 4.3 `PassChain` and `BuiltinPipeline`

`PassChain` is the chain a host composes; `BuiltinPipeline` is the two built-in recipes over it and keeps no runtime
state of its own. `addPass` / `addOverlay` answer whether the declaration was taken; the commit verbs (`apply` /
`restate` / `rebindContent` / `restyle` / `setShadingMode` / `setPassEnabled`) answer `ChainOutcome` (see 2.7), so a
refusal's reason is part of the call's answer, not only its diagnostic.

| Interface | Purpose |
|---|---|
| `PassChain(registry, diagnostics[, scope])` | The chain's registration scope (invalid scope = a token the chain mints and owns; `passScope()` reads it back) |
| `addPass(desc[, role])` / `addOverlay(role, content, desc, layout)` / `apply()` | Declare the rows (each answers whether it was taken), then commit them as one plan through the one `commit()` path every live edit and `resize()` share |
| `setWindowPass(name)` / `presentingPass()` | What presents the picture to the window (resolved from the name on every read) |
| `setPicturePass(name)` / `picturePass()` | What turns geometry into the picture - the pass a mode overrides and the pass whose attachment-0 clear is the picture's background (the deferred composite names its lighting pass, not its present copy) |
| `addTarget(name, target)` / `target(name)` | Named targets, sized by `resize()` |
| `addOwnedScene(scene)` / `publishContent()` | The scenes the chain owns (a background, a transparent layer) |
| `rebindContent(previous, replacement)` | Restates every pass that draws that content |
| `isValid()` / `draws(scene)` | Whether the engine is alive / whether this chain draws that scene |
| `resize(w, h, ratio)` | Every named target, then the overlays' layout - one commit; returns `PlanResult` (a refused layout leaves targets and rows unchanged) |
| `setShadingMode()` / `restyle(style, rows)` / `canExpress(mode)` / `shadingMode()` / `style()` | What the picture means (`PictureStyle`: mode + backface-culling switch + background colour), how the style and the rows beside it are stated as ONE plan, and the ASK that says whether this chain can say it (a per-geometry mode needs a `DrawKind::Scene` picture pass) |
| `restate(desc)` / `restate(descs)` | State one or several of this chain's rows as one plan: all or nothing, and the table follows only a plan the engine took |
| `passByRole(role)` / `overlayContent(role)` / `setPassEnabled(role, on)` / `isPassEnabled(role)` | The role-keyed lookup (distinct from the plan-name lookup `RenderEngine::pass(name)`) and the switch over a leaf pass |
| `BuiltinPipeline::build(engine, desc[, scope])` | Build one of the two built-in pictures; passing `view->passScope()` is the rebuild form |
| `BuiltinPipeline::canExpress(path, mode)` | The description-side ask: whether a picture built on `path` can express `mode` (the same rule `PassChain::canExpress` reads off the built picture pass) |
| `BuiltinPipeline::canSample(path, samples)` | The same kind of ask for the sample count: the deferred path refuses multisampling, and this is that rule without a build |
| `BuiltinPipeline::kMainRole` / `kShadowRole` / `kTransparentRole` / `kBackgroundRole` / `kGizmoRole` / `kStatsRole`, `kGBufferTarget` / `kCompositeTarget` / `kPictureTarget` | The recipe's public vocabulary |
| `BuiltinPipeline::setBackgroundMap(chain, map)` | The one background switch (the map and the pass' visibility together); returns `ChainOutcome` (`NotStated` without a recipe background, `Invalid` / `Refused` from the commit) |
| `addOffscreenToScreen(chain, camera, content, output_name, ...)` | The off-screen + PiP preset: declares its pair on `chain` (the PiP row under role `output_name`), so both rows commit and leave with the chain |

### 4.4 `SceneView` / `RenderArea`

| Interface | Purpose |
|---|---|
| `SceneView::setEngine()` / `setScene()` / `camera()` | Binding and the view's own camera handle; `setScene()` answers `SceneBindOutcome` and commits only after its chain re-binds (2.7); a null scene is a fresh empty scene, so the view's scene is never null and a later setScene re-binds cleanly |
| `SceneView::resize()` | Returns the layout `PlanResult` (a presenting view forwards `RenderArea::resize`'s answer) |
| `SceneView::setChain()` / `chain()` / `passScope()` | Adopt the recipe (returns the layout `PlanResult`); `passScope()` is the view-owned scope a rebuilt chain restates |
| `SceneView::presentingPass()` | Forward the surface's question |
| `SceneView::resize()` / `addSurfaceResizeHandler()` | Follow the size |
| `RenderArea::present(view)` / `present(pass)` | Declare presentation; returns `PresentationOutcome` (`Declared` / `AlreadyPresented` / `Refused` + `Refusal`), `AlreadyPresented` for the same picture, and reports foreign view/area, missing chain/window pass, unregistered pass and second presentation once |
| `RenderArea::resize(w, h, ratio)` | The single definition of the surface size |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
|---|---|
| C1 | A device is not a window: `RenderDevice` owns the device/queues, window targets are issued by the device. |
| C2 | Pass registration, named outputs, diagnostics and presentation each have one owner, no second list. |
| C3 | Scheduling is in the engine only; the backend only materialises `FrameDescription.passes`. |
| C4 | A public SDK header states the CONTRACT, not the survey: it names no concrete backend (`check_vk_exposure.py` V5) and no unit a plugin keeps in its own `internal/` (V6) - the id's meaning is the contract, the table that answers it is that plugin's. The one exception is a diagnostic code, whose prefix is an identity a host matches. |
| C5 | A backend module states its SDK ABI revision once (`VN_DECLARE_RENDER_BACKEND_ABI()`), and the registry refuses another revision before it calls into the module. A virtual set or a value type that crosses the boundary changes ⇒ `VN_RENDER_BACKEND_ABI_VERSION` is bumped in the same change, and a new virtual ships a default implementation. The surface is frozen in `scripts/backend_abi_baseline.txt`: `scripts/check_backend_abi.py` (ctest `backend_abi`) hashes the contract headers' declarations and refuses a changed surface at an unchanged revision, because the load-time check cannot see a host that forgot to move the number. |
| C6 | A module's test links the module's OBJECT SET (`<owner><ShortName>Objects` - `vnGraphicsObjects` - a build-tree target), never its shared library plus copies of its sources: one definition per process, on every platform (`cmake/VineLibraryHelper.cmake`'s `OBJECT_TARGET`, 2.19). |

### 5.2 Requirements (R#)

| # | Requirement |
|---|---|
| R1 | A backend must not reorder passes, build its own dependency graph or report cycles. |
| R2 | `PassChain` only borrows the engine and does not extend its lifetime; the engine dies first ⇒ `isValid()` false. |
| R3 | One area, one picture; multi-cell layout belongs to the application layer, no second area in the engine. |
| R4 | A loader (the registry, or a host's own) verifies `isRenderBackendAbiCompatible` before calling any virtual of a backend module; a refusal is reported, never thrown or asserted during startup. |

### 5.3 Invariants (N#)

| # | Invariant |
|---|---|
| N1 | `PassChain` only borrows the engine (`PassRegistry` / `DiagnosticsHandle` hold `wptr<RenderEngine>`) and does not own it; the engine dies first ⇒ `isValid()` false. |
| N2 | The chain's passes are registered with the engine; the chain keeps no second pass list. |
| N3 | `PassDesc::camera` is an owning `sptr<Camera>`; do not pass the address of a stack camera. |
| N4 | One area, one picture; multi-cell layout belongs to the application layer, do not add a second area to the engine. |
| N5 | `Camera` answers the shape of the picture its live projection produces (`pictureAspect()`: the aspect for a perspective camera, the orthographic window's extent ratio for an orthographic one - a mirrored window by the magnitudes of its extents); a pass rectangle inconsistent with that shape is reported at compile time. |
| N6 | The backend materialises `FrameDescription.passes` only; do not reorder or build a dependency graph on the recording path. |
| N7 | `frame()`'s `FrameCallOutcome` only says whether it ran (Ran / Submitted) or the engine was not up (NotReady + reason); if it ran but drew nothing, read `frameReport()`, do not infer the drawing result from the return value. |
| N8 | `RenderBackendAbi::abi_version` stays the first member and the struct stays standard layout: a reader reads no other member until the revision matches. |

## 6. Caveats and Traps

### 6.1 One fact, one home

- How it fails: the same state is kept in two places, change one and the other goes stale.
- How to detect it: two writable values / two writable registries appear.
- How to prevent it: go back to §5's N#; keep one owner, everything else read-only.

### 6.2 Backend/platform boundary

- How it fails: platform differences are written into the engine/application layer, and every platform change forks everywhere.
- How to detect it: an "if Windows/X11 then …" branch appears.
- How to prevent it: platform facts stay in the backend, the engine consumes only compiled frame values.
### 6.3 A stale backend module

- How it fails: a module built against another SDK revision registers, and the first virtual call lands in the wrong vtable
  slot - a segfault or nonsense, with nothing naming the module (measured 2026-11-23).
- How to detect it: `engine.backend.abi_mismatch` / `engine.backend.abi_missing` on `RenderBackendRegistry::diagnostics()`, or
  a backend that is absent from `entries()` although its plugin reports a successful load.
- How to prevent it: rebuild the module against this SDK. Do NOT "fix" it by reading `RenderBackendInfo` first - that read is
  the crash the refusal exists to avoid, and it is why the refusal carries no backend name.

### 6.4 A test that compiles a module it also links

- How it fails: the binary holds a second definition of every class it compiles in, beside the library's. Nothing warns
  at build time; under AddressSanitizer the process aborts at LOAD (`odr-violation` on a `typeinfo name`), and without a
  sanitizer the suite silently drives the copies the library's own objects never see - a `static` or a `thread_local`
  in the test's copy is not the library's.
- How to detect it: `ldd bin/<test>` names the module although the target also lists its sources; ASan's report names
  the same file once per image.
- How to prevent it: link the module's object set (C6, 2.19) and write no source list in `tests/`; a module whose
  private half a test needs is the module's own to hand out, never the test's to recompile.
## 7. Rejected Options

| # | Rejected | Reason |
|---|---|---|
| D1 | Built-in multi-cell split-screen layout in the engine | Composition belongs to the application layer; the SDK guarantees only the three mechanisms of rectangle, input and size fan-out. |
| D2 | One frame across several windows / one engine driving several areas | Only "one picture across two screens" would need it; today one window, one picture. Multiple windows = one device serving several engines (see [ADR-2026-11-13](ADR-2026-11-13-one-engine-one-surface.md), which also rejects graphics-next's F8). |
| D3 | `PassPipeline` / `ScenePicture` naming | Reopens K1's PSO ambiguity / reads as "scene picture"; the current name is `PassChain`. |
| D4 | One engine doing the pass table, the output table, diagnostics and the UI facade | One type, several jobs; split into three narrow facades. |
| D5 | The backend sorting the passes again | Two sortings, two frame vocabularies; scheduling moved up into the engine. See [ADR](../decisions/ADR-2026-10-22-engine-schedules-passes.md). |
| D6 | A `FrameBorrowed<T>` marker type on `FrameDescription` | The answer to borrowing is already "copy the immutable value if you keep it"; a borrowed window is only one `executeFrame` call wide, and a marker type would pierce `FrameDescription` / `PassDraw` / `ImageSource` and could be bypassed by `auto` (`G8` / `G10`). |
| D7 | A public GPU resource type, or a polymorphic resource table | A host never names a GPU object, so the type would have no consumer at any backend count; a base class would be a forwarding layer over whichever library creates the object (`G7`), and it would need a device reference on the resource (`G2`). See 2.15 and [ADR-2026-11-10](../decisions/ADR-2026-11-10-gpu-residency-pinned-by-content.md) option D. |
| D8 | Reporting the ABI through a virtual (`RenderBackendFactory::abi()`) or a field of `RenderBackendInfo` | Both are reads through the object the check has not vouched for yet: a stale module's vtable or layout makes the report itself the crash. The handshake is a C entry point returning a standard-layout value (`BackendAbi.hpp`, 2.16). |
| D9 | Guard the test's private `target_sources` with `if(WIN32)`, or export the private half with a second export macro | The guard leaves the SAME duplicate definition on Windows - the platform it was written for - so it hides the cause instead of removing it; an export macro puts `src/` types on the export table, contradicting "`sdk/` is everything exported" and the gate rule that a declaration crossing the DLL boundary lives in the installed API root. See [`ADR-2026-11-27`](../decisions/ADR-2026-11-27-a-module-test-links-the-modules-objects.md). |

## 8. Tests and Acceptance

| # | Criterion |
|---|---|
| T1 | `test_graphics` / `test_gui` / `test_core` all green. |
| T2 | `check_ai_docs.py --strict` / `check_doc_symbols.py` / `check_public_docs.py` / `check_header_symbols.py` / `check_comment_blocks.py` 0 findings. |
| T3 | `test_vk` on the lavapipe + validation device: 0 VUID, no skipped device case, and the window pixels asserted through `TestHostWindow.hpp`. |
| T4 | The ABI gate: `test_graphics`'s `RenderBackendRegistryTest` covers equality, both refusals and the report on the route; `test_vk` passes with the plugin's own `vineRenderBackendAbi()` (a module that states nothing cannot register); ctest `backend_abi` reports 0 findings against the frozen surface, and a probe that adds a field to `Capabilities::Limits` at that revision reports 1. |
| T5 | `test_graphics` runs its whole suite under AddressSanitizer with no ODR report, and its binary references no graphics library | `VN_ASAN_TARGET=test_graphics VN_ASAN_FILTER='*' scripts/asan_check.sh` → `RESULT: PASS`; `ldd bin/test_graphics` names no `libvnGraphics` (C6, 2.19) |

## 9. Status and Evolution

### 9.1 Current status

Current design; the feature points and interfaces are the tables above.

### 9.2 Known gaps / backlog

See `../backlog/graphics.md`; open items stay by trigger condition.

### 9.3 Compatibility / migration

Old names/paths appear only in §7's rejected options or in git history; new code follows §4's interfaces.

2026-11-25: a backend module compiled before `VN_RENDER_BACKEND_ABI_VERSION` existed states no revision and is refused
(`engine.backend.abi_missing`). Every in-tree backend is rebuilt with this batch; an out-of-tree module adds
`VN_DECLARE_RENDER_BACKEND_ABI()` once, next to its registration, and passes `vineRenderBackendAbi()` to `registerFactory`.

## 10. References

`graphics-scene.md` · `graphics-geometry.md` · `graphics-rendering.md` ·
`graphics-content-lifecycle.md` · `vsg-backend.md` (the retired backend's record) · `../backlog/graphics.md` ·
`../decisions/ADR-2026-11-23-retiring-the-reference-backend.md` (the seam's promise rule and the retirement's terms) ·
`../decisions/ADR-2026-11-27-a-module-test-links-the-modules-objects.md` (the test binary as a second image of the module's objects)
