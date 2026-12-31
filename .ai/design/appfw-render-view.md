# appfw's render view

> **Status**: current (the backface-culling style field of §2.5 - `ViewStyle::cull_backfaces` - is specified 2026-12-21 and landed with `T119`; the per-view interactive ViewCube composition landed 2026-12-27; the picture background field and its palette/theme following landed 2026-12-28)
> **Last verified**: 2026-12-31
> **Scope**: the host-facing side of `RenderControl` / `Viewer` / `SceneView` / `PassChain`; the surface lifetime is in `appfw-render-surface.md`, and the graphics layer's recipes and pass scheduling are in `graphics-architecture.md`.
> **Sources**: `RenderControl.hpp`, `Viewer.hpp`, `ViewerOptions.hpp`, `SceneView.hpp`, `PassChain.hpp`.
> **Backlog**: `../backlog/graphics.md`

## 1. Overview

### 1.1 Problem and background

A host that wants a 3D area otherwise repeats the same bookkeeping — build a pipeline, follow the window's resize, fill in the DPR, route the input — and the graphics SDK mixes the **recipe** (which chain, which overlays) with the **geometry** (camera, content, viewport) on the view.
Both sides need one clear division.

### 1.2 Goals

- A host gets a 3D area that draws, zooms and reacts with one line of configuration.
- A host that wants to go deeper builds its own chain and declares its own main pass without the higher layer standing in the way.
- A recipe change pays for one chain restatement; a run-time switch (shading mode, overlay visibility) touches one pass' state.
- The display request is split by what each value OWNS - a recipe field is what the chain is made of, a style field is what one pass draws - which is the axis every peer draws (`2.5`).
- One area shows one picture, and there is no second answer for clearing, order or presenting.

### 1.3 Non-goals

- Multi-pane / split / PiP in the framework: the app computes the rectangles and hands the pass its sub-viewports.
- One top-level window per document: one control is one area today.
- Selection / highlight / rubber-band in the framework: picking is in the SDK and selection is business logic.
- More than four simultaneous 3D documents: not a limit - each document still owns its device, and the old four-device ceiling retired with the reference backend (2026-11-23).

### 1.4 One-paragraph conclusion

`RenderControl` gives the host a 3D area; `Viewer` turns the host's request (`ViewerOptions`) into one `PassChain` and adopts it on the `SceneView`; a host that wants to go deeper calls `BuiltinPipeline::build()` + `view()->setChain()` itself, and the higher layer stands down once the lower one appears. The request is two values - a `PipelineRecipe` that owns which passes and
targets exist, and a `ViewStyle` that owns what one pass draws - because a per-click choice must not have an allocation
path, and because that is how every renderer splits it (`2.5`).

## 2. Design Points

### 2.1 Objects and ownership

| Object | Owns | Does not own |
| --- | --- | --- |
| `RenderControl` (the public control) | the private `SurfaceWindow`; forwards `engine()` / `view()` / `viewer()` / `surface()` / `init()` / `state()` | builds no chain and interprets no recipe |
| `SurfaceWindow` (the private implementation) | the native `QWindow`, the `RenderEngine`, the `SceneView`, the `Viewer`; the attach rules, deferred resize, Qt events → view input | keeps no second copy of the surface or size facts |
| `RenderArea` (graphics layer) | one area's presentation declaration, size and target; it only **resolves** the declaration | builds no chain, creates no view, guesses no default pass |
| `SceneView` (graphics layer) | camera, content scene, manipulators, 2D groups and input, **the chain it adopted** (a strong reference) | owns no recipe and no surface |
| `PassChain` (graphics layer) | its passes, its named targets, the overlays' content, and the scenes it publishes; it hands the passes back to the engine when destroyed | owns no engine (a lease), no view, and no “built-in” meaning |
| `BuiltinPipeline` (graphics layer) | the two built-in recipes, as functions over a chain; no runtime state between calls | owns no chain and no picture |
| `Viewer` (appfw) | **one area's two requests** (`PipelineRecipe` + `ViewStyle`) plus building, adopting, declaring and replaying the style across a rebuild; the chain it built | owns no presentation (`isActive()` reads the area) and no view |
| `RenderEngine` (graphics layer) | the device, the pass table, the frame scheduling | knows neither views nor chains |

**One hard edge**: `SceneView` → `PassChain` is a strong reference; `PassChain` → `RenderEngine` is a borrowed lease; `RenderEngine` → `SceneView` / `PassChain` has no edge (the engine knows only passes).

### 2.2 The two API layers

