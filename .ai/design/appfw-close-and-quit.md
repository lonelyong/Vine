# Closing a document and quitting the application

> **Status**: current
> **Last verified**: 2026-12-27
> **Scope**: what happens to running work when a document closes or the application quits - who may refuse, who
> asks, what the user is told, what an unattended host does instead of asking, and what the framework guarantees when
> work does not stop. It does not describe the document model (`appfw-document-model.md`), the admission half of the
> busy policy (`appfw-command-manager.md` 2.3), or the progress presenters (`appfw-progress.md`).
> **Sources**: `Application.hpp`, `Application.cpp`, `DocumentManager.hpp`, `DocumentManager.cpp`, `CommandManager.hpp`,
> `CommandManager.cpp`, `gui/Window.hpp`, `Window.cpp`, `gui/CentralDocumentHost.cpp`, `UserIO.hpp`, `tests/test_gui`,
> `tests/test_appfw`.
> **Backlog**: `../backlog/appfw-close-and-quit.md`

## 1. Overview

### 1.1 Problem and background

Two lifecycle acts destroy state that something else is still using, and the two are not the same act:

- **Closing a document** destroys one object in the open set. A running command chain holds the document it
  resolved as its target as a *borrowed* pointer for the whole frame, and a document command that has not
  committed yet leaves the document looking clean, so the document's own `canClose()` answers "yes". The document
  therefore cannot decide this question about itself.
- **Quitting the application** destroys the command manager, the user IO, the plugins and the event bus. A frame
  still live when that starts resumes into freed memory.

The facts exist but live apart: the command manager knows which chain acts on which document
(`isTargetBusy()`), `Application` composes that as `DocumentManager`'s close gate, a document answers for its own
content (`canClose()`), and `Application::shutdown()` drains the chains before it tears anything down. What is
missing is the part a user experiences: a refusal that reaches the initiator, a quit that can be refused at all, and
a place to ask. None of the three document-close paths shows the reason the gate returned - two say nothing at all,
and the console command substitutes a sentence of its own - and the window close has no seam, so a product cannot ask
before the process ends.

### 1.2 Goals

- One predicate per act, one owner, and every entry of that act asks it.
- A refusal is a value that reaches the party that initiated the close, and that party presents it.
- A document that cannot close silently is asked about at ONE point in the framework, and the question is the
  application's (`F8`).
- A question that yields does not decide alone: the rule it was asked after is asked again before the act it allows
  (`2.14`).
- A command that closes its own target closes it after its frame, because the target is borrowed until then.
- Quitting is two phases: a request that may be refused before anything is destroyed, and a teardown that never
  asks and never blocks forever.
- The framework exposes gates and presents through `UserIO`; it never chooses a dialog on the product's behalf.
- An unattended host answers a quit request by policy: cancel the work, or let it finish and exit with the work's own
  outcome; the exit code reports which happened.
- Abandonment is bounded, named and warned about; it is never silent.

### 1.3 Non-goals

- No framework-level quit dialog and no "force quit" answer type: the product composes its question and acts
  before it answers a gate (`2.7`, `D3`).
- No execution-owned document: `CommandTarget` stays a borrow (`D2`, decided in
  `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` `D10`).
- No queue of close or quit requests, and no automatic takeover of running work (`D1`).
- No save prompt in the framework: the framework hands in a QUESTION SEAM and asks it at one point (`F8`), while
  what the question shows - a dialog, a policy answer, or nothing at all - is the application's (`2.5`, `2.7`).
- No asynchronous close: closing is a synchronous lifetime act (`D5`).
- No `--unattended` switch and no mode that changes several behaviours at once: unattended is
  `isInteractive() == false`, and the answer to a quit request is its own setting (`2.10`, `D7`).

### 1.4 One-paragraph conclusion

A close is refused rather than cancelled: `DocumentManager::close()` asks one gate (composed by `Application`
from `isTargetBusy()`) before the document's own `canClose()`, a refusal changes nothing and returns its reason to
the initiator, which presents it through `UserIO`. When the document's own rule refuses, the application's question
(`setCloseQuestion()`) decides whether the close still happens - and the gate answers once more after it, because a
question that yields leaves a live event loop behind, in which work can start on the document being closed. A command
never closes its own target inside its frame; it closes after the frame. A quit is two phases: a request that a product may refuse through a window close gate,
and a teardown that cancels the pending input read, cancels every chain, waits a bounded time, warns when it
gives up, and only then unloads. The framework guarantees the order and the bound; the product owns the question.
A host with nobody to ask answers a quit request by policy instead - cancel the work and report the shell's
interrupted status, or let the work finish and report its own outcome - while a document close stays a refusal.

## 2. Design Points

### 2.1 Two acts, one vocabulary

- What it is: the terms this page uses, and what each one is not.

  | Term | Means | Not to be confused with |
  | --- | --- | --- |
  | close (a document) | end one document's life; the open set loses it | a plugin `unload()`, or `save()` - closing does not save |
  | quit (the application) | end the process: the loop stops, then the teardown runs | closing a window - a window closes, the application quits |
  | `shutdown` | the teardown that runs after the loop stopped (`Application::shutdown()`) | quit - shutdown is the consequence, never the request |
  | close gate | the rule asked before a close is allowed | `canClose()` - the document's own answer about its content |
  | close answer | the three answers EVERY close rule gives: allowed, refused with a sentence, cancelled | `CloseResult` - that one reports WHICH rule refused and the sentence |
  | close question | the application's answer, asked only when `canClose()` refused and after the gate allowed | the gate - that one reports other work, not a person's choice; a `UserIO` read - this one is synchronous |
  | quit question | the product's answer asked in the window gate before the process ends | the close question - that one is per document, and the framework asks it |
  | busy | a live chain whose recorded target is that document | `Application::isBusy()` - a wider fact that includes the boot |
  | interaction slot | the one pending user-input read | the foreground command slot - a different resource |
  | drain | request stop on every chain and wait, bounded (`cancelAllAndWait()`) | cancel alone - cancelling without waiting leaves a live frame |
  | abandon | stop waiting and tear down with a chain still live | "force quit" - too many meanings to be a contract |
  | quit request | a host asking the process to end, before anything is destroyed | `exit()` - the verb that stops the loop |
  | quit policy | what the process does with a quit request nobody can answer (`WaitForWork` / `CancelWork`) | a prompt - an unattended host never asks |
  | unattended | `UserIO::isInteractive()` is false: nobody can be asked | a mode switch - one fact already has one flag (`--non-interactive`) |
  | document id | the stable identity a manager issues for one open document; a close that outlives its frame carries it | the `Document*` - a borrow that ends at the document's close |
  | not open | the manager holds no document with the requested id | refused - nothing was asked and nothing changed |

- Why: the naming error that produced the defects below was one word for two subjects ("is it busy?" asked of
  the application, the slot and the document), so the predicate lost its subject (`G1`, `G4`, `G12`).
- Boundary: a command's verbs are verbs (`close()`, `cancelAllAndWait()`); a question about state is a noun
  accessor (`isTargetBusy()`, `hasPendingInput()`). A name that hides a cost is a defect even when it is short.

### 2.2 One gate per act, asked by every entry

- What it is: `DocumentManager::close()` is the only way a document closes, and it asks, in one fixed order, the gate
  `setCloseGate()` holds, then the document's own `canClose()`, then - only when that refused - the question
  `setCloseQuestion()` holds, and every one of them answers the one `CloseAnswer` type. `Application` composes the gate
  from `isTargetBusy()`. A window close is gated the same way (`F5`), so an operating-system close request and a
  programmatic `close()` get one answer.
