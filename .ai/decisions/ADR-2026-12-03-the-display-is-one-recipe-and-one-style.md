# ADR-2026-12-03: a display request is one recipe and one style

- Status: accepted (2026-12-03). **Not implemented**: the landing is staged as `B1`-`B7` in "Implementation status".
- Date: 2026-12-03
- Related: `../design/appfw-render-view.md` §2.5 / §2.6 / §2.7, §5, §9.3; `../design/appfw-ribbon.md`; `../design/graphics-rendering.md` §2.7 / §2.17; `../backlog/graphics.md` (`S8`, `S9`, `T93`, `T94`).

## Background

`ViewerOptions` (`src/fw/appfw/sdk/vine/appfw/gui/ViewerOptions.hpp`) is the one value a host hands the render-view
layer, and its own two `@details` blocks already state that it mixes two costs: "CHANGING IT REBUILDS ... What costs
nothing is a mode the built chain can express and the visibility of an overlay it has". One type, two lifetimes, and a
reader cannot tell a click from a project setting without reading a paragraph.

Six facts make the cost of that mixing visible:

1. **The rule lives in four places and they can disagree.** `BuiltinPipeline::effectivePath` (a non-Lit mode with
   Deferred builds forward), `PassChain::setShadingMode` (a mode needs a `DrawKind::Scene` picture pass),
   `Viewer::setShadingMode` (compares the two effective paths to choose live switch against rebuild), and
   `RenderPipelineCommand::availability` / `execute` (`src/plugins/app_shell/src/commands/ShadingModeCommands.cpp`,
   which refuses every mode while the requested path is Deferred). The fourth is the UI restating the first: `G1` (one
   fact, one owner) and `G7` (the rule pushed into every shell that ships buttons).

2. **`setViewerOptions` rebuilds unconditionally.** `Viewer::setViewerOptions` assigns the request and calls
   `buildPipeline()`; stating the same request again still pays a build, so `appfw-render-view.md` §5.2's "setting the
   same `ViewerOptions` again is idempotent" is a requirement the code does not meet.

3. **A rebuild is a NEW registration scope, not a restated one.** `Viewer::buildPipeline` calls
   `BuiltinPipeline::build(engine, pipeline_options)` without the `owner` argument, so the chain is its own scope. The
   build's own contract says the opposite for a rebuild ("a host that replaces a view's chain passes the VIEW as
   `owner` ... Without an owner the chain is its own scope - right for a one-off chain, wrong for a rebuild"), and
   `SceneView::~SceneView` already takes a view-scoped chain's rows back.

4. **A recipe change recompiles identical shader text.** `makeProgram` (`src/viz/graphics/src/BuiltinShaders.cpp`)
   creates a new `ShaderProgram` on every call, `ShaderProgram` takes a new `ProgramId` from `ContentRegistry`
   (`src/viz/graphics/src/ShaderProgram.cpp`), and the Vulkan backend keys its program cache by the description
   pointer (`ProgramKey` in `src/plugins/gfx_backend_vk/src/internal/ContentCaches.cpp`).
   `PassChain::setShadingMode` calls `flatForwardProgram()` / `unlitForwardProgram()` / `normalsForwardProgram()` per
   switch and the builder calls `forwardProgram()` per build, so even the "zero rebuild" mode switch recompiles.

5. **A viewer that has been taken over still rebuilds.** When a host declares its own main pass, `Viewer::isActive()`
   is false but `setViewerOptions` builds anyway and adopts the new chain on the view - the viewer takes the picture
   back (`G1`: two answers for "whose picture is this").

6. **A host's chain is mutated by a request that no longer describes it.** `tests/test_gui/AppShellDisplayTest.cpp`
   pins the rule "a chain someone else built is theirs to manage: the command only asks whether that chain can change
   its mode; it does not rebuild on the host's behalf", and `Viewer::setShadingMode` writes `d->options.mode` in its
   cheap path even then, so the recorded request stops describing the picture.

