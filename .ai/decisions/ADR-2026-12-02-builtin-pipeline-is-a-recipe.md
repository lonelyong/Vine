# ADR-2026-12-02: a built-in pipeline is a recipe that fills a general chain

- Status: accepted (2026-12-02; revised the same day after review, before implementation - the recipe keeps its runtime state on a content object instead of on the handle, and the defect is stated as it is) and IMPLEMENTED 2026-12-02. Two points changed under the compiler: `addOverlay` keeps BORROWING its content (the intrusive count is a hidden friend of `RefCounted<T>`, so `intrusive_ptr<Object>` cannot be formed), and the background is a `Scene` subclass the chain owns like any scene. See "As built", which also records a second review of the landed handle (one row table, one commit, `setPassEnabled`).
- Date: 2026-12-02
- Related: `../design/graphics-architecture.md` §3.3 / §4.3, `../design/graphics-rendering.md` §2.7, `../design/appfw-render-view.md` §4 / §9.3, and items `S8` / `S9` of `../backlog/graphics.md`

## Background

**Composition already exists; the HANDLE around it does not.** `RenderEngine::applyPlan(Plan)` and `PassDesc` are public, and the engine states it in its own note (`RenderEngine.hpp:208`: "It imposes NO fixed pipeline: nothing renders unless the caller states passes (applyPlan, or a chain)"). So a host can already describe its own passes. What it cannot obtain is the object that owns a plan: `PassChain` is publicly constructible (`PassChain.hpp:311` / `:327`) and then every verb that would fill it is private - `addPass`, `apply`, `setWindowPass`, `passForRole` and the three role constants (`PassChain.hpp:723-795`) - with `detail::ChainBuilder` as `addPass`'s only friend.
A type that advertises "you may make one" and forbids "you may fill one" is not a general type with a missing feature; it is a recipe product wearing a general name (`G1`, `G4`, `G12`).

The same sentence reads backwards at the recipe's entry: `PassChain::build(engine, ChainDesc)` (`PassChain.hpp:348` / `:365`) is the only way to obtain a filled chain, it always assembles one of the two built-in pictures, and `ChainDesc` is declared in the handle's header - so a reader sees "generic description -> generic build" while `ChainBuilder.hpp:25` says the opposite: "recipes, not a public concept".

**The recipe's runtime state already sits on the handle**, which a rename would leave there:

| On `PassChain` today | What it really is |
|---|---|
| `path_` + `shadingPath()` (`:667`) and `setShadingMode`'s refusal (`:691`, "a Deferred picture has no geometry left to shade") | a Forward/Deferred fact |
| `background_material_` + `setBackgroundMap` (`:472`), the material handed in by the builder (`ChainBuilder.cpp:82`) | the recipe's material, kept only so the live map switch can find it |
| `gizmo()` / `gizmoPass()` / `fpsOverlay()` / `fpsOverlayPass()` / `isGizmoVisible()` / `isStatsVisible()` / `backgroundPass()` (`:456`) | the recipe's two overlay roles and one background role as typed methods |
| `offscreenTarget()` / `compositeTarget()` (`:434`) | the recipe's two target names |

It also carries an ownership convention that no signature states: `addOverlay(role, raw_ptr<Object> content, desc, layout)` (`:506`) keeps the content alive by expecting `layout`'s closure to capture it (the header says so in prose only). Two answers for one question are the same defect: the role constants are private while the role-keyed accessors are public (`G4`).

**Why now.** A user-visible shadow switch and an anti-aliased picture are RECIPE choices - one suppresses the lights' shadow requests, the other states the picture's sample count and adds a present copy - and they have no honest home while the recipe is private and its runtime state lives on the handle.

**Naming.** `PassChain` keeps its name. `appfw-render-view.md` §9.3 refused `Pipeline` / `PipelineOptions` for the CHAIN because that spelling reads as a graphics-API pipeline state object; this ADR does not reopen it. `BuiltinPipeline` names the PRODUCT - the thing `ViewerOptions::path` selects and what the Render tab calls "Forward / Deferred pipeline" - it is not the chain, and no PSO is built or named through it. The rejected spelling is `ChainRecipe`: right about the mechanism, wrong about the product's own name, and it would put a second word for one thing into the SDK (`G1`).

## Decision

Two layers, one owner each.

