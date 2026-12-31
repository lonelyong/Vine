# ADR-2026-12-31: graphics identity, outcomes and one verb vocabulary

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-architecture.md` §2.3 / §2.6 / §2.7 / §4, `../design/graphics-threading.md` C20 / C24,
  `../design/graphics-content-lifecycle.md` F1, `../memory/graphics.md`; `src/viz/graphics/sdk/vine/graphics/PassScope.hpp`,
  `RenderEngine.hpp`, `PassChain.hpp`, `PassRegistry.hpp`, `OutputRegistry.hpp`, `DiagnosticsHandle.hpp`, `PassDesc.hpp`,
  `RenderPass.hpp`, `RenderDevice.hpp`, `BackendAbi.hpp`.

## Background

An API review of the graphics SDK found four places where one fact had two public spellings, and one place where a
failure could disappear before reaching the caller:

1. Pass-table ownership was a raw `const void* owner` compared by address. The implementation kept a registration
   ticket so a deferred take-back would not delete a later object's rows at a recycled address, but the public contract
   still asked callers to use an address as identity, and a later object at the same address could update an older row
   in place before the deferred take-back ran.
2. `RenderEngine::applyPlan`, `PassRegistry::apply`, `PassChain::pass`, `RenderEngine::pass`, `OutputRegistry::transientCount`,
   `DiagnosticsHandle::setSink` / `count` / `report` and the corresponding engine methods were two public vocabularies
   for one mechanism, with different names and defaults.
3. Several verbs that can be refused returned `void` or `bool` (`setDevice`, `initialize`, `shutdown`, `PassChain::resize`,
   `SceneView::resize` / `setChain`), while outcome structs defaulted some to success (`PlanResult{}` = Applied,
   `SceneBindOutcome{}` = Bound, `FrameThreadingOutcome{}` = Applied) and others to failure.
4. `RenderPass` exposed its engine-only write (`resolveInputTextures`) and a standalone execution path (`execute`) as
   public methods, so the published node could mutate the compiler's execution state or bypass the engine's plan gate.
   `RenderDevice::releaseContent` also exposed `Material` / `MaterialInstance` overloads that were documented no-ops
   returning a success-shaped bool.

`Geometry` activation was considered separately and deliberately deferred to the next round: shape setters are often
called in batches and the owner of the edit knows when the batch ends, so choosing between per-setter bumps and a scoped
edit needs a dedicated decision.

## Decision

### 1. A pass scope is a typed token, not an address

`PassScope` is a small value identity minted once and never reused. It is valid when non-zero (`isValid()`); the default
value is invalid. The table entry stores `PassScope` by value. The scoped operations take it directly:

- `RenderEngine::applyPlan(plan, PassScope scope, PlanScope mode[, PlanWait])`, `passFor(name, scope)`, `planFor(scope)`,
  `removePassesOwnedBy(scope)`.
- `PassRegistry::applyPlan(plan, scope, mode[, wait])`, `passFor(name, scope)`, `clearOwnedBy(scope)`.
- `PassChain(registry, diagnostics, PassScope scope = {})`: an invalid scope mints one owned by the chain;
  `PassChain::passScope()` returns it. `BuiltinPipeline::build(..., PassScope scope = {})` and `SceneView::passScope()`
  carry the same token across a chain rebuild.
- The scoped form refuses an invalid scope with `PlanRefusal::InvalidScope`; the whole-session form is the overload
  with no scope parameter, so `PassScope{}` no longer silently means "whole session".
- `RenderControl::passScope()` gives an appfw host one stable scope for its own contributed rows; the demo uses it
  instead of passing its `RenderControl*` address.

The registration ticket remains in the table as a bookkeeping guard for a deferred take-back (a scope may be reused by a
later chain after an explicit rebuild), but identity no longer depends on object addresses.

### 2. One outcome convention, no optimistic defaults

Outcome structs carry a closed `Status` enum and named predicates (`applied`, `invalid`, `refused`, ...). They are not
default-constructible when a default would have to guess whether an answer means success; construction names the answer
(`PlanResult{PlanResult::Status::Applied}`, `ChainOutcome{...}`, `ContentBindOutcome{...}`,
`SceneBindOutcome{...}`, `FrameThreadingOutcome{...}`). `PrepareReport` and `FrameCallOutcome` already default to a
non-success `NotReady`, so they keep default construction for the backend return path.

Failible engine lifecycle and view verbs return values too:

- `EngineLifecycleOutcome` (`Status::Applied` / `Status::Refused` + `EngineLifecycleRefusal`) is returned by `setDevice`,
  `initialize` and `shutdown`. A host can tell `NoDevice` from `DeviceNotUp` or `Reentrant` without parsing a diagnostic;
  `explicit operator bool` keeps the existing `if (engine->initialize())` calls idiomatic.
- `PassChain::resize` returns `ChainOutcome`; `SceneView::resize` / `setChain` and `RenderArea::resize` return the
  chain layout answer they already computed. A refused resize no longer disappears between `restate()` and the caller.

### 3. One verb vocabulary on the engine and its narrow handles

The engine facade and the narrow handles (`PassRegistry`, `OutputRegistry`, `DiagnosticsHandle`) spell the same
operations with the same verbs: `pass`, `passFor`, `passCount`, `passOrder`, `bindPassContent`, `contentOf`,
`publish`, `resolve`, `unpublish`, `transientTarget`, `transientTargetCount`, `setDiagnosticSink`, `diagnosticCount`,
`diagnosticsClean`. The handles remain the narrow, weak-lifetime views a recipe depends on; the engine keeps its flat
facade for hosts, and both forward to the one `detail::PassTable` / `Diagnostics` / `FrameResources` implementation.

Reporting names its origin explicitly: `RenderEngine::reportHostProblem` marks a host finding, `RenderEngine::reportDiagnostic`
forwards a diagnostic with the origin it carries, and `DiagnosticsHandle::reportEngineProblem` is the recipe/engine-door
form that marks the finding `Engine`.

`PassChain::pass` is renamed `passByRole`; `RenderEngine::pass` remains the pass-name lookup. `PassDesc::name` is
documented as the plan identity, not merely a diagnostic label.

### 4. `RenderPass` is a read-only public view; execution stays internal

`RenderPass` exposes its declaration and derived reads but no mutator: `resolveInputTextures` is private and reached by
the engine through `detail::PassNode::resolveInputs`; adoption, resolved target and draw size are already behind
`PassNode`. The standalone one-pass execution path is no longer a public member: it lives in
`src/RenderPassExecute.hpp` as internal `detail::executeSinglePass` for the low-level tests, and the public SDK's frame
path is `PassDesc`/`Plan` through `RenderEngine`.

### 5. Material release overloads are removed

Material values are packed into each draw's uniform buffer and keep no per-material GPU state. `RenderDevice` and
`RenderEngine` no longer expose `releaseContent(const Material&)` / `(const MaterialInstance&)` no-ops. This removes two
virtual slots from `RenderDevice` and is therefore ABI revision 43 (`BackendAbi.hpp` and
`scripts/backend_abi_baseline.txt`); the vk backend's overrides and the two material release tests are removed.

## Rejected options

- **Keep `const void*` and rely on the internal ticket.** Rejected: the ticket fixes one deferred-removal path only; the
  public API still presents an address as identity and cannot prevent a different object at the same address from
  updating rows by `(address, name)`, and the caller cannot name a scope safely after an object dies.
- **Remove the engine flat facade and keep only narrow handles.** Rejected: hosts already hold a `RenderEngine` and use
  the flat methods everywhere; the handles exist so recipes can depend on a weak view without owning the engine. Two
  reach levels over one implementation are useful if they share one vocabulary, and removing the facade would make every
  host call mint a handle and pass `self` for no semantic gain.
- **One shared outcome type for every command.** Rejected (`G4` / `G8`): each command has its own closed set of
  answers; a shared enum would expose states a call cannot return and lose the payload types (`PlanProblem`, `PlanRefusal`,
  `ChainOutcome`, `EngineLifecycleRefusal`).
- **`PassDesc` as a `std::variant<ScenePassDesc, FullscreenPassDesc>`.** Reconsidered here and not adopted in this
  batch. The flat value is the one shape `PassChain` (restyle/restate), `Plan` diffing, validation, the frame table and
  the tests edit generically; a variant would turn every generic declaration operation into a kind-specific visitor and
  add two public payload types for a closed two-kind set. Kind-specific fields remain guarded by `validatePlan`'s
  `FieldUnusedByKind`, and the two documented dual readings (`content`, `program`) stay one field. This is a recorded
  trade-off, not an unexamined omission.
- **One generic global handle for all identities.** Rejected: pass scopes, content ids and light ids name different
  domains with different generation rules; a single numeric token would make cross-domain misuse compile.

## Consequences

- Public pass-table identity is now a value with explicit validity, and the engine/registry/chain APIs tell the same
  story with the same verb names.
- Failures that used to be diagnostic-only or silently dropped are now values; callers that ignore them still compile
  (the value is not `[[nodiscard]]` on lifecycle/resize verbs), while callers that need to retry or branch can do so.
- `RenderPass` can no longer be mutated or driven around the engine through its public type; `RenderPass::execute` and
  `RenderDevice` material release overloads are gone, with the backend ABI bumped to 43.
- `PassChain`, `SceneView`, `BuiltinPipeline::build` and `RenderControl` carry a `PassScope`; the demo's pass rows use
  the control's scope rather than a borrowed object address, and its resize callback captures the scope by value.
- The next round still owns the `Geometry` revision/edit protocol (auto-bump vs scoped edit) and any further
  kind-specific `PassDesc` restructuring if a third pass kind or a real consumer makes the flat trade-off pay off.

## Amendment 2026-12-31

The layout verbs no longer return the five-state `ChainOutcome`: `PassChain::resize`, `SceneView::resize` / `setChain` /
`applySurfaceGeometry`, and `RenderArea::resize` return `PlanResult`, because a layout commit cannot answer `NotStated`
or `CannotExpress` and only `Applied` / `Invalid` / `Refused` are actionable there. Chain edit verbs that can express a
style or name a row keep `ChainOutcome`. See
`ADR-2026-12-31-graphics-live-rows-and-explicit-edit-contracts.md`.
