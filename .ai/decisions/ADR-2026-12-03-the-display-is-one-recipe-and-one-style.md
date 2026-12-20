# ADR-2026-12-03: a display request is one recipe and one style

- Status: accepted and **implemented** (2026-12-03, batches `B1`-`B8`; see "Implementation status").
- Date: 2026-12-03
- Revised (2026-12-03, the same day, before any implementation): the split is founded on WHAT A VALUE OWNS - the axis
  every peer draws - and "a change costs a build" is its corollary, not its axiom. See "What the field does".
- Related: `../design/appfw-render-view.md` §2.5 / §2.6 / §2.7, §5, §9.3; `../design/appfw-ribbon.md`; `../design/graphics-rendering.md` §2.7 / §2.17; `../backlog/graphics.md` (`S8`, `S9`, `T93`, `T94`, `T95`).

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

7. **The one host that toggles an overlay pays a rebuild for it.** `src/apps/meshstudio/plugins/meshstudio/src/ModelRenderView.hpp`
   turns the frame-rate readout on with a read-modify-write of the whole request, and the comment right above the call
   says the show/hide is the zero-rebuild switch (`PassChain::setPassEnabled`) - so the statement that means "one leaf
   pass changes one flag" re-registers the whole picture. That is the aggregate setter's cost, measured on the one
   consumer this tree has.

**What the vocabulary already says.** `ShadingPath.hpp` calls the path an OPTION and says the other things a host wants
(shadows, screen-space effects) are ORTHOGONAL to it; `ADR-2026-12-02-builtin-pipeline-is-a-recipe` separated the
request value from the live chain and named the recipe; `PassChain::setPassEnabled`'s contract states that which passes
are structural is the RECIPE's answer. The split below is the missing half of that same division.

**What the field does, and the axis it splits on.** Every mature renderer keeps these two apart, and the axis it
splits on is WHAT THE VALUE OWNS and HOW LONG IT LIVES - never "does applying it reallocate":

