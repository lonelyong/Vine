# Proposal - a child command is a task or a stage: the band hand-over

Dated: 2026-12-06. Non-authoritative proposal: the normative text stays in the headers and the design pages it
cites; this page converts to `.ai/design/appfw-progress.md` plus an ADR once it is accepted and implemented.

Follows the review `appfw-progress-2026-12-06-review.md` (F6 open) and the design discussion on what a nested
`LongRunning` child means: the parent awaits it, one parent has one child at a time, and a chain's role is fixed at
creation and inherited.

## 1. Decision requested

Adopt **two explicit nesting modes**, chosen by the call, and leave the registry alone:

| Call | The child is | Main bar | Task list / badge |
|---|---|---|---|
| `executeChild(name, args)` | a separate **task** | takes the bar while it runs (foreground chain) | one row / one badge count |
| `executeChild(name, args, portion)` | a **stage of the parent** | the parent's bar, continuous | nothing |

The second mode is new. It is implemented by handing the child a `ProgressRange` carved from the parent's own scale
("a band"), instead of creating a second `ProgressHost`.

## 2. Why this shape

- The parent **awaits** the child (`executeChild` returns a lazy `Task`; a parent that does not await never starts
  it), so there is exactly one child running at a time and the parent's frame is suspended for the child's whole run.
  A band can therefore be created on the parent's thread and consumed by the child with no ownership hand-over
  protocol (`G4`).
- The chain's **role** is already fixed at creation and inherited by every child (`chain->background`), so a stage
  child cannot touch the bar when its chain is a background task - provided it has no host, which the band mode
  guarantees structurally (`C11`, `G12`).
- A stage is not a task, so it must not appear in the badge or the task list. No host is created for it, so this is a
  property of the registry, not a presenter rule (`G1`).
- The parent must estimate a share either way (`N10` already says a share is an estimate); making the parent carve it
  keeps the estimate where the knowledge is (`G14`: the scale belongs to the step that owns it).

## 3. Vocabulary

| Word | Means | Today |
|---|---|---|
| **operation** | one command chain: root + nested children, one cancel source, one role | exists in `CommandManager::Chain`, not in the progress registry |
| **step** | one command execution in that chain (root or child) | one `ProgressHost` |
| **stage** | a named portion of ONE step's scale | `ProgressScope` (`name()`, `localPos()`, ...) |
| **task** | what the badge counts and the list rows | one host |

The proposal adds no new noun: a **stage child** is a step without a host, reporting into its parent's scale. What it
removes is the sentence "a child is always a task".

## 4. Design points

### 4.1 The mode is chosen at the call, never by a switch (`G1`, `G4`)

- What: two overloads. The presence of the `portion` argument IS the declaration "this child is a stage of mine".
- Why: one percentage with two meanings inside one chain is unreadable (a bar that advances, jumps back, then
  advances again). A per-call choice keeps one meaning per call site, visible in the code the secondary developer
  reads.
- Boundary: a chain may mix modes across different children (task A, then stage B), but a single percentage never
  changes meaning inside one *step*.

### 4.2 A stage gets a band, not a host (`G1`, `G10`)

- What: the parent carves `progress::ProgressRange band = root.next(share)` from its own scope and passes it to
  `executeChild`. The child's `OperationProgress` is bound to `(parent host, band)`: `scope(name, max)` builds a
  `ProgressScope` over the band (no reset), `range()` returns the band once, `setLabel()` writes the parent host.
- Why: no second indicator, no second host, no second label; the bar is monotone because the band is a portion of the
  one scale the bar already draws; the registry cannot list a stage as a task because there is nothing to list.
- Boundary: `ProgressScope`'s own rules apply unchanged - the band is one-shot and move-only, a step that overruns it
  is clamped to the remainder, and a scope that reports nothing completes on destruction (`base-progress.md` C3, R5).

### 4.3 The stage borrows the owner's label, and the owner gets it back (`G3`, `G6`)

