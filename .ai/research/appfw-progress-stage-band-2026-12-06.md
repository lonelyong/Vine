# Proposal - a child command is a task or a stage: the band hand-over

Dated: 2026-12-06. Non-authoritative proposal: the normative text stays in the headers and the design pages it
cites; this page converts to `.ai/design/appfw-progress.md` plus an ADR once it is accepted and implemented.

Follows the review `appfw-progress-2026-12-06-review.md` (F6 open) and the design discussion on what a nested
`LongRunning` child means: the parent awaits it, one parent has one child at a time, and a chain's role is fixed at
creation and inherited.

**Revision 2 (same date).** The mechanism stays: a portion of the parent's scale is base's existing "portion"
concept (`ProgressRange`), and every alternative below either invents a second progress model or hides the hand-over
in a protocol. What changed is the semantics and the safety around it:

- **The child's code is mode-blind.** `scope(name, max)` and `setLabel()` mean the same thing in both modes; only
  where the numbers land differs. That is the promise a secondary developer relies on, and it is what lets a command
  move from task to stage by changing the CALL, not the body.
- **The message line is a borrow, like the share.** The framework writes the child's title on entry and restores the
  owner's label on exit; one rule covers both things a stage takes from its owner.
- **"One child at a time" is enforced**, not assumed: a second `executeChild` while one is outstanding is refused.
- **An empty portion means "run unobserved"**, not an error: a parent without a progress host still runs its child.
- **The instance overload stays task-only** (`executeChild(unique_ptr<Command>)`); a parameterised child that should
  be a stage has no consumer today (`G8`, backlog).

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
- **The child does not know which mode it is in** (`G4`). Its body opens stages with `scope(name, max)` and reports
  steps; whether those numbers advance its own indicator or a portion of its parent's is the caller's declaration. A
  command - and a helper like `runOnWorker` - therefore reads the same in both modes, and a command moves from "task"
  to "stage" by changing the call, never the body. A mode the child had to branch on would be a convention the
  framework transferred to every author (`G7`).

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

### 4.3 The stage borrows the message line and returns it (`G3`, `G6`)

- What: a stage child borrows TWO things from its owner - a portion of the scale and the message line. On entry the
  child's title (its `description()`, else its name) becomes the owner host's label; on exit the label the owner had
  before the hand-over is restored, whatever the child's outcome. A child that sets its own stage labels refines the
  text in between.
- Why: read as ONE rule - "a stage borrows what its owner has" - the two writes stop being magic: the child is named
  without doing anything, and the owner is named again without remembering to. The alternative, requiring the parent
  to pass a label, adds a fourth argument whose relation to the portion is unchecked (a parent could name one stage
  while embedding another), and the alternative of leaving the owner's stale label in place names the wrong stage.
- Boundary: the label is presentation state of the OPERATION, not identity of the child; the stage child never becomes
  the label's owner, and a task child (mode A) keeps its own host and its own label.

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

### 4.6 One child at a time is enforced (`G4`, `G10`)

- What: a `CommandExecutionContext` remembers that it started a child and clears the mark when the child returns; a
  second `executeChild` while the mark is set is refused with `Failed` and a sentence saying to await the first. All
  four child shapes share the guard.
- Why: the chain is a stack and the bar is a breadcrumb, so two concurrent children would be recorded as one inside
  the other - a lie the type can prevent. The band makes it worse: two bands carved from one scale would interleave
  their reporting with no order. The parent cannot await two children at once anyway, so refusing costs nothing a
  correct command needs (`G4`: the invariant is written in the code, not in a comment).
- Boundary: parallel work belongs inside ONE child (which carves its own portions, `base-progress.md` R7) or in a
  background task of its own; a command that needs two concurrent children is asking for a different shape, not a
  relaxed guard.

### 4.7 The child's code never sees the mode (`G1`, `G7`)

