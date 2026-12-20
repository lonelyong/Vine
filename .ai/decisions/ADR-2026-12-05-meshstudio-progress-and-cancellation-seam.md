# ADR-2026-12-05: a mesh operation reports progress and honours cancellation through a borrowed, dependency-free context

- Status: accepted
- Date: 2026-12-05
- Related: `../design/meshstudio.md` (2.16, 3.15, 5.1, 5.2, 5.3, 7, 8), `../design/appfw-progress.md`,
  `ADR-2026-12-04-meshstudio-operations-are-configured-objects.md` (its "trigger" clause)

## Background

The ambient progress bar is landed and live (`appfw-progress.md`): a `LongRunning` command gets an ambient
`ProgressHost`, and the shell's status bar already renders `gui::ProgressPresenter` (with its cancel button) out of
it. What is missing is the other end: meshstudio's processing commands declare `CommandFlags::None` and call
`kit::` free functions that have no way to report progress or observe cancellation, so simplifying a large model
shows no bar and cannot be cancelled.

`ADR-2026-12-04-meshstudio-operations-are-configured-objects.md` reserved this exact seam in its "when to reopen"
clause: *a consumer needs progress or cancellation inside a step (then the borrowed `OperationContext` seam is
designed, and it must not become a second `appfw::ProgressHost`)*.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A A borrowed `OperationContext` (a `std::function<void(double)>` progress plus a `std::stop_token`) passed to the algorithm for one call; the command bridges it to the ambient host | The kit keeps its "no appfw, no graphics" boundary (`C8`); progress and cancellation are run facts, not configuration; the command owns the status vocabulary | A new public type and context overloads; `Operation`'s vtable changes, so the ABI moves 1→2 |
| B Put `progress` / `cancel` into `SimplifyOptions` / `NormalsOptions` | No new type | Mixes run state into configuration (`G14`): options live as long as the configured operation, the run context lives as long as the call |
| C Let the kit depend on `vn::progress` and borrow a `ProgressIndicator` | Reuses the existing [0,1] + token + callback vocabulary | A whole module edge for a leaf callback (`G8`/`G10`); `geometry.md` G14 already said try a dependency-free callback first |
| D Add `cancelled` to `OperationResult` | The kit reports its own cancellation | A second status vocabulary: the command already owns the shared `std::stop_source` and can read its own token (`G4`) |

## Decision

**Option A.**

- **The context.** `OperationContext` (declared in `Operation.hpp`, beside `OperationResult`) carries
  `std::function<void(double)> progress` - the operation's completion in [0, 1], monotonically non-decreasing,
  best-effort, called synchronously on the caller's thread; empty means no reporting - and `std::stop_token cancel`
  - polled between work items, never requested by the kit. It is the same vocabulary `base/progress` already
  publishes, so no new spelling enters the SDK.
- **The surface.** `Operation::apply(Model&, const OperationContext&)` becomes the overridable virtual;
  `apply(Model&)` stays a non-virtual convenience that forwards an empty context. The free functions gain context
  overloads (`simplify` / `generateNormals`), and the two-argument forms forward, so existing callers, the opener
  and the tests are untouched. `runOperations` and `convert` gain the same overload. `Operation`'s vtable is a
  contract (`ADR-2026-12-04-meshstudio-operations-are-configured-objects.md`), so `MESHSTUDIO_KIT_ABI_VERSION`
  moves 1→2.
- **The command.** `SimplifyCommand` declares `CommandFlags::LongRunning`; its body takes
  `ProgressHost::current()`, carves one `host->scope(name, 1.0)`, bridges the kit's fraction into
  `scope.next(done - last)` and passes `host->cancelSource().get_token()` as `cancel`. With no host (a fixture)
  the command runs with an empty context. After the kit returns, the command reads its own token and maps
  `stop_requested()` to `CommandStatus::Cancelled`.
- **Simplification is the reference implementation.** `simplify` weights each mesh by its triangle count and
  reports per pass (grid / assign / cluster / build), so one large mesh still moves the bar. `generateNormals`,
  `runOperations` and `convert` follow the same pattern in the next round.