**The fast layer** (`RenderControl` / `Viewer`): `viewerOptions()` / `setRecipe()` / `setStyle()` / `setShadingMode()` / `release(view)` / `view()` / `isActive()` / `ownsPicture()` / `takeArea()`.
`ViewerOptions` is the construction pair `{PipelineRecipe, ViewStyle}` and has NO live setter. `PipelineRecipe` states what the chain is made of: `path`, `shadows`, `samples`, `gizmo_overlay` / `stats_overlay` (existence), `offscreen_width/height`, `layer_mask`. `ViewStyle` states `mode`, `show_gizmo` / `show_stats` (visibility), `cull_backfaces` (the viewport's backface-culling switch over the picture's geometry passes, §2.5) and `background` (the picture's clear colour in linear light, §2.12).
A command reaches this layer through the ability, not through the widget: `gui::View3D` answers the borrowed `Viewer` and a frame request, and the control's forwards above are the convenience layer for hosts that already hold the widget (2.10).

**The low level** (the graphics SDK): `BuiltinPipeline::build(engine, desc)` for one of the two built-in pictures, or a `PassChain` of the host's own (`addPass` / `apply`); then `view()->setChain(chain)`, `surface()->present(pass)`, `view()->setManipulator(...)`.

**The standing-down rule**: once the host declares its own main pass on the area, `Viewer::isActive()` is false and `takeArea()` builds no default chain; `release(view)` hands the view back to the host.
Once the lower level appears, the higher one stops deciding for it.

### 2.3 One area draws one picture

`RenderArea` has one presentation; a second one is refused and reported once.
Several pictures are the app's business: it computes the rectangles, gives the pass its sub-viewports and decides the clearing itself.
When the host takes over, `surface()->present(pass)` declares its main pass and the default chain stands down. The
declaration returns `PresentationOutcome` (`Declared` / `AlreadyPresented` / `Refused` + `Refusal`), so a second
picture is a named `AnotherPresentation` refusal and the same picture is `AlreadyPresented`, not a failure.

### 2.4 Input has one route and two handlers: the active tool, then the manipulator

`SceneView` pushes window events into `InputRouter`, which offers a press to the view's active interaction tool first
and falls back to the manipulator (`CameraManipulator`) - the protocol is `graphics-interaction.md`. A host or plugin
that only navigates swaps the manipulator; a host that adds a mode activates a `Tool` on the view. There is still no
second route through `setInputRouter` / `focusedView`, and no host-side event filter.
Picking is a mechanism (`Picker`, built from the camera, scene, extent and presented picture: ray/line picks and the
screen-region query); selection, highlighting, rubber-banding and product HUD content are business logic. A product
HUD rectangle is a view-owned leaf `PassStage::Overlay` row declared through the generic `PassChain::addOverlay()`,
which the framework already provides for its own overlays; no framework selection or HUD-rectangle type is added.

### 2.5 One display request, two owners

- **What it is**: the request is two values. `PipelineRecipe` owns what the chain IS MADE OF - which passes exist, which targets exist and their shape, `layer_mask`, and the fields that decide those (`path`, `shadows`, `samples`, the off-screen sizes). `ViewStyle` owns what one pass DRAWS - `mode` (with its polygon mode), `cull_backfaces`, `background` and which declared overlays show; the picture half (`mode` + `cull_backfaces` + `background`) is the graphics SDK's `PictureStyle` - the value `PassChain::style()` answers and `PassChain::restyle()` states - while the overlay flags are the viewer's own leaf-pass rows. `ViewerOptions` is the pair, stated at construction; it has no live setter.
- **Why**: one type carried both halves, so its own header had to explain two costs, and a per-click choice stayed cheap only through a rule every caller and every shell had to know (`G1`: one concept, one owner; `G7`: the rule belongs in the framework). The split is the one industry draws - Vulkan's pipeline state object against its dynamic state, Filament's `RenderTarget` against its `View`, Unreal's project settings against `FEngineShowFlags`, Blender's off-screen target against the `View3DShading` struct - and those pairs are divided by WHAT THE VALUE DESCRIBES, not by what applying it costs (`G14`).
- **Boundary**, and it is checkable: a `ViewStyle` field is a fact ONE `PassDesc` carries (`program`, `state.polygonMode`, `state.cullMode`, `attachments.color`, `enabled`); every other field is a `PipelineRecipe` field, because it decides which rows or targets exist or states a fact on every row. "A style change never allocates" then follows from the mechanism instead of resting on today's implementation (`G9`), and a gate can enforce it (every `ViewStyle` field names a `PassDesc` member). Today's live set is `mode`, `show_gizmo`, `show_stats`, `cull_backfaces` (true maps the picture's geometry passes' `state.cullMode` to `CullMode::Back` - the picture pass when it draws geometry, otherwise the chain's `PassStage::Geometry` Scene passes - false resets the override to the content's own word: the viewport backface-culling switch, ADR-2026-12-21) and `background` (the picture pass' attachment-0 clear colour, §2.12); a new one arrives with its own consumer (`G8`).

### 2.6 A rebuild is the same scope restated, removal included

- **What it is**: the recipe is restated INTO the chain the viewer holds, in the VIEW's registration scope (`applyPlan(plan, view)`), so a row that still exists is updated in place - the node, and everything the backend keyed by it, survives - and a row the new recipe no longer names is REMOVED from that same scope. `SceneView::~SceneView` takes the scope's rows back (`clearOwnedBy(this)`).
- **Why**: without the owner the replacement is a new registration scope, so every pass is a new node and every pipeline key downstream of it is new. And an UPSERT is not a replace: a scoped plan never removes (`PassTable::applyValidatedPlan`), so a recipe that drops an overlay would leave it drawing. Both halves are `G10` at the one place the cost is decided.
- **Boundary**: the scope belongs to the VIEW, not to the viewer. A one-off chain a host composes keeps its own scope, and a chain adopted from a host is a different scope on the same view (2.7).

### 2.7 The picture belongs to the viewer until a host states its own

- **What it is**: the recipe verbs build, adopt and declare only while the picture is the viewer's: nothing presented yet, or the area presents this view AND the view's chain is the one the viewer holds. A host's main pass (`area()->present(pass)`) or a host's own chain (`view()->setChain(...)`) ends that - including a chain adopted BEFORE the viewer's first build (the demo's order: passes and pipeline first, then the attach): the yes/no answer is the view's live chain, not only the chain the viewer remembers. The recipe verbs refuse with one sentence and change nothing; `ownsPicture()` is that question, public.
- **Why**: "this area shows my chain" had two answers - the area's presentation and the chain's identity - and asking only the first let a viewer that had been taken over rebuild and adopt, replacing the host's picture (`G1`).
- **Boundary**, and the other half of the same question: a mode is a CHAIN property, so the style verbs keep answering through whatever chain the view holds - and they do NOT write the viewer's style when that chain is not the viewer's. The live chain is the truth about what is shown; the stored value is the truth about what was asked. A checked state reads the chain and falls back to the value only while no chain exists.

### 2.8 A style statement is ONE plan, and only the fields that differ

- **What it is**: `setStyle` reads each field off the live chain (`style()`, `isPassEnabled(role)`), states only the ones that DIFFER - the picture's style (`PictureStyle`: `mode` and its `cull_backfaces` mapping to `state.cullMode` on the picture's geometry passes, and `background` mapping to `attachments.color` on the picture pass) and every declared overlay's enabled flag - and hands them over as ONE plan (`PassChain::restyle(PictureStyle, rows)`; the mode alone is `setShadingMode`, which leaves the cull state and background as they are). An equal style commits nothing.
- **Why**: a field per commit applies this chain's whole plan up to three times per click, and a refusal landing between two of them leaves a picture nobody described - "a refusal changes nothing" (R7) would hold per field and not per statement. The fields are one statement because a `ViewStyle` is one (2.5), so they get one plan (`G4` / `G10`).
- **Boundary**: the style is the CHAIN's vocabulary, not the caller's - `restyle(style, rows)` takes the `PictureStyle` and the other rows, and the chain owns what the style means on its picture (`program` + `state.polygonMode` on the picture pass; `state.cullMode` on the passes that rasterise geometry, and a Fullscreen pass never carries one; `attachments.color` on the picture pass' clear policy), so no caller spells the picture row. `restate` stays the general per-row verb behind `setPassEnabled` and `resize`.

### 2.9 What a picture can express is answered from both sides, and they agree

- **What it is**: `PassChain::canExpress(mode)` reads the BUILT picture pass (`DrawKind::Scene`); `BuiltinPipeline::canExpress(path, mode)` reads the DESCRIPTION side, and `BuiltinPipeline::canSample(path, samples)` does the same for the other structural fact a control greys (a deferred picture cannot be multisampled). A viewer asks the description side before it replaces anything - asking the chain would mean building it, and the build restates the VIEW's rows; a ribbon greys a button by asking the same pair of predicates (`isCurrentShadingMode`, `ToggleAntiAliasingCommand`).
- **Why**: each pair rule was copied into the layer above it - the viewer's own `path == Forward`, the AA button's own precondition - so the host layer encoded graphics facts that the builder and the chain already answer (`G1` / `G2`). The two answers are tied by tests (T14 for modes, T16 for samples), which is where they have to meet again if a recipe ever grows a geometry pass on the deferred path, or a sample count the deferred path can carry.
- **Boundary**: `canExpress` / `canSample` are the ASKS; the WRITE is `setStyle` / `setRecipe` (and the build's own refusal), and a write refuses by the same rule. The command layer's availability asks (a greyed button must not write, `D12`); the device's sample ceiling is a different question, answered at build time with the requested / supported pair.
- **The ownership half**: a RECIPE button also asks `Viewer::ownsPicture()` first - while a host holds the picture the recipe verb would refuse (2.7), so the button is greyed before the click and no path is checked (`isCurrentRenderPath()` answers false, even though the stored request still names one); the two recipe switches answer the same way (`isShadowsEnabled()` / `isAntiAliasingEnabled()` report false, so the host's picture never checks them). The STYLE buttons do not ask: a mode is a chain property and restates whatever chain is live. Each mode button's checked state asks the live chain for both facts (`canExpress(mode)` and `shadingMode() == mode`): a deferred / full-screen picture means Lit, so its Lit button stays checked while the non-Lit modes stay unchecked (and greyed by their own availability ask), and a chain with no picture pass checks none; the stored request stands in only before the first build.

### 2.10 The ability answers the picture request, not the widget (G1, G14)

- What: `gui::View3D` (`View3D.hpp`) answers two facts: `viewer()` - the borrowed `Viewer` that owns the recipe and the
  style, never null - and `requestFrame()` - the presenting area's frame request. A command reads or restates the
  request through `Viewer` and asks the ability for a frame; it never names a `RenderControl`.
- Why: a display command's job is exactly those two facts, and the request is widget-free (`ViewerOptions` / `Viewer`),
  so handing out the control made every command depend on Qt and made the ability unanswerable by a headless host. The
  payload now matches the ability's contract (`G14`), and the picture vocabulary stays on one type (`G1`) - see
  `../decisions/ADR-2026-12-03-the-view-ability-answers-the-picture-request.md`.
- Boundary: `RenderControl` keeps `viewerOptions()` / `setRecipe()` / `setStyle()` / `setShadingMode()` as the fast
  layer for hosts that hold the widget; the command layer uses `viewer()` + `requestFrame()` only. The frame request
  stays with the presentation (surface, event loop, coalescing), never on `Viewer`. Moving `Viewer` / `ViewerOptions` /
  `View3D` out of `appfw/gui` into a Qt-free seam is a later move, trigger-gated in `../backlog/appfw-cli.md` (T17).

### 2.11 The ViewCube is one per viewer, not one per recipe build (`G14`, `G4`)

- What: `PipelineRecipe::view_cube_overlay` states whether the picture HAS the interactive cube;
  `ViewStyle::show_view_cube` states whether it SHOWS. `Viewer` creates one `ViewCube` lazily when a recipe first
  declares the overlay, keeps it across chain rebuilds, passes it to `BuiltinPipelineDesc::view_cube` (the builder only
  declares its overlay), and syncs `SceneView::setNavigationChrome()` after every build/style/release. The chrome is
  attached only while this viewer owns the picture, the recipe declares the cube, and the LIVE chain's `view_cube` leaf
  pass is enabled; `Viewer` calls `syncViewCubeChrome()` which attaches or withdraws through `SceneView`.
- Why: the cube's chrome identity must survive a recipe rebuild; an overlay recreated with its chain (the passive
  `AxisGizmo` pattern) would leave the view attached to an old object or lose the attachment. Gating on the live pass,
  not the requested style, keeps a refused style change from leaving an invisible chrome intercepting input.
- Boundary: low-level hosts using `BuiltinPipeline` own the cube, bind its source camera and attach the chrome
  themselves; the full cube and input contract is in `graphics-view-cube.md` §2.7. `Viewer`'s destructor and
  `release(view)` withdraw the borrowed chrome while the view and cube are whole.

### 2.12 The render background follows the window palette (`G1`, `G6`, `G14`)

- What: `ViewStyle::background` (linear light) is forwarded to `PictureStyle::background`; `PassChain::restyle` states it
  as the picture pass' attachment-0 clear colour (the forward main pass, or the deferred lighting pass behind a present
  copy). `RenderControl` states the current `QGuiApplication::palette()` `QPalette::Window` colour on construction and
  updates its viewer's style on `GuiApplication::theme_changed`, requesting a frame when the style lands. A host that
  took the picture over (`ownsPicture()` false) is left alone.
- Why: the area before its first frame shows the window's palette background (`appfw-window-background.md`); clearing
  the first frame to the module's #333333 grey flashed from the light window background to a dark 3D view and left the
  light theme with a dark viewport. Reading the same palette role keeps one source of truth for light/dark and decodes
  sRGB once into linear light (`G6`: no second colour table; `G14`: the colour is a per-pass declaration, hence a style
  field, not a recipe one).
- Boundary: a custom background is a style statement (`ViewStyle::background`); a host chain or host main pass owns its
  clear policy, and `RenderControl` never rewrites it. The deferred composite form names its lighting pass as
  `picturePass()` for the same reason, so the background lands on the pass that clears the picture and not on the copy
  that presents it.

### 2.13 Right-click is a provider of generic menu entries, not a hard-coded menu (`G1`, `G2`, `G7`)

- **What**: `RenderControl::setContextMenuProvider(provider)` installs `ContextMenuProvider`, a function receiving a
  `Menu&` and the right-click position in logical surface pixels. `SurfaceWindow` already owns right-click detection:
  a right-drag pans; a release within the click slop of the right press opens one menu. It builds a generic
  `gui::Menu` guarded by the surface's host widget, calls the provider to populate it, appends a divider and the
  framework's own `Fit to window` action, and runs it at the global click point; the menu is not opened while another
  popup is active and `Menu` trims empty dividers/submenus. The framework knows no command policy or command binding:
  a product adds plain callback actions or command-bound `RibbonAction`s and applies its own policy before adding
  them. A right press is cleared on focus loss, and the click point is captured per event rather than stored in
  shared state.
- **Why**: the old menu held one hard-coded action and a product with its own actions could only add a second event
  filter or its own `QMenu`; `Menu` centralizes presentation and ownership rules once (`G1`, `G7`), while command
  state stays on `RibbonAction`/`CommandBinding` and product policy stays in the product (`G2`). `Fit to window`
  becomes one more action entry rather than a special case inside the menu.
- **Boundary**: the provider populates the menu; it never receives a native menu pointer and never mutates a document
  directly. Document mutations stay registered commands, and only a view action with no command is a plain callback.
  The framework owns right-click arbitration (navigation keeps the drag), divider/empty-submenu trimming, tooltip
  visibility, host-teardown cancellation and the built-in action; product entries carry their own command binding and
  policy filtering. An area with no provider still offers `Fit to window`.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Construction only assembles; attaching has an explicit entry | `new RenderControl()` chooses no backend and attaches nothing; `init()` / `initAsync()` / the first-turn fallback attach | landed |
| F2 | `Viewer` turns a request into a chain | `setRecipe()` / `setStyle()` build, restate and declare on the area | landed |
| F3 | Rebuild only when the recipe changes | a recipe change = one restatement; a shading mode or an overlay visibility rebuilds nothing | landed |
| F4 | One area, one picture, and host takeover | a second presentation is refused; a host main pass makes the default chain stand down | landed |
| F5 | Input and picking | events go to the active tool first, then the manipulator; picking is one `Picker`, selection in business code | landed |
| F6 | Several 3D documents, each with its own device | one `RenderControl` per document; the cap is 4 and the fifth fails with a reason | landed |
| F7 | A style change never builds | `ViewStyle` states only the fields that differ, as ONE plan on the live chain (2.8); a rebuild replays it | landed |
| F8 | A recipe change is one restatement, in the view's scope | `PipelineRecipe` compares by value: equal states nothing, a difference restates the view's rows (removing what the recipe dropped) | landed |
| F9 | The viewer owns only the picture it built | the recipe verbs refuse while a host presents a pass or holds its own chain; the style verbs answer through the live chain without writing the viewer's style | landed |
| F10 | The picture background follows the window palette | `ViewStyle::background` states the picture pass' clear colour; `RenderControl` takes `QPalette::Window` and follows `GuiApplication::theme_changed` (2.12) | landed |
| F11 | A right-click menu is a product-extensible generic menu | `RenderControl::setContextMenuProvider` populates a generic `Menu`; `SurfaceWindow` adds `Fit to window`, and command/policy decisions stay with the product entries (2.13) | landed |

### 3.1.1 F1 Construction only assembles; attaching has an explicit entry

- **Behaviour**: the constructor builds the engine, view, viewer and diagnostic routing and chooses no backend; the first attach comes from the first-turn event-loop fallback, or from the host's explicit `init()` / `initAsync()`.
- **Constraints** (C1): `engine()->setDevice()`, `viewer()->setRecipe()`, `view()->setChain()` and the content assembly must all be able to run synchronously after construction and before the first attach.
- **Requirements** (R1): no chain is built and no pipeline compiled before the attach; configured before the attach = zero rebuilds.
- **Acceptance** (T1): `RenderControlTest.ConstructionOnlyComposesAndTheFirstTurnAttaches`.
- **Caveat** (N1): `initAsync()` is `co_return init()` — it does not suspend and goes to no pool; the device, session, pipeline and warm-up all run on the application thread.

### 3.1.2 F2 `Viewer` turns a request into a chain

- **Behaviour**: `setRecipe(recipe)` builds a `PassChain` from the recipe (with this area's camera, content and pixel ratio filled in), adopts it on `view()` and declares the presentation on the `RenderArea`; the style is replayed on it. With no request, `takeArea()` builds one from the default recipe.
- **Constraints** (C2): the chain must be built for this view's camera and content; `setChain` does not check, and the engine reports a shape mismatch.
- **Requirements** (R2): stating the same recipe again must rebuild nothing (idempotent); with a host declaration already on the area no default chain may be built.
- **Acceptance** (T2): `TheControlsSurfacePresentsItsOwnViewByDefault`, `ADeferredViewerRefusesANonLitModeAndKeepsItsPicture`.
- **Caveat** (N2): `Viewer` owns the request only; `isActive()` reads the area, not a memory.

### 3.1.3 F3 Rebuild only when the recipe changes

- **Behaviour**: the recipe is a build request and the style is not: one recipe change = one restatement, a style change = one declaration diff.
  A `ShadingMode` the chain can already express is just one override through `PassChain::setShadingMode()`; overlay visibility is `setPassEnabled(role, on)` (the same verb switches the background - it is about a LEAF pass, one nothing else reads).
  Switching a mode or a toggle **only changes state on the chain and produces no frame by itself**: the area renders on demand (attach, resize, input, `requestFrame()`), so whoever changes the state requests the frame — the commands call `RenderControl::requestFrame()` after a change (a request, not a synchronous `renderFrame()`: the draw lands in the display-sync turn, coalesced within it, and nothing is drawn while off screen).
- **Constraints** (C3): the path decides which picture pass exists, so a Deferred disposition has no geometry pass to shade - a non-Lit mode on it is refused by the chain, and a request that would need both is refused BEFORE anything is built (`B4` deletes the `effectivePath` repair that used to build forward instead).
- **Requirements** (R3): a run-time switch rebuilds nothing; a rebuild replays the whole style (an overlay the user hid stays hidden, `N12`).
- **Acceptance** (T3): `ARebuildReplaysTheWholeStyleOnTheNewChain`.
- **Caveat** (N3): after `setRecipe()` rebuilds, an existing declaration on the area is left alone and re-resolves to the new chain's presenting pass.

### 3.1.4 F4 One area, one picture, and host takeover

- **Behaviour**: `RenderArea` has one presentation; a second is refused and reported once (`PresentationOutcome::Refused` / `AnotherPresentation`). After the host declares its own main pass with `surface()->present(pass)`, `Viewer::isActive()` is false and `takeArea()` does nothing; `release(view)` hands the view back to the host.
- **Constraints** (C4): one area cannot carry both a host pass and the default chain; two pictures in one area have no correct answer for clearing or order.
- **Requirements** (R4): while the host has taken over, `Viewer` builds no chain and declares nothing; after `release(view)` the chain stays adopted on the view and the host replaces it.
- **Acceptance** (T4): `AHostPassTakesTheAreaAndTheViewerStandsDown`, `ReleasingTheViewTakesItOutOfTheArea`.
- **Caveat** (N4): multi-pane / split is not in the framework; the app computes the rectangles and gives the pass its sub-viewports.

### 3.1.5 F5 Input and picking

- **Behaviour**: the `RenderControl` container translates Qt events into view input, and `SceneView` pushes them to the router, which gives an active tool the first claim and falls back to the manipulator (`graphics-interaction.md`). Picking is one `Picker` (`Camera::screenToWorldRay` / `CameraSnapshot::screenRay` + `RayIntersection` for ray/line queries, `pickRegion()` for a screen rectangle); selection, highlighting, rubber-banding and product HUD content are business logic. MeshStudio's box-selection overlay is a view-owned product content object declared on the live chain as a leaf `PassStage::Overlay` row through the generic `PassChain::addOverlay()`; the framework owns the overlay row mechanism, not the product's gesture, resolver or HUD content (`meshstudio-box-selection.md`).
- **Constraints** (C5): input cannot bypass the router; the handler is chosen on press and captured until release; a drag end is not a click (the slop lives in the router, `graphics-interaction.md` 2.3).
- **Requirements** (R5): navigation behaviour does not change when a tool is active or the manipulator is swapped: a tool claims only the buttons it handles, and an unclaimed press reaches the manipulator unchanged.
- **Acceptance** (T5): `TheViewReceivesInputAndADragKeepsSteeringIt`, `MeshStudioTest.AClickSelectsTheGeometryUnderTheCursorAndHighlightsIt`.
- **Caveat** (N5): clicking empty space is a legitimate deselection, and the original material pointers captured before the selection must be handed back.

### 3.1.6 F6 Several 3D documents, each with its own device

- **Behaviour**: each 3D document has its own `RenderControl` (its own surface / session / device / pipeline); only the DockPanel and ribbon shell are shared at application level.
- **Constraints** (C6): an attach that cannot be served (no presenting device, unusable surface) is reported through `deviceFailureMessage()` / `failureReason()`, never as an exception; there is no device-count ceiling.
- **Requirements** (R6): an attach failure must carry its reason and must not escape to the event loop.
- **Acceptance** (T6): `MeshStudioTest.EachDocumentViewOwnsItsOwnRenderArea`.
- **Caveat** (N6): every document still owns its device, so N documents cost N devices' worth of memory and compilation until `Device : Engine = 1 : N` lands (S10b, not built).

### 3.1.7 F7 A style change never builds

- **Behaviour**: `setStyle` compares each field with the live chain and states only the ones that differ - the mode override (with its polygon mode), `cull_backfaces` (`state.cullMode` on the picture's geometry passes), `background` (`attachments.color` on the picture pass) and each declared overlay's enabled flag - as ONE plan (2.8); `setShadingMode(mode)` is that call with no rows beside it and leaves the cull state and background as they are. It never allocates, and it MAY be refused - the chain refuses a mode its picture pass cannot express, and a pass-table change landing inside a frame is refused like every other; the outcome carries the sentence and nothing was stated. A rebuild (F8) replays the whole style on the new chain.
- **Constraints**: C7.
- **Requirements**: R7.
- **Acceptance** (T15): `AModeAndTheRowsBesideItAreOneStatement`, `AStyleChangeNeverBuilds`, `ARefusedStyleChangeChangesNothing`.
- **Caveats**: N9.

### 3.1.8 F8 A recipe change is one restatement, in the view's scope

- **Behaviour**: `setRecipe` compares against the realized recipe; equal states nothing; otherwise the pair is validated FIRST (the current style must be expressible by the picture the recipe describes, asked through `BuiltinPipeline::canExpress(recipe.path, mode)` - 2.9), then the recipe is restated as a SCOPED REPLACE in the VIEW's scope - rows the new recipe no longer names are removed, the rest updated in place - and the current style is replayed. A refusal leaves request, chain and style unchanged.
- **Constraints**: C8, C10.
- **Requirements**: R8.
- **Acceptance** (T9): `TheSameRecipeBuildsNothing`, `ARebuildKeepsItsRowsAndPipelines`, `ADroppedPassLeavesNoRow`.
- **Caveats**: N10.

### 3.1.9 F9 The viewer owns only the picture it built

- **Behaviour**: the recipe verbs refuse while a host presents its own pass or holds its own chain on the view - including a chain adopted before the viewer's first build (the demo's shape); the style verbs keep working through the live chain, and do NOT write the viewer's style when that chain is not the viewer's. A checked state reads the live chain and falls back to the value only while no chain exists, and no path is checked while the picture is the host's (`ownsPicture()`). `release(view)` stays the way a host takes the picture back.
- **Constraints**: C9.
- **Requirements**: R9.
- **Acceptance** (T10): `AHostPassTakesTheAreaAndTheViewerStandsDown`, `AHostChainAdoptedBeforeTheFirstBuildIsNotTheViewers`, `AppShellDisplayTest.ARecipeButtonIsGreyedWhileTheHostOwnsThePicture`.
- **Caveats**: N11.

### 3.1.10 F10 The picture background follows the window palette

- **Behaviour**: `RenderControl` states `QPalette::Window` (decoded to linear light) as its viewer's `ViewStyle::background` on construction and on every `GuiApplication::theme_changed`, requesting one frame when the style lands; the style is part of the chain's one-plan restyle and never rebuilds. Opening a document after the theme is applied draws the first frame with that background, and a live light/dark switch changes the same chain's picture pass clear colour.
- **Constraints**: C7, C11.
- **Requirements**: R10.
- **Acceptance**: `PassChainTest.ABackgroundStyleClearsThePicturePassOfBothRecipes`, `BrepStudioTest.TheViewBackgroundFollowsTheApplicationTheme`, `RenderControlTest.TheThemeBackgroundFollowsThemeAndKeepsAHostColour`.
- **Caveat**: N13.

### 3.1.11 F11 A right-click menu is a product-extensible generic menu

- **Behaviour**: `RenderControl::setContextMenuProvider()` forwards the provider to its `SurfaceWindow`. On a
  right-click (right press then release within 6 px) `SurfaceWindow` builds a generic `Menu` guarded by the host
  widget, calls the provider with the menu and the click position, adds a divider and a `Fit to window` action, and
  runs the menu at the global click position; right-drag remains pan navigation and another active popup suppresses
  opening. `Menu` trims empty dividers and submenus, so a provider that adds nothing still yields `Fit to window`.
- **Constraints** (`C12`): the provider is called on the application thread per open; the framework appends the
  built-in action and never passes a native menu pointer; product entries carry their own policy and command binding.
- **Requirements** (`R11`): a right-click with no provider shows only `Fit to window`; a provider's command entries
  follow availability and the product policy exactly as on the ribbon; the click position reaches the provider in the
  surface's logical coordinates.
- **Acceptance** (`T21`): `RenderControlTest.RightClickOpensTheMenuWithProductEntriesAndTheFrameworkAction`,
  `MeshStudioWorkbenchTest.TheViewportRightClickOffersTheSelectionCommandsAndFitToWindow`.
- **Caveat** (`N14`): right-click detection uses a 6 px slop around the press; a small pointer travel that the user
  intended as a pan opens the menu only when it stayed within the slop, and a release outside the surface still
  reaches the captured drag.

## 4. Public Interface

### 4.1 `RenderControl` (appfw)

| Interface | Contract | Note |
| --- | --- | --- |
| `engine()` / `view()` / `viewer()` / `surface()` | borrowed, the control owns them | `view()` is null after `release` |
| `viewerOptions()` / `setRecipe()` / `setStyle()` / `setShadingMode()` | forwarded to `Viewer` | see F2/F3; the pair is read as a value, never written as one; the command layer reaches the same request through `View3D` (2.10) |
| `PipelineRecipe::view_cube_overlay` / `ViewStyle::show_view_cube` | existence and live visibility of the per-view interactive ViewCube | the viewer owns the cube and gates its ViewNavigationChrome attachment on the live pass (§2.11) |
| `ViewStyle::background` | linear-light clear colour of the picture pass; defaults to the module grey; `RenderControl` states `QPalette::Window` and follows `GuiApplication::theme_changed` | one style field, never a rebuild (§2.12) |
| `requestFrame()` | asks for one frame on the next drawing beat; several requests merge; a no-op while off screen | the `View3D` ability forwards here |
| `init()` / `initAsync()` | synchronous, idempotent attach | `initAsync()` never suspends |
| `state()` / `failureReason()` | `Pending` / `Presenting` / `Failed` | `failureReason` non-empty ⟺ `Failed` |
| `renderFrame()` / `fitToScreen()` | render on demand / frame the content | must not push the state to `Presenting` before the attach |
| `setContextMenuProvider(provider)` | product populates a generic `Menu` for the area's right-click menu; framework appends `Fit to window` | provider gets `Menu&` and the click point in logical surface pixels; one `Menu` per open (§2.13) |

### 4.2 `Viewer` (appfw)

| Interface | Contract | Note |
| --- | --- | --- |
| `setRecipe(recipe)` | validate the pair, then one scoped replace + adopt + declare | a refusal keeps the old chain and the old recipe |
| `setStyle(style)` | the differing fields, as ONE plan on the live chain (2.8); never builds | returns false when the chain refuses (nothing changed) |
| `setShadingMode(mode)` | `setStyle` with no rows beside the mode | never builds |
| `release(view)` | withdraw the declaration, forget the view, drop the reference | the chain stays adopted on the view |
| `ownsPicture()` | whether the recipe verbs can act: the area shows this view and the view draws this viewer's chain | asked by the recipe buttons (greyed when false); false for a host chain adopted before the first build too |
| `view()` / `isActive()` | read the area / read the view | keeps no second answer |
| `takeArea()` | build and declare a default chain when there is none; stand down when a host pass exists | called on attach |

### 4.3 The graphics SDK

| Interface | Contract | Note |
| --- | --- | --- |
| `BuiltinPipeline::build(engine, desc)` | the built-in picture's entry; a failure returns null and reports once. A host that composes its own chain states it on `PassChain` (`addPass` / `apply`) | see `BuiltinPipeline.hpp` |
| `SceneView::setChain(chain)` | adopt / replace / drop a chain | the chain must be built for this view's camera and content |
| `RenderArea::present(view/pass)` | declares the presentation | one presentation per area |
| `SceneView::setManipulator(...)` | swaps the input handler | the only input channel |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | Configuration completes before the first attach; no chain is built and no pipeline compiled before it. |
| C2 | A chain must be built for this view's camera and content; `setChain` does not check and the engine reports a shape mismatch. |
| C3 | `path` is what the chain is made of and `mode` is what ONE pass draws: a Deferred picture has no geometry pass, so a non-Lit mode on it is refused by the CHAIN (`PassChain::setShadingMode`) rather than repaired into a different picture. |
| C4 | One area has exactly one presentation; a host pass and the default chain never coexist. |
| C5 | Input goes through the view's one router: the active tool first, then the manipulator; there is no second route. |
| C6 | An attach that cannot be served is refused with a reason, never an exception; no device-count ceiling (the old four-device one retired with the reference backend). |
| C7 | A `ViewStyle` field is a fact ONE `PassDesc` carries (`program`, `state.polygonMode`, `state.cullMode`, `attachments.color`, `enabled`) and restates nothing else - no pass, no target, no program identity; a per-click choice is never a `PipelineRecipe` field. |
| C8 | A `PipelineRecipe` field decides which passes or targets exist, or states a fact on EVERY row (`layer_mask`); it is never restated on a live chain, and it is never edited per frame. |
| C9 | One area, one picture, one author: the viewer builds and rebuilds only the chain it holds, and only while the area presents its view or presents nothing. |
| C10 | A recipe change is a SCOPED REPLACE in the view's scope - the rows the new recipe no longer names are removed, the ones it still names are updated in place. A scoped upsert alone is not a rebuild (`T95`). |
| C11 | A picture background is stated only on the pass that clears the picture; a host chain or host main pass owns its clear policy and `RenderControl` never rewrites it when the theme changes. |
| C12 | The right-click menu is a generic `Menu` populated by the provider plus the framework action, with the host widget as its non-owning lifetime guard; the provider is called on the application thread per open, a right-drag stays navigation, focus loss clears a pending right press and a second popup is not opened. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | Configured before the attach = zero rebuilds; a recipe change after it = one chain build. |
| R2 | Setting the same `ViewerOptions` again is idempotent; no default chain while the host has declared a main pass. |
| R3 | Run-time switches (mode, the cull switch, the background colour, overlay visibility) rebuild nothing; a rebuild carries the run-time choices. |
| R4 | While the host has taken over, `Viewer` builds and declares nothing; `release(view)` hands the view back. |
| R5 | A tool claims only the buttons it handles, so navigation does not change when a tool is active; swapping the manipulator does not change it either. |
| R6 | A device-cap failure must carry a reason and must not escape to the event loop. |
| R7 | A style change never builds, never allocates and never draws; the differing fields are ONE plan (2.8), MAY be refused (the chain's own sentence, or a frame in flight) and then nothing was stated, and the caller requests the frame (`requestFrame()`). |
| R8 | The same recipe states nothing - including before the first attach, where the FIRST statement still builds because no chain exists; a rebuild keeps the pass rows and the pipelines keyed by them, and REMOVES the rows the new recipe does not name. |
| R9 | A recipe verb refused because a host owns the picture changes nothing and names the owner - the test is the view's live chain, including one adopted before the viewer's first build; a style verb answered through the host's chain does not write the viewer's style; `release(view)` is the way back. |
| R10 | `RenderControl` states `QPalette::Window` (linear light) as its viewer's background on construction and on `GuiApplication::theme_changed`, asking for a frame when the style lands; a picture the host owns is left alone. |
| R11 | A right-click opens the menu the provider populated (with product policy and command binding on its own entries) followed by `Fit to window`; right-drag still pans; an empty menu is never opened. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | One area draws one picture; a second presentation is refused and reported once. |
| N2 | A view adopts at most one chain; `setChain(nullptr)` takes the view out of the frame. |
| N3 | `Viewer` owns the request, not the presentation; `isActive()` reads the area, not a memory. |
| N4 | The engine knows neither views nor chains; a chain only borrows the engine and never extends its life. |
| N5 | `Presenting` ⟺ a frame is already in the surface; before that the area stays hidden. |
| N6 | The public surface has one configuration entry: `ViewerOptions` or `PassChain`, not both. |
| N7 | With no host request the default chain comes from `Viewer::takeArea()`; with a host main pass it is not built. |
| N8 | `ViewerOptions` states what the VIEWER can turn into a chain, not every field of `BuiltinPipelineDesc`: a field is a RECIPE field when one `PassDesc` cannot carry it (`path`, `shadows`, `samples`, the overlay existence bits, the off-screen sizes, `layer_mask`) and a STYLE field when it can (`mode`, overlay visibility). The rebuild a recipe choice asks for belongs to its command, and the button's checked state is that request (`isShadowsEnabled()` / `isAntiAliasingEnabled()`). A host that needs a chain the request cannot describe builds its own and adopts it. |
| N9 | The display request is two values split by what they own; `ViewerOptions` is the construction pair, with no live setter. |
| N10 | `style.mode != Lit => recipe.path == Forward`: an incoherent pair is ASKED about before anything is replaced - `BuiltinPipeline::canExpress(desc, mode)` for the description `setRecipe` is about to assemble, `PassChain::canExpress(mode)` for a live chain, one rule with two doors (2.9, T14) - and refused, never repaired into a picture the request does not describe. |
| N11 | A host chain adopted on the same view is not a takeover of the AREA, but it is not the viewer's chain either - whether it was adopted before or after the viewer's first build: the recipe verbs refuse, and the style verbs answer through it without writing the viewer's style. |
| N12 | The style is remembered independently of the recipe's existence bits: hiding an overlay survives a recipe that drops and then restores it, because the style is the memory (today the live chain carries that fact for exactly one rebuild). |
| N13 | A theme-driven background update follows `ownsPicture()` and only the default: a host picture's clear policy is not rewritten, and a background the host stated through `setStyle` (different from the last palette colour stated) survives theme changes; a refused style change leaves the previous background until the next theme change or rebuild states it again. |
| N14 | The view area holds no native menu construction of its own: `SurfaceWindow` builds one generic `Menu`, lets the product populate it, and adds only the framework action; `Menu` knows no command or policy. |

## 6. Caveats and Traps

### 6.1 A chain and its view must have the same shape

- How it fails: the chain was built for another camera or content, so the picture belongs to something else; each pass looks legal on its own and nothing downstream notices.
- How to detect it: the engine reports a shape mismatch; `PassChain::draws(scene)` says whether the chain draws this scene.
- How to prevent it: build the chain for this view before adopting it; never reuse a chain across views.

### 6.2 `initAsync()` is not background initialisation

- How it fails: assuming it pushes the device, session and pipeline onto a pool, and therefore changing the scene concurrently or waiting at the wrong moment.
- How to detect it: it is `co_return init()` and never suspends; `InitAsyncCompletesWithoutSuspending`.
- How to prevent it: treat `initAsync()` as the coroutine shape of a synchronous attach; assemble content after it returns.

### 6.3 A host pass and the default chain coexisting

- How it fails: one area with two pictures, and no correct answer for clearing or order.
- How to detect it: `Viewer::isActive()` is false and `takeArea()` does nothing.
- How to prevent it: the host declares its main pass with `surface()->present(pass)` first, or calls `release(view)` first.

### 6.4 The complexity of multi-pane / split spilling over

- How it fails: split views, PiP and focus routing pushed back into the framework, each adding a second answer for surface, input and clearing.
  Detection: an API such as `addView` / `setPaneRect` / `focusedView` appearing is the regression.
  Prevention: the app computes the rectangles, gives the pass its sub-viewports and decides the clearing — the framework only guarantees one picture per area.

### 6.5 A build recreates the objects its keys name

- How it fails: a recipe change (or a mode switch) allocates new targets and new program objects, so the backend compiles the same shader text and creates a new pipeline; the change looks free and costs milliseconds.
- How to detect it: the backend's `program_builds` / `pipeline_builds` counters (`ContentCaches`) grow on a switch that changed no text.
- How to prevent it: one built-in program object per text (`BuiltinShaders`), one registration scope per view for a rebuild, and a SCOPED REPLACE rather than a scoped upsert (`PlanScope::Replace`).

### 6.6 A request the picture cannot express

- How it fails: a caller states Deferred with a non-Lit mode and expects both; the recipe can build only one of the two, so a repaired picture is drawn while the request still reads the other.
- How to detect it: the request differs from the chain actually drawn. With this design that cannot happen, because the pair is refused instead.
- How to prevent it: state the pair the viewer can honour; the refusal names the path a mode needs, and the viewer asks before it replaces anything instead of building and then reporting.

### 6.7 A scoped apply is an upsert, so it is not a rebuild

- How it fails: a chain (or a viewer) restates its rows through a scoped plan, the engine updates the names it sees and leaves every other row of that scope alone - so a pass the new plan no longer names keeps running, keeps drawing, and keeps being found by `passByRole(role)`. A rebuild that passes the view's `PassScope` (2.6) loses the removal it used to get from `~PassChain`, and nobody sees the leftover pass until something asks the scope for its plan.
- How to detect it: compare `planFor(view)` with the recipe that was just stated - the extra name is the row that did not leave. `ADroppedPassLeavesNoRow` is the case.
- How to prevent it: state the scoped REPLACE (remove this owner's rows the plan does not name, then upsert) as the only way a recipe reaches the chain (`PlanScope::Replace`); never "clear the scope then apply", which removes the node identity the in-place update is for.

### 6.8 A host chain adopted before the viewer's first build

- How it fails: the host builds its own chain first (the demo's order: passes and pipeline, then the attach) and the viewer, which never built one, reads "no chain of mine" as "nothing taken over" - so a recipe verb rebuilds and replaces the host's picture, exactly what 2.7 forbids.
- How to detect it: `Viewer::ownsPicture()` answers false for any chain on the view that is not the viewer's, including the one adopted before its first build; `AHostChainAdoptedBeforeTheFirstBuildIsNotTheViewers` pins it.
- How to prevent it: compare the view's live chain, never only the chain the viewer remembers - the predicate `ownsPicture()` owns that comparison, and the recipe buttons ask it.

## 7. Rejected Options

| # | Rejected | Reason | ADR |
| --- | --- | --- | --- |
| D1 | Multi-pane / split in the framework | The complexity belongs to the business layer that needs it; the framework only guarantees one picture per area. | — |
| D2 | One process-wide session + one `SceneView` per document | Each 3D document carries its own `RenderControl` / device; the shared-session API no longer exists. | — |
| D3 | An independent widget per view | Reparenting the central area recreates the native window; one picture per area with page switching inside a container is simpler. | — |
| D4 | A host pass coexisting with the default chain | Two pictures in one area have no correct answer for clearing or order. | — |
| D5 | `setInputRouter` / `focusedView` multi-route input | Input has one channel, the manipulator, and after multi-pane went away there is no second destination. | — |
| D6 | Putting the recipe back into `SceneView::Options` | The recipe belongs to the chain and the view only adopts it; two configuration surfaces would fork. | — |
| D7 | Silently downgrading a Deferred request to Forward | It is the defect, not the cure: a picture drawn forward under a Deferred request is a request that disagrees with what is shown. The pair is refused instead, and the repair (`effectivePath`) is deleted (`B4`). | — |
| D8 | One `ViewerOptions` with a per-field patch rule | Every field needs a patch rule, the first structural field makes the ordinary case an exception, and "which fields are live" becomes an unwritten convention. | `../decisions/ADR-2026-12-03-the-display-is-one-recipe-and-one-style.md` |
| D9 | A static path-to-mode support table | A second answer to the chain's own rule, and one that has to be kept in step by hand: `PassChain::canExpress` answers it (`B5`). | `../decisions/ADR-2026-12-03-the-display-is-one-recipe-and-one-style.md` |
| D10 | A `PictureState` aggregate (request + effective path + capabilities) | Three owners and no invariant; `mode` is either a copy of the request or unused, and `State` already means the backend's render state. | `../decisions/ADR-2026-12-03-the-display-is-one-recipe-and-one-style.md` |
| D11 | One `ViewStyle` enum per combination | Combinatorial: shadows and samples multiply it, and a new axis renumbers it. | `../decisions/ADR-2026-12-03-the-display-is-one-recipe-and-one-style.md` |
| D12 | The command layer computing the rebuild/live split | The rule moves into every UI, and asking the chain by writing to it reports a diagnostic while the button is greyed - so the ASK (`PassChain::canExpress`) is the API, not a table. | `../decisions/ADR-2026-12-03-the-display-is-one-recipe-and-one-style.md` |
| D13 | Keeping `ViewerOptions` as a live setter over the pair | A third configuration surface that has to decide which half the caller changed, so the dispatch rule lands in the framework (`G7`); the aggregate stays an input (construction) and the two verbs are the live entries. | `../decisions/ADR-2026-12-03-the-display-is-one-recipe-and-one-style.md` |
| D14 | Keep `View3D::renderControl()` as the ability's payload | Commands depend on a QWidget and a headless picture cannot answer the ability; the payload contradicts the ability's contract (`G2` / `G14`). | `../decisions/ADR-2026-12-03-the-view-ability-answers-the-picture-request.md` |
| D15 | `View3D` exposes the request verbs itself | A second spelling of one request on the view; two implementations can disagree about the same picture (`G1`). | `../decisions/ADR-2026-12-03-the-view-ability-answers-the-picture-request.md` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | construction only assembles, the first turn attaches | `RenderControlTest.ConstructionOnlyComposesAndTheFirstTurnAttaches` |
| T2 | the control draws its own view by default; only a change of request rebuilds | `TheControlsSurfacePresentsItsOwnViewByDefault`, `ADeferredViewerRefusesANonLitModeAndKeepsItsPicture` |
| T3 | a rebuild replays the whole style | `ARebuildReplaysTheWholeStyleOnTheNewChain` |
| T4 | a host main pass takes over, releasing the view | `AHostPassTakesTheAreaAndTheViewerStandsDown`, `ReleasingTheViewTakesItOutOfTheArea` |
| T5 | input reaches the view, a drag keeps steering | `TheViewReceivesInputAndADragKeepsSteeringIt` |
| T6 | each document view has its own render area | `MeshStudioTest.EachDocumentViewOwnsItsOwnRenderArea` |
| T7 | one view with two panes: the target carries the view and the view answers which pane counts | `DocumentViewTest.AViewWithTwoPanesAnswersForTheOneTheUserWorkedInLast` |
| T8 | a style change never builds, allocates or draws; a refused one changes nothing | `AStyleChangeNeverBuilds`, `ARefusedStyleChangeChangesNothing` |
| T9 | the same recipe states nothing; a rebuild keeps its rows and pipelines | `TheSameRecipeBuildsNothing`, `ARebuildKeepsItsRowsAndPipelines` |
| T10 | a host's own picture is not replaced by a recipe verb (also when adopted before the first build), its mode does not rewrite the viewer's style, the recipe buttons are greyed while it owns the picture, and a host full-screen chain checks Lit while greying the non-Lit modes | `AHostPassTakesTheAreaAndTheViewerStandsDown`, `AHostChainAdoptedBeforeTheFirstBuildIsNotTheViewers`, `AppShellDisplayTest.ARecipeButtonIsGreyedWhileTheHostOwnsThePicture`, `AShadingCommandDrivesTheTargetViews3DArea` (host-chain block) |
| T11 | Deferred with a non-Lit mode is refused before anything is replaced | `APairThePictureCannotExpressIsRefused` |
| T12 | one recipe field per feature switch | `TheShadowsButtonRebuildsAndKeepsThePicture`, `TheAntiAliasingButtonGreysOnDeferred` |
| T13 | a recipe that drops a pass removes its row; the rows it keeps are the same nodes | `ADroppedPassLeavesNoRow` |
| T14 | the builder's answer for a description and the chain's answer for the picture it built agree, for every mode on both paths | `TheBuildersModeAnswerAgreesWithTheChainItBuilds` |
| T15 | a mode and the rows beside it are one statement; a row this chain does not state refuses the whole set | `AModeAndTheRowsBesideItAreOneStatement` |
| T16 | the samples ask agrees with what the build does, for both paths and both counts | `TheBuildersSamplesAnswerAgreesWithTheBuildItRefuses` |
| T17 | the 3D ability answers the request and a frame request; the widget is not part of it | `DocumentViewTest.The3DAreaIsAnAbilityInterface` (two panes), `AppShellDisplayTest` (commands drive the picture) |
| T18 | the backface-culling style field maps to the picture's geometry passes' `state.cullMode` (Back when true, reset when false) in the same one-plan diff and never builds | `RenderControlTest.AStyleCullSwitchStatesThePicturePassAndNeverBuilds`, `AppShellDisplayTest.TheBackfaceCullingCommandTogglesTheStyleAndNeverRebuilds` |
| T19 | the viewer keeps one ViewCube across recipe rebuilds and attaches its chrome only while the live pass is enabled and the picture is the viewer's | `RenderControlTest.TheViewerKeepsOneViewCubeAndGatesItsControlByLiveVisibility` |
| T20 | the background style lands on the clearing picture pass of both recipes (including the deferred composite form), and the view's background follows the window palette on open and on live theme changes while a host-stated colour is kept | `PassChainTest.ABackgroundStyleClearsThePicturePassOfBothRecipes`, `BrepStudioTest.TheViewBackgroundFollowsTheApplicationTheme`, `RenderControlTest.TheThemeBackgroundFollowsThemeAndKeepsAHostColour` |
| T21 | a right-click opens the provider's entries followed by `Fit to window`, the click point reaches the provider, and a chosen product action runs | `RenderControlTest.RightClickOpensTheMenuWithProductEntriesAndTheFrameworkAction`, `MeshStudioWorkbenchTest.TheViewportRightClickOffersTheSelectionCommandsAndFitToWindow` |

## 9. Status and Evolution

### 9.1 Current status

2026-12-27: `PipelineRecipe::view_cube_overlay` and `ViewStyle::show_view_cube` landed with the per-view ViewCube
composition in `Viewer` (§2.11, T19); the cube's HUD pass, hit table and input route are in `graphics-view-cube.md`.

2026-12-28: `ViewStyle::background` (and `PictureStyle::background`) landed for the picture's empty colour; `RenderControl`
states `QPalette::Window` and follows `GuiApplication::theme_changed` (§2.12, F10, T20). `VN_APPFW_PLUGIN_ABI_VERSION`
moves 58u -> 59u because `ViewerOptions` changed; every plugin is rebuilt.

2026-12-31: `RenderControl::setContextMenuProvider` landed: the area's right-click menu is a generic `Menu` the
product populates plus `Fit to window`, replacing the hard-coded one-action menu (§2.13, F11, T21). The new public
surface is additive (a non-virtual method and `Menu.hpp`); no existing layout or vtable changed.

F1-F9 are landed. The request is two values - a `PipelineRecipe` a change restates and a `ViewStyle` a change restates on one pass - and `ViewerOptions` is the construction pair with no live setter. `BuiltinPipeline::effectivePath` and `BuiltinPipelineDesc::mode` are gone, so a Deferred request carrying a non-Lit mode is REFUSED instead of built forward (`../decisions/ADR-2026-12-03-the-display-is-one-recipe-and-one-style.md`, batches `B1`-`B8`).
`Viewer` holds the chain it built (so `ownsPicture()` can answer "is the picture still mine"), and `SceneView` adopts it.
A follow-up batch (2026-12-03, after `B1`-`B8`) made the style statement one plan (2.8, `T15`) and moved the
coherence ask to the builder's side of the rule (2.9, `T14`); the deferred-AA gap is still backlog `S9`.
A further batch (2026-12-03) made `gui::View3D` answer the request (`viewer()`) and a frame request instead of handing
out the `RenderControl`; the display commands no longer name a widget
(`../decisions/ADR-2026-12-03-the-view-ability-answers-the-picture-request.md`, plugin ABI 20u).

### 9.2 Known gaps / backlog

- More than four 3D documents is no longer a ceiling; what remains is the cost (one device and one compiled pipeline set per document), tracked by S10b.
- Multiple windows (one top-level window per document) are outside this design.
- **A command finding its view**: dispatch resolves the target (`gui::resolveCommandTarget()`: the current document's view → its document) and carries it with the execution; there is no window-level `primaryRenderControl()` and no publish slot.
  A window shows one view at a time (tabs), and several 3D areas side by side are expressed by the view's panes.
- Per-instance attributes and GPU indirect are not in the render-view layer, see `../backlog/graphics.md`.

### 9.3 Compatibility / migration

The names are `PassChain` / `BuiltinPipelineDesc`, not `Pipeline` / `PipelineOptions`; `BuiltinPipeline` names the PRODUCT (the Forward / Deferred picture), not the chain and not a graphics-API pipeline state object.
There is no `RenderControl::present()`, no public `SceneView::removeWindowPass()`, no `setInputRouter` and no `focusedView`.
New code uses the interface of §4 only.
`ViewerOptions` is `{recipe, style}`: a read is `viewerOptions().recipe.path` / `.style.mode`, and a Deferred request carrying a non-Lit mode is a refusal instead of a forward build.
The aggregate has no live setter (`D13`): `setRecipe` / `setStyle` are the two live entries and the pair is stated at construction. `setShadingMode` keeps its name as the one-line `setStyle`; `setViewerOptions` is withdrawn. `BuiltinPipelineDesc::mode` and `BuiltinPipeline::effectivePath` are removed with it (`B4`), so a direct `BuiltinPipeline::build` caller states a coherent request too.
A host that read `viewerOptions().mode` while a HOST chain was live must read the chain's own `shadingMode()`: the viewer's stored style describes the picture it built, not the host's.
`gui::View3D` lost `renderControl() const` and gained `viewer()` + `requestFrame()`; every view that derives it is rebuilt (plugin ABI 20u). `RenderControl` keeps its request forwards for hosts that hold the widget; commands use the ability → `Viewer`. `ViewStyle` gains `cull_backfaces` (default false): a viewer that does not set it keeps the content's cull state (`CullMode` / `double_sided`). The graphics-side picture half is `PictureStyle` (`PassChain::style()` / `PassChain::restyle(PictureStyle, rows)`). 2026-12-27: `PipelineRecipe::view_cube_overlay` and `ViewStyle::show_view_cube` add fields to `ViewerOptions`; `Viewer` owns the per-view ViewCube and attaches its ViewNavigationChrome through `SceneView` (§2.11). `VN_APPFW_PLUGIN_ABI_VERSION` moves 57u -> 58u; every plugin is rebuilt. 2026-12-28: `ViewStyle::background` adds the picture background field to `ViewerOptions`; `RenderControl` states the palette window colour and follows `GuiApplication::theme_changed` (§2.12). `VN_APPFW_PLUGIN_ABI_VERSION` moves 58u -> 59u; every plugin is rebuilt.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/gui/RenderControl.hpp`
- `src/fw/appfw/sdk/vine/appfw/gui/Menu.hpp`, `src/fw/appfw/src/gui/Menu.cpp`, `src/fw/appfw/src/gui/SurfaceWindow.cpp` (the right-click menu of §2.13)
- `src/fw/appfw/sdk/vine/appfw/gui/Viewer.hpp`
- `src/fw/appfw/sdk/vine/appfw/gui/ViewerOptions.hpp`
- `src/viz/graphics/sdk/vine/graphics/SceneView.hpp`
- `src/viz/graphics/sdk/vine/graphics/PassChain.hpp`
- `src/viz/graphics/sdk/vine/graphics/RenderArea.hpp`

### 10.2 Documents and ADRs

- `appfw-render-surface.md`
- `appfw-startup-splash.md`
- `graphics-architecture.md`
- `ADR-2026-12-03-the-display-is-one-recipe-and-one-style.md`
- `ADR-2026-12-27-view-cube-is-navigation-chrome.md`
- `../backlog/graphics.md`

### 10.3 External material

- Host usage: `docs/guides/render-views.md`
- The reference picking implementation: `src/apps/meshstudio/plugins/meshstudio/src/MeshRenderView.hpp`