- Why: the same question answered at the call sites drifts - the tab, the floating window and the `close_document`
  command already answer it three ways (`G1`, `G5`, `G6`). The order is the framework's for the same reason: work
  still acting on the document is answered before content a user can keep, because a save asked while a task runs
  promises content that task may still change (`2.14`).
- Boundary: the document gate is internal composition (the application wires two services); the question is the
  application's because asking needs a user interface; the window gate is product-facing because only a product knows
  what unsaved state it has (`2.7`).

### 2.3 The gate speaks about other work, because a command defers its own close

- What it is: the intended question is "is a live chain acting on this document, other than the one asking". The
  predicate answers "is a live chain acting on it", and a command reaches the intended answer by asking after its
  own frame, when its borrow of the target has ended.
- Why: the predicate has no notion of "the asker", so a command that closes its target inside its own frame
  refuses itself. A probe that does exactly that observes `isTargetBusy()` true and `close()` false, with the
  document still open (`F3`, `P1`).
- Boundary: no chain identity is added to the public surface. Teaching `isTargetBusy()` to exclude the asker
  would expose the chain type to every command and would still leave the target borrowed while the close runs;
  moving the close after the frame removes both problems (`G4`, `G7`).

### 2.4 A refusal is a value, not a log line

- What it is: `close()` reports which rule answered (`CloseRefusal`) and, when it refused with something to say, its
  sentence (`F2`). The party that requested the close presents that reason.
- Why: a close that reports only "no" is the failure mode this value exists to remove - the tab and the floating
  window showed nothing at all, and the console command substituted a sentence of its own (`G4`, `G11`).
- Boundary: THE OUTCOME IS ONE FACT, HELD ONCE. `CloseResult` stores the answering rule, and `None` is the close
  itself, so `isClosed()` derives from it: an outcome cannot say "closed" and name a refusing rule at the same time,
  and there is no default value that would spell that impossible pair (`G1`, `G4`). The manager returns the outcome and
  never presents it; the console command turns the sentence into its output, and the GUI host writes one `UserIO` line
  through the same `presentCloseRefusal()` the window's gate uses (`4.7`).

### 2.5 The framework never chooses a dialog

- What it is: a refusal is presented through `UserIO` (`putString()` for a line, the console panel for a headless
  host). A modal dialog is a product decision made inside a gate the product installed.
- Why: the framework has no confirm surface (`UserIO` offers `putString()` and the asynchronous `get*Async()`
  reads), a headless host has nobody to answer a dialog, and a framework that picks a dialog decides presentation
  for every product (`G2`, `G7`).
- Boundary: `UserIO::isInteractive()` tells a host whether a question can be asked at all; a gate that asks must
  answer by policy when it is false.

### 2.6 Quitting is two phases

