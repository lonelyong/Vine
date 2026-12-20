# ADR-2026-12-06: a nested child is a task or a stage of its caller

- **Status**: Accepted (2026-12-06); implemented in plugin ABI 23u.
- **Supersedes**: nothing. Extends `ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md`, which fixed the slot, the
  background role and the busy policy but left a nested `LongRunning` child with no model of its own.
- **Design**: `.ai/design/appfw-progress.md` 2.8 / F8 / C11; `.ai/design/appfw-command-manager.md` 2.3 / F2.

## Context

`CommandExecutionContext::executeChild` joins the caller's chain, so a parent and its child share one target, one
cancellation source and one role. Progress, however, belonged to nobody in particular: the manager created one
`ProgressHost` per `LongRunning` execution, so a child always had a scale of its own. Three consequences followed, and
the progress review (`appfw-progress-2026-12-06-review.md`, F6) recorded them:

1. A foreground nested child drives the bar with its own 0-100 %, so the bar walks forward, jumps back to 0 % for the
   child, then continues. A backwards progress bar is read as a retry, and the percentage means "this stage" on one
   line and "the operation" on the next.
2. A background chain's nested child is counted as a second task by the badge and listed as a second row, although both
   rows share one stop source and cancel the whole operation.
3. Nothing stated which of the two a given child was meant to be, so a command author could not tell whether the bar
   was theirs.

The facts that make a fix possible were already in the code: the parent **awaits** its child (`Task` is lazy, so a child
that is not awaited never starts), a parent therefore has **one** child at a time, the chain's role is fixed at creation
and inherited, and `base`'s `ProgressScope::next(share)` already carves a portion of a scale for someone else to report
into - that is exactly what meshstudio's worker stage does.

## Decision

**The caller declares whether its child is a task or a stage, by the overload it calls.**

- `executeChild(name, args)` - the child is a **task**: it owns its scale, drives the bar, appears in the task list and
  the badge. Unchanged behaviour.
- `executeChild(name, args, portion)` - the child is a **stage** of the caller: the caller carves `portion` from its own
  scope with `next(share)`, the child reports inside it, and **no host is created for the child**. The bar keeps one
  meaning and never jumps at a stage boundary; the registry has nothing to count, promote or cancel, so "a stage is not
  a task" and "a background chain never touches the bar" become structural rather than presenter rules.
- **The child's code is mode-blind.** `scope(name, max)`, `setLabel()` and `isObserved()` mean one thing in both modes,
  and `range()` is "the root of this execution's scale" - a stage's root is its portion, already positioned and never
  reset. A command moves from task to stage by changing the CALLER, not its body; a helper such as meshstudio's
  `runOnWorker` is unaffected.
- **A stage borrows the message line like it borrows the share**: the framework writes the child's title while it runs
  and restores the owner's own label when it returns, on success, failure and cancellation alike.
- **One child at a time is enforced** by the execution context: a second `executeChild` before the first returned is
  refused with `Failed` and a sentence saying to await it. The chain is a stack and the bar is a breadcrumb, so two live
  children would be recorded as one inside the other.
- An **empty portion means "run unobserved"**, not an error: an execution without a scale still runs its children, so a
  parent never branches on whether it is observed.

## Consequences

- `CommandExecutionContext` gains one appended virtual; plugin ABI is **23u**. The two-argument overload now states in
  its own documentation that its child is a separate task.
- A stage's numbers advance the caller's indicator, so the caller's scale is the only writer while the child runs. The
  caller is suspended for exactly that interval, which is what makes the contract hold; the one misuse left is "carve,
  report, then await", recorded as `N7`.
- A stage cannot be cancelled on its own, and does not appear anywhere as a task. That is the intended reading: it is
  part of the operation, and cancellation is the operation's.
- Meshstudio needs no change: its worker and install stages are portions of ONE command's scale (`WorkerProgress.hpp`),
  and it nests no commands. The first product consumer of the new overload will be a command whose work is naturally
  split into registered sub-commands.

## Rejected options

| # | Option | Why it loses |
|---|---|---|
| D1 | One `ProgressHost` handed from parent to child and back, with save/restore of position and label | The position belongs to the stage (`G14`); the protocol is implicit, needs a storage slot per nesting level, and a parent reporting while the child runs becomes a race the type cannot prevent (`G4`, `G10`) |
| D2 | The framework carves the share automatically from a weight | The framework does not own the caller's scale - the command's `ProgressScope` does; it would have to own it or guess its shape (`G1`, `G4`) |
| D3 | `Snapshot::operationId`, so a chain's hosts are grouped in the list | With a stage owning no host, the only remaining case is "one operation, several tasks", which has no consumer today (`G8`); it also costs a `Snapshot` layout change |
| D4 | A global mode switch, or a per-command "I am a stage" flag | One percentage with two meanings inside one operation; the mode must be a fact of the call site, visible where it is read (`G1`) |
| D5 | A second bar per stage in the status bar | The task list already gives every task its own row and bar; a second ambient bar duplicates it and moves complexity to the presenter (`G7`, `G8`) |
| D6 | Keep the independent child and smooth the jump in the presenter | The presenter would remember where the parent was - state that belongs to the parent (`G7`); the parent's position still jumps underneath |
| D7 | A separate `executeStage(name, args, portion)` function | "Stage" is not a kind of command; the name would also claim the child is not a task when the same command called through the two-argument overload is one. The overload keeps one verb and lets the argument declare the relationship |
| D8 | `executeChild(name, args, ProgressScope& my_scale, double share)` - carve at the call | The framework would advance a cursor it does not own (the scope could belong to another execution) and the signature would carry a mutable, non-movable base type instead of a value (`G10`) |

## Verification

`test_gui`: `CommandManager_AStageChildReportsIntoItsParentsScale` (a 30 % band reporting half of itself lands the
operation at 15 %, one host, one stack entry, the child's label while it runs, the owner's label after),
`CommandManager_AStageChildOfABackgroundChainNeverTouchesTheBar` (the bar still belongs to the holder while a background
stage reports), `CommandManager_ASecondChildIsRefusedWhileOneRuns` (one child runs, the other is refused with the
sentence), `CommandManager_AnEmptyPortionRunsTheChildUnobserved` (the child runs, creates no host and reports nothing).