**What the vocabulary already says.** `ShadingPath.hpp` calls the path an OPTION and says the other things a host wants
(shadows, screen-space effects) are ORTHOGONAL to it; `ADR-2026-12-02-builtin-pipeline-is-a-recipe` separated the
request value from the live chain and named the recipe; `PassChain::setPassEnabled`'s contract states that which passes
are structural is the RECIPE's answer. The split below is the missing half of that same division.

**What the field does.** Every mature renderer keeps these two apart: Unreal's project-level renderer (forward /
deferred) against `FEngineShowFlags` (per view, per click); Hydra's render settings against `HdRenderPassState`;
Blender's `View3DShading.type` against the Workbench switches; Godot's viewport MSAA against `Environment` /
`debug_draw`; three.js' `antialias` at renderer construction against `shadowMap.enabled`; Filament's `RenderTarget`
against its `View` settings; and, at the API floor, an immutable pipeline state object against dynamic state. None of
them offers "deferred" and "flat shading" as two peers of one per-view toggle group, which is exactly the shape the
Render tab has today.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep one `ViewerOptions` and diff it field by field, patching what can be patched | One type; "only the changed field" reads literally | Every field needs a patch rule; the first genuinely structural field makes the ordinary case an exception; the rule set grows in the framework (`G7`), and "which fields are live" stays an unwritten convention (`G4`) |
| B. Two values with a cost each: `PipelineRecipe` (a change builds) and `ViewStyle` (a change never builds), with `ViewerOptions` as their snapshot (chosen) | The cost is a property of the type, so a per-click choice cannot accidentally build; `mode != Lit => path == Forward` makes the request coherent, which deletes the effective-path field, the UI's exclusion rule and the "request disagrees with the picture" class | One more type to learn; a caller must pick the half it edits (defaults plus the ribbon cover the common case); a public break (pre-release) |
| C. One `ViewStyle` enum listing every combination (`ForwardLit`, `ForwardFlat`, ..., `DeferredLit`) | One value, one setter | Combinatorial: shadows and samples multiply it again, and a new axis renumbers the enum (`G1` / `G8`) |
| D. Publish a static "which path supports which mode" table | The UI can answer without the chain | It is a second answer to `effectivePath`, and it is wrong: `Deferred + Flat` is legal (it builds forward) |
| E. A `PictureState` value aggregating the request, the effective path, the mode and two capability flags | One call answers everything | A type with three owners and no invariant: its fields belong to `Viewer`, `BuiltinPipeline` and `PassChain`, so it cannot keep any of them true; `mode` is either a copy of the request or unused, and `State` already means the backend's render state in this corpus (`G1` / `G6` / `G8`) |
| F. Keep the command layer computing the cost | No new API | The rule moves to every UI that ships these buttons, and `availability()` must learn that it may not ask the chain by writing to it (that reports a diagnostic while the button is greyed) |

## Decision

**One request, split by what a change costs.**

| Concept | Type | A change to it | Owns |
|---|---|---|---|
| Recipe | `PipelineRecipe` | one chain build | what passes exist: `path`, `shadows`, `samples`, `offscreen_width` / `offscreen_height`, `layer_mask`, which overlays EXIST |
| Style | `ViewStyle` | never builds | what the picture MEANS and which declared overlays SHOW: `mode`, overlay visibility (later: exposure, a grid, a section plane) |
| Snapshot | `ViewerOptions` | one call = one configuration | the pair `{recipe, style}`, for construction and presets |

**Three verbs, each stating its cost.**

- `Viewer::setStyle(const ViewStyle&)` - one restate on the live chain: the mode override, its polygon mode and every
  overlay's enabled flag in ONE declaration diff. Never builds. With no chain yet (nothing draws) it only stores the
  style for the first build.
- `Viewer::setRecipe(const PipelineRecipe&)` - compared with the realized recipe: equal states nothing; otherwise ONE
  `BuiltinPipeline::build` + `apply` in the VIEW's scope, and the current style is replayed on the new chain. A refusal
  leaves request, chain and style unchanged.