- What it is: phase one is the *quit request* - the last window is about to close; the product may refuse it
  through the window gate. Phase two is the *teardown* - `run()` returns and `Application::shutdown()` cancels the
  pending input read, cancels every chain, waits at most `exclusiveDrainTimeout()` while delivering the calls posted
  to the application thread and refusing new top-level chains (so a cancelled chain parked on `resumeOnMainThread()`
  can unwind without a pumped callback starting work outside the drain's snapshot), then unloads the plugins, drains
  the bus and saves the configuration.
- Why: `shutdown()` runs after the loop has stopped, so nothing it calls can ask a question; a question asked
  there would have no one to show it and no way to be refused. The phase boundary is where "may this happen?" is
  answered and "make it happen" begins (`G3`, `G4`).
- Boundary: `Application::exit()` stays the loop verb and is callable from any thread; it is not the place for a
  question, because a request may arrive from a worker and must not block it.

### 2.7 A quitting product composes its question; the framework does not

- What it is: a product that must ask before quitting installs the window close gate, reads the facts the
  framework publishes (`documents()` with `isDirty()`/`canClose()`, `CommandManager::isTargetBusy()` per document, the
  task list), asks its own question, performs the chosen action (cancel a task, save a document), and then answers the
  gate: allowed, refused with a sentence, or cancelled by the user (nothing presented).
- Why: "wait for it", "cancel it and quit" and "quit anyway" are not framework choices - each is an action on
  product-owned state. An answer type would make the framework perform product actions (`G7`, `G8`).
- Boundary: meshstudio deliberately does not ask: its documents keep no write-back source, so a dirty document
  may close and the gate stays unset (`meshstudio.md` `N5`). A product with a file-backed document is the
  consumer that installs the gate - RobotStudio is the first (`robotstudio.md` `F29`), and `2.15` states the order it
  follows. The console REPL already answers this question for dirty documents - `quit` is refused with a reason and
  `quit!` discards (`app-vntest-cli.md` `F6`) - and that product spelling, not a framework answer type, is the shape
  a second product copies.

### 2.8 Abandonment is bounded, named and warned about

- What it is: when the drain exceeds its bound, `shutdown()` logs that the chains did not stop and continues.
  A command still live at that point must not touch the manager, the user IO, the plugins or the bus. While the drain
  waits on the application thread it delivers the calls posted there (the same pump the synchronous plugin door uses,
  every posted `MetaCall`), so "cooperative" includes a chain whose next step resumes on the application thread even
  though the loop has stopped. New top-level chains are refused for the duration of the drain, so a delivered callback
  cannot start work the snapshot missed.
- Why: the alternative is a process that never exits; the bound is the price and it is written down (`G10`). Blocking
  the application thread without delivering its queue would make the bound expire for a command that did observe its
  stop token, and report a false abandonment.
- Boundary: the bound is a duration, not a guarantee - a cooperative command observes its stop token and ends; an
  uncooperative one is outside the framework's protection from that moment on.

### 2.9 A gate may ask a question, because a click is not a frame

- What it is: a synchronous gate may run a modal dialog on the application thread. It is asked once per close or
  quit request, never on a per-frame path.
- Why: `G14` separates the cost that may reshape a design from the cost that is paid once. A question answered by
  a human is paid once and then lives with the result; it does not compete with the frame budget, so it does not
  justify an asynchronous answer type (`G14`, `G10`).
- Boundary: the gate must not be asked under a manager lock, must not close documents itself, and must not be used
  from a per-frame path.

### 2.10 Unattended is a fact; the answer to a quit request is a policy

- What it is: "unattended" is not a mode - it is `UserIO::isInteractive()` answering false (a pipe, a batch run,
  `--non-interactive`, a `Server` host). The policy answers every quit request that cannot be asked: a signal always,
  and any request when nobody is present. `QuitPolicy::CancelWork` - the default and today's behaviour - stops the
  running work and quits; `QuitPolicy::WaitForWork` lets it finish and then quits with the work's own outcome.
- Why: a person can be asked and a script or an agent cannot; without a policy the only choices are "wait on a prompt
  nobody sees" and "always destroy the work". The two answers are a choice about the work, so the values name the
  work (`CancelWork` / `WaitForWork`); a value called `Cancel` would read as "cancel the quit" (`G4`).
- Boundary: the value describes how this process is RUN, so it lives with the host profile vocabulary and is set per
  invocation (a product default in `AppConfig`, overridden by the parsed command line) - not on a document or a
  command (`G14`). `WaitForWork` has no framework deadline: a deadline shorter than the work is `CancelWork` wearing
  another name (`D8`); the escalation is a second request or the orchestrator's hard kill.

### 2.11 A signal is an instruction; a window close may be asked

- What it is: both end the process, and their conventional answers differ. `SIGINT` and `SIGTERM` are instructions:
  the host answers them from `QuitPolicy` and never prompts. A window close is an instruction too, but the desktop
  convention is that the application may refuse it and ask - that is the window gate (`F5`).
- Why: a signal handler cannot show a dialog (it runs asynchronously and may only marshal), and an interrupt
  conventionally stops rather than asks; a window close is initiated at a point where a person expects a question
  (`G6`).
- Boundary: the handler marshals to the application thread and touches no framework object; the policy is read
  there (`N6`, `P9`).

### 2.12 A document close is refused when nobody can answer, never auto-cancelled

- What it is: an unattended document close gets the same answer as an attended one - a refusal with a reason.
  Nothing about "unattended" makes cancel-and-close sound.
- Why: closing destroys what the running frame borrows, and a close cannot await the cancel inside itself (`D1`). In
  the same moment, a *process* stop can be answered by policy because cancelling chains is an action the manager can
  perform; closing a document mid-frame is not.
- Boundary: "cancel the task, then close" is a sequence the caller performs (it can read the task list and cancel),
  not a mode of `close()`.

### 2.13 A close that outlives its frame names the document by id
- What it is: `DocumentManager::documentId()` returns the stable `DocumentId` a manager issued when it adopted a
  document. `close(DocumentId)` is the form a deferred close uses; `close(Document*)` remains for a caller whose
  pointer is a live borrow. Both run one close path, and both answer `NotOpen` when the manager holds no such document.
- Why: `afterExecution()` runs a step after the frame that borrowed the document. That frame's pointer is invalid, and
  the allocator may hand the same address to a later document, so closing by address would destroy a document the
  caller never named - a lifetime defect the type system would otherwise let through (`G1`, `G4`, `G10`). An id is a
  value that stops matching at the close, so a stale request can only report `NotOpen`.
- Boundary: ids are manager-scoped and never reused; `0` means "not held". This is not a document registry and it does
  not make a pointer safe past close - a caller with a live borrow still closes by pointer, and a caller naming the
  document later must capture the id before the borrow ends.

### 2.14 A question yields, so the gate answers again

- What it is: after the application's question returned an ALLOWED answer, the close path asks the gate a SECOND time,
  and only an allowed answer lets the document leave the set.
- Why: the question exists because a person answers it, so it runs a modal - and a modal leaves the event loop live
  while the answer is outstanding, during which a chain can start, or one already scheduled can act on the document.
  The gate's first answer was true for one instant, and closing on it would destroy what the new chain holds: the very
  use-after-free the gate exists to prevent (`G4`, `G10`; the check-then-act shape). The second ask is one call per
  close request - a click, not a frame - and the gate is cheap by contract (`G14`).
- Boundary: only the gate is asked again. `canClose()` is not, because the question answered exactly its refusal, and
  re-asking it would pose the same question twice and could loop when the answer was "discard". The document is
  RE-RESOLVED by its id after the question, because a close delivered from inside the dialog's event loop may already
  have ended it - the outer request then answers `NotOpen` instead of touching what it resolved before the question. A
  change that begins AND settles inside the dialog is the answer's own risk (`P16`); a change still being made is
  reported by the second ask, because every content change in this tree is a command.

### 2.15 The quit question follows the close's order and its revalidation

- What it is: a product that installs the window gate asks, in ONE order, the same two facts a document close asks:
  work still acting on an open document first (refused with a sentence naming the command, before any question), then
  every document whose own rule refuses a silent close (the same question, once per document), then the work again once
  a question ran. A cancelled question answers `CloseAnswer::cancel()`, which presents nothing.
- Why: both acts lose the same state, so a second order would answer one question two ways (`G6`); work first is
  `2.14`'s reason (a save offered while a task runs promises content that task may still change), and asking again is
  `2.14`'s reason too - the questions run modals, and quitting is what destroys the chains (`G10`). The open set is
  read by ID for every question, so a document that closes while another is being asked about is skipped instead of
  dereferenced (`C17`'s rule, applied to the product's loop).
- Boundary: the framework does NOT run this sequence - the product composes it inside the gate (`F5`). What the
  framework owns is the vocabulary (`CloseAnswer` distinguishes allowed / refused / cancelled) and the presentation of a
  refusal. Work with NO document is not a reason to refuse: the per-document `isTargetBusy()` is the published fact
  (`2.7`), and the teardown drains the chains; a product that must keep such work states it in its own gate (`N9`).
  RobotStudio is the first consumer (`robotstudio.md` `F29`), and its suites pin the order (`T18`).

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Document close gate | `close()` asks the gate, then `canClose()`; a refusal changes nothing | landed |
| F2 | A refusal reaches the initiator | `close()` returns the reason and which half refused; the initiator presents it through `UserIO` | landed |
| F3 | A command closes its own target once its execution has ended | `close_document` closes instead of refusing itself; the refusal still reaches the user | landed |
| F4 | The refusal names the work | the reason names the command that is acting on the document | landed |
| F5 | A window close can be refused | a product can ask before the last window closes and the process ends | landed |
| F6 | Quit: request, drain, teardown | pending input released, chains cancelled, bounded wait, warning on overrun | landed |
| F7 | Unattended quit: cancel or wait | nobody to ask; the policy cancels the work or lets it finish, and the exit code reports which | landed |
| F8 | The application's close question | asked only when `canClose()` refused, after the gate; `true` allows the close, and the gate is re-asked after it | landed |

### 3.1.1 F1 Document close gate

- **Behaviour**: `DocumentManager::close()` asks the installed `CloseGate` first, then `canClose()`, and - when that
  refused - the application's close question (`F8`); a refusal changes nothing. `Application` composes the gate from
  `isTargetBusy()`. A chain records the document its dispatch resolved - a background chain included - so a
  background task refuses the close of the document it was dispatched with (`P4`).
- **Constraints** (`C1`, `C2`, `C3`).
- **Requirements** (`R1`).
- **Acceptance** (`T1`).
- **Caveats** (`P2`, `P4`).

### 3.1.2 F2 A refusal reaches the initiator

- **Behaviour**: `close()` returns a `CloseResult`: whether it closed, which rule refused (`Gate` = the live chain,
  `Document` = the document's own `canClose()`, `Question` = the application's answer, `NotOpen` = the manager holds no
  such document), and the sentence the refusing rule stated. The tab's button and a floating window's button present
  that sentence through `UserIO`; the console command (`close_document`) prints it after the frame. A `Document` refusal
  carries no sentence and no host invents one: what "cannot close" means is the type's own judgement, and it may
  already have asked the user itself. A gate's and a question's sentence are presented through
  `presentCloseRefusal()` - the window gate passes the `CloseAnswer` it was given, a document close passes the
  `CloseResult` it was returned - so every close path shows the same answer through one implementation.
- **Constraints** (`C3`, `C4`, `C6`).
- **Requirements** (`R2`).
- **Acceptance** (`T2`).
- **Caveats** (`P2`, `P7`).

### 3.1.3 F3 A command closes its own target once its execution has ended

- **Behaviour**: the context's `afterExecution()` runs a step on the application thread once this run's stack entry and
  run count are gone, so the gate answers about OTHER work and the close succeeds. `close_document` captures the
  document's id while its borrow is live, uses it after the frame, and presents a refusal through
  `presentCloseRefusal()`.
- **Boundary**: the step is queued, so it is ordered against THIS run only. A top-level execution's step is also ordered
  against its whole chain (that chain is the one frame); a nested step's is not - when the loop delivers it, the parent
  may still be running, may have finished, or may have moved on. `close_document` therefore declares
  `CommandFlags::TopLevelOnly`, and a nested run is refused with `NotApplicable` before its body: the same
  nested call used to close the document or to be refused depending on whether the parent happened to suspend.
- **Constraints** (`C5`).
- **Requirements** (`R3`).
- **Acceptance** (`T3`).
- **Caveats** (`P1`).

### 3.1.4 F4 The refusal names the work

- **Behaviour**: `CommandManager::busyCommandName()` returns the innermost running command of a chain that declared
  the document, so the application's gate composes "`<command>` is acting on this document" instead of "a command".
  The gate `Application` installs asks `isTargetBusy()` for WHETHER and `busyCommandName()` for WHO, and the two read
  the same chains and the same declaration.
- **Constraints** (`C3`).
- **Requirements** (`R2`).
- **Acceptance** (`T2`).
- **Caveats** (`P3`).

### 3.1.5 F5 A window close can be refused

- **Behaviour**: `gui::Window::setCloseGate()` installs a rule asked on every close request - the operating system's
  decoration or `close()` - before the widget acts on it. It answers one of three things (`CloseAnswer`): allowed;
  refused with a sentence, which ignores the close and presents the sentence through `UserIO`; or cancelled by the
  user, which ignores the close and presents nothing. With no gate the close behaves as it always did. This is where a
  product asks before the process ends, and `2.15` states the order.
- **Constraints** (`C4`, `C6`, `C7`, `C18`).
- **Requirements** (`R4`, `R5`).
- **Acceptance** (`T4`, `T17`).
- **Caveats** (`P5`, `P6`).

### 3.1.6 F6 Quit: request, drain, teardown

- **Behaviour**: the request phase may be refused (`F5`); the teardown cancels the pending input read first
  (`cancelPendingInput()`), then cancels every chain and waits (`cancelAllAndWait()`, delivering application-thread
  posted calls and refusing new top-level chains while it waits on that thread), warns when the bound runs out, and
  then unloads the plugins, drains the bus and persists the configuration. Calling `shutdown()` twice is harmless.
- **Constraints** (`C8`, `C9`).
- **Requirements** (`R6`).
- **Acceptance** (`T5`).
- **Caveats** (`P8`).

### 3.1.7 F7 Unattended quit: cancel or wait

- **Behaviour**: a stop signal is answered by `QuitPolicy`, answered on the application thread and never by a prompt.
  `CancelWork` requests a stop on every chain, releases a pending read and exits with the shell's interrupted status
  (today's `SIGINT` path). `WaitForWork` lets the live chains finish and exits with the work's own outcome; a second
  request during the wait escalates to `CancelWork`. `SIGTERM` is the same request, with the shell's terminated
  status. A host with nobody to ask answers its own quit requests the same way.
- **Constraints** (`C10`, `C11`, `C12`).
- **Requirements** (`R7`, `R8`).
- **Acceptance** (`T7`, `T8`, `T9`).
- **Caveats** (`P9`, `P10`, `P11`, `P12`).

### 3.1.8 F8 The application's close question

- **Behaviour**: `DocumentManager::close()` asks the installed `CloseQuestion` exactly when `canClose()` refused, after
  the gate allowed. An answer that is not allowed returns `CloseRefusal::Question` with the question's own sentence
  (a save that could not happen says why) or none (the user cancelled); an `allow()` answer lets the document close
  once the gate is asked again (`2.14`). With no question installed a refused `canClose()` stays the whole answer,
  which is what a headless host and a product with nothing to ask need.
- **Constraints** (`C7`, `C15`, `C16`, `C17`).
- **Requirements** (`R9`).
- **Acceptance** (`T13`, `T14`, `T15`, `T16`).- **Caveats** (`P16`).

## 4. Public Interface

### 4.1 `DocumentManager`

| Interface | Contract | Note |
| --- | --- | --- |
| `close()` | asks the gate, then the document, then - when it refused - the application's question; the result says whether it closed, which rule refused and why | `F1`, `F2`, `F8`, `2.14` |
| `close(DocumentId)` | closes the open document with that id; `NotOpen` when none has it | `F3`, `2.13`; the form a deferred close uses |
| `documentId()` | the stable id of an open document, `0` when this manager does not hold it | `2.13` |
| `setCloseGate()` | installs the rule asked before a close; empty removes it | internal composition by `Application`; asked a second time when a question runs (`2.14`) |
| `CloseGate` | `CloseAnswer(const Document*)` | the type of the rule; one answer type for every close rule (`CloseAnswer.hpp`) |
| `setCloseQuestion()` | installs the application's question, asked only when `canClose()` refused; empty removes it | `F8`; the product asks, the framework orders |
| `CloseQuestion` | `CloseAnswer(Document&)`; it may save the document. `allow()` = the refusal is settled, `cancel()` = the user said no, `refuse(sentence)` = it could not settle it | `F8`; the sentence travels in `CloseResult::reason()` and reaches the user like a gate's |
| `CloseResult` | `isClosed()` / `refusal()` / `reason()`: the outcome of one close request; the answering rule is the one stored fact (`None` = closed) and `isClosed()` derives from it | `F2`, `2.4` |
| `CloseRefusal` | `None` / `Gate` / `Document` / `NotOpen` / `Question`: which rule refused, or that nothing was open | `F2`; `None` exactly when the document closed |

### 4.2 `CommandManager`

| Interface | Contract | Note |
| --- | --- | --- |
| `isTargetBusy()` | true when some live chain that DECLARED the document acts on it | used by the close gate |
| `busyCommandName()` | the innermost running command of such a chain, or empty | `F4`: names the work in the refusal |
| `cancelAll()` | requests a stop on every live chain | does not wait |
| `cancelAllAndWait()` | requests a stop and waits up to `exclusiveDrainTimeout()` | the teardown's phase two |
| `exclusiveDrainTimeout()` | the bound `cancelAllAndWait()` uses by default | 2000 ms |

### 4.3 `gui::Window`

| Interface | Contract | Note |
| --- | --- | --- |
| `close()` | asks the window's gate, then closes | `F5`: a refusal leaves it open and presents the reason; a cancel leaves it open silently |
| `setCloseGate()` | installs the rule asked when a close is requested; empty removes it | `F5`, `2.15`; the product's quit question lives here |
| `CloseAnswer` | `allowed` / `refuse(reason)` / `cancel()`: the three answers to one close request | `F5`; only a reason is presented |

### 4.4 `CommandExecutionContext` and `UserIO`

| Interface | Contract | Note |
| --- | --- | --- |
| `afterExecution()` | defers one step to the application thread once the run is no longer live; a step that throws is contained and logged | `F3`; dropped when the application is tearing down, run at frame end without an event loop; nothing about the target outlives the run, so the step must be written for "it may already be closed" |
| `putString()` | presents one line to the user | the only text channel the framework presents through |
| `hasPendingInput()` | true while a read holds the interaction slot | the slot's own query |
| `cancelPendingInput()` | releases whatever holds the slot; the read answers "cancelled" | the teardown calls it first |
| `isInteractive()` | false for a host with nobody to answer | a gate that asks answers by policy when false; both implementations can be told to answer false |

### 4.5 `Application`

| Interface | Contract | Note |
| --- | --- | --- |
| `exit()` | stops the loop with the given code; callable from any thread | a request, not a question |
| `shutdown()` | the teardown: drain, unload, drain the bus, persist | runs after the loop stopped; asks nothing |

### 4.6 `AppConfig` and the CLI contract

| Interface | Contract | Note |
| --- | --- | --- |
| `quitPolicy()` | the answer this process gives a quit request when nobody can be asked | `F7`; a product default overridden per invocation |
| `QuitPolicy` | `WaitForWork` / `CancelWork`; a fact about how the process is run | `F7`; beside the host profile vocabulary |
| `CliExitCode` | `Success` / `Failed` / `Usage` / `NotApplicable` / `Cancelled` / `Terminated` | `Cancelled` = 130, `Terminated` = 143 |

### 4.7 Close vocabulary

| Interface | Contract | Note |
| --- | --- | --- |
| `presentCloseRefusal()` | presents a refusing rule's sentence through the current application's `UserIO`; silent when there is none. Two forms - one taking the `CloseAnswer` a gate returned, one taking the `CloseResult` a close returned - over one implementation | `F2`, `2.4`; the one presentation every close path uses: a window's gate, a document's tab, a floating window and `close_document` |
| `DocumentId` | the stable id a manager issues for an open document; `0` means "not held" | `2.13` |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | One gate per act: `DocumentManager::close()` is the only close entry, and a window asks its own gate. No caller re-implements the rule. |
| C2 | The document gate is asked before `canClose()`, outside every manager lock, on the thread that asks. |
| C3 | A refusal changes nothing: the open set, `current()` and a window's visibility stay as they were. |
| C4 | A rule answers `CloseAnswer`; it never presents, never closes documents and never waits for a read. |
| C5 | A command does not close its own target inside its frame. |
| C6 | A refusal is presented through `UserIO`; a modal dialog is the product's choice inside its own gate. |
| C7 | A gate may run a modal on the application thread, but never on a per-frame path and never under a lock. |
| C8 | The teardown releases the interaction slot before it cancels chains, because a chain parked on a read holds no cancellation token. |
| C9 | The teardown's wait is bounded; overrunning the bound produces a warning and the teardown continues. |
| C10 | A stop request that arrives as a signal is marshalled to the application thread; the handler calls no framework object. |
| C11 | The exit code reports what happened: the shell's interrupted/terminated status when the work was cancelled, the work's own code when it finished. |
| C12 | An unattended host never prompts; a question it cannot ask is answered by policy. |
| C13 | A close that runs after the frame which requested it names the document by its id, never by its address. |
| C14 | A close outcome says one thing: closed, refused by the gate, refused by the document, refused by the question, or not open. |
| C15 | The three rules are asked in one order: the gate, then `canClose()`, then - only when it refused - the question. A document that may close silently is never questioned. |
| C16 | The gate is asked AGAIN after a question returned `true`, before the document leaves the set: the manager never closes on an answer that outlived the rule which allowed it. |
| C17 | After a yield, the document is resolved again by its id: a close delivered from inside the question's event loop can already have ended it, and that request answers `NotOpen` rather than using a stale iterator or pointer. |
| C18 | The window gate answers allowed, refused-with-a-sentence, or cancelled-silently. The framework presents a reason and never invents one for a cancel. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | Every close path - the tab's button, a floating window's button, `close_document`, the console - asks the same gate. |
| R2 | The reason the gate returned reaches the initiator, and the initiator presents it; no close path drops it. |
| R3 | A command that closes its own target does so once its execution has ended; the close gate is not widened to admit the asker. |
| R4 | A product may refuse a quit request before anything is destroyed; the framework asks nothing on its own. |
| R5 | A product that waits for or cancels running work does it before it answers the gate, not through an answer type. |
| R6 | The teardown order is fixed: pending input, chains, plugins, bus, configuration. |
| R7 | A quit request in an unattended host is answered by `QuitPolicy`, never by waiting for a person. |
| R8 | A second quit request while `WaitForWork` is waiting escalates to `CancelWork`. |
| R9 | The framework asks nothing on its own: whether a question exists, what it says and how it presents are the application's, and a host with nobody to ask leaves it empty. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | A closed document is destroyed when `close()` returns; the open set no longer holds it. |
| N2 | A refused close leaves the set, the selection and the window exactly as they were. |
| N3 | `shutdown()` is idempotent: a second call repeats nothing that needs repeating. |
| N4 | A command still live after the drain bound is outside every guarantee this page makes. |
| N5 | A question about a quit is never asked after the loop has stopped. |
| N6 | A signal handler never calls a framework object; it only wakes the application thread. |
| N7 | A manager never reuses an id; `NotOpen` leaves the open set and the selection untouched. |
| N8 | A `Question` refusal leaves the open set, the selection and the document exactly as they were, like the gate's and the document's own. |
| N9 | The quit question covers documents, not work with no document: `isTargetBusy()` is a per-document fact, and the teardown drains a chain that named none. |

## 6. Caveats and Traps

### 6.1 P1 A command that closes its own target

- How it fails: a `NeedsDocument` command calls `close()` on its dispatch target inside its body; its own chain
  declares that document with a live run, so the gate refuses it; the command answers "not closed" while nothing
  else is running at all.
- How to detect it: run `close_document` on a document with no other task; if the document stays open, some frame is
  closing from inside itself.
- How to prevent it: close after the execution (`afterExecution()`, `F3`); never widen the gate to admit the asker, because
  the target is still borrowed while the body runs. The witness is `CloseAndQuitTest.ACommandClosesItsOwnTargetAfterItsExecution`.

### 6.2 P2 A refusal that looks like nothing happened

- How it fails: a close caller ignores the `CloseResult`, so a refusal reaches nobody and the button appears dead.
- How to detect it: close the tab of a document a background task is processing; it must produce one line, not silence.
- How to prevent it: every caller presents `reason()` when the gate refused (`F2`); a new host copies one of the
  three existing presentations rather than inventing a fourth.

### 6.3 P3 "A command is acting on this document" names nothing

- How it fails: the reason is generic ("a command is acting on this document") and the user cannot tell which task to
  cancel, so the only recovery is opening the task list by hand.
- How to detect it: two commands can act on the same document, yet the refusal is identical for both.
- How to prevent it: compose the reason from `busyCommandName()` (`F4`); the fallback sentence is for the instant the
  chain ends between the two questions.

### 6.4 P4 A chain that never touches the document still blocks its close

- How it fails: the GUI resolves the current document into every dispatch target, so a command that declares no
  document need - a quick view command, or a `LongRunning` maintenance job admitted as background while a document
  task holds the slot - still records the document on its chain, and `isTargetBusy()` answers true for it. Closing
  that document is refused by work that never reads it.
- How to detect it: start a non-document `LongRunning` command with a document open, then close the document; the
  refusal names a task that has nothing to do with it.
- How to prevent it: the chain carries the declaration it was admitted under (`declares_document`) and
  `isTargetBusy()` answers from that, so the admission decision ("it does not share the document") and the close gate
  read one fact (`G1`). Witness: `CloseAndQuitTest.AnUndeclaredCommandDoesNotMakeItsDispatchTargetBusy`.

### 6.5 P5 Asking the quit question inside `shutdown()`

- How it fails: `shutdown()` runs after the loop stopped; a dialog created there has no event loop to run, and a
  question asked there cannot be refused anyway - the window and its tab strip are already gone.
- How to detect it: a "quit?" dialog that never appears, or appears after the windows vanished.
- How to prevent it: ask in the close request (`F5`, `N5`).

### 6.6 P6 A quit question built as a `UserIO` read

- How it fails: `askStringAsync()` takes the interaction slot and is asynchronous; the close request that must
  decide "close now or not" is synchronous, and the read may itself be refused while another read holds the slot.
- How to detect it: a quit prompt that never resumes, or a second prompt refused with "a command is waiting for
  your input".
- How to prevent it: use the product's own modal choice inside the gate (`2.9`).

### 6.7 P7 Two policies: a product refuses a close but allows a quit

- How it fails: a document refuses to close because it is dirty, while quitting discards it without asking - the
  same unsaved state has two answers.
- How to detect it: close a dirty document (refused), then quit (accepted).
- How to prevent it: one product gate answers both questions from the same facts (`2.7`), or the product states
  deliberately that quitting discards (`meshstudio.md` `N5`).

### 6.8 P8 Abandoning at the end of the drain

- How it fails: the bound expires, the teardown unloads the plugins and stops the bus, and a command that ignored
  its stop token touches services that are being destroyed; or the command DID stop but its continuation was posted
  back to the stopped loop and never delivered, so the same warning fires for a cooperative run.
- How to detect it: the shutdown warning, then a crash in a command frame rather than in the teardown; or the warning
  with a command that checks its stop token and still never reports.
- How to prevent it: a command observes its stop token (`LongRunning` work is cancellable); the drain delivers
  application-thread posted calls while it waits and refuses new top-level chains for the call
  (`CommandManager::cancelAllAndWait()` uses `MainThreadDispatcher::runToCompletion()`,
  `../decisions/ADR-2026-12-27-shutdown-drain-pumps-main-thread-calls.md`); and the warning stays the signal that a
  genuinely uncooperative command outlived the bound.

### 6.9 P9 `WaitForWork` can outlive the caller's patience

- How it fails: the policy has no framework deadline, so a command that never finishes keeps the process alive; an
  orchestrator that trusted one request times out and hard-kills it, and the result is lost anyway.
- How to detect it: a stop request followed by no exit, and then an external kill.
- How to prevent it: a second request escalates to `CancelWork` (`R8`); an agent that needs a bound sends the second
  request instead of trusting the first, and the policy is documented where the tool lists its options.

### 6.10 P10 A windowed host claims a person unconditionally

- How it fails: `VisualUserIO::isInteractive()` used to return true unconditionally ("a windowed process always has a
  person in front of it"), so an agent driving the GUI could not ask a host not to prompt and an unattended rule keyed
  on `isInteractive()` never fired there.
- How to detect it: a quit prompt in an automated, screen-driven run.
- How to prevent it: both implementations expose the same override (`setNonInteractive()`), and the GUI comment now
  reads "usually has a person". A GUI leaf that expects automation calls it.

### 6.11 P11 Unattended also refuses reads

- How it fails: a command with a required parameter run on a non-interactive host fails at once instead of parking on
  stdin - which is correct, and is why "unattended" is more than "do not prompt at close".
- How to detect it: a `--non-interactive` run of a command that declares parameters.
- How to prevent it: nothing to fix; pass the arguments on the command line.

### 6.12 P12 A cancelled stop must not look like success

- How it fails: the process exits 0 after cancelling the work, and a script or an agent records the run as
  completed.
- How to detect it: an agent that checks the code and sees 0 while the output is truncated.
- How to prevent it: the shell's interrupted/terminated status for the cancelled half, the work's own code when it
  finished (`C11`).

### 6.13 P13 A step that assumes its chain has ended

- How it fails: a nested command defers work that destroys what the chain borrows. Its step runs once its OWN run is
  released, and whether the parent is still alive when the loop delivers it depends on whether the parent suspended in
  between - so the same call closes the document, or is refused with a sentence that names the parent.
- How to detect it: run the nested command twice, once from a parent that awaits something and once from a parent that
  does not; the two outcomes differ.
- How to prevent it: a command that must observe the end of the chain declares `CommandFlags::TopLevelOnly`
  (`close_document` does). A child cannot destroy what its parent borrows, and must not answer as if it could.

### 6.14 P14 A refused close that reported success

- How it fails: `close_document` answers `Success` when the close was REQUESTED; the outcome arrives later through a
  step, so a caller that reads only the result believes a refused document is gone.
- How to detect it: run `close_document` on a document another task acts on; the command is successful and the document
  is still open, with the gate's sentence printed after it.
- How to prevent it: read the outcome where it is decided (the deferred step, an event, or the manager afterwards), and
  do not treat `Success` from this one command as "the document is gone". The two-phase result is
  `../backlog/appfw-close-and-quit.md` `T7`; a pre-check in the body can only see itself.

### 6.15 P15 A deferred close that kept the pointer

- How it fails: an `afterExecution()` step captures `Document*`, the document closes before the step runs, a later
  document is allocated at the same address, and `close(pointer)` destroys the later one - a document the caller never
  named.
- How to detect it: close a document from a deferred step after another document was created in between; if the second
  one disappears, the step kept an address instead of an id.
- How to prevent it: capture `documentId(document)` while the borrow is live and call `close(id)`; a stale id answers
  `NotOpen` and acts on nothing. Witness: `CloseAndQuitTest.AStaleIdNeverClosesAnotherDocument`.

### 6.16 P16 Work that began and settled inside the question

- How it fails: the question runs a modal, so a chain can act on the document while the user answers. A chain still
  live when the dialog closes is caught by the gate's second ask (`2.14`); one that starts AND commits entirely inside
  the dialog is not, so a "save" may write content the command has already changed, or a "discard" may discard content
  the user never saw.
- How to detect it: a host that dispatches commands from timers, plugins or an automation channel while a close
  question is open - the give-away is a document that is dirty again right after the user chose Save.
- How to prevent it: do not start work on a document behind a modal. The modal blocks the user's own input, and every
  content change in this tree is a command, so the dangerous case - a live chain - is exactly what the second ask
  reports; what remains is a host that deliberately drives commands behind a dialog, and that host owns the fact that
  its answer may describe content it has since changed (`G10`: the cost is stated, not hidden). A question must not
  REPLACE itself either: it runs from the manager's own storage, so a `setCloseQuestion()` call inside the callback
  destroys the function object that is executing (a nested close re-enters the same question, which is safe).

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | A close cancels the work and proceeds | It discards the user's work and is unsound mid-frame: the document is borrowed until the frame ends (`G4`, `G10`) | `../decisions/ADR-2026-12-06-close-refuses-and-quit-asks-the-product.md` |
| D2 | The execution owns the document | The ownership vocabulary every command reads changes, and `commitChange()` must be answered after the tab is gone (`G10`) | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` `D10` |
| D3 | A framework quit prompt with a three-state answer | The three outcomes are actions on product state; an answer type makes the framework perform them (`G7`, `G8`) | `../decisions/ADR-2026-12-06-close-refuses-and-quit-asks-the-product.md` |
| D4 | An application-level quit gate asked by `exit()` | `exit()` is callable from any thread and while no loop runs; asking there blocks a worker or asks nobody (`G4`) | `../decisions/ADR-2026-12-06-close-refuses-and-quit-asks-the-product.md` |
| D5 | An asynchronous close | Closing is a synchronous lifetime act; a coroutine or a read would let the object outlive its own decision (`G3`) | `../decisions/ADR-2026-12-06-close-refuses-and-quit-asks-the-product.md` |
| D6 | A global busy gate that refuses every close | The fact is per target, so an unrelated document must still close (`G1`) | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` |
| D7 | An `--unattended` mode switch | A mode is a second spelling of `isInteractive()` and hides which behaviour changed; one flag (`--non-interactive`) plus its own answer setting (`G1`) | `../decisions/ADR-2026-12-06-close-refuses-and-quit-asks-the-product.md` |
| D8 | A framework deadline on `WaitForWork` | A bound shorter than the work turns it into `CancelWork` with extra steps; the escalation belongs to a second request (`G4`) | `../decisions/ADR-2026-12-06-close-refuses-and-quit-asks-the-product.md` |
| D9 | `SIGINT` always cancels, whatever the policy | The policy exists so an agent's stop does not destroy minutes of work (`G8`) | `../decisions/ADR-2026-12-06-close-refuses-and-quit-asks-the-product.md` |
| D10 | Exiting 0 after a cancelled stop | Scripts and agents read the code; the cancelled half has its own status (`G4`) | `../decisions/ADR-2026-12-06-close-refuses-and-quit-asks-the-product.md` |
| D11 | Asynchronous shutdown that keeps the loop running until chains drain, or bypassing `resumeOnMainThread()` on shutdown / patching each command's resume step | Each host would own an exit state machine and an uncooperative command could keep the process alive (`G3`, `G7`, `G10`); bypassing the post would run continuations on a worker while every other posted caller still needs a pump (`G4`, `G5`) | `../decisions/ADR-2026-12-27-shutdown-drain-pumps-main-thread-calls.md` |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | the close gate refuses the running task's document and allows another | `CommandManager_DocumentCommandsWaitWhileTheSlotIsHeld` (close-gate half, `test_gui`) |
| T2 | a refusal reaches the initiator with its reason, and names the command when known; a nested child's declaration counts for its chain | `CloseAndQuitTest.ADeclaredTargetMakesTheDocumentBusyAndTheLockedOutCommandIsNamed`, `CloseAndQuitTest.ANestedChildsDeclarationCountsForTheWholeChain`, `DocumentCloseTest.AGateRefusalCarriesItsSentence` (`test_appfw`) |
| T3 | a command closes its own target once its execution has ended | `CloseAndQuitTest.ACommandClosesItsOwnTargetAfterItsExecution` (`test_appfw`) |
| T4 | a window close gate refuses, leaves the window open, and closes once the gate is removed | `GuiTest.AWindowCloseGateCanRefuseTheCloseAndNamesItsReason` (`test_gui`) |
| T5 | quitting drains within the bound; a chain parked on a read only unblocks when the read is cancelled; a cancelled worker-hop chain parked on `resumeOnMainThread()` finishes while the drain delivers application-thread posted calls; a top-level command posted during the drain is refused, and the bound holds while the pump runs | `CommandManager_CancelAllAndWaitDrainsChains`, `CommandManager_PendingUserInputBlocksDrainUntilCancelled` (`test_gui`), `HeadlessBootTest.ShutdownDrainsACommandWaitingToResumeOnTheApplicationThread`, `HeadlessBootTest.ShutdownDrainRefusesATopLevelCommandStartedByAPostedCall`, `HeadlessBootTest.CancelAllAndWaitStaysBoundedWhilePumpingTheApplicationThread` (`test_appfw`) |
| T6 | a command still live after the bound is not touched by the framework | planned: a command that ignores its stop token, with the warning asserted |
| T7 | an unattended cancel: a pre-host action's stop request cancels its work and exits with the interrupted status; the host policy selects cancel and has the same state machine | `CliFrontEndTest.ProductActionObservesSigint` (pre-host); `CliOptionsTest.OnQuitAcceptsBothValueSpellingsAndHelpMatches` (policy selection); the host process-level script was retired with `exec` (`9.2`) |
| T8 | an unattended wait: the policy lets the work finish and exits with the work's own code, and the REPL releases only its own prompt read | `CliOptionsTest.OnQuitAcceptsBothValueSpellingsAndHelpMatches` (policy selection); the host process-level script was retired with `exec` (`9.2`) |
| T9 | a second stop request during the wait escalates to cancel; `SIGTERM` cancels and exits 143 | `CliFrontEndTest.ProductActionObservesSigint` (pre-host signal path); the host process-level script was retired with `exec` (`9.2`) |
| T10 | a top-level-only command refuses a nested run without touching the target, and runs at the top level | `CloseAndQuitTest.ATopLevelOnlyCommandRefusesANestedRun`, `CloseAndQuitTest.AChildsDeclarationOutlivesItsFrame` (`test_appfw`) |
| T11 | a step that throws is logged and contained, and the run still ends normally | `CloseAndQuitTest.ADeferredStepThatThrowsIsContained` (`test_appfw`) |
| T12 | a stale id never names a later document, and an id never issued is `NotOpen` | `CloseAndQuitTest.AStaleIdNeverClosesAnotherDocument`, `CloseAndQuitTest.AnIdThatWasNeverIssuedIsNotOpen` (`test_appfw`) |
| T13 | the question is asked only when the document refuses, and its answers decide: an allowed answer closes, a cancelled one reports `Question` with no sentence, and nothing changes | `DocumentCloseTest.ACleanDocumentIsNeverQuestioned`, `DocumentCloseTest.TheQuestionAnswersTheDocumentsOwnRefusal`, `DocumentCloseTest.ACancelledQuestionLeavesTheDocumentOpenAndSaysNothing` (`test_appfw`) |
| T14 | work acting on the document is answered before the question, and work that started while the question was open refuses the close | `DocumentCloseTest.TheGateIsAskedBeforeTheQuestion`, `DocumentCloseTest.AWorkStartedWhileTheQuestionWasOpenRefusesTheClose` (`test_appfw`) |
| T15 | a robot document's question decides save / discard / cancel, and a failed write keeps the document open | `RobotStudioTest.ACancelledCloseQuestionLeavesTheDirtyDocumentOpen`, `RobotStudioTest.ADiscardedCloseQuestionLetsTheDirtyDocumentCloseWithoutWriting`, `RobotStudioTest.TheSaveAnswerIsTheWritesOwnOutcome` (`test_gui`) |
| T16 | a close delivered from inside the question's event loop ends the document, and the outer request answers `NotOpen` instead of using what it resolved before | `DocumentCloseTest.ADocumentClosedWhileTheQuestionWasOpenAnswersNotOpen` (`test_appfw`) |
| T17 | a window gate may refuse with a sentence (presented through the same rule a document close uses) or cancel silently (which presents nothing) | `GuiTest.AWindowCloseGateCanRefuseTheCloseAndNamesItsReason`, `GuiTest.AWindowCloseGateCanCancelTheCloseSilently` (`test_gui`) |
| T18 | a quit asks every unsaved document, a cancel leaves the application open, and work acting on a document refuses the quit before the content question | `RobotStudioTest.AQuitAsksEveryDocumentThatCannotCloseSilently`, `RobotStudioTest.ACancelledQuitQuestionKeepsTheApplicationOpen`, `RobotStudioTest.AQuitRefusesWhileACommandActsOnADocument` (`test_gui`) |
| T19 | every close rule answers the one type: a gate may refuse silently, and a question that states a reason carries it in the outcome | `DocumentCloseTest.AGateMayRefuseSilently`, `DocumentCloseTest.AQuestionThatStatesAReasonCarriesIt` (`test_appfw`) |

## 9. Status and Evolution

### 9.1 Current Status

All eight features are landed and covered: the close gate with its `CloseResult`, the refusal reaching the initiator
(the tab, the floating window and `close_document`), the post-frame close, the named refusal, the window close gate
(which has its first consumer, `robotstudio.md` `F29`), the teardown, the unattended `QuitPolicy`, and the
application's close question with its revalidation. The close vocabulary holds each fact once: `CloseResult` stores
the answering rule with `isClosed()` derived from it, and `presentCloseRefusal()` has one implementation with two
entry forms (`CloseAnswer` / `CloseResult`), so a window refusal and a document refusal cannot drift apart. The
residual gaps are behaviours rather than mechanisms - see 9.2.

### 9.2 Known Gaps and Backlog

- A GUI host that is driven without a person still has to call `VisualUserIO::setNonInteractive()` itself; the leaf
  helper lands with the first automated GUI product (`P10`).
- A command that ignores its stop token can outlive the drain bound; the warning is the only signal, and asserting it
  is a backlog test (`T6`).
- The process-level host signal/quit-policy scripts (`SigintCancels.cmake`, `StopPolicies.cmake`) drove a fixture
  command through one-shot `exec` and were retired with that action; a TTY-driven console harness for the host path
  is the trigger (`T7`-`T9` pre-host coverage remains in `CliFrontEndTest`).
- MeshStudio installs no window gate on purpose: its documents keep no write-back source, so a dirty document may be
  discarded by a quit (`meshstudio.md` `N5`).
- Item list and triggers: `../backlog/appfw-close-and-quit.md`.

### 9.3 Compatibility and Migration

- `DocumentManager::close()` returns `CloseResult` instead of `bool`. It is a deliberate source break: a caller writes
  `.isClosed()` (and reads `refusal()` / `reason()`); a caller that ignored the result keeps compiling if it discards
  the value explicitly.
- `afterExecution()`, the window gate, `busyCommandName()` and the quit policy append to public headers; plugin ABI 25u
  marks the batch, and every plugin is rebuilt. `CommandRequirements::top_level_only` is a value returned across the
  plugin boundary, so its layout change took plugin ABI 26u; 35u then moved the fact to
  `CommandFlags::TopLevelOnly`, because the call's place is an admission/scheduling trait, not an availability
  requirement - the flag values and the `CommandRequirements` layout changed, so every plugin is rebuilt and
  `close_document` declares the flag.
- A host that used `CliSigintWatcher` (private to the CLI leaf) now gets `CliStopWatcher`, which reports the signal
  number and delivers every request so a second one can escalate.
- `DocumentId`, `close(DocumentId)`, `documentId()` and `presentCloseRefusal()` append to the public close vocabulary;
  `CloseRefusal` gains `NotOpen`. Plugin ABI 27u marks the batch. `close(Document*)` now answers `NotOpen` for a
  pointer the manager does not hold (it used to answer `None` with `isClosed() == false`): a caller that branches on
  `isClosed()` is unaffected, while a caller that read `refusal() == None` as "closed" must use `isClosed()`.
- `setCloseQuestion()`, `CloseQuestion` and `CloseRefusal::Question` append to the same vocabulary. They are host-level
  additions - no plugin entry point changes - so the plugin ABI stays 27u; a host that installed only a gate keeps
  compiling after the type change below (a gate returns `CloseAnswer::refuse(sentence)`).
  `suggestedFileName()` joins `fileSource()` / `fileSourcePath()` in `Document.hpp` so a save-as suggestion has one
  implementation.
- EVERY close rule answers `CloseAnswer` (`CloseAnswer.hpp`), so `CloseGate` is
  `CloseAnswer(const Document*)` and `CloseQuestion` is `CloseAnswer(Document&)`, where a `String` gate used to spell
  "empty = allowed" and a `bool` question could not state a reason. A gate that returned a sentence returns
  `CloseAnswer::refuse(sentence)`; a rule that has nothing to say returns `CloseAnswer::cancel()`, which is what the
  window gate does for a cancelled quit instead of the product inventing a sentence. Deliberate source breaks with the
  gate's one consumer in the tree; no plugin entry point changes, so the plugin ABI stays 27u.
- `CloseResult` now takes `(CloseRefusal, String)` instead of `(bool, CloseRefusal, String)`: the answering rule is
  the stored fact and `isClosed()` derives from it, so the two answers cannot disagree, and the default constructor -
  the one value that spelled "not closed, and the kind that means it closed" - is deleted. A caller that reads
  `isClosed()` / `refusal()` / `reason()` is unaffected; a caller that CONSTRUCTED one moves to the two-argument form,
  which the manager's own calls already use. `presentCloseRefusal(const CloseAnswer&)` is appended beside the outcome
  form. No plugin entry point changes, so the plugin ABI stays 27u.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/CloseAnswer.hpp` - the three answers every close rule gives (allowed / refused with a
  sentence / cancelled), shared by the document's two rules and the window gate.
- `src/fw/appfw/sdk/vine/appfw/DocumentManager.hpp` - the close gate, the close question and `close()`'s contract.
- `src/fw/appfw/src/DocumentManager.cpp` - the open set, the ids it issues and the two close paths.
- `src/fw/appfw/sdk/vine/appfw/CommandManager.hpp` - `isTargetBusy()`, the drain and its bound.
- `src/fw/appfw/sdk/vine/appfw/Application.hpp` - `exit()` and `shutdown()`.
- `src/fw/appfw/src/Application.cpp` - the composed close gate and the teardown order.
- `src/fw/appfw/sdk/vine/appfw/gui/Window.hpp` - the window's `close()` and its close gate.
- `src/fw/appfw/src/gui/Window.cpp` - the close filter and its `UserIO` presentation.
- `src/fw/appfw/src/gui/CentralDocumentHost.cpp` - the tab and floating-window close paths.
- `src/plugins/app_shell/src/commands/CloseDocumentCommand.cpp` - the command that closes its target once its execution
  has ended.
- `src/fw/appfw/src/cli/CliStopWatcher.cpp` - the signal watcher: one delivery per request, both signals.
- `src/fw/appfw/src/cli/CliApplication.cpp` - the stop state machine (`CancelWork` / `WaitForWork` / escalation).
- `src/fw/appfw/src/cli/CliReplCommand.cpp` - the REPL's `quit` refusal, its `quit!` force and the stop-request hook.
- `tests/test_appfw/CloseAndQuitTest.cpp` - the close/quit witnesses.
- `CliStopWatcher` / `CliActionStopWatcher`, `CliFrontEndTest.ProductActionObservesSigint` and `CliOptionsTest.OnQuitAcceptsBothValueSpellingsAndHelpMatches` - pre-host signal cancellation and the host quit-policy selection.

### 10.2 Documents and ADRs

- `appfw-command-manager.md` 2.3, 2.8, `C12`, `P9` - the admission half and the busy predicate.
- `appfw-document-model.md` `F1`, `R1`, 6.2 - document lifetime and the close event order.
- `appfw-progress.md` - the task list and the per-host cancel.
- `appfw-userio.md` - the interaction slot and `isInteractive()`.
- `app-vntest-cli.md` `F6` (the REPL's `quit` / `quit!`) and `F8` (signals, `--non-interactive`, `130`) - the console
  host that already answers both questions.
- `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` - why busy is per target.
- `../decisions/ADR-2026-12-06-close-refuses-and-quit-asks-the-product.md` - this page's decisions.

### 10.3 External Sources

- Qt: `QWidget::closeEvent()` can ignore a close (`QCloseEvent::ignore()`); `QApplication::aboutToQuit` runs
  after the decision, never as part of it.
- Windows: `WM_CLOSE` asks the window, `WM_QUERYENDSESSION` asks before the session ends - two questions, two
  moments.
- macOS: `applicationShouldTerminate` may return "later" and the reply decides, which is the same two-phase
  shape as `2.6`.