- What: `OperationProgress` keeps ONE meaning per name in both modes. `scope(name, max)` opens a stage of THIS
  execution's scale and names it; `setLabel(label)` names the running stage; `isObserved()` answers "is there a scale".
  `range()` is "the root of this execution's scale" - a step that owns its scale starts it at zero, a stage's root is
  the portion it was given, which is already positioned.
- Why: a second surface per mode (a "StageProgress" beside an "OperationProgress") would double the API a command has
  to learn and split every helper that takes a progress surface today.
- Boundary: the mode is visible where it is DECLARED (the parent's call) and through `isObserved()`, never as a flag
  the child branches on.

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
  refusal results; only the progress surface differs. A second child started before the first returned is refused by
  the one-child guard (`4.6`), and a default-constructed portion is legal: it means "this child runs unobserved".
- The two-argument overload says in its own doc that its child is a separate **task**; the three-argument one says its
  child is a **stage**. The word "child" stays true in both: same chain, same target, same cancellation.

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
- The mode is a fact of the call, not a flag: `executeChild(name, args)` never produces a band surface, and nothing on
  the command-facing surface lets a child learn which one it received (`4.7`).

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
- `executeChild(unique_ptr<Command>)` stays task-only; a stage form waits for the first command that is both
  parameterised by its parent and a stage of it (`../backlog/appfw-command-manager.md`).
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
| D7 | A second function name (`executeStage(name, args, portion)`) instead of an overload | "Stage" is not a kind of command, and it implies the child is a stage in every call; a name that also claims the child is not a task would be false when the same command is called through the two-argument overload. The overload keeps one verb and lets the argument declare the relationship |
| D8 | `executeChild(name, args, ProgressScope& parent_scale, double share)` - carve at the call | The framework would advance a cursor it does not own and cannot validate (the scope could belong to another execution), and the API would carry a mutable, non-movable base type instead of a value. The misuse it prevents (reporting between carving and awaiting) is one line of contract; the ownership it weakens is structural (`G10`) |

## 8. Tests

| # | Criterion | Shape |
|---|---|---|
| T1 | a stage child reports into the parent's scale: 50 % of a 30 % band puts the owner at offset + 15 % | `test_gui`: a command that carves 30 and a child that reports half |
| T2 | a stage child creates no host: `activeHostCount()` and `currentView().foreground.size()` do not change, the parent stays the bar's owner | same case |
| T3 | the label becomes the child's title on entry and returns to the owner's label on exit; a child-set stage label shows in between | same case |
| T4 | a stage child of a background chain never touches the bar | a background command with a stage child; the presenter's foreground host stays null |
| T5 | a stage child that overruns its band is clamped, and one that reports nothing still completes its band | `test_gui`, mirroring `AStageNeverSpendsAnotherStagesShare` |
| T6 | `executeChild(name, args)` still pushes the bar (task mode) | existing `CommandManager_NestedLongRunningChildInheritsItsChainsRole` |
| T7 | a second child started before the first returned is refused, with the sentence that says to await it | `test_gui`: two `executeChild` calls without awaiting the first |
| T8 | a stage child of a parent without a host runs unobserved and touches nothing | `test_gui`: a non-LongRunning parent hands a default-constructed portion |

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

## 10. Questions settled for this revision

| # | Question | Answer |
|---|---|---|
| Q1 | Does the framework write and restore the stage label, or does the parent pass it? | The framework borrows the line and returns it (`4.3`); a passed label would be a fourth argument nothing checks |
| Q2 | Is `LongRunning` required for a band child to report? | No: the band is the declaration, and the flag is ignored for a stage child (`5.2`, `6`) |
| Q3 | Does an empty band refuse the call, or run the child unobserved? | Runs unobserved: a parent without a host still runs its child, and one rule covers both (`5.1`) |
| Q4 | When does the instance overload get a stage form? | When a command that is both parameterised by its parent and a stage of it exists; backlog until then |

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