- `Viewer::setViewerOptions(const ViewerOptions&)` - a recipe difference goes to `setRecipe` (with the new style), an
  equal recipe goes to `setStyle`. This is the construction and preset entry.
- `Viewer::setShadingMode(mode)` stays as the one-line convenience: `setStyle` with `mode` replaced.

**Invariants.**

1. **Coherence.** A request is never incoherent: `style.mode != Lit => recipe.path == Forward`. Stating Deferred while
   a non-Lit mode is current is REFUSED with the reason, and stating a non-Lit mode on a chain whose picture pass draws
   no geometry is refused with the same sentence (through `PassChain::setShadingMode`'s existing rule).
   `effectivePath` stays in the graphics layer as the recipe's answer for a direct `BuiltinPipelineDesc` caller; the
   viewer does not need it, because it never stores an incoherent request.
2. **Ownership.** The viewer builds, declares and rebuilds only while the picture is its own: nothing is presented
   yet, or the area presents this view AND the chain on it is the one the viewer adopted. A host's main pass
   (`area()->present(pass)`) or a host's own chain (`view()->setChain(chain)`) ends that; the recipe verbs refuse with
   one sentence and change nothing, and the style verbs keep answering through the live chain.
3. **Idempotence.** The same recipe states nothing (`operator==`); the same style restates one declaration diff. The
   FIRST statement still builds, because there is no chain yet - idempotence is about the realized picture, not about
   the value.
4. **One scope.** A rebuild passes the VIEW as `owner`, so same-named rows are updated in place (the node and
   everything the backend keyed by it survives) and `~SceneView` takes them back.
5. **Refusal changes nothing.** Request, chain and style stay what they were.

**Command layer.** Two families, one virtual each: `StyleCommand::choose(ViewStyle&)` and
`RecipeCommand::choose(PipelineRecipe&)`. The Render tab's commands are one `choose` each; `PlannedFeatureCommand`
and `RenderPipelineCommand::Dimension` are deleted. Availability is asked, not restated: "the viewer owns this
picture" and "the live chain can express a mode" (the rule `setShadingMode` enforces, asked without writing). The
ribbon's two-group exclusion then falls out of the facts - on a Deferred recipe the chain has no geometry picture
pass, so the mode commands are unavailable with the library's own sentence - and no graphics rule is left in
`app_shell`.

**S8 / S9.** `PipelineRecipe::shadows` (default `true`, matching `BuiltinPipelineDesc::shadows`) and
`PipelineRecipe::samples` (default 1, the device semantics) plus one `RecipeCommand` each: `choose` flips the field,
the framework builds once, and the checked state is the request. Sample-count device limits stay the build's refusal;
the UI does not duplicate that check.

## Consequences

- Good: a per-click choice cannot build, because it has no build path. "Does one property rebuild everything" stops
  being a tuning problem and becomes a type boundary.
- Good: `Deferred + Flat` becomes unrepresentable in the viewer, so the effective-path field, the "which of the two
  facts do I read" question and the ribbon's exclusion rule all disappear, and a checked state can no longer disagree
  with the picture.
- Good: a rebuild is a restate in the view's scope and a built-in program text has one object, so a recipe change
  diffs instead of recompiling (`T93` / `T94` are the two prerequisites).
- Good: a host's chain is no longer silently replaced by a viewer that has been taken over, and a host's mode switch
  no longer rewrites the viewer's request.
- Cost: a public break (pre-release). `ViewerOptions` becomes `{recipe, style}`, and every `viewerOptions().path` /
  `.mode` read becomes `.recipe.path` / `.style.mode`.
- Cost: three behaviours pinned by tests change - `RenderControlTest.ADeferredViewerSwitchesChainOnlyWhenTheRequestNeedsIt`
  (a Deferred + Unlit statement becomes a refusal), `ARebuildCarriesTheLiveChainsRuntimeChoices` (the whole style is
  replayed, instead of the two overlay flags being carried by hand), and `AppShellDisplayTest`'s host-chain case (the
  mode switch stays; a recipe command there is refused). Each is rewritten with the new rule, not deleted.