- What: on entry the child's title (its `description()`, else its name) becomes the host's label; the label the owner
  had before the hand-over is restored when the child's frame ends. A child that sets its own stage labels refines the
  text in between.
- Why: "the message names the stage that is running" must hold without every parent remembering to rename the bar;
  restoring on return is what stops a stale child label surviving into the parent's next step.
- Boundary: the label is presentation state of the operation, not of the child; the band child never becomes the
  label's owner.

### 4.4 The role, the target and cancellation do not change (`G6`, `G10`)

- What: a band child joins the same chain, so it shares the target and the `stop_source`, and inherits
  `background` - exactly like a task child. The difference is only its progress surface.
- Why: the gate's decision is about what may run beside the slot; nesting does not re-open it.
- Boundary: a band child cannot promote a background chain, because it has no host to promote.

### 4.5 The parent must not report between carving the band and awaiting the child (`G4`)

- What: `root.next(share)` advances the owner's scale past the band. A report emitted before the child runs would be
  ordered after the band and would make the bar jump forward and then back.
- Why: the contract is one line and follows from the base's ordered steps; the parent is suspended while the child
  runs, so the only violation is "report, then await late".
- Boundary: recorded as a requirement and tested; it is not enforced at run time because the framework cannot see the
  parent's scope.

## 5. Public interface

### 5.1 `CommandExecutionContext`

```cpp
virtual vn::async::Task<CommandResult> executeChild(const String& name, const CommandArguments& args,
                                                    progress::ProgressRange portion) = 0;
```

- Appending a virtual keeps the previous slot indices; plugin ABI becomes **23u**.
- Ownership: the range is consumed by the child's frame. The call must be awaited directly; handing the returned task
  to another thread (a detached style) would outlive the parent's scale and is refused by contract, not by the type.
- The overload behaves like `executeChild(name, args)` for registration, validation, history, disabling and the
  refusal results; only the progress surface differs.

### 5.2 `OperationProgress`

Two modes behind one value:

| | owns a scale (today) | a portion of the owner's scale (new) |
|---|---|---|
| `isObserved()` | a host exists | the band is active (an unobserved parent hands an empty range) |
| `range()` | `host.range()` - resets the scale | the band, once |
| `scope(name, max)` | `host.scope(name, max)` - resets, names | a `ProgressScope` over the band, named |
| `setLabel()` | the host's label | the owner host's label |

- The band is borrowed from the execution frame, like the host: a surface kept past `execute()` reads a dead frame.
- A second `range()` / `scope()` on a stage surface yields an inert scope, the same one-run rule as today.
- The mode is a fact of the call, not a flag: `executeChild(name, args)` never produces a band surface.

### 5.3 What a command author writes

```cpp
// Task: the child drives the bar with its own scale (may jump at the boundaries).
co_await context->executeChild(u8"nested_child", args);

// Stage: the child runs inside this share of MY scale (bar continues, no row, no badge).
progress::ProgressRange portion = root.next(30);   // 30 of my 100 units
const auto result = co_await context->executeChild(u8"decode", args, std::move(portion));
```

## 6. What does not change

- `ProgressHost`, `Snapshot`, `View`: no new field, no layout change; `operationId` is **not** added (see `D3`).
- The foreground stack, the badge count and the task list keep counting hosts; a stage child has none.
- `LongRunning` keeps its gate meaning at the top level; for a band child it does not decide observation (the band
  does), and the framework does not create a host for it either way.
- Cancellation stays chain-wide; a stage child's `isCancelled()` is the operation's.

## 7. Rejected options

