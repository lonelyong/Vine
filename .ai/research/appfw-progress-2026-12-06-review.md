# Review — appfw progress: the bar's host and the operation's host

Dated: 2026-12-06. Non-authoritative: this page records the review and the discussion/batch plan
(`F1`..`F13`, `B1`..`B3`, `Q1`..`Q4`); the normative text is the design page, header or test each
finding cites.

Scope: the progress pipeline and its two roles - `ProgressHost` (base `vn::Progress` arithmetic,
the appfw registry, the foreground stack and the background role), the three presenters
(`gui::ProgressPresenter`, `ConsoleProgressReporter`, app_shell's `TaskListPanel`), the command-layer
admission that creates the hosts, and the mesh product (`meshstudio`) that consumes the pipeline.
Not in scope: no sanitizer run, no benchmark, no full `ctest`; the round rests on reading the code at
the revision plus the repository's own gates.

Verified at **`b828ee71`** (`git log --oneline -1`), working tree clean (`git status --short`
empty before the first read). The five commits behind this work are `dad43942` (one foreground task,
a background role, a task list), `a8d85470` (meshstudio's operation context), `b828ee71` (the
status-bar cluster and the one pipeline), and the docs they carried.

"meshlab" in the review request is read as the repository's mesh product - `meshstudio`; there is no
MeshLab source in this tree.

## 1. Method

1. Read the normative pages first: `.ai/design/appfw-progress.md`, `.ai/design/base-progress.md`,
   `.ai/design/appfw-command-manager.md` (2.3, 2.9, F10), `.ai/design/meshstudio.md` (2.16, 2.17),
   and the two ADRs the work cites.
2. Read the implementation end to end:
   - `src/fw/appfw/sdk/vine/appfw/ProgressHost.hpp`, `src/fw/appfw/src/ProgressHost.cpp`;
   - `src/fw/appfw/sdk/vine/appfw/gui/ProgressPresenter.hpp`, `src/fw/appfw/src/gui/ProgressPresenter.cpp`;
   - `src/fw/appfw/sdk/vine/appfw/ConsoleProgressReporter.hpp`, `src/fw/appfw/src/ConsoleProgressReporter.cpp`;
   - `src/plugins/app_shell/src/TaskListPanel.{hpp,cpp}`, `commands/ShowTasksCommand.cpp`, `AppShellPlugin.cpp`;
   - `src/fw/appfw/src/CommandManager.cpp` (the gate: `admit`, the host creation, the guard);
   - `src/fw/appfw/src/StartupProgress.cpp`, `src/fw/appfw/src/gui/BootSplash.cpp`;
   - the meshstudio commands and `WorkerProgress.hpp`, plus the kit's `OperationContext`;
   - the acceptance cases in `tests/test_gui/ProgressHostTest.cpp`, `tests/test_gui/test_gui.cpp`
     (the busy-policy and background-role cases) and `tests/test_progress`.
3. Asked of every progress path: **who owns this host, who may report into it, and what does a
   presenter read** - and checked that the answer is the same at the framework edge and in the
   product.

## 2. What the review verified as sound

Recorded so a later round re-opens these on purpose rather than by accident.

- **The three-layer split and its direction.** base `vn::Progress` owns the `[0,1]` arithmetic, the
  move-only range and the staged scope with no dependency; appfw owns the process registry, the
  foreground stack, labels and the change signal; the presenters own only drawing
  (`appfw-progress.md` 2.1). `ProgressHost` links `vn::Progress` publicly and returns its types by
  value - the dependency points one way (`G2`).
- **A value snapshot, not a borrowed pointer, is what an observer reads.** `Snapshot` carries
  `id` / `position` / `title` / `label` / `cancelSource` as values, the signal carries no payload,
  and the unregister notification fires after the host left the registry (`ProgressHost.cpp`
  destructor). The pointer-sampling trap is stated and avoided in both presenters
  (`appfw-progress.md` 6.1; `G4`, `G10`).
- **One lock acquisition for "who drives the bar" and "how many run beside it".** `currentView()`
  samples the chain and the registry together, so `View::backgroundCount()` cannot be off by a host
  that registered between two calls (`ProgressHost.cpp:180`; `G1`, `G10`).
- **The foreground slot is occupancy, the stack is depth.** A nested `LongRunning` child of a
  foreground chain pushes and the innermost drives the bar; a background task and its children stay
  off the stack. The chain carries its role fixed at creation, and the guard clears the gate flag
  only for the frame that claimed it (`CommandManager.cpp` `admit` / `ChainGuard`; `G1`).
- **The bar is a delayed indicator; the task list is an exact view.** Both read the same snapshots
  and differ only in their time constants; the presenter writes the WHOLE cluster on every refresh,
  so no value survives from a previous run (`ProgressPresenter.cpp` `refresh`; `G1`, `G11`).
- **Notification is coalesced at the single writer.** `ProgressIndicator` announces a whole percent,
  the end and a backwards step only; the bar gets about 100 wakes for 10 000 items
  (`base-progress.md` 2.4).
- **The meshstudio two-stage scale.** The command owns one scale, carves the worker stage
  (`kWorkerStageShare`) and the install stage out of it, and closes the install stage only after
  `commitChange()` rebuilt the scene, so the bar reaches 100 % with the picture (`WorkerProgress.hpp`;
  `meshstudio.md` 2.17).

## 3. Findings

| # | One sentence | Severity | Evidence | G# / spec | Class | Batch |
|---|---|---|---|---|---|---|
| F1 | A `LongRunning` command admitted as a **background task** takes the **foreground** host from `ProgressHost::current()`; it resets that host's indicator and overwrites its label, while its own host never receives progress. | P0 (correctness) | `ProgressHost.cpp:144` `current()` returns `foreground.back()`; `CommandManager.cpp:2743-2745` creates the host and promotes it only when `!admission.background`; `OpenMeshPathCommand.cpp:83`, `SimplifyCommand.cpp:81`, `ReloadDocumentCommand.cpp:79` all call `ProgressHost::current()`; `OpenMeshPathCommand.hpp` declares no `requirements()` (so `open_mesh` can be admitted as background), while `SimplifyCommand.hpp:41` declares the model target; the background witness `BackgroundProbeCommand` (`test_gui.cpp:6326`) observes the registry but reports no progress, so it cannot see this. | `G1`, `G4`, `G10` | rule the framework owns (the context does not hand the command its host) | `B1` |
| F2 | `ProgressHost::current()` is documented as "the operation's own entry point"; that is true only for a foreground operation (or a nested child of one). For a background task and for a non-`LongRunning` command it names someone else's host. | P1 (semantics) | `ProgressHost.hpp` class note + `current()` doc ("the operation's own entry point"); the example `if (auto* host = ProgressHost::current())`; `Application.cpp:777` ("current() is the operation's borrowed entry point"); `meshstudio.md` 2.16 ("A LongRunning command takes `ProgressHost::current()`"); `appfw-command-manager.md` 2.9. | `G1`, `G4` | documentation/vocabulary | `B1` + `B2` |
| F3 | `CommandExecutionContext::executeChild` still says a child "takes over the progress bar for its own duration"; a **background** chain's child stays off the bar with its parent. | P1 (semantics) | `Command.hpp:557`; the correct rule is `appfw-progress.md` 2.4 / `appfw-command-manager.md` 2.3, and `CommandManager.cpp` `admit` returns `chain->background` for a nested child. | `G4` | documentation drift | `B2` |
| F4 | The cancel affordances say "Cancel", but cancellation is the **chain's** (the whole operation), not the stage's or the row's; the design itself asks for "cancel the operation". | P1 (semantics/UX) | `ProgressPresenter.cpp:166` `setToolTip(translate("appfw", "Cancel"))` and `:167` the accessible name; `TaskListPanel.cpp:280` the row button text; `appfw-progress.md` 6.4 ("label the action as 'cancel the operation'"). | `G4`, `G6` | vocabulary in the UI | `B2` |
| F5 | `foregroundSnapshots()` and `activeSnapshots()` are routed through `currentView()`, so the former copies every background host and the latter every chain host; `currentView()` itself samples a foreground host twice. | P1 (cost/consistency) | `ProgressHost.cpp:175` and `:206` return `currentView().foreground` / `.active`; `:190` and `:194` call `snapshotLocked()` for the same foreground host in both loops. | `G10`, `G7` | defect of one implementation | `B2` |
| F6 | "Task" has two answers: a `ProgressHost` and a command **chain**. The badge counts hosts (`active - foreground`), and the task list has no chain identity, so one background task with one nested child reads as "Background 2" and as two unrelated rows. | P1 (semantics/UX) | `ProgressHost.hpp` `View::backgroundCount()`; `TaskListPanel.cpp` orders `active` and marks only the foreground chain; `Snapshot` carries no chain id; `appfw-progress.md` 2.5 calls the badge "operations", but its text is "Background N". | `G1`, `G5` | modelling gap with a trigger | `B3` |
| F7 | `activeHosts()` and `foregroundStack()` return borrowed raw pointers, have no in-tree consumer, and invite exactly the dangling-pointer read the design page warns about. | P2 (structure) | `ProgressHost.cpp:211` / `:218`; `grep -rn 'activeHosts()\|foregroundStack()' src tests` finds only their definitions; `appfw-progress.md` 6.1. | `G8`, `G11` | zero-consumer public surface | `B2` (deprecate) / `B3` (remove) |
| F8 | `isActive()` (any host) sits beside `isForeground()` / `hasForegroundHost()` (the bar), and the pair is easy to misread; `ProgressPresenter::isBusy()` uses the former, `Application::isBusy()` the latter. | P2 (naming) | `ProgressHost.hpp` / `ProgressHost.cpp` `isActive`; `ProgressPresenter.cpp:227`; `Application.cpp:779`; `Application.hpp:592`. | `G4` | naming | `B2` |
| F9 | `ProgressHost::scope()` writes the new label **before** resetting the scale, so a synchronous observer can see the new stage at the previous run's position for one notification. | P2 (ordering) | `ProgressHost.cpp:282` `scope()` calls `setLabel(name)` and then `range()`; `ProgressHost.cpp:297` `setLabel()` fires `changed()` immediately. | `G3` | defect of one implementation | `B2` |
| F10 | The stage label is written twice: on the host (the field presenters read) and on `ProgressScope::name` (no consumer). `beginOperationProgress` / `runOnWorker` / `scope()` all feed the dead one. | P2 (dead vocabulary) | `ProgressHost.hpp::scope()` passes `name.as_std_str()`; `WorkerProgress.hpp:53` and `:92`; `base-progress.md` 9.2 already records the unused introspection accessors. | `G8`, `G1` | obsolete vocabulary | `B2` (stop feeding) / `B3` (delete) |
| F11 | The task list re-writes every row's cells on every percent, including cells whose text did not change. | P2 (cost) | `TaskListPanel.cpp:237-239` `setText` on all three columns in the per-percent `refresh()`. | `G10` | defect of one implementation | `B2` |
| F12 | Long-running classification is inconsistent in the product: `simplify` / `open_mesh` / `reload` hop to a worker with progress and cancel, while `export`, `generate_normals`, `delete_triangles` and `merge` run synchronously on the application thread. | P2 (consistency) | `ExportCommand.cpp:137` `kit::exportModel(...)`; `GenerateNormalsCommand.cpp:65` `kit::generateNormals(...)`; neither declares `LongRunning`; the export limitation is stated (`meshstudio.md` 2.16), the edit operations are not. | `G6`, `G8` | gap with a trigger | `B3` |
| F13 | The bar's cancel is a glyph ("×") with a tooltip while the task list uses a text button; the same action is spelled twice, and F4's wording difference follows from it. | P2 (consistency) | `ProgressPresenter.cpp:162-167`; `TaskListPanel.cpp:280`. | `G6` | design choice to state | `B2` |

## 4. Deep dives

### 4.1 F1 — the operation's host is not the bar's host

The manager creates one `ProgressHost` per `LongRunning` command, and promotes it only when the
run claimed the slot:

```cpp
// CommandManager.cpp:2743
progress_host = std::make_unique<vn::appfw::ProgressHost>(chain->stop_source, std::move(title));
if (!admission.background) {
    progress_host->setForeground(true);
}
```

`ProgressHost::current()` answers a different question:

```cpp
// ProgressHost.cpp:144
ProgressHost* ProgressHost::current()
{
    ...
    return value.foreground.empty() ? nullptr : value.foreground.back();
}
```

So for a background task `current()` returns the **slot holder's** host. The meshstudio commands use
it as their own:

```cpp
// OpenMeshPathCommand.cpp:83
vn::appfw::ProgressHost* host = vn::appfw::ProgressHost::current();
...
vn::progress::ProgressScope root = beginOperationProgress(host, stage_label); // host->range()
```

`beginOperationProgress` calls `host->range()`, which resets the indicator of the foreground task;
`runOnWorker` then calls `host->setLabel(stage_label)`, renaming the foreground task's stage. The
background task's own host stays at position 0 with no label, and the badge/list cannot tell the two
apart.

The trigger is real and user-reachable: `open_mesh` is `LongRunning` and declares **no document
target**, so while `simplify` holds the slot it is admitted as a background task - and then hijacks
the bar.

**Cause, not symptom.** One text accessor answers two questions: "which host drives the bar?" and
"which host belongs to this execution?". The framework already hands the execution its document,
arguments and stop token through `CommandExecutionContext`; the host belongs in the same place.

**Proposed fix (discussion point `Q1`).**

- Add to `CommandExecutionContext`:
  `virtual ProgressHost* progressHost() const` - the host the manager created for THIS execution,
  or `nullptr` when the command is not `LongRunning`. `CommandManager::Context` stores the pointer
  the frame already owns (`CommandManager.cpp:2743`).
- Keep `ProgressHost::current()` as **the bar's host** (top of the foreground stack), with the doc
  corrected; commands read `context->progressHost()`.
- Update the three meshstudio commands and the two `test_plugin` progress commands, and correct the
  `executeChild` comment (F3).
- Appending a virtual slot to `CommandExecutionContext` bumps
  `VN_APPFW_PLUGIN_ABI_VERSION` (`Plugin.hpp:156`, currently `20u`).

**Witness (must go red without the fix).** A `LongRunning` probe admitted as a background task
reports `0.3`; assert (a) the foreground host's `position()` and `label` are unchanged, (b) the
probe's own snapshot shows `0.3`. Today it would report into the holder's indicator.

### 4.2 F5 — one read should sample each host once

`currentView()` is the right shape (one lock, two lists from one instant), but the two loops each
call `snapshotLocked()` for the same foreground host, and the single-list conveniences pay for both
lists:

```cpp
// ProgressHost.cpp:190 / :194
view.foreground.push_back(host->snapshotLocked());
...
view.active.push_back(host->snapshotLocked());
```

Options for discussion (`Q2`):

- **A (recommended):** sample each active host once into `view.active`, remember `id -> index`, then
  build `view.foreground` from those copies in stack order. One label lock per host; the two lists
  still describe one instant.
- **B:** leave `currentView()` as is, and implement `foregroundSnapshots()` /
  `activeSnapshots()` with their own single-list loops. Fixes the convenience cost; the double
  sample remains.

A and B are independent and can both land.

### 4.3 F6 — what is a "task"?

The framework says "one foreground task" (the slot) but counts background **hosts** for the badge
and the list. A background chain with a nested `LongRunning` child therefore reads as two tasks in
the UI and as `Background 2` in the badge, while the foreground side reads as one task with depth.

Options (`Q3`):

- **A (minimal):** state the current rule - "the badge and the list count live hosts; a nested level
  is a host" - and leave the model alone. No API change; a background chain still looks flat.
- **B (chain identity):** add a chain id to `Snapshot` (and to `ProgressHost`), let the badge count
  distinct background chain roots and the list indent a background chain. This is the only option
  that makes "task" mean the same thing on both roles; it changes `Snapshot`'s layout (ABI) and
  `ProgressHost`'s constructor.
- **C:** define task = host everywhere (rename the badge to "Background steps", document the list
  rows as hosts). Consistent, but the user-facing word becomes unusual.

Recommendation: decide the model before B1 lands, because `Snapshot` is the same ABI batch. A is
acceptable if background nesting has no product consumer today (`G8`); B is the honest model if the
promise "background tasks may nest" is kept.

## 5. Discussion points and batch plan

### 5.1 Questions to settle first

| # | Question | Why it blocks |
|---|---|---|
| Q1 | Does the operation's host belong on `CommandExecutionContext` (appending a virtual, ABI 21u), or is `ProgressHost::current()` redefined to a thread-local "current execution" instead? | The first is the framework handing a resource to the command (`G2`, `G4`); the second ties a host to the reporting thread and breaks after a worker hop. The review recommends the context. |
| Q2 | F5 option A, B or both? | Both are internal; A changes `currentView()`'s sampling, B removes the double list cost from the conveniences. |
| Q3 | F6: is a "task" a chain or a host? | If the answer is "chain", `Snapshot` needs a chain id before the API batch is frozen. |
| Q4 | F12: are `generate_normals` / `delete_triangles` / `merge` meant to be `LongRunning` now, or is the gap trigger-gated on a measured slow case? | Decides whether they join B1 (worker + progress) or B3 (backlog). |

### 5.2 Batches

- **B1 - the blocking correctness batch (needs an explicit go; public API + ABI).**
  `CommandExecutionContext::progressHost()`; ABI `21u`; the meshstudio command switch; the
  `test_plugin` / `test_gui` progress commands; the F1 witness; the vocabulary correction in
  `ProgressHost.hpp`, `Application.{hpp,cpp}`, `appfw-progress.md`, `appfw-command-manager.md` and
  `meshstudio.md` 2.16. If `Q3` answers "chain", the `Snapshot` chain id lands here too.
- **B2 - the no-ABI batch (can be one commit).** F4 / F13 cancel wording and affordance, F3 comment,
  F5 sampling, F7 deprecation notes, F8 naming/doc table, F9 ordering, F10 stop feeding the dead
  scope name, F11 skip unchanged `setText`.
- **B3 - design/backlog only.** F6 if deferred, F7 removal, F10 `ProgressScope::name` deletion,
  F12 long-task classification trigger.

### 5.3 Acceptance for the round

- B1: the new background-progress witness fails on the pre-fix tree and passes after; `test_gui`,
  `test_progress`, `test_meshstudio` green; all `.ai` gates green; plugin ABI reported as `21u`.
- B2: no test count changes; the existing presenter/snapshot cases stay green; the translation gate
  accepts the new strings (or the old ones stay and only the tooltip/accessible name change).
- B3: `check_ai_docs --strict` / `check_design_docs` / `check_cross_refs` green.

## 6. References

### 6.1 Code

- `src/fw/appfw/sdk/vine/appfw/ProgressHost.hpp`, `src/fw/appfw/src/ProgressHost.cpp`
- `src/fw/appfw/sdk/vine/appfw/Command.hpp`, `src/fw/appfw/src/CommandManager.cpp`
- `src/fw/appfw/sdk/vine/appfw/gui/ProgressPresenter.hpp`, `src/fw/appfw/src/gui/ProgressPresenter.cpp`
- `src/fw/appfw/sdk/vine/appfw/ConsoleProgressReporter.hpp`, `src/fw/appfw/src/ConsoleProgressReporter.cpp`
- `src/plugins/app_shell/src/TaskListPanel.{hpp,cpp}`, `src/plugins/app_shell/src/commands/ShowTasksCommand.cpp`
- `src/fw/appfw/src/StartupProgress.cpp`, `src/fw/appfw/src/gui/BootSplash.cpp`
- `src/apps/meshstudio/plugins/meshstudio/src/commands/{OpenMeshPathCommand,SimplifyCommand,ReloadDocumentCommand}.cpp`
- `src/apps/meshstudio/plugins/meshstudio/src/commands/WorkerProgress.hpp`
- `tests/test_gui/ProgressHostTest.cpp`, `tests/test_gui/test_gui.cpp` (`CommandManager_NonDocumentLongRunningRunsAsBackgroundTask`)
- `src/base/progress/**`

### 6.2 Documents and ADRs

- `.ai/design/appfw-progress.md` (2.1-2.7, 6.4, 6.6)
- `.ai/design/base-progress.md` (2.4, 9.2)
- `.ai/design/appfw-command-manager.md` (2.3, 2.9, F10)
- `.ai/design/meshstudio.md` (2.16, 2.17)
- `.ai/decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md`
- `.ai/decisions/ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`

## 7. Landed (2026-12-06) - B1

- **Shape.** `CommandExecutionContext::progress()` returns `OperationProgress`, a new public value type
  (`OperationProgress.hpp` with its forwarding bodies in `src/OperationProgress.cpp`). It borrows the host the manager created for the execution and exposes only `range()`,
  `scope()` and `setLabel()` (plus `isObserved()`); it is inert when the command is not `LongRunning`. The manager's
  `Context` constructs it from the host it already owns, so no lifetime is added.
- **Why the surface, not the host.** `Command` was the wrong home: the host is run-scoped, while a command is
  configuration (`G14`). The context is the right home, but returning the whole `ProgressHost` would also hand a
  command `setForeground()` and the registry vocabulary. The narrow value makes "a background task cannot touch the
  bar" structural (`G4`, `G12`), and its inert state removes the `host == nullptr` branch from
  `beginOperationProgress` (`G1`).
- **Vocabulary.** `ProgressHost::current()` is renamed `foregroundHost()` (no alias): it names the host that drives
  the bar, never the execution's own host. Commands read `context->progress()`.
- **Commands switched.** meshstudio `open_mesh` / `reload_document` / `simplify`, `WorkerProgress.hpp`, the
  `test_plugin` nested commands, the GUI test commands and the meshstudio scale test.
- **Witness.** `BackgroundProbeCommand` now reports `0.5` into `context->progress()` while a document task holds the
  bar; the test asserts the probe's own snapshot moved to `0.5` and the bar owner's `position` and `label` are
  unchanged. The pre-fix shape fails both comparisons.
- **ABI.** `VN_APPFW_PLUGIN_ABI_VERSION` is **21u** (appended virtual). `appfw-plugin-system.md` §9.3 now records
  21u/20u/19u; `appfw-progress.md` 2.1 / 9.3, `appfw-command-manager.md` 2.3/2.9/4.2, `meshstudio.md` 2.16,
  `memory/appfw.md` and the two 2026-12-05 ADRs carry the correction.
- **Verified.** Build clean (`test_gui`, `test_meshstudio`, `test_progress`, `test_appfw`, `test_cli`, the meshstudio
  and test plugins); `test_gui` / `test_meshstudio` / `test_progress` / `test_appfw` / `test_cli` green; gates
  `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`, `check_public_docs`
  (0 new), `check_header_symbols`, `check_export_annotations`, `check_api_style`, `check_include_hygiene`,
  `check_comment_blocks`, `check_diagnostic_formats`, `check_translations`, `check_product_ids` green. The
  include-hygiene sweep also removed a pre-existing duplicate `<QLabel>` in `tests/test_gui/test_gui.cpp`.

## 8. Landed (2026-12-06) - the admission side renamed

- `CommandContext` -> `CommandAvailabilityContext` (now `VN_APPFW_API`; `documentTypeId()` is an out-of-line public
  method, so the missing annotation was a Windows link defect, not a style issue).
- `CommandExecutionContext::context()` -> `admission()`: it returns the exact value the gate evaluated. The manager
  builds it once at admission, the `Context` carries it, and `target()` reads that value's target - one home for the
  target, and no second `makeCommandAvailabilityContext()` that could report a different `interactive` answer.
- `documentType()` -> `documentTypeId()` (the method returns an id, like `Document::typeId()` and `document_types`);
  `makeCommandContext()` -> `makeCommandAvailabilityContext()`.
- Plugin ABI **22u**. The command-manager interface table, the app-host design sketch, the command-argument prompt
  notes, the vntest CLI page, the older open proposal and `memory/appfw.md` carry the new names. Verified: build clean;
  `test_gui` / `test_appfw` / `test_meshstudio` / `test_progress` / `test_cli` green; every documentation, style,
  public-surface and include gate green.

## 9. Landed (2026-12-06) - B2, and where its design was corrected

- **F5 one sample per host.** `currentView()` samples every active host once and projects `foreground` from those
  copies (a linear scan per chain host: a registry holds concurrent operations, not work items);
  `foregroundSnapshots()` / `activeSnapshots()` take their own single-list lock instead of copying the other list.
- **F9 stage transition.** `scope(name, max)` stores the label without publishing, consumes the reset, then publishes:
  a synchronous observer never sees the new stage at the previous stage's position. Witness:
  `ProgressHostTest.ScopePublishesTheNewStageAtTheResetPosition` (the old order fails it).
- **F11 row rewrite.** The task list writes a cell only when its text - or the bold flag - changed.
- **F4 / F13 cancel wording.** One name for the action, "Cancel operation", in the status bar's tooltip/accessible
  name and in the task row's button. The glyph-vs-text difference stays (space); the vocabulary no longer differs.
- **F8 naming.** `ProgressHost::isActive()` -> `hasActiveHosts()`, pairing with `hasForegroundHost()`.
- **Correction to F10 / F7 (reviewed, then reversed).** Removing the consumer-less surface was the wrong fix. `name`,
  `parent`, `indicator`, `localPos`, `localLength` and `globalLength` are the stage's own vocabulary - a future
  breadcrumb or per-stage bar reads them - and `activeHosts()` / `foregroundStack()` are the documented borrowed
  identity views that tests and diagnostics use. All are kept. The real defect was the inert scope's answers:
  `localPos()` / `localLength()` / `globalLength()` now answer 0 instead of reporting a length (which read as
  "complete").
- **Per-stage names.** One call writes both: `ProgressHost::scope(name, max)` stores the host label (what presenters
  draw) and hands the same name to the scope (the stage's identity; `name()` + `parent()` is a breadcrumb). A later
  `setLabel()` moves the label only, so the stage's name and the bar's current text are two facts, not two copies.
- **Verified.** Build clean; `test_gui` / `test_appfw` / `test_meshstudio` / `test_progress` green; documentation,
  style, public-surface and include gates green.

## 10. Follow-up (2026-12-06) - the bar's message on a nested chain

The question "why does a nested `LongRunning` child not update the message" exposed two defects around one behaviour
that was already right: a child host carries its command description as `title`, and the presenter draws the top of the
stack.

- **One naming rule.** The presenter fell back to `title` only when the chain held ONE host; a breadcrumb segment used
  the label alone and showed an ellipsis otherwise. Every segment now goes through `hostText()`: label -> title ->
  ellipsis, so a child that reports before naming its stage still appears by what it is.
- **The show delay belongs to the operation.** It restarted whenever the bar's owner changed, so a chain of stages each
  shorter than 400 ms could run without the bar ever appearing. The clock now starts when a foreground chain appears and
  survives a nested takeover.
- **Witnesses.** `ProgressPresenterTest.NamesANestedHostByItsTitleUntilItReportsAStage` and
  `ProgressPresenterTest.ANestedHostDoesNotRestartTheShowDelay`.
- **Docs corrected.** The two test commands still said the child "shares the parent's progress host" and that "the parent
  drives the shared bar"; since B1 every `LongRunning` command owns a host and its own scale, and the child drives the
  bar while it runs.

## 11. Landed (2026-12-06) - F6, as the stage band

F6 ("task" = host vs chain) is closed by giving the CALLER the choice, not by grouping hosts. See
`../decisions/ADR-2026-12-06-a-nested-child-is-a-task-or-a-stage.md` and `../design/appfw-progress.md` 2.8 / F8 / C11.

- `executeChild(name, args)` stays a **task**; the new `executeChild(name, args, portion)` makes the child a **stage** of
  the caller: no host, reports inside a `ProgressRange` the caller carved, continuous bar, no row and no badge entry.
- The child's code is mode-blind; a stage borrows the caller's message line and returns it on every outcome.
- "One child at a time" is enforced (`C11`), and an empty portion means "run unobserved".
- Plugin ABI **23u**. Witnesses: the four `CommandManager_AStage*` / `_ASecondChild*` / `_AnEmptyPortion*` cases in
  `test_gui`.
- `Snapshot::operationId` was NOT added: with a stage owning no host, "one operation, several tasks" has no consumer
  (`G8`); it is not in the backlog either, because the trigger would be a UI requirement that does not exist.
