# Review 60 — graphics module: elegance, conventions, clarity, maintainability and extensibility

Dated: 2026-12-24. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/graphics-*.md` and each public header.

Status (2026-12-24): all seven accepted findings are fixed in this batch. No behaviour, type layout or named
function signature changed; the public headers changed in attributes, includes and the removal of the redundant
inline `operator!=` companions (C++20 rewrites `!=` from `==`). `test_graphics` grew from 832 to 833 cases
(833 pass). One contract gap that requires a public API change is recorded in §4 and was not edited.

Scope: `src/viz/graphics/sdk/vine/graphics/**`, `src/viz/graphics/src/**`, `src/viz/graphics/shaders/**`,
`tests/test_graphics/**`, and the matching comments in those trees (excluding `gfx_backend_vk`). This pass asks
the five quality questions in order: is the code elegant, does it follow the repository's rules, is it clear,
will it stay maintainable, and does it stay extensible.

## 1. Method

1. Swept every public declaration for the mechanical house rules (`[[nodiscard]]` as a misuse guard only, enum
   underlying types, field/member naming, include hygiene, Doxygen shape) and checked the six remaining hand-written
   equality operators against the newer defaulted ones.
2. Read the handle classes with destructor side effects (`PassChain`, `RenderArea`, `RenderPass`, `SceneView`,
   `RenderEngine`) for implicit copy/move semantics, unreachable defences and ownership statements.
3. Walked `BuiltinPipelineBuilder`'s forward and deferred recipes side by side for declaration rows duplicated across
   both paths.
4. Audited host/plugin callbacks reachable under a lock (`RenderBackendRegistry` factory calls) and the public
   report/attach paths against the module's threading rules.
5. Swept comments in SDK headers, sources, shaders and the module's tests for historical review/audit identifiers
   that name material now held by git and `.ai/research`.
6. Re-measured: `vnGraphicsObjects` + `vnAppfw` + `vn_plugin_gfx_backend_vk` build clean, `test_graphics`
   **833 cases / 85 suites** (833 passed), 12 static gates green.

## 2. What holds (measured)

- **The G1–G14 structure of the module is unchanged**: declarations stay values, the backend owns device state,
  the engine is the composition root, and the public headers still express the contracts they own.
- **The frame pipeline, session shape, residency and interaction contracts are unchanged**: this pass changes no
  behaviour, no frame value field, no public signature and no plugin ABI surface.
- **The documented owner of each value stays one home**: the equality/row/recipe corrections remove duplicate field
  lists rather than adding a second spelling.
- **The latest vk backend pass's history rule now also holds for the graphics tests and shaders**: comments state
  the rule and the rationale; `review N` / audit identifiers are gone from the SDK, src, shaders and tests.

## 3. Findings fixed

### 3.1 F1 (P3, conventions / G4, G6) — `[[nodiscard]]` marked pure query getters

**Evidence.** Eight pure read operations carried `[[nodiscard]]`: `ImageInput::texture()`, `PassChain::pass(role)`,
`PassRegistry::find()` / `findFor()`, `RenderArea::presentingPass()`, `RenderEngine::diagnostics(self)`,
`RenderEngine::pass()` / `passFor()`. They are accessors/queries, not misuse guards: ignoring their result is dead
code a reviewer sees, not a defect the compiler must report. The house rule keeps the attribute only where ignoring
the result loses an ownership/resource handle, misses a failure/refusal from a side-effecting operation, drops a
one-shot value or skips an async handle. Sibling handle accessors (`RenderEngine::passes()`, `outputs()`) and
`PassChain::presentingPass()` already carried none, so the marked set was also inconsistent.

**Fix.** Removed `[[nodiscard]]` from those eight declarations; all factory/outcome/refusal entries
(`BuiltinPipeline::build`, `createArea`, `applyPlan`, `bindPassContent`, `PassChain::apply`/`restate`/`set...`,
`RenderBackendRegistry::registerFactory`, readback, `prepareFrame`, `Geometry::prepareBvh`/`adoptBvh`, etc.) keep it.
The test suite compiles unchanged.

### 3.2 F2 (P3, elegance / extensibility / G1, G9) — hand-written equality lists could fall out of step with fields

**Evidence.** `DepthRange`, `DepthState`, `BlendState`, `PolygonOffset`, `RenderState` and `ResolvedRenderState`
spelled `operator==` as a hand-written field chain and `operator!=` as `!(==)`; none was `noexcept`. Adding a field
to any of them silently left `==` comparing the old set. Newer SDK values (`AxesStyle`, `MaterialParameters`,
`Sampler`, `PictureStyle`, `VineMaterialBlock`) use `= default`, but `Sampler` and `PictureStyle` had not been marked
`noexcept` either. Internally, `DrawListBake`'s six small values, `SceneSnapshot::RowsVersion` and
`WiringReport::OutputIdentity` had the same missing `noexcept` / hand-written comparison; `ProgramVariant::operator==`
spelled the four switches a second time beside its own `bits()`.

**Fix.**
- Replaced the six hand-written pairs with defaulted `friend bool operator==(...) noexcept = default;` inside each
  value (the C++20 `!=` rewrite covers the old spelling) and marked `Sampler` / `PictureStyle` comparisons
  `noexcept`.
- Marked the internal defaulted comparisons `noexcept`; `OutputIdentity::operator==` is defaulted in the struct and
  its out-of-line body is deleted; `ProgramVariant::operator==` compares `bits()` (the one mapping of the four
  switches, exported signature unchanged).
- Pinned the rule in `PassStateTest.cpp` with `static_assert(noexcept(... == ...))` for the eight SDK comparisons.
  A future field added to any of these values joins equality by construction and the comparison stays `noexcept`.

### 3.3 F3 (P3, clarity / maintainability / G4, G11) — effectful handles were implicitly copyable, and one dead defence hid it

**Evidence.** `PassChain` and `RenderArea` have user-written destructors with side effects on state shared by
identity: `~PassChain` clears the rows of its scope, `~RenderArea` detaches its view. Both classes only hold
copyable members (`PassRegistry`/`DiagnosticsHandle` hold `wptr`, `RenderArea` holds `wptr`/`rptr`/`sptr`), so both
were implicitly copy-constructible and copy-assignable. Copying one produced a second handle releasing the same
scope or detaching the same view on destruction. `PassChain::commit` also carried
`if (scope_ == nullptr) scope_ = this; // belt for a moved-from chain`, although the constructor always sets a
non-null `scope_` and the user-declared destructor already suppressed implicit move (an rvalue would have copied,
not moved-from); the state the branch defended cannot exist.

**Fix.** Deleted copy construction/assignment on `PassChain` and `RenderArea` (matching `SessionShape`, `FramePump`,
`DrawListSource`, `RenderArea`'s peer handles), removed the unreachable `scope_ == nullptr` branch from
`PassChain::commit`, and pinned non-copyability with `static_assert`s in `ChainRegistrationTest.cpp` and
`RenderAreaTest.cpp`. No in-tree call copied either type; no layout changed.

### 3.4 F4 (P3, maintainability / extensibility / G1) — `BuiltinPipelineBuilder` spelled three pass rows twice

**Evidence.** The forward and deferred recipes each built the same three declarations field by field:
- the baked-picture present copy (`present`, `PassStage::Present`, fullscreen, camera/content/layer mask, copy
  program, source input) in `buildForwardPath` and the deferred-composite branch;
- the forward-only transparent pass in both paths (stage, camera, content, layer mask, `drawOver`, `TestOnly`,
  shadow-map input, plus target / borrowed depth view as the paths differ);
- the deferred lighting row in the no-forward-only branch and the composite branch (stage, kind, camera, content,
  layer mask, G-buffer and shadow inputs, program, colour-clear policy, optional composite target and depth view).

A new field or a wording change on one of these rows had to be repeated per path, and a missed copy would make the
two paths draw different pictures from the same request.

**Fix.** Added three private builder helpers (`presentPassDesc`, `transparentPassDesc`, `lightingPassDesc`) with
their contracts in `BuiltinPipelineBuilder.hpp`; both recipes now call them. The existing comments that named the
reason for each row live once at the helper. No public header or behaviour changed; the forward and deferred paths
emit the same declarations in the same order (tests unchanged and green).

### 3.5 F5 (P3, conventions / G4, G11) — the backend registry called virtual factory methods under its mutex

**Evidence.** `RenderBackendRegistry::create()` held `d->mutex` while calling `factory->create(desc)`, and
`entries()` held it while calling `factory->info()` for every registered factory. A factory is a plugin object;
its virtual call can report on the registry's route or query the registry (`has`, `names`, `entries`, registration).
The registry's docs say the lock protects its own map; holding it across host code turned a legal re-entrant query
into a self-deadlock and stalled every other registration for the length of a device creation.

**Fix.** Both methods now read the borrowed factory handle(s) into a local under the lock and release it before the
virtual calls; `entries()` keeps the map's name order by snapshotting the ordered vector first. Added
`RenderBackendRegistryTest.AFactoryMayQueryTheRegistryWhileItsVirtualCallsRun` (`GraphicsTest.cpp`), whose factory
calls `has()`/`names()`/`entries()` from `info()` and `create()` (it deadlocks at the old lock cost, passes now).

### 3.6 F6 (P3, clarity / maintainability / G6) — historical review/audit identifiers in comments

**Evidence.** 100+ comments in SDK headers, sources, shaders and module tests carried review, audit, batch and
census identifiers (`review 17`/`19`/`22`/`41`/`42`, `REVIEW 6 / P1-4`, `AUDIT A1 / K7`, `CENSUS 2026-11-28`,
`A-06`, `CAP-87`, `BC-08`/`BC-25`/`BC-43`, `R41-2`, `R42-2`). Some had already broken across lines or left
dangling punctuation after the reference they qualified. The rationale is current knowledge; the review identifier
is history that git and `.ai/research` keep (the latest vk backend pass removed the same class from its tree).

**Fix.** Removed the identifiers while keeping every rationale sentence and the `G#`/design references; cleaned
the punctuation, empty parentheses and line breaks they left behind, including the shader comments. No code tokens
or test names changed.

### 3.7 F7 (P3, conventions / clarity / G6) — unused includes in public headers

**Evidence.** The public headers carried standard includes no declaration used: `<set>` and `<vector>` in
`RenderEngine.hpp`, `<vector>` in `SceneView.hpp`, `<functional>` in `PassDesc.hpp`, `<memory>` and `<utility>` in
`ShaderProgram.hpp`, and `<algorithm>` in `Primitive.hpp` (verified by removing comments/includes and searching for
the declared types).

**Fix.** Removed those includes; the headers still compile both the module and the test suite, and each now
includes only what its declarations name.

## 4. Reported, not changed: the C26 lifetime guard is still missing from two engine entries

**Finding (P2, contract / G4, G10).** `RenderEngine.hpp`'s class note and `.ai/design/graphics-threading.md` 2.21
state that every entry which can run host code holds the caller's `const sptr<RenderEngine>& self` for the whole
call, and name `initialize()` among them. `RenderEngine::initialize()` has no `self` parameter: it calls
`reportEngineProblem` directly when the borrowed device is not up, and further down calls
`surface_->attach(*device_)`, which asks `device.createSurfaceTarget(...)`; a backend reports through this engine's
route, so the host's sink can run there and release the last reference, after which `initialized_ = true` writes into
the freed engine. The existing case `AnEngineReleasedFromASinkDuringInitializeIsTornDownWhenTheCallReturns` covers
only the not-up branch (where the write happens before the report) and cannot see the attach-path write.
`RenderEngine::reportEngineProblem(const RenderDiagnostic&)` likewise invokes the sink without holding `self`.

**Why not changed here.** Closing it requires adding `const sptr<RenderEngine>& self` to both public signatures
(and their `external` call sites: roughly 185 in-tree calls, `Viewer.cpp`, the docs guide and tests). That is a
public API change and needs an explicit API decision rather than a silent edit in a quality pass. Proposed shape for
that batch: `bool initialize(const sptr<RenderEngine>& self);` and `reportEngineProblem(..., const sptr<RenderEngine>& self)`,
each copying `const auto keep = self;` as its first statement (as `shutdown` / `applyPlan` / `setDevice` do); the
attach-path witness is a backend whose `createSurfaceTarget` reports while a sink resets the last holder and the
test asserts destruction lands when `initialize()` returns.

## 5. Verified

- `test_graphics`: 833 cases / 85 suites, 833 pass (new case:
  `RenderBackendRegistryTest.AFactoryMayQueryTheRegistryWhileItsVirtualCallsRun`).
- `vnGraphicsObjects`, `vnAppfw` and `vn_plugin_gfx_backend_vk` build clean with the updated public headers.
- Static gates green: `check_api_style`, `check_include_hygiene`, `check_export_annotations`, `check_comment_blocks`,
  `check_header_symbols`, `check_public_docs`, `check_diagnostic_formats`, `check_vk_exposure`, `check_ai_docs
  --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`.