| # | Option | Why it loses |
|---|---|---|
| D1 | One `ProgressHost` handed from parent to child and back (save/restore position and label) | The position belongs to the stage (`G14`); the hand-over needs an implicit protocol and a storage slot per level, and a parent worker reporting during the child is a data race the type does not prevent (`G4`, `G10`) |
| D2 | Framework carves the share automatically from a weight | The framework does not own the parent's scale - the command's scope does; it would have to own it or guess the shape (`G1`, `G4`) |
| D3 | `Snapshot::operationId` now, to group a chain's hosts | With stages having no host, the only remaining case is "one operation, several tasks", which has no consumer today (`G8`); it also costs a `Snapshot` layout change |
| D4 | A global "mode" switch or a command-level flag | One percentage with two meanings; the mode must be a fact of the call site (`G1`) |
| D5 | A second bar per stage in the status bar | The task list already gives each task its own row and bar; a second ambient bar duplicates it (`G7`, `G8`) |
| D6 | Keep the independent child and smooth the jump in the presenter | The presenter would remember where the parent was - state that belongs to the parent (`G7`); the parent's position still jumps underneath |

## 8. Tests

| # | Criterion | Shape |
|---|---|---|
| T1 | a stage child reports into the parent's scale: 50 % of a 30 % band puts the owner at offset + 15 % | `test_gui`: a command that carves 30 and a child that reports half |
| T2 | a stage child creates no host: `activeHostCount()` and `currentView().foreground.size()` do not change, the parent stays the bar's owner | same case |
| T3 | the label becomes the child's title on entry and returns to the owner's label on exit; a child-set stage label shows in between | same case |
| T4 | a stage child of a background chain never touches the bar | a background command with a stage child; the presenter's foreground host stays null |
| T5 | a stage child that overruns its band is clamped, and one that reports nothing still completes its band | `test_gui`, mirroring `AStageNeverSpendsAnotherStagesShare` |
| T6 | `executeChild(name, args)` still pushes the bar (task mode) | existing `CommandManager_NestedLongRunningChildInheritsItsChainsRole` |

## 9. ABI, migration and order

1. `OperationProgress` gains the band mode (value type; `CommandExecutionContext::progress()` unchanged).
2. `CommandExecutionContext::executeChild(name, args, portion)` appended; plugin ABI **23u**; `appfw-plugin-system.md`
   §9.3 records it.
3. `CommandManager`: a context carrying the parent host and the band; no host for a band child; label hand-over and
   restore around the child's frame.
4. Docs: `appfw-progress.md` (a new design point + the interface table rows), `appfw-command-manager.md` 2.3 / F2 /
   the interface table, `Command.hpp` for all three refusals and the one-shot rule.
5. An ADR records the decision and `D1`-`D6`; this page is deleted then.

No migration for existing commands: the two-argument overload keeps its meaning.

## 10. Open questions to settle before coding

| # | Question | Recommendation |
|---|---|---|
| Q1 | Does the framework write and restore the stage label, or does the parent pass the label? | Framework writes the child's title and restores the owner's label: one source of names, nothing to remember |
| Q2 | Is `LongRunning` required for a band child to report? | No: the band is the declaration; the flag is ignored for a band child (documented, no silent inert surface) |
| Q3 | Does a zero or empty band refuse the call, or run the child unobserved? | Run unobserved (the parent may be unobserved itself); one rule, no branch |

## 11. References

- `.ai/design/base-progress.md` C3 / R5 / R7 - one-shot ranges, clamping, one scope per thread.
- `.ai/design/appfw-progress.md` 2.4 / 2.5 / 2.6 / C7 / C11 - the slot, the background role, the presenters.
- `.ai/design/appfw-command-manager.md` 2.3 / F2 / C2 - the chain, the role, the nesting depth.
- `.ai/decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` - the slot and the background role.
- `appfw-progress-2026-12-06-review.md` F6, §10 - the findings this proposal closes.
- Industry shapes this proposal is checked against: Eclipse Jobs `SubMonitor.split()` (a parent hands a child a work
  share), VS Code `window.withProgress(...)` (one reporter, sub-steps increment it), IntelliJ's `ProgressIndicator`
  (one percentage, a second line names the current step). All three keep ONE percentage per user-visible operation;
  none lets a sub-step restart the bar.