| Concept | Type | Owns |
|---|---|---|
| The chain | `PassChain` | a registration scope, its declared passes and their roles, the window pass, the picture pass, named sized targets, overlays (content borrowed, as before), the scenes it draws, `apply`, `restate`, `resize`, `rebindContent`, `publishContent` |
| The built-in pipeline | `BuiltinPipeline` (static functions + constants), `BuiltinPipelineDesc`, `Backdrop` | the recipe: `build`, `effectivePath`, the recipe's role / target constants, the background switch, and the `Backdrop` scene it installs |

**`PassChain` becomes the full chain handle.** Public: `addPass`, `addOverlay`, `apply`, `setWindowPass`, `setPicturePass` / `picturePass`, `addTarget` / `target`, `addOwnedScene`, `rebindContent`, `setPassEnabled(role, on)` (plus the overlay verbs it already has). It learns no product and no recipe meaning:

- `shadingPath()` and the recipe half of `setShadingMode`'s refusal are deleted. "Can this picture express a per-geometry mode" is answered generically: a mode overrides the PICTURE pass' program with a per-geometry program, so the picture pass must be a `DrawKind::Scene` pass. A Forward picture is one; a Deferred picture is the fullscreen lighting pass and is refused (`ChainBuilder.cpp:585` / `:623` / `:681` are the only `Fullscreen` pictures). One predicate, no path field - and it keeps answering correctly when a picture is baked off-screen (S9), because that picture pass is a scene pass again.
- `setShadingMode` / `shadingMode` stay on the chain: `ShadingMode.hpp` already states that a mode is a property of the chain that owns the picture pass, and the mode's meaning (`program_override` + polygon mode) is a `PassDesc` property, not a recipe one.
- `background_material_` / `setBackgroundMap` move out. The background becomes a `Backdrop` SCENE - the scene the pass draws, holding the material its geometry reads - so the chain owns it the way it owns every scene it draws (see `addOwnedScene`), and the map switch reaches it through the pass (`pass(kBackgroundRole)->content()`). `BuiltinPipeline::setBackgroundMap(chain, map)` is the ONE verb that writes the material and states the pass' visibility together ("the map and the enable are one answer").
- The typed overlay accessors and `backgroundPass()` are deleted in favour of the role constants and ONE lookup: `pass(BuiltinPipeline::kGizmoRole)` / `overlayContent(...)` - the access path the header already documents for a third overlay. One rule for every overlay instead of a method per overlay the recipe ships, and one lookup instead of an `overlayPass` alias of `pass`.
- `offscreenTarget()` / `compositeTarget()` become `target(BuiltinPipeline::kGBufferTarget)` / `target(BuiltinPipeline::kCompositeTarget)`; `resize()` sizes every named target instead of knowing two fields.
- `addOverlay` keeps its BORROWED content (`raw_ptr<Object>`): whoever registers the overlay keeps it alive, as it does for every object a pass draws. The chain owns the scenes it is given (`addOwnedScene`) and the targets it sizes (`addTarget`); it cannot own an arbitrary `Object`, because `intrusive_ptr_add_ref` / `intrusive_ptr_release` are hidden friends of `RefCounted<T>` - a per-concrete-type mixin - so no `intrusive_ptr<Object>` can be formed at all (`src/base/core/sdk/vine/RefCounted.hpp`).
- `rebindContent(previous, replacement)` replaces every declaration this chain registered whose content is `previous`; a null `previous` is refused (nothing identifies the rows, and a fullscreen pass also has no content). `SceneView::setScene` then states "the chain is for this content" once instead of binding the presenting pass and leaving the other content passes on the old scene.

**`BuiltinPipeline` is the recipe, and it keeps no runtime state of its own.**