| Peer | The structure/allocation side | The per-view presentation side | Why the line is there |
|---|---|---|---|
| Vulkan / D3D12 / Metal | pipeline state object (immutable) | dynamic state | does the value enter the pipeline's identity |
| Filament | `RenderTarget` (allocation, sample count) | `View` (per-view render settings) | which object the value describes |
| Unreal | project renderer settings (forward / deferred), the render-target pool | `FEngineShowFlags` - per view, per click, **Shadows and Anti-Aliasing included** | project vs view |
| Hydra | delegate render settings | `HdRenderPassState` | delegate vs pass |
| Blender | the off-screen target | `View3DShading` (a STRUCT: type + colour + lighting + shadow + cavity) | target vs view |
| Godot | `Viewport.msaa_3d` (reallocates the viewport's attachments) | `Environment`, `debug_draw` | viewport vs environment |
| three.js | `new WebGLRenderer({ antialias })` (construction) | `renderer.shadowMap.enabled` (flipped per click) | construction vs runtime |
| Vine | which passes and targets the chain is made of | what one pass draws | one `PassDesc` vs the chain |

Three lessons follow, and the last two are what this ADR is for:

1. **A presentation value is a STRUCT of independent fields, never an enum per combination.** Every peer's
   presentation half is a struct or a flag set, and none of them lists `Deferred + Flat` as one enumerator (`D11`).
2. **A per-click toggle that still reallocates is fixed on the PASS side, not by moving the value into the other
   type.** Unreal flips Shadows per click because its frame graph is fixed and its passes read a show flag; Vine
   builds the shadow pass only when the picture shows shadows, so the same switch is structural here. The answer to
   "this toggle must stop rebuilding" is therefore a `PassDesc` field the pass reads - not a promotion of the setting
   into the presentation type, because a setting's owner does not change just because applying it became cheap.
3. **Peers DEGRADE a contradictory request silently; Vine REFUSES it.** Godot ignores `msaa_3d` where the path cannot
   sample it, and three.js ignores unsupported combinations. Vine's refusal is a deliberate deviation (`G4` / `G6`),
   taken because a request that disagrees with the picture is exactly the defect class this ADR exists to delete.
   The deviation is stated, not implied.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep one `ViewerOptions` and diff it field by field, patching what can be patched | One type; "only the changed field" reads literally | Every field needs a patch rule; the first genuinely structural field makes the ordinary case an exception; the rule set grows in the framework (`G7`), and "which fields are live" stays an unwritten convention (`G4`) |
| B. Two values split by what they own: `PipelineRecipe` (which passes and targets the chain is made of) and `ViewStyle` (what one pass draws), with the aggregate kept for CONSTRUCTION only (chosen) | The split is the one every peer draws (see the table above), and "a click cannot allocate" falls out of it as a consequence; the coherence refusal deletes the effective-path repair, the UI's exclusion rule and the "request disagrees with the picture" class | One more type to learn; a caller must pick the half it edits (defaults plus the ribbon cover the common case); a public break (pre-release) |
| C. One `ViewStyle` enum listing every combination (`ForwardLit`, `ForwardFlat`, ..., `DeferredLit`) | One value, one setter | Combinatorial: shadows and samples multiply it again, and a new axis renumbers the enum (`G1` / `G8`) |
| D. Publish a static "which path supports which mode" table | The UI can answer without the chain | It is a second answer to the rule the chain already enforces, and it has to be kept in step by hand; the ASK (`PassChain::canExpress`) is what the UI actually needs (`D9`) |
| E. A `PictureState` value aggregating the request, the effective path, the mode and two capability flags | One call answers everything | A type with three owners and no invariant: its fields belong to `Viewer`, `BuiltinPipeline` and `PassChain`, so it cannot keep any of them true; `mode` is either a copy of the request or unused, and `State` already means the backend's render state in this corpus (`G1` / `G6` / `G8`) |
| F. Keep the command layer computing the cost | No new API | The rule moves to every UI that ships these buttons, and `availability()` must learn that it may not ask the chain by writing to it (that reports a diagnostic while the button is greyed) |
| G. One type, one verb, the viewer diffs the row set | One concept and no choice for the caller | The caller cannot tell a cheap statement from an allocating one, so "a click never allocates" stops being a guarantee and becomes a property of today's implementation - exactly what `G9` says will drift |

## Decision

**One request, split by what it owns.**

This is `G14`: a boundary is drawn by what a value OWNS and how long it lives, never by what applying it costs - so
the cost of each change is stated below as a consequence of the split, not as the reason for it.

**The rule, and it is checkable.** A `ViewStyle` field is a fact ONE `PassDesc` carries (`program_override`,
`polygon_mode`, `enabled`). Every other field is a `PipelineRecipe` field: which rows exist, which targets exist and
what shape they are, and any fact stated on EVERY row (`layer_mask`). "A style change cannot allocate" is then a
corollary of the mechanism instead of a promise about today's implementation, which is what lets the line survive a new
path, a new overlay or a new platform (`G9`) - and what a script can check: every `ViewStyle` field names a `PassDesc`
member, and every `PipelineRecipe` field names a `BuiltinPipelineDesc` member that is NOT one.

| Concept | Type | Peer analogue | Owns | A change |
|---|---|---|---|---|
| Recipe | `PipelineRecipe` | `RenderTarget` + the frame-graph description | which passes exist, which targets exist and their shape, `layer_mask` | re-assembles the chain: rows and targets restated, possibly allocated |
| Style | `ViewStyle` | `View` / `FEngineShowFlags` / `View3DShading` | `mode` (with its polygon mode) and which declared overlays SHOW | ONE row's declaration diff; never allocates |
| Construction | `ViewerOptions` | `FSceneViewInitOptions` | the pair `{recipe, style}` | nothing live: an input, not a setter |

**Two live verbs; the aggregate has no setter (`D13`).**

- `Viewer::setStyle(const ViewStyle&)` - compared with the style the live chain was built from; a difference is ONE
  declaration diff per field (the picture pass' override and polygon mode, one overlay's `enabled`). It never builds
  and never allocates, and it CAN be refused: the chain refuses a mode a full-screen picture cannot express, and a
  shape change landing inside a frame is refused like every other (`graphics-threading.md` 2.12 / C20). The outcome
  says which, carrying the chain's own sentence.
- `Viewer::setRecipe(const PipelineRecipe&)` - validated first (the current style must be expressible by the chain the
  recipe describes, asked through `PassChain::canExpress`), then ONE scoped replace in the VIEW's scope, then the
  current style replayed. An equal recipe states nothing. A refusal changes nothing.
- Construction states both at once, before a picture exists; nothing is diffed there because nothing is there yet.
- `Viewer::setShadingMode(mode)` stays as the one-line convenience: `setStyle` with `mode` replaced.

**Invariants.**

1. **Coherence, refused not repaired.** `style.mode != Lit` needs a picture pass with geometry, so `recipe.path` must be
   `Forward`. The viewer ASKS before it replaces anything (`PassChain::canExpress`), refuses with the chain's own
   sentence, and leaves request, chain and style as they were. Nothing is built "forward" on behalf of a Deferred
   request: `BuiltinPipeline::effectivePath` and `BuiltinPipelineDesc::mode` are DELETED (`B4`), so there is no second
   answer left to disagree with.
2. **Ownership.** The viewer builds, declares and rebuilds only while the picture is its own: nothing presented yet,
   or the area presents this view AND the view's chain is the one the viewer holds. A host's main pass
   (`area()->present(pass)`) or a host's own chain (`view()->setChain(chain)`) ends that; the recipe verbs refuse with
   one sentence and change nothing.
3. **The chain is the truth about the picture; the value is the truth about the request.** A style verb answered
   through a chain the viewer did not build does NOT write the viewer's style - the host's picture is the host's - and a
   checked state reads the LIVE CHAIN (`shadingMode()`), falling back to the request only while no chain exists. That is
   what stops a stored request from describing a picture it does not describe (fact 6).
4. **Idempotence and one scope.** The same recipe states nothing; the same style restates one diff. A recipe change is a
   SCOPED REPLACE in the view's scope - the rows it no longer names are REMOVED, the ones it still names are updated in
   place - so a rebuild keeps every node, and therefore every backend state keyed by it (`T94`); a scoped UPSERT alone
   would leave the dropped pass running (`T95`). `~SceneView` takes the scope's rows back.
5. **Refusal changes nothing.** Request, chain and style stay what they were.
6. **The style is remembered independently of the recipe's existence bits.** Hiding an overlay survives a recipe that
   drops and then restores that overlay, because the style is the memory - not the live chain, which is what carries the
   fact for exactly one rebuild today.

**Command layer.** Two families, one virtual each: `StyleCommand::choose(ViewStyle&, StyleOutcome&)` and
`RecipeCommand::choose(PipelineRecipe&, RecipeOutcome&)`. Both carry an OUTCOME, because either change can be refused
(the chain's sentence, or a frame in flight) and the button must say so. The Render tab's commands are one `choose`
each; `PlannedFeatureCommand` and `RenderPipelineCommand::Dimension` are deleted. Availability is ASKED, not restated:
"the viewer owns this picture" and "the live chain can express this mode" (`PassChain::canExpress`). The ribbon's
two-group exclusion then falls out of the facts - on a Deferred recipe the chain has no geometry picture pass, so the
mode commands are unavailable with the library's own sentence - and no graphics rule is left in `app_shell`.

**S8 / S9.** `PipelineRecipe::shadows` (default `true`, matching `BuiltinPipelineDesc::shadows`) and
`PipelineRecipe::samples` (default 1, the device semantics) plus one `RecipeCommand` each: `choose` flips the field,
the framework replaces the chain once, and the checked state is the request. Both are recipe fields for the reason the
rule gives - a shadow map is a declared INPUT of the pass that samples it, and a sample count is the picture target's
SHAPE. Sample-count device limits stay the build's refusal; the UI does not duplicate that check.

## Consequences

- Good: a per-click choice has no allocation path, and the reason is a mechanism rather than a measurement, so the
  guarantee survives a new path, a new overlay or a new platform (`G9`).
- Good: `Deferred + Flat` becomes unrepresentable, and the repair that used to make it silently forward
  (`effectivePath`, `BuiltinPipelineDesc::mode`) is DELETED rather than given a second owner.
- Good: a rebuild restates the view's scope (rows and pipelines kept) and a built-in program text has one object, so a
  recipe change diffs instead of recompiling (`T93` / `T94`, with `T95` for the removal half).
- Good: a host's chain is no longer silently replaced by a viewer that has been taken over, and a host's mode switch
  no longer rewrites the viewer's request.
- Good: the tree's one overlay toggle (`ModelRenderView`'s FPS readout) stops rebuilding the picture.
- Cost: a public break (pre-release). `ViewerOptions` becomes a construction pair `{recipe, style}`; every live change
  goes through the two verbs; `BuiltinPipelineDesc::mode` and `BuiltinPipeline::effectivePath` are removed.
- Cost: two shapes a caller must learn, and the ribbon must pick the right verb per button - which it already does: a
  mode is a feature of the picture, a path is what the picture is made of.
- Cost: three behaviours pinned by tests change - `RenderControlTest.ADeferredViewerSwitchesChainOnlyWhenTheRequestNeedsIt`
  (a Deferred + Unlit statement becomes a refusal), `ARebuildCarriesTheLiveChainsRuntimeChoices` (the whole style is
  replayed, instead of the two overlay flags being carried by hand), and `AppShellDisplayTest`'s host-chain case (the
  mode switch stays and no longer rewrites the request; a recipe command there is refused). Each is rewritten with the
  new rule, not deleted.