- Cost (accepted, `G8` stated): `setStyle` ships with the fields that have a UI today (the mode and the two overlay
  visibilities). A new live field arrives with its own consumer, one line each.
- Trigger (when to reopen): a product wants `path` or `samples` changed per FRAME or per camera rather than per view
  configuration. That would move the field into the style half and would need the recipe to be expressible as a live
  restate, which today it is not.

## Evidence

- `ViewerOptions.hpp` - both `@details` blocks state the two costs; the type has no `operator==`.
- `Viewer.cpp` - `setViewerOptions` assigns then always builds; `buildPipeline` builds without `owner`;
  `setShadingMode` compares effective paths and records `d->options.mode` on the cheap path; `isActive` reads
  `presentedView()`.
- `BuiltinPipeline.cpp` - `build` applies then refuses a mode the picture cannot express; `effectivePath` is the
  request-to-path rule.
- `PassChain.cpp` - `setShadingMode` refuses a full-screen picture pass and reports once; `scope_` is the registration
  scope and `scope_owned_` decides who clears it.
- `SceneView.cpp` - `~SceneView` clears the rows a chain stated in the view's scope.
- `BuiltinShaders.cpp` - `makeProgram` has no cache; `ShaderProgram.cpp` - each program takes a new `ProgramId`.
- `ContentCaches.cpp` - `ProgramKey` is the description pointer plus the variant, so a new program object is a new
  compile.
- `ShadingModeCommands.cpp` - the refusal that restates the forward rule; `AppShellDisplayTest.cpp` - the host-chain
  rule the commands are documented to honour.
- `appfw-render-view.md` §2.2 and §5.2 - the goal "a run-time switch rebuilds nothing" and the requirement "setting
  the same `ViewerOptions` again is idempotent", neither met today.

## Implementation status

Not started (2026-12-03). The batches are ordered so each one is independently testable and the cost claims are
measured before the public API moves.

1. **B1 - stable built-in programs** (`T93`). One object per built-in program text. Acceptance: switching a mode twice
   leaves the backend's `program_builds` unchanged; a build adds only the programs it newly names.
2. **B2 - a rebuild restates the view's scope** (`T94`). The viewer passes the view as `owner`; `SceneView::setChain`
   takes the scope's rows back when a different chain replaces them. Acceptance: a recipe change keeps the pass rows
   and adds no `pipeline_builds`.
3. **B3 - `ViewStyle` + `setStyle`**, replayed on every build. Acceptance: a style change never builds; a rebuild
   carries the mode and the overlay visibilities together (`ARebuildCarriesTheLiveChainsRuntimeChoices` rewritten).
4. **B4 - `PipelineRecipe` + `setRecipe` + coherence**; `ViewerOptions` becomes the snapshot and `setViewerOptions`
   diffs. Acceptance: idempotence including before the first attach; `Deferred + Flat` refused; a refusal changes
   nothing.
5. **B5 - ownership**. The recipe verbs refuse while a host presents its own pass or adopted its own chain; the style
   verbs keep working through the live chain. Acceptance: `AHostPassTakesTheAreaAndTheViewerStandsDown` and the
   `AppShellDisplayTest` host-chain case, extended.
6. **B6 - the command layer** (`StyleCommand` / `RecipeCommand`), then **B7 - `S8` and `S9`**, one `choose` each.

Documentation to update as each batch lands: `appfw-render-view.md` (the feature statuses F7-F9),
`../design/appfw-ribbon.md` (the Render tab's two command families), `../design/graphics-rendering.md` (`shadows` /
`samples` reachable through the viewer), `docs/guides/graphics.md` (the Render tab's behaviour).
