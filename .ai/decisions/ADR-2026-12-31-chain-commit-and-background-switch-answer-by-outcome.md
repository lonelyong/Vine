# ADR-2026-12-31: Chain layout commits take the one commit path, and the background switch answers by outcome

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-architecture.md` 2.7 / 2.21 / 4.3,
  `../design/graphics-rendering.md` 2.15 / F29 / 4.4, `../design/graphics-scene.md`;
  `src/viz/graphics/sdk/vine/graphics/PassChain.hpp`, `src/viz/graphics/src/PassChain.cpp`,
  `BuiltinPipeline.hpp`, `BuiltinPipeline.cpp`, `tests/test_graphics/ChainRegistrationTest.cpp`,
  `tests/test_graphics/GraphicsTest.cpp`.

## Background

Two chain-facing paths kept preconditions or causes outside the outcome vocabulary the rest of the SDK had settled on:

1. `PassChain::commit()` checked replacement names (NotStated) and then delegated to `commitShape()`, which separately
   checked the engine lease (`EngineGone`) and applied the plan. `resize()` called `commitShape()` directly, so the
   "names belong to this chain" precondition lived only on the edit path and the two checks could not be read or changed
   in one place.
2. `BuiltinPipeline::setBackgroundMap()` returned `bool` for three unrelated cases: the chain has no background row, the
   row under `kBackgroundRole` belongs to a host, and the plan commit itself was invalid or refused. A caller could not
   tell "this recipe has no background to install into" (a configuration fact) from "the engine is gone / the plan needs
   editing / retry between frames" (actions on the commit).

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Leave both as they are | No API change | `resize()` bypasses the chain-level name precondition; the background switch folds configuration facts and retryable/edit-required refusals into one bool (`G4`) |
| B. Keep `commitShape()` and duplicate name validation into `resize()` | Both paths check names | Two copies of the same precondition and two code paths to keep in step (`G1`) |
| C. **Route every shape commit through `PassChain::commit()`, and return `ChainOutcome` from `BuiltinPipeline::setBackgroundMap()`** | One precondition order (`name belongs to chain` -> `engine alive` -> apply -> write rows), layout and edit answers derive from one commit; the background switch distinguishes `NotStated` from `Invalid` / `Refused` | `resize()` converts `ChainOutcome` to `PlanResult` (layout cannot answer style states); `setBackgroundMap()`'s callers that ignore the answer must cast `void` or use the outcome |

## Decision

Chose **C**.

1. `PassChain::commit()` owns both preconditions in one place: every replacement names one of this chain's rows
   (`NotStated`), then `registry_.isValid()` (`Refused` / `EngineGone`), then plan build/apply and finally the row writes.
   The private `commitShape()` is removed. `apply()`, `restate()`, `restylePicture()`, `rebindContent()` and `resize()`
   all go through `commit()`. `resize()` maps a non-applied commit to `PlanResult` (`Invalid` + problems or `Refused` +
   refusal); its layout candidates are built from the chain's own rows, so the other `ChainOutcome` states are
   unreachable and asserted. `resize()` also answers `EngineGone` before running any host layout callback, because
   those callbacks mutate host objects and cannot be rolled back when the commit cannot land.
2. `BuiltinPipeline::setBackgroundMap()` returns `[[nodiscard]] ChainOutcome`: `Applied` installs the map and sets the
   pass enabled state; `NotStated` means this chain has no recipe background (absent role, reported once through the
   role switch, or a foreign host row left untouched); an invalid or refused commit is carried through unchanged with the
   material and enabled flag untouched.
3. Declaration-time `addPass` / `addOverlay` / `setOverlayUpdater` bools are left as they are: their negative means
   "the table already says otherwise", a documented declaration-time case with its own diagnostic; the live verbs
   (including the background switch) carry outcomes.

## Consequences

- A chain layout commit and a chain edit cannot disagree about whether a replacement names a row or whether the engine
  is alive; `resize()` still returns `PlanResult` because layout has no style or missing-row state.
- Callers of `setBackgroundMap()` can now branch: no background vs invalid plan vs retryable/engine-gone refusal. The
  demo's fire-and-forget call spells `(void)` explicitly.
- No backend ABI change: `PassChain` and `BuiltinPipeline` are not part of the backend module contract closure.

## Evidence

- `ChainRegistrationTest.ARefusedResizeLeavesEveryNamedTargetAtItsSize`,
  `ChainRegistrationTest.AResizeAfterTheEngineIsGoneRunsNoLayoutCallback`,
  `ChainRegistrationTest.ARefusedRestateLeavesTheChainStatingWhatTheEngineHolds`,
  `PassChainTest.ARefusedBackgroundSwitchLeavesTheMaterialUntouched`,
  `PassChainTest.AHostPassUnderTheBackgroundRoleIsLeftUntouchedBySetBackgroundMap`,
  `PassChainTest.ABackgroundIsAChainOwnedPassAboveTheShading`;
  `test_graphics`, `test_vk`.