- Cost (accepted, `G8` stated): `setStyle` ships with the fields that have a UI today (the mode and the two overlay
  visibilities). A new live field arrives with its own consumer, one line each - and the gate refuses one that names no
  `PassDesc` member.
- Trigger (when to reopen): a product needs a per-click toggle that TODAY is structural (`shadows`, `samples`,
  `layer_mask`) to stop reallocating. The answer is the pass-side one every peer uses - the pass carries a show flag its
  fragment stage reads (Unreal's show flags; Filament's `View` settings reaching a pass) - NOT a promotion of the field
  into `ViewStyle`: a setting's owner does not change because applying it became cheap.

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
  compile - and therefore the one-object-per-text fix must be PROCESS-wide, not per engine.
- `SessionShape.cpp` - a scoped `applyPlan` never removes ("ONLY THE WHOLE-SESSION FORM REMOVES"), which is why the
  rebuild's removal currently rides on `~PassChain`; with the view as `owner` that half is gone (`T95`).
- `PassChain.cpp` - the chain is its own scope unless one is given, and `~PassChain` clears only what it owns.
- `PassDesc.hpp` - `program_override` / `polygon_mode` / `enabled` are the three fields a style statement writes;
  `layer_mask` is on every row, which is why it is a recipe field.
- `ModelRenderView.hpp` - the read-modify-write that rebuilds the chain to show one overlay.
- `ShadingModeCommands.cpp` - the refusal that restates the forward rule; `AppShellDisplayTest.cpp` - the host-chain
  rule the commands are documented to honour.