- `build(engine, desc[, owner])` returns the `intrusive_ptr<PassChain>` - the chain IS the result and the registration scope, so a host keeps one handle, not two. `detail::ChainBuilder` (renamed `BuiltinPipelineBuilder` with its file) stays private behind it.
- `effectivePath(desc)` is the request -> path rule; a caller that needs "what will be built" has the `desc` it passed, so the chain need not remember a path.
- `kMainRole` / `kShadowRole` / `kBackgroundRole` / `kGizmoRole` / `kStatsRole` and `kGBufferTarget` / `kCompositeTarget` / `kPictureTarget` become public vocabulary instead of private strings.
- `setBackgroundMap(chain, map)` is the recipe's one live switch; it reports when the chain has no background.
- `ChainDesc` is renamed `BuiltinPipelineDesc` and moves to `BuiltinPipeline.hpp` with `BackgroundOptions`, `AxisGizmoOptions` and `FpsOverlayOptions`; `PassChain.hpp` keeps the handle only.
- `ChainPresets` stays the piece library; it is not the recipe entry.
- Structural passes (shadow, G-buffer, lighting, present) are switched by A DIFFERENT RECIPE VALUE, never by a generic enable flag: they are declared consumers of each other, and a flag leaves a consumer bound to a producer that no longer runs (`G1` / `G10`).

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Rename the entry only (`PassChain::buildBuiltin`) | Smallest diff | Leaves `ChainDesc` generic-sounding, the private verbs private, the recipe's runtime state on the handle, and no home for a second built-in pipeline |
| B. Two layers; the recipe is static functions + constants, and its runtime state becomes a content object the chain owns (chosen) | Each concept has one name and one owner; the handle a host already can compose with `applyPlan` becomes obtainable; a second recipe has a home; the only mutable recipe state (`Backdrop`) is owned the way every drawn content object is | Public API break (pre-release); a documentation sweep; `shadows` / `samples` land as recipe fields afterwards |
| B'. Two layers, but `BuiltinPipeline` is a HANDLE owning the chain, a backdrop and the path | One object answers every recipe question | The handle would hold one material and one enum and become a second name for the chain; two handles for one object make "which do I keep" a documented rule (`G1` / `G4`), and the path would have to be mirrored back for `setShadingMode` |
| C. Make `PassChain` generic and keep `build` on it instead of a recipe noun | No new type | Two entry points for the same question (`applyPlan` vs `build`) and no name for the recipe, which is exactly the ambiguity this ADR closes |
| D. Base class + one subclass per path | Type-level switch | The base class would be `PassChain` in full; the path is already a value (`ShadingPath`); a new path becomes a class, and every composition field grows on the base (`G8`) |
| E. Public generic `setPassEnabled` for recipe passes | One switch for everything | Disabling a producer leaves its consumers bound to it (shadow input / G-buffer / lighting / present); the picture stays "legal" and wrong |

## Consequences