- **Designed 2026-12-05**; the surface lands next round, `simplify` first.

## Consequences

- Good: a simplification reports into the shell's status bar and can be cancelled, with no new module edge and no
  second progress registry (`G2`, `G5`, `G8`).
- Good: the seam is optional by construction - a tool or a test with no host passes `{}` and the algorithm still
  runs (`G3`).
- Bad / cost: the kit's installed ABI moves 1→2, so an out-of-tree consumer rebuilds. It is a version-1 product
  package, and this is the trigger the operations ADR reserved.
- Bad / cost: the fraction is an estimate, not a promise - the bar may jump at a pass boundary - and `export` /
  `open_mesh` still have no seam (meshio has none), so they stay non-`LongRunning` until meshio grows one.
- Trigger (when to reopen): `export` / `open_mesh` report progress and cancel mid-I/O (needs a meshio seam);
  `generateNormals` / `convert` / `runOperations` get their context overloads; a caller needs a per-stage label
  inside one operation (then the fraction grows a label beside it).

## Evidence

- Design: `../design/meshstudio.md` 2.16 / 3.15 / 5.1 / 5.2 / 5.3 / 7 / 8.
- The surface this lands: `src/apps/meshstudio/kit/sdk/meshstudio/kit/Operation.hpp` (`OperationContext` and the
  `apply` overload), `.../Operations.hpp` (the context overloads),
  `src/apps/meshstudio/plugins/meshstudio/src/commands/SimplifyCommand.cpp` (`LongRunning` plus the bridge).
- Tests this lands: `tests/test_meshstudio/MeshOperationsTest.cpp` (monotonic progress, early cancellation) and a
  command case in `tests/test_gui`; the ambient bar those exercise is the one `appfw-progress.md` 8 already
  accepts.

## Correction (2026-12-06)

- The command takes `CommandExecutionContext::progress()` (an `OperationProgress` surface), not
  `ProgressHost::current()`. The surface is inert when the run is unobserved and always names the execution's own
  host, so a background task reports into its own host while the bar keeps the foreground task. Plugin ABI 21u.

## Correction (2026-12-06) — the seam is one `vn::progress::ProgressRange`

- Two facts overturned Option A's `OperationContext`. First, `base-progress.md` 2.7 does not answer the question the
  original ADR assumed: the progress module is dependency-free and NAMES a loader or a kernel as its consumer, so the
  kit gaining the `vn::progress` edge is the intended direction, not the `G8`/`G10` cost Option C claimed. Second,
  the kit already carried FOUR hand-written "slice a fraction into a band" helpers - the band lambda in
  `runOperations`, the `[0.1, 0.9]` lambda in `convert`, `readModelFile`'s `fraction * 0.8`, and `runOnWorker`'s
  monotonic clamp - each a second answer to what `ProgressScope::next()` already owns (`G1`, `G6`).
- So the run-scoped seam is now a `vn::progress::ProgressRange` passed by value and consumed by the call: the caller
  carves a portion (`scope.next(share)` or `OperationProgress::range()`) and the callee opens its own
  `ProgressScope` to decide its internal phases. Cancellation rides the same range (`isCancelled()` is the
  execution's own stop source), so nothing else is passed beside it. `OperationContext` is deleted;
  `Operation::apply(Model&, ProgressRange)` is the overridable and every free entry keeps a two-argument convenience
  overload that forwards an empty range.
- `MeshLoader` grew the seam this ADR's trigger named: an assimp `IOSystem` proxy counts read bytes against the main
  file's size (`kReadShare`), a `ProgressHandler` aborts on the range's cancellation (answering the new
  `IoError::Cancelled`), and the model build reports per mesh. `MESHSTUDIO_KIT_ABI_VERSION` moves 2→3.
- Rejected again: `ProgressIndicator&` / `ProgressScope&` in a public signature (an indicator owns a scale; a scope
  pushes the phase split back onto the caller) and any second progress vocabulary (a `std::function`, a bespoke
  sink, a return-value callback). `export` stays non-`LongRunning` until meshio's exporter grows its own seam.