- `appfw-render-view.md` §2.2 and §5.2 - the goal "a run-time switch rebuilds nothing" and the requirement "setting
  the same `ViewerOptions` again is idempotent", neither met today.

## Implementation status (landed, 2026-12-03)

All eight batches are in, each with its own test:

1. **`B1` - one object per built-in program text** (was `T93`). Each factory in `BuiltinShaders.cpp` holds its own
   `static const` handle, so the backend's description-pointer cache is hit on every later build and mode switch;
   `fullscreenCopyProgram` keys on (attachment, channels). Pinned by
   `EmbeddedShadersTest.EveryBuiltInProgramIsOneObjectPerText` (identity, and that a different statement is still a
   different program).
2. **`B2` - a scoped replace** (was `T95`). `PlanScope { Merge, Replace }` on `applyPlan(plan, owner, scope)`; phase 1
   removes the owner's unnamed rows only under `Replace`. `PassChain`'s commit states its whole row set, so it passes
   `Replace`. Pinned by `PlanTest.AScopedReplaceDropsTheRowsItNoLongerStatesAndOnlyThose`.
3. **`B3` - the view's scope for a rebuild** (was `T94`). The viewer builds with the VIEW as `owner`, so rows restate
   in place and a removed pass leaves; `~SceneView` takes the scope's rows back. **Deviation from the plan**: the
   builder still assembles a NEW chain object in that scope instead of restating into the one the viewer held. The
   observable contract is the same (the engine updates (owner, name) in place and `Replace` removes the rest), and it
   keeps one builder; what it gives up is chain-identity, which nothing reads.
4. **`B4` - the repair deleted**. `BuiltinPipeline::effectivePath` and `BuiltinPipelineDesc::mode` are gone; the pass
   set follows recipe fields only, so a chain styled Unlit keeps the shadow pass its recipe declared (the waste is
   documented where `shadows` is). Tests: `ADeferredPictureRefusesANonLitModeAndKeepsItsChain`,
   `AShadowPassFollowsTheRecipeAndNotTheShadingMode`.
5. **`B5` - `ViewStyle` + `setStyle` + `PassChain::canExpress`.** A style change is one declaration diff per field and
   can be refused; `canExpress` is the ask `setShadingMode` answered by writing.
6. **`B6` - `PipelineRecipe` + `setRecipe`**, `ViewerOptions` as the construction pair with no live setter. The pair is
   validated before anything is replaced, so a Deferred recipe with a non-Lit style is refused and changes nothing
   (`RenderControlTest.ADeferredViewerRefusesANonLitModeAndKeepsItsPicture`).
7. **`B7` - ownership and truth.** The recipe verbs refuse while a host presents its own pass or holds its own chain;
   a style verb through a host chain answers without writing the viewer's style; a checked state reads the live chain
   and falls back to the request.
8. **`B8` - the command layer.** `StyleCommand` / `RecipeCommand` carry one `choose` each and an outcome; availability
   asks the live chain (`PassChain::canExpress`) and the field's own precondition; `PlannedFeatureCommand` and
   `RenderPipelineCommand::Dimension` are deleted, and `toggle_shadows` / `toggle_anti_aliasing` are real. Pinned by
   `AppShellDisplayTest.ThePipelineAndItsFeaturesAreSeparateSwitches`.

Documents that moved with it: `appfw-render-view.md` (§2.1-2.7, F1-F9, C1-C10, R1-R9, N9-N13, D7-D13, T1-T13, §9),
`graphics-architecture.md` (the `effectivePath` row), `graphics-rendering.md` (the forward-build sentence),
`appfw-ribbon.md` and `docs/guides/graphics.md` (the two command families). Backlog `T93` / `T94` / `T95` and `S8` are
closed; `S9` is down to the Deferred edge-smoothing question.