- Good: `build` stops being ambiguous, and the built-in recipe has a name a host can find. A host that wants its own composition uses `addPass` + `apply` on a chain it built itself (or `RenderEngine::applyPlan`), with no recipe in the way and no second lifetime to keep.
- Good: the split removes three places that assume the presenting pass is the content pass - `PassChain::setShadingMode` (which must override the PICTURE pass), `SceneView::setScene` (which rebinds only the presenting pass, so a Deferred chain keeps drawing its G-buffer's old scene today: the presenting pass is `deferred_lighting` / `present`, and `gbuffer` + `shadow` still name the replaced scene), and `RenderEngine`'s `presented_view` / `presented_snapshot` (`RenderEngine.cpp:565` / `:588`, which read the presenting pass - so the recipe now states camera, layer mask and content on the pass that presents: the Deferred lighting pass, or the present copy of the composite, which previously carried none).
- Good: `resize()` sizes the chain's named targets and lays out its overlays, so a recipe registers what it wants sized instead of the chain knowing `offscreen` / `composite`.
- Cost: a public API break (pre-release). Measured 2026-12-02 over `src tests tools`, `*.hpp` / `*.cpp`, `grep -rn`: `ChainDesc` 115 occurrences in 19 files, `PassChain::build` 79 in 21 files (each includes its own declaration in `PassChain.hpp`: 21 / 6 lines). `addOverlay` keeps its signature and all call sites. The call sites that hold the result are few - `Viewer`, `DemoScene`, MeshStudio's `ModelRenderView` - and the rest are tests.
- Cost (accepted, `G8` stated): `setPicturePass` has no built-in consumer until S9. It is the seam without which a chain cannot say which pass a mode overrides WHEN its presenting pass is a copy - a chain a host can build today with `addPass`, and the alternative is a chain that refuses a mode on its own copy. Its consumer is therefore the recipe's S9 picture, named here rather than discovered later.
- Delivered 2026-12-02: the four acceptance cases in `tests/test_graphics/ChainRegistrationTest.cpp` (`AHostComposesAChainAndStatesItsPicturePass`, `RebindContentRenamesEveryPassAndResizeSizesTheNamedTarget`, `TheRecipeIsAddressedByItsOwnConstants`, plus the existing role-keyed cases), the full suite green, and the documentation gates green.
- Trigger (when to reopen): a host needs to REPLACE ONE PASS INSIDE a built-in recipe (not reorder or drop it). That is a hook on the recipe (`BuiltinPipelineDesc` field, the shape `gbuffer_program` already has), not a subclass and not a generic enable flag.

## As built: what the first review of the landed handle changed (2026-12-02, same day)

The decision above stands; the SHAPE of the handle it produced was reviewed once more, and four things were
corrected before the batch was committed. None of them reopens an option - they are the price of the split being
judged by the same `G#` as everything else.

- **One row table, one commit.** Declarations (`pending_`), roles (`entries_`) and overlays (`overlays_`) were three
  parallel vectors keyed by the same thing, so a role could name two passes and `overlayPass(role)` was a verbatim
  alias of `pass(role)`. They are one `StatedPass` table now, and `apply()` projects it into the plan
  (`design/graphics-architecture.md` 2.21). `addOverlay` DECLARES like `addPass` (it applied on the spot only to hand
  back a node), which is also what lets an overlay read a name a pass declared after it publishes;
  `AChainTakesBackExactlyThePassesItRegistered` + `AnOverlayMayReadANameAPassDeclaredAfterItPublishes` are the
  witnesses. A resize lays every overlay out in ONE apply rather than one per overlay.
- **`setOverlayVisible` / `isOverlayVisible` became `setPassEnabled` / `isPassEnabled`.** The verb also switches the
  BACKGROUND, which is not an overlay, and its refusal sentence said "this chain has no overlay registered as
  'skybox'". Option E above still stands: the switch is for a LEAF pass (nothing reads its output); a structural pass
  is chosen by the request value.
- **`presentingPass()` resolves its name on read**, like `picturePass()`. It returned a cached `intrusive_ptr` that
  kept one node alive past its engine, so `isValid()` could be false while `presentingPass()` still answered a pass.
- **A build either produces the requested picture or nothing.** `build` used to ignore `setShadingMode`'s answer, and
  it restated `Lit` (a no-op) on every build; it now skips `Lit` and answers null when the assembled picture cannot
  express the requested mode (the chain has already reported why).

## What proves the split (lands with `C1`)

1. A composition test with NO recipe: construct `PassChain`, `addPass` a picture pass and a separate presenting pass, `setWindowPass(presenting)`, `setPicturePass(picture)`, `apply()`; assert `setShadingMode` overrides the picture pass and that `presentingPass() != picturePass()`.
2. A rebind test: one chain, two passes naming one scene, `rebindContent(old, replacement)`; both declarations name the replacement (the Deferred `setScene` defect as a case).
3. `resize` sizes a named target and lays out an overlay, with no `offscreen` / `composite` knowledge in the chain.
4. A `BuiltinPipeline::build` test that addresses the recipe by CONSTANT only - `target(kGBufferTarget)`, `pass(kGizmoRole)`, `picturePass()` - so the recipe's vocabulary is proven public.
5. `SceneView::setScene` on a Deferred chain draws the replacement: the live defect becomes a regression case.

## Evidence

- `RenderEngine.hpp:208` - "nothing renders unless the caller states passes (applyPlan, or a chain)": composition is public, the handle is not.
- `PassChain.hpp:311` / `:327` - the class and its public constructor; `:723-795` - `addPass` / `apply` / `setWindowPass` / `passForRole` private, and the three role constants private.
- `PassChain.hpp:348` / `:365` / `:380` - the only factory and the recipe policy (`effectivePath`) on the handle.
- `PassChain.hpp:434` / `:456` / `:472` / `:506` / `:667` / `:691` - the recipe facts the handle carries (two target names, the background pass and material, the overlay content kept alive by `layout`, the path, the mode refusal).
- `ChainBuilder.hpp:25` - "recipes, not a public concept"; `ChainBuilder.cpp:82` - the builder hands the background material to the chain; `ChainBuilder.cpp:124` - `makeBackgroundScene` already builds the scene + material pair.
- `ChainBuilder.cpp:585` / `:623` / `:681` - the only `DrawKind::Fullscreen` picture passes; the forward picture (`main`) is a scene pass, which is the generic expressibility predicate.
- `ChainPresets.hpp` - the built-in pieces are already public.
- `appfw-render-view.md` §9.3 - the naming decision that is kept (and why `BuiltinPipeline` does not reopen it).
- `PassChain.cpp:117` (`setShadingMode` targets `presentingPass()`), `SceneView.cpp:235` (binds `presentingPass()` only), `RenderEngine.cpp:565` / `:588` (read the presenting pass) - the three assumptions the split fixes.
- `Viewer.cpp:164` restates the expressibility rule (`shadingPath() == effectivePath(request)`) that `setShadingMode` enforces again - the two answers the split collapses into one.
