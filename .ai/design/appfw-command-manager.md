# appfw's CommandManager

> **Status**: current
> **Last verified**: 2026-12-27
> **Scope**: command registration, the execution chain, the serialisation gate and the busy policy (a foreground slot, the background role, the close/quit guard and the worker rule), history, disabling, the result status, carrying arguments, and the boundary between a command and the library that owns its domain work; the dialog and the input / output are in `appfw-userio.md`.
> **Sources**: `CommandManager.hpp`, `Command.hpp`, `CommandArguments.hpp`, `tests/test_appfw/CommandArgumentsTest.cpp`, `tests/test_appfw/HeadlessBootTest.cpp`.
> **Backlog**: `../backlog/appfw-command-manager.md`

## 1. Overview

### 1.1 Problem and background

A command has four entries (async / sync × by name / by instance), and on top of that it needs nested sub-commands, cancellation, exclusion, history, disabling and "this command does not apply right now".
Each of those turns into a requirement on the same object: a synchronous entry must not block the UI thread, exclusion must stop every live chain rather than the foreground one, history must not keep a pointer to a command that is already destroyed, and `Failed` must not be confused with `NotApplicable`.

### 1.2 Goals

- One command chain = one stack + one cancellation source; chains are independent of each other.
- The top-level entries contain every exception, so none reaches the UI or a `DetachedTask`.
- An exclusive command either takes over or is refused outright; it never runs alongside an older chain.
- History keeps value snapshots only; disabling is a flag in the registry, not a removal.
- `Failed` (an error) and `NotApplicable` (no object right now) stay apart.
- A command declares its availability (`CommandRequirements`); one evaluator answers the manager, the binding and the CLI.
- The product's command policy narrows the registry: an excluded name never registers, whether it arrives as a command or as an alias, so the listing, `help` and the console agree that the product does not have it.

### 1.3 Non-goals

- No run-time hot unload of a command; disabling is only a flag.
- No synchronous `executeCommandAndWait()` inside a command (it would deadlock).
- No filtering of the ribbon by a hand-written condition: the binding evaluates `CommandRequirements`; a dynamic condition stays in `availability()` or the body.
- No string `when` expression language; the requirements are typed data.
- No `Scheduler` class extraction; the scheduling logic stays in `Impl`.
- No run-time change of the product's command policy: `AppConfig::commands` is fixed at construction.

### 1.4 One-paragraph conclusion

`CommandManager` runs one top-level execution per chain: nested inside a chain, independent between chains; the top-level entries turn every exception into `Failed`; exclusion stops every live chain before taking over; history keeps values; disabling is a flag; `NotApplicable` is not an error.

## 2. Design Points

2.0 **A command declares its availability, and one evaluator refuses uniformly**: two types, two subjects. `CommandFlags` says how a run is SCHEDULED (`Undoable`, `Exclusive`, `LongRunning`, `TopLevelOnly`); `CommandRequirements` says what its context must PROVIDE - target presence (`needs_document`, `needs_view`), document types, host capabilities and interactive input. A target fact is never also a flag: `TopLevelOnly` is an admission rule about the PLACE of the call, so a nested run of such a command is refused at admission while a listing still offers it. A target's abilities are asked of the object itself (an interface it derives), so the declaration carries only framework-evaluable facts. `Command::requirements()` is the declaration; a non-empty `document_types` implies `needs_document` through `declaresDocumentTarget()`/`evaluate()`, never by writing the bool back into the value. `CommandManager` reads `requirements()` directly (there is no `effectiveRequirements()` merge) and evaluates it, plus the command's own `availability()` override, before taking over a chain or admitting a command; a refusal is `NotApplicable` with a reason, and the body does not run. `CommandBinding` and the CLI's `list-commands` call the same `CommandRequirements::evaluate()`, so a greyed item, a listed reason and a dispatch refusal cannot disagree. A dynamic condition the declaration cannot express - an ability of the target included - is the command's own (`availability()` or the body), reported as `NotApplicable` with a detail; an `availability()` override may also name a `CommandAvailabilityReason`.
The target is resolved **at dispatch** (`gui::resolveCommandTarget()`: the current document's view → its document, and the view enters the target as a reference) and travels with the execution, see `../decisions/ADR-2026-10-24-command-target.md`.

### 2.1 The four public entries

All of them are **top-level entries** (`nested=false`); only `CommandExecutionContext::executeChild()` runs with `nested=true`.

| Entry | Use | Thread / blocking |
| --- | --- | --- |
| `executeCommandAsync(Command*)` | top-level async | returns a `Task` at once |
| `executeCommandAsync(name)` | top-level async by name | returns a `Task` at once |
| `executeCommandAndWait(...)` | tools, tests, a synchronous UI edit | blocks the calling thread; never a `LongRunning` command from the application thread |
| `executeDetached(...)` | ribbon / fire-and-forget | waits for nobody and reports nothing |

A command must **not** use the synchronous entry inside itself; it should `co_await executeCommandAsync(...)` or call `executeChild()`.

### 2.2 The chain model

```
CommandManager ── Impl ─┬─ shared_ptr<Chain> current_chain
                        ├─ vector<weak_ptr<Chain>> live_chains
                        ├─ bool foreground_busy
                        ├─ bool exclusive_busy
                        ├─ atomic<uint64_t> cancel_generation
                        ├─ deque<CommandHistoryEntry> history
                        ├─ map<String, RegisteredCommand> registry
                        ├─ map<String, String> aliases
                        ├─ mutex (current_chain/live/history/snapshot)
                        └─ registry_mutex (registry/aliases, leaf lock)
Chain ── vector<Command*> commands (the stack, innermost at the tail)
      ├─ int runs (zero = this chain is winding down)
      ├─ bool background (role, fixed at creation)
      └─ stop_source (stopped, never replaced)
```

- One chain = one stack + one cancellation source; chains cannot clear, pop or cancel each other.
- `current_chain` is the most recently started top-level chain - what `currentCommand()` / `cancelCurrent()` name. It need not own
  the bar: a background task admitted later becomes current while the foreground slot stays with the older chain. A presenter that
  draws the bar asks `ProgressHost`, never this field.
- A chain carries its **role** (`background`) fixed at creation, next to its target; a nested child inherits both, so every frame of
  one chain agrees about whether it may join the foreground stack.
- The cancellation source only ever `request_stop()`s and is never replaced ⇒ a `stop_token` handed out through a `Context` stays valid.
- A chain's `runs` reaches zero only after its own frame has completely wound down (destroy the `ProgressHost`, pop the stack, and only then `leaveChain()`); the entry, the
  stack entry and the two gate claims are released by one RAII object (`ChainGuard`), and the entry is taken **before** that object exists, so the guard can only give back
  what the frame already holds.
- Allocation failure is not modelled on the admission path, or anywhere else in this manager: the only exception a chain allocation, the live-registry push, the stack push
  or the `ProgressHost` constructor can raise is `std::bad_alloc`, and it is not turned into a command outcome. Everything after the entry - including the `changed()`
  handlers the progress host fires - runs inside the guard and is therefore released normally.
- `executeCommandLineAsync()` is not a coroutine for the same reason it cannot be lazy: it splits the line before it hands the tokens over, because a lazy task cannot
  own the caller's reference. A `std::bad_alloc` from the tokeniser therefore leaves the function as an exception instead of becoming a `Failed` result - the same policy
  as above, not a second one, and the result language (`Failed` is for the line or the name, not for the machine) stays honest.

### 2.3 The serialisation gate, the background role and exclusion

**Two halves.** The gate answers two different questions with two different facts:

- **The boot half**: `ProgressHost::hasForegroundHost()` while no command chain exists means a startup host (or a
  host created outside the manager) is current. Every top-level command is refused - the serving beat is unchanged
  (`appfw-startup-phases.md` §6.4). The chain check is what tells that host from a nested `LongRunning` child's, which
  a command created even when its parent claimed no slot.
- **The command half**: a claimed slot (`foreground_busy`) - or any other foreground host a running chain owns - means
  the bar is held. A new top-level command is refused **iff it declares a document target** (`needs_document` or a
  non-empty `document_types`, read from `Command::requirements()`); a view-only or file-only command is
  admitted. The criterion is "shares the document", not "modifies it": a read of a `model` being mutated in place is
  a data race too, so `export` waits while `show_tasks` (a dock, no document) does not. `Exclusive` bypasses this half
  as before.

The check and the claim happen in one critical section, and `ChainGuard`'s destructor releases what this frame
took. `holds_gate` is therefore `top_level && LongRunning && this frame CLAIMED the slot` - not merely
`top_level && LongRunning` - or a background task's guard would clear the flag the foreground one still holds.
Both halves are read by one `GateState` evaluator (`Impl::gateStateLocked()` / `gateState()`), which admission and
`commandAvailability()` share, so the item and the gate cannot answer the busy question differently.

**The background role.** A top-level `LongRunning` command admitted while the bar is held runs as a
background task: the document criterion has already restricted it to no document target, its `ProgressHost` is not
pushed onto the foreground stack (the command reaches it through `CommandExecutionContext::progress()`), it does not
claim `foreground_busy`, and it is observed through the registry count and the task list (`appfw-progress.md` 2.5). When the foreground task ends the background one is NOT promoted:
promotion would be queue semantics, and the queue is rejected (`D7`). The role is the CHAIN's: a nested
`LongRunning` child of a foreground chain pushes onto the stack (the slot is per chain root, not per host), while a
child of a background task stays off it - otherwise the child would drive the bar and effectively promote a task
the gate kept in the background.

**A nested child is a task or a stage, and the CALLER declares it** (`appfw-progress.md` 2.8).
`executeChild(name, args)` makes the child a task: it has its own host, so the rules above apply to it exactly as
to a top-level run of the same command. `executeChild(name, args, portion)` makes it a stage of the caller: no host is
created, so nothing about the slot, the stack or the badge changes - the child reports inside a share of the caller's
scale, and "a background chain's stage never touches the bar" follows from having nothing to promote. One child at a
time per execution, refused otherwise (`C12`).

**A busy refusal is `NotApplicable`, not `Failed`.** Nothing went wrong and the bound item was greyed for the same
reason; "not available right now" is the honest status (`appfw-command-binding.md` 2.9), and `executeDetached()`
already reports `NotApplicable` as a hint instead of an error.

**Exclusion is unchanged**: a top-level Exclusive command takes a snapshot of the live chains, calls
`request_stop()` on **each** of them, and then waits in 5 ms slices for them to drain (bounded at 2 s). On success it
bypasses the gate; on timeout ⇒ `Failed`, and it never runs alongside an older chain. `cancelAll()` bumps
`cancel_generation`, so a waiting take-over winds down with `Cancelled` at its next polling point.

`availabilityChanged` fires **once when the slot is claimed and once when it is released** (outside the manager's
lock, `N3`), and **once whenever a foreground host no command chain explains arrives or leaves**: that host (the
startup sink, or an embedder's block of work) is the one gate fact no manager event reports, and the shell's
catalogue is built during the boot, so without the announcement every item made then would stay greyed for the life
of the process. The manager observes the process-wide `ProgressHost::changed()`, records the gate answer it sampled
(`Impl::announceGate()` / `watchAmbientHosts()`) and fires only when the ANSWER moved - a command's own host push and
pop record the state the claim / release announcement already published and stay silent. Every bound item re-asks
the busy question in the same instant the gate closes or opens (`appfw-command-binding.md` 2.4).

**A drain closes admission.** While `cancelAllAndWait()` runs, a new top-level command is refused with
`NotApplicable` ("The application is shutting down."), and `commandAvailability()` reports the same. The drain-caller
count and the chain snapshot are taken under the same mutex `admit()` checks, so a command is either in the snapshot
or refused while the drain pumps application-thread calls; nested children of an already-running chain remain part of
that chain. The count is cleared however the call returns (drained, timed out or unwinding), so the manager stays
reusable by tests and tools.
- **Why**: the drain pumps every posted `MetaCall`, not only the cancelled chains' continuations (`G1`, `G4`); a
  callback that started a new top-level chain would create work outside the snapshot and could outlive the drain.
  Taking the count and the snapshot in one critical section leaves no admission between them (`G1`, `G4`).
- **Boundary and price**: the refusal covers only the duration of `cancelAllAndWait()`, not a permanent Application
  shutdown state, and nested children of a running chain remain allowed (`G10`). Re-entrant posted callbacks can
  still touch documents or UI during the drain; the price is documented rather than hidden, and dispatch and
  `commandAvailability()` share the same refusal detail so the two answers cannot disagree (`G4`, `G11`).

**No queue.** A refused command is refused, not parked (`D7`).

Known residue: exclusion is "clear the field at start time", not an entry lock; an ordinary top-level command
admitted while an Exclusive command that is not `LongRunning` runs can still coexist with it. The refined gate does
not widen that - a top-level Exclusive does not set `foreground_busy`, exactly as before - and the per-target gate
that would close it is backlog (`../backlog/appfw-command-manager.md`).

### 2.4 Thread safety

- A command's `execute()`, the factory, the snapshot callbacks, the event callbacks and the command's virtual functions all run outside the locks.
- `ProgressHost::foregroundHost()` is sampled outside the `mutex`.
- `Signal` itself is a thread-safe snapshot (an immutable table plus an atomic publish); subscribing and firing may run concurrently.
- The read-modify-write of the disable preference is not atomic (only the UI thread calls it, and `ConfigManager` locks itself), deliberately without a mutex of its own.

### 2.5 Arguments travel with the execution

The name entry carries no caller data and the instance entry carries it in fields; the difference is the **source**, not two mechanisms: the framework tokenises once and hands the tokens to `context.arguments()` with the execution frame; what they mean is a declared command's parameter table, and the command's own code when it declares none (see `appfw-command-arguments.md` §2.1).

### 2.6 Aliases are names, and a name resolves to one command

- An alias is a second spelling of a command name; the map is followed transitively, so an alias may point at another alias.
- **A spelling has one meaning**: registration refuses a command and an alias that share one, from both sides - `registerAlias()` refuses a spelling that is a registered command, and `registerCommand()` refuses a spelling that is already an alias - whichever arrives first. The failure this removes is the silent one: a command-first resolution would leave the alias dead, an alias-first one the command.
- `registerAlias()` is the only place that can still explain a mistake, so it refuses the shapes that would make a name silently unreachable: a spelling another name already owns (above), and an alias that closes a cycle, a self-alias being the one-hop case (`resolveName()` stops at the first repeat, so the name resolves to nothing).
- A target that is not registered yet is *not* refused: a plugin may declare its aliases before its commands.
- The product's vocabulary gate covers aliases too: an alias spelling the product excludes, and an alias whose target it excludes, are refused (`AppConfig::commands`), so no second spelling reintroduces a name the product does not have (§2.7).
- Every refusal logs why. The alternative is what the rule exists to remove: a registration that "worked" and a command that then does nothing.
- The owner tag these commands are attributed to has **one home, the application** (`Application::registrationOwner()`, under its own lock): the manager reads it when it registers a command and keeps no copy, so a host that sets the tag straight on the application cannot end up with two answers.

### 2.7 The product narrows the registry, the user narrows execution (G1, G8)

- What: `AppConfig::commands` (`CommandPolicy`) is the product's answer to "what does this build offer". An `excluded` name is refused by `registerCommand()` before the factory runs and by `registerAlias()` as a spelling or a target, so it never reaches the registry, `names()`, a `help` answer or a child execution; both funnels ask the same predicate (`CommandPolicy::isExcluded()`), and the refusal is logged at info level because it is a product decision, not a defect. A `hidden` name stays registered and runnable and is kept only off generated command items (`CommandPolicy::isShown()`), which the catalogue helpers (`gui::buildCommandGroup()`, `gui::addBackstageCommand()`) ask before they create an item. A name that matched nothing is reported once after the startup phase (`Application::run()` logs `unmatchedCommandPolicyNames()`), so a misspelled policy entry is a log line instead of a silently unchanged surface.
- Why: a shared plugin's catalogue (the shell's ribbon and Backstage) ships every product's display commands, and a product that does not have a concept must be able to remove it from the vocabulary - not merely grey it out, or the console, the listing and `help` would advertise a command that cannot exist for that product. There is no `allow` list: commands arrive with the plugins a product selects, so the product cannot enumerate them and narrows by subtraction, while `PluginPolicy` can select its roots.
- Boundary: the policy is one fact with one owner (the product) and one enforcement point per funnel (command registration, alias registration). The user's `commands.disabled` preference stays a separate fact: it narrows execution, is persisted, is reversible, and changes nothing about the surface. Hiding is a surface decision, never enforcement: a command that must not run is excluded, because hiding would still let the console run it. There is no `denied` state: a command that exists but can never run is not part of the product's vocabulary, and the "visible but refuses" pattern is the command's own `availability()` (the shell's planned features use it). The lists name canonical commands and are fixed for the process lifetime.

The system in one table - the four questions a command name can answer, and who owns each one:

| Question | Owner | Where it is answered |
| --- | --- | --- |
| Does the product have this name at all? | the product's `CommandPolicy` (`excluded`) | `registerCommand()` / `registerAlias()` ask `isExcluded()` |
| Does the product put it on generated items? | the product's `CommandPolicy` (`hidden`) | `gui::buildCommandGroup()` / `gui::addBackstageCommand()` ask `isShown()` |
| Does the user allow it? | the user's `commands.disabled` preference | `setCommandEnabled()`; a bound item only displays it |
| Can it run right now? | the command and the current target | `CommandRequirements` + `Command::availability()`, through `commandAvailability()` |
| How does an item that exists show that state? | `CommandBinding` | `appfw-command-binding.md` §2 (`enabled`, tooltip, checked) |

### 2.8 Closing the target document and quitting while a task runs

- **What**: while a chain runs, the document it DECLARED cannot be closed. The manager records the resolved document
  and the admission declaration on the chain (a child inherits the parent's fixed facts, so there is one document and
  one declaration per chain); `CommandManager::isTargetBusy(const Document*)` answers "is some live chain that declared
  this document still running", and `busyCommandName()` answers WHICH command, so a refusal can name the work.
  `Application` composes that as `DocumentManager`'s close gate, checked before `canClose()`, and composes the sentence
  from `busyCommandName()`; every `close()` caller gets the same answer. Quitting calls `cancelAllAndWait()` (bounded;
  on the application thread it delivers posted calls while waiting and refuses new top-level chains for the call)
  and only then destroys the application.
- **Why**: `DocumentManager::close()` destroys the document, while a running command holds a borrowed
  `CommandTarget::document` and - for the in-memory operations - its worker mutates `model()` in place; closing
  mid-run is a use-after-free and a data race. `canClose()` cannot answer it: a task in progress has not called
  `commitChange()`, so the document is not dirty yet and the default answer is "may close". The declaration decides,
  not the resolved target alone: the GUI fills the current document into every dispatch target, so a command that
  declared nothing carries one it does not share - and admission already admitted it on that basis. The chain OR-s
  the declaration of every frame, so a root that declared nothing still counts once a CHILD declares the document.
- **Boundary**: the gate answers one question and is internal composition (the application wires the two services),
  not a plugin extension point. A refused close leaves everything as it was. Making the execution OWN the document
  (`sptr` in `CommandTarget`) is rejected (`D10`): it changes the ownership vocabulary every command reads
  and has to answer "`commitChange()` after the tab is gone". This point owns the busy FACT; what a host does with
  the answer - the refusal reaching the initiator and the two phases of quitting - is `appfw-close-and-quit.md`.

### 2.9 A task body runs off the application thread

- **What**: a `LongRunning` command's body does not run its heavy, synchronous work on the application thread. It
  hops to a worker (`co_await vn::async::runOn(pool, ...)`, the `ThreadPoolScheduler` / `runOn` seam of
  `async-design.md` F4) and reports progress from there; presenters and bindings marshal their own updates back
  (`appfw-progress.md` 2.2, `appfw-command-binding.md` 2.4).
- **Why**: `executeDetached()` drives the lazy task on the calling thread until its first suspension, and the GUI
  calls it from the application thread; a synchronous algorithm therefore blocks the event loop, so the bar never
  paints and the cancel button cannot be clicked - the progress machinery would exist and stay invisible. It is also
  what makes the document rule meaningful: the worker is the one writer, and every other reader is held off by the
  busy policy.
- **Boundary**: the framework does not schedule the body. The manager provides the host, the token and the gate,
  and hands the host's reporting surface to the execution as `CommandExecutionContext::progress()`; choosing a pool
  and the hop belongs to the command. The framework cannot detect a body that blocks the
  application thread; the acceptance test is that the bar advances while the command runs.

### 2.10 A command is an entry point; the domain work is a linkable library (G2, G5, G9, G12)

- **What**: a command owns the facts only the command layer can state - its declaration (`parameterSets()`,
  `requirements()`, `outputs()`; the grammar is registration data, not a parser), its identity (name, group,
  description, history and cancellation), the host words its execution needs (progress, the worker hop, `UserIO`,
  the resolved target, `executeChild()`) and the mapping from the operation's result to `CommandResult`. The
  operation itself - an algorithm, a format rule, an edit rule - lives in an image every consumer can link: a
  framework module, or a product library under `src/apps/<id>/kit/` published as the product's own package
  (`apps-product-template.md` 2.4). It does not live in a command body alone, because a plugin is a `MODULE`
  (`vn_add_plugin`): no other image can link it, so the work would be reachable only through plugin registration.
- **Why**: `G2`/`G5` (one direction, one owner), `G9` (a second front end, a suite, a tool or a third-party
  plugin calls the same operation and composes its OWN commands without loading this plugin), `G10` (one compiled
  image, one copy, one ABI instead of a header compiled into every consumer) and `G12` (the domain is product
  vocabulary; a plugin is where third parties add behaviour, not where a product hides its own policy). Rejected
  alternatives: `../decisions/ADR-2026-12-01-meshstudio-business-is-a-product-library.md`.
- **Boundary**: domain *workflow* composition (load -> process -> write) belongs to the library
  (`kit::runOperations`), while host orchestration (stages, cancellation, the thread hop, opening and selecting a
  document, prompting) stays in the command (`app_shell`'s `OpenDocumentCommand.cpp`). A second "action" or "use case" layer above
  `Command` is not introduced: it would duplicate dispatch, validation, help, prompts and exit codes
  (`ADR-2026-12-01`, option D). The library's own boundary is the test of the split: it links no `vn::Appfw` and no
  `vn::Graphics`, and a suite drives it with no document and no window (`test_meshstudio`, `test_robotstudio`); if
  the operation needs an `Application`, a widget or a dialog, the rule being moved is the host's, not the domain's.
  A bound stated by the declaration may still be enforced in the body when only dispatch can answer
  `InvalidArguments` (`meshstudio.md` 2.14); the library refuses invalid input with a reason of its own either
  way. A command whose whole work is one library call is the correct shape, and a host-only command (`about`,
  `clear`, `show_help`) has no domain to move.
### 2.11 A programmatic run's answer has one presentation (G1, G6, G11)

- **What**: `presentCommandResult(const CommandResult&)` shows a run's answer to the person who caused it: `Failed` and
  `InvalidArguments` carry the command's sentence (or "The command failed" when it wrote none), `NotApplicable` passes
  its explanation on, `Cancelled` and `Success` show nothing. The message is marshalled to the application thread through
  `MainThreadDispatcher`, and the live application is asked at delivery time (`Application::current()`), never a captured
  owner. `executeDetached()` calls it, and so does a caller that awaits `executeCommandAsync()` and has to show the answer
  itself (a plugin running a sequence of commands at boot).
- **No status inherits another's presentation**: the dispatch carries one case per `CommandStatus` and no `default:`, so
  a status added later has to state here whether a person hears about it. The failure sentence is therefore never the
  quiet default for an outcome nobody classified.
- **A detached run says something even when it threw**: `executeDetached()` presents whatever the run ended as, including
  the `Failed` it defaults to when the framework's own exception (allocation, a throwing copy) escaped before dispatch
  could classify anything - a fire-and-forget failure is logged AND shown, not only logged.
- **Why**: the rule already existed, but only inside `executeDetached()`'s local lambda, so the second programmatic caller
  would have written it again and the two would drift on the first status added (`G1`). It mirrors `presentCloseRefusal()`,
  which is the same shape for a close outcome (`G6`), and it keeps a command's answer out of the log alone, where a person
  never reads it (`G11`).
- **Boundary**: it PRESENTS, it does not decide. The status was classified by dispatch, the sentence is the command's; this
  function adds only the one rule "which statuses are shown to a person and with which fallback". A caller that wants a
  different surface (a modal, a page) still gets the `CommandResult` and presents it itself.
## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Top-level execution | the four entries create a chain, write `foreground` and contain exceptions | landed |
| F2 | Nested sub-commands | `executeChild()` joins the parent chain, depth capped at 64 | landed |
| F3 | Result status | `Success` / `Failed` / `Cancelled` / `NotApplicable` | landed |
| F4 | Cancel / drain | `cancelCurrent` / `cancelAll` / `cancelAllAndWait` | landed |
| F5 | History | value snapshots, capacity 1024, no result payload | landed |
| F6 | Disabling | a registry flag + a persisted preference + both entries gated | landed |
| F7 | The command manager dialog | list / state / disable / enable | landed |
| F8 | Declared availability | `CommandRequirements` + one evaluator; the manager, the binding and the CLI's listing agree | landed |
| F9 | Product command policy | `AppConfig::commands`: `excluded` refuses registration, `hidden` keeps a command off generated items | landed |
| F10 | Busy admission policy | document-target commands wait, view/file-only commands are admitted; a non-document `LongRunning` admitted while the slot is held runs as a background task | landed |
| F11 | Close / quit guard | the target document cannot close while its chain runs; quitting drains via `cancelAllAndWait()` | landed |
| F12 | One presentation of a result | `presentCommandResult()` is the one rule for showing a programmatic run's non-success answer; `executeDetached()` and a boot-time command sequence share it | landed |

### 3.1.1 F1 Top-level execution

- **Behaviour**: the four entries create a new chain and write `foreground`; `nested=true` uses the parent chain.
- **Constraints** (C1): the top-level entries turn an exception that escapes the command body or the factory into `Failed`; allocation failure is not modelled (§2.2), so a throw from the call itself - copying into the frame, splitting the line - is not a command outcome.
- **Requirements** (R1): a snapshot callback that throws ⇒ the command does not run; a throwing `executing` / `executed` callback is logged only.
- **Acceptance** (T1): the `CommandManager_*` top-level execution cases.
- **Caveat** (N1): an uncaught exception in a `DetachedTask` is `terminate`, so the containment is not optional.

### 3.1.2 F2 Nested sub-commands

- **Behaviour**: `context->executeChild(name)` or `executeChild(unique_ptr<Command>)`; it joins the parent chain.
- **Constraints** (C2): `stackSize() >= maxChainDepth()` refuses and returns `Failed`; the instance overload refuses `nullptr` and a disabled instance.
- **Requirements** (R2): a sub-command enters events and history under the name it reports itself; an unregistered one does not appear in `commandInfos()`.
- **Acceptance** (T2): `CommandManager_ExecuteChildRunsACallerSuppliedInstance` and friends.
- **Caveat** (N2): nesting must go through `executeChild()`; the manager cannot tell "nested" from "a new top level".

### 3.1.3 F3 Result status

- **Behaviour**: `Success` / `Failed` / `Cancelled` / `NotApplicable`.
- **Constraints** (C3): `NotApplicable` is not a failure; `succeeded()` is still `status == Success`.
- **Requirements** (R3): the three user-visible paths stay apart: `logOutcome()` logs at info level, `executeDetached()` passes it on, the console shows a warning.
- **Acceptance** (T3): `CommandManager_DetachedNotApplicableIsExplainedAndNotReportedAsAFailure`, `UserIOTest.NotApplicableTypedInTheConsoleIsAHintNotAnError`.
- **Caveat** (N3): never use `setCommandEnabled()` to express "not applicable" (that is the persisted preference).

### 3.1.4 F4 Cancel / drain

- **Behaviour**: `cancelCurrent()` stops the current chain only (the most recently started top-level chain, which may be
  a background task); `cancelAll()` stops every live chain; `cancelAllAndWait(timeout)` waits for them to drain. On the
  application thread the wait pumps every call posted to that thread (`QEvent::MetaCall`, through
  `MainThreadDispatcher::runToCompletion()`), so a cancelled chain parked on `resumeOnMainThread()` finishes instead of
  waiting for an event loop that shutdown already stopped; timers, paint and input are not delivered, and off the
  application thread the pump is a no-op. For the duration of the call, new top-level runs are refused with
  `NotApplicable` at entry, before validation, prompting or factory construction (the drain gate above), so a pumped
  callback cannot start a chain the snapshot missed or open input/factory work during teardown; the refusal ends when
  the call returns. A chain counts its root run from admission, so a drain that snapshots it before its root enters
  waits for it instead of seeing `liveRuns() == 0`.
- **Constraints** (C4): a chain's `runs` reaches zero only after the stack is popped and the host destroyed; the wait polls in 5 ms steps instead of using an `AsyncManualResetEvent` and bounds the wait with the caller's timeout.
- **Requirements** (R4, R13): `Application::shutdown()` calls `UserIO::cancelPendingInput()` before `cancelAllAndWait()`;
  the drain wait delivers application-thread posted calls on that thread, refuses new top-level chains while it runs,
  and remains bounded when a chain ignores its stop token.
- **Acceptance** (T4): `ExclusiveStopsEveryLiveChain`, `CancelAllAbortsWaitingTakeOver`,
  `HeadlessBootTest.ShutdownDrainsACommandWaitingToResumeOnTheApplicationThread`,
  `HeadlessBootTest.ShutdownDrainRefusesATopLevelCommandStartedByAPostedCall`,
  `HeadlessBootTest.CancelAllAndWaitStaysBoundedWhilePumpingTheApplicationThread`,
  `HeadlessBootTest.DrainDoesNotConsiderAnAdmittedChainDrainedBeforeItsRootEnters`.
- **Caveat** (N4): a command must not call `cancelAllAndWait()` inside itself; to stop the application use `Application::exit()`.

### 3.1.5 F5 History

- **Behaviour**: when the `deque` reaches `maxHistoryEntries()` (1024) it `pop_front()`s; `historyAt(0)` is the oldest entry kept.
- **Constraints** (C5): history keeps value snapshots only; neither the `std::any` of `CommandResult::data()` nor the declared output values are stored.
- **Requirements** (R5): a command object may be destroyed as soon as its coroutine returns; history holds no pointer.
- **Acceptance** (T5): the `CommandManager_*History*` cases.
- **Caveat** (N5): the entry count bounds how many records are kept and one command line is bounded (`appfw-command-arguments.md` F14), so the kept history text is bounded with it; a declared command's record goes past the bound only by its own `--name ` prefixes and defaults.

### 3.1.6 F6 Disabling

- **Behaviour**: `setCommandEnabled()` resolves the name first, then writes the preference and flips `RegisteredCommand::enabled`.
- **Constraints** (C6): disabling is a flag, not a removal; a disabled command is still in `names()` / `commandInfos()`.
- **Requirements** (R6): both the by-name and the by-instance entries are gated; `isRegistered()` only tests existence.
- **Acceptance** (T6): `CommandManager_DisableIsAFlagAndIsPersisted`, `CommandManager_DisableBlocksCallerSuppliedInstance`.
- **Caveat** (N6): console completion skips disabled commands; `list_commands` appends `[disabled]` to the row.

### 3.1.7 F7 The command manager dialog

- **Behaviour**: a filter box → the command table (name / state / alias / plugin / group / description) → refresh / disable / close. The table follows `commandsChanged` while the dialog is open, and a rebuild keeps the selected row by command name.
- **Constraints** (C7): a disabled row is greyed and italic, never hidden; the buttons are greyed until something is selected.
- **Requirements** (R7): the dialog offers no "unload command"; disabling is a flag.
- **Acceptance** (T7): `CommandManagerDialogTest.*`.
- **Caveat** (N7): the table style is shared with the plugin manager through `TableStyle.hpp`.

### 3.1.8 F8 Declared availability

- **Behaviour**: `CommandRequirements::evaluate(context)` checks document presence, document type, view presence, host capability and interactive input, in that fixed order; the first failure answers `available = false` with a reason and a detail. Dispatch asks the command's `availability()` before admission; the default evaluates these requirements, while an override may add a dynamic condition. `CommandBinding` uses `commandAvailability()` to ask the same full answer on a throwaway instance; `list-commands` uses `declaredCommandAvailability()` over cached requirements to avoid constructing every command.
- **Constraints** (C8): the declared facts are typed data; a static refusal returns `NotApplicable` before the body; a dynamic condition is the command's own and must carry a reason.
- **Requirements** (R8): target presence is declared once, in `CommandRequirements` (`needs_view` is presence, and a non-empty `document_types` implies `needs_document`); `CommandFlags` carries only scheduling traits (`Undoable` / `Exclusive` / `LongRunning` / `TopLevelOnly`). Dispatch, binding and CLI share the declared evaluator, with the binding adding the command's dynamic answer.
- **Acceptance** (T8): `test_appfw` requirement/refusal cases, `test_gui` binding cases, `test_cli.ListCommandsReportsRequirementsAndAvailability`, `test_cli.GuiOnlyCommandIsNotApplicable`.
- **Caveat** (N8): a listing reports the declared half and can differ from a dynamic refusal; the binding asks the full answer, and a change nobody announces through `notifyAvailabilityChanged()` leaves it stale (`appfw-app-hosts.md` §6.12).

### 3.1.9 F9 Product command policy

- **Behaviour**: `AppConfig::commands` carries two lists. `excluded` is applied by `registerCommand()` at the one registration funnel (the module queue, a lifecycle hook and a direct call all end there) and by `registerAlias()` on the alias spelling and its target; `hidden` is read by the catalogue helpers (`gui::buildCommandGroup()`, `gui::addBackstageCommand()`) before they create an item, so a group, tab or navigation page left with nothing is not added. After the startup phase, `Application::run()` reports every policy name that matched nothing (`unmatchedCommandPolicyNames()`), one warning each.
- **Constraints** (C9): the policy is fixed at construction and read-only; it names canonical commands; exclusion is the only enforcement, hiding is a surface decision; a spelling is either a command or an alias, never both, whichever registers first.
- **Requirements** (R9): a hidden command stays registered, listed and runnable; an excluded name is reported like an unknown name by the console, the listing and `help`, and no alias can reintroduce it; a policy name that matched nothing is reported at boot; the user's disable preference is untouched by either list.
- **Acceptance** (T9): `CommandPolicyTest.*` in `test_appfw` (exclusion before the factory, hiding, the alias gates, the unmatched-name report); `CommandItemsTest.*` (the helper contract: no item, no empty group, no dangling divider) and `AppShellCatalogueTest.*` (the shell's catalogue), `MeshStudioRibbonTest.ACommandTheProductHidesGetsNoButtonAndAnEmptyGroupDropsTheTab` and `MeshStudioBackstageTest.ACommandTheProductHidesGetsNoPage` in `test_gui`.
- **Caveat** (N9): a command a plugin registers after the catalogue was built gets no item; the catalogue is built once, at plugin load.

### 3.1.10 F10 Busy admission policy

- **Behaviour**: while a top-level `LongRunning` command holds the foreground slot, a new top-level command is
  admitted iff it does not declare a document target. A non-document `LongRunning` either takes the slot (when free)
  or runs as a background task (when held); a background task never claims `foreground_busy`, never pushes the
  foreground stack (its nested `LongRunning` children included) and is never promoted. A refused command answers
  `NotApplicable` with the busy reason. The manager announces the gate answer at claim and release, and when a
  foreground host no command chain explains arrives or leaves.
- **Constraints** (`C10`, `C11`).
- **Requirements** (`R10`).
- **Acceptance** (`T10`, `T12`).
- **Caveats** (`P7`, `P8`).

### 3.1.11 F11 Close and quit while a task runs

- **Behaviour**: the manager records the resolved document and the declaration on the chain, answers
  `isTargetBusy(const Document*)` and `busyCommandName(const Document*)` from them; `Application` wires the first as
  `DocumentManager`'s close gate and composes the refusal from the second, so `close()` of the declared document is
  refused with a sentence that names the work, while another document still closes. A command that closes its own
  target does so after that execution (`CommandExecutionContext::afterExecution()`); quitting calls `cancelAllAndWait()` before
  destruction. The refusal's journey to the user and the place a quit question may be asked are
  `appfw-close-and-quit.md`.
- **Constraints** (`C12`).
- **Requirements** (`R11`).
- **Acceptance** (`T11`).
- **Caveats** (`P9`).

### 3.1.12 F12 One presentation of a result

- **Behaviour**: `presentCommandResult(result)` shows a programmatic run's answer: `Failed` / `InvalidArguments` with the
  command's sentence (or "The command failed"), `NotApplicable` as its own explanation, `Cancelled` and `Success` silently.
  The message is marshalled to the application thread and delivered to the live application's `UserIO`. `executeDetached()`
  calls it; a plugin that awaits `executeCommandAsync()` for a sequence of runs calls it on each answer. `executeDetached()`
  presents every outcome it can end with, including the `Failed` it defaults to when a framework-level exception escaped
  before dispatch classified anything, and the dispatch itself carries one case per `CommandStatus` with no `default:`, so
  a new status has to state its presentation instead of inheriting the failure sentence.
- **Constraints** (`C13`).
- **Requirements** (`R12`).
- **Acceptance** (`T14`).
- **Caveats** (`6.4`): the delivery asks `Application::current()` instead of a captured owner, so a message that arrives
  after the application is gone reaches nobody.

## 4. Public Interface

### 4.1 `CommandManager`

| Interface | Contract | Note |
| --- | --- | --- |
| `executeCommandAsync(Command*)` / `(std::unique_ptr<Command>)` | top-level async | the pointer is borrowed for the whole execution, the `unique_ptr` is owned by the task |
| `executeCommandAsync(name, args, target)` / `executeCommandAndWait(name, args, target)` / `executeDetached(name, args, target)` | the name entries carrying arguments | arguments are only carried |
| `executeCommandLineAsync(line, target)` | the text entry | the dispatch entry that calls `tokenizeCommandLine`; the bound and the first-token split are `splitCommandLine()` (`CommandArguments.hpp`) |
| `executeCommandAndWait(...)` | blocking | tools / tests, and a UI edit that must refuse and restore synchronously (robotstudio's `PanelBase::runEdit`); a `LongRunning` command must not go through it on the application thread |
| `executeDetached(...)` | fire-and-forget | a failure goes to `UserIO` through `presentCommandResult()` |
| `presentCommandResult(result)` | the one presentation of a programmatic run's answer | free function in `CommandManager.hpp`; silent on `Success` and `Cancelled`, an explanation for `NotApplicable`, an error for the rest; marshals to the application thread |
| `cancelCurrent()` / `cancelAll()` / `cancelAllAndWait(timeout)` | cancellation | chains are independent |
| `registerCommand<T>()` / `unregisterCommand()` | registration | the factory is probed once; a name the product excludes, or a spelling an alias already owns, is refused before the probe |
| `registerAlias()` / `unregisterAlias()` | a second spelling of a name | a spelling has one meaning; an excluded spelling or target is refused; the target may register later |
| `unmatchedCommandPolicyNames()` | the policy names this boot never applied, `excluded` first | logged as warnings by `Application::run()`; empty without an application |
| `setCommandEnabled()` / `isCommandEnabled()` / `disabledCommands()` | disabling | persisted |
| `names()` / `commandInfos()` / `isRegistered()` | enumeration / existence | disabled commands are still listed |
| `commandOutputs(name)` / `commandOutputsForLine(line)` | the declared outputs of a command or of a line | the declaration a result is rendered with, read BEFORE the run (`appfw-command-arguments.md` 2.25); a host query such as `help` answers `nullopt` |
| `commandFlags()` / `commandDescription()` | one entry's flags / description (cached at registration, aliases resolved) | the command UI is in `appfw-command-binding.md` |
| `commandRequirements(name)` / `declaredCommandAvailability(name, context)` | the effective declared requirements and the declared answer | never instantiates the command; aliases resolve |
| `commandAvailability(name, context)` / `notifyAvailabilityChanged()` | the declared answer, then the busy fact for a document-target command (never `Exclusive`), then the command's own `availability()`; the announcement fires once when the slot is claimed and once when it is released | builds one instance per query; the GUI binding's path |
| `historyCount()` / `historyAt()` / `clearHistory()` | history | value snapshots |

### 4.2 `Command` / `CommandExecutionContext`

| Interface | Contract | Note |
| --- | --- | --- |
| `execute(CommandExecutionContext*)` | the command body | a coroutine |
| `flags()` / `name()` / `group()` | metadata | called outside the locks |
| `requirements()` / `availability(CommandAvailabilityContext)` | the declared facts and the answer | the default availability evaluates the requirements; the answer is its reason (`None` = available) and `isAvailable()` derives from it; the value is the same one the gate used |
| `admission()` / `target()` / `arguments()` | the admission facts this run was admitted with, its target and its tokens | `admission()` returns the VALUE the gate evaluated; `target()` is that value's target; all borrowed for the frame |
| `progress()` / `OperationProgress` | the progress surface of THIS execution: `range()`, `scope()`, `setLabel()` | inert for a non-`LongRunning` command; a background task reports into its own host and the bar never reads it |
| `executeChild(name)` / `executeChild(unique_ptr<Command>)` | nesting | joins the parent chain |
| `stopToken()` / `isCancelled()` | cancellation | stopped, never replaced |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | The top-level entries turn an exception that escapes the command body or the factory into `Failed`; allocation failure is not modelled (§2.2). |
| C2 | Nesting depth ≤64; the instance overload refuses `nullptr` and a disabled instance. One child at a time: a second `executeChild` while one has not returned is refused with `Failed`. |
| C3 | `NotApplicable` is not a failure; `succeeded()` is still `Success`. |
| C4 | A chain's `runs` reaches zero only after the stack is popped and the host destroyed; the wait polls. The entry and every release are one RAII object, constructed after the entry. |
| C5 | History keeps value snapshots only, never a result payload. |
| C6 | Disabling is a flag; both the by-name and the by-instance entries are gated. |
| C7 | The dialog greys a disabled row out and never hides it. |
| C8 | Declared availability is typed data, evaluated before the body; the manager, the GUI binding and the CLI listing call the same `CommandRequirements::evaluate()`, and the full answer adds the command's own `availability()` on a throwaway instance. |
| C9 | The product's `excluded` list is enforced at command and alias registration, before the factory runs; `hidden` changes no execution path; a spelling is either a command or an alias, never both. |
| C10 | The gate's boot half refuses every top-level command; its command half refuses exactly the commands that declare a document target (`needs_document` or a non-empty `document_types`). |
| C11 | A background task does not claim `foreground_busy`, never pushes the foreground stack (its nested `LongRunning` children included), is never promoted, and never drives the main bar; `holds_gate` means "this frame claimed the slot". |
| C12 | The target document cannot close while its chain is live; the answer comes from one close gate composed by the application, checked before `canClose()`; quitting drains before destruction. |
| C13 | `presentCommandResult()` is the only rule for showing a programmatic run's answer; it presents the status dispatch classified and never rewrites it. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | A snapshot callback that throws ⇒ nothing runs; a throwing event callback is logged only. |
| R2 | A sub-command enters events and history under the name it reports itself. |
| R3 | `NotApplicable` is distinguished in the log, the console and the ribbon. |
| R4 | `Application::shutdown()` cancels pending input before draining the command chains. |
| R5 | A command object may be destroyed once its execution returns; history holds no pointer. |
| R6 | `isRegistered()` tests existence only; executability is `isCommandEnabled()`. |
| R7 | The dialog offers no "unload command". |
| R8 | Target presence is one spelling: `CommandRequirements::needs_document` / `needs_view` (a non-empty `document_types` implies `needs_document`); `CommandFlags` carries scheduling only. The first missing fact names the refusal reason. |
| R9 | A hidden command stays registered, listed and executable; an excluded name cannot be reached through an alias; the user's disable preference is independent of both policy lists. |
| R10 | `commandAvailability()` answers the busy fact for a document-target command (never `Exclusive`) after the declared requirements, so "no document open" keeps its reason; `availabilityChanged` fires at claim and release and when a foreground host no command chain explains arrives or leaves, outside the manager's lock. |
| R11 | A `LongRunning` body does no heavy synchronous work on the application thread; progress and cancellation are observed on the worker. |
| R12 | A programmatic caller that does not use `executeDetached()` shows a non-success answer through `presentCommandResult()`; the call is safe from any thread. |
| R13 | `cancelAllAndWait()` on the application thread delivers the calls posted to that thread while it waits, so a cancelled chain parked on `resumeOnMainThread()` unwinds, while refusing new top-level chains for the duration of the call; it stays bounded. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | One chain = one stack + one cancellation source; chains are independent. |
| N2 | The cancellation source is stopped, never replaced. |
| N3 | No user callback runs under a lock. |
| N4 | The current chain is unique; `cancelCurrent()` acts on it only. It is the most recently started top-level chain, not necessarily the task that owns the bar. |
| N5 | An exclusive command either takes over or is `Failed`; two exclusives never run at once. |
| N6 | History and nesting depth are bounded. |
| N7 | `AppConfig::commands` is fixed for the process lifetime; no setter changes it. |
| N8 | One foreground slot per process; the foreground stack is depth (nested children), not occupancy; background hosts are outside it. |
| N9 | A refused command is refused, never queued; a background task is never promoted when the slot frees. |
| N10 | A command outcome is presented once: a fire-and-forget run and an awaiting run reach the person through the same rule. |
| N11 | `cancelAllAndWait()` delivers all posted application-thread `MetaCall` calls while it waits on the application thread and refuses new top-level chains during the call; a wait off that thread pumps nothing. |

## 6. Caveats and Traps

### 6.1 Exclusion is not an entry lock

- How it fails: an ordinary top-level command admitted after an exclusive one started runs alongside it.
- How to detect it: `ExclusiveStopsEveryLiveChain` only covers the moment of start; the run-time window is still there.
- How to prevent it: only a "closed door" state removes it, which is a separate API change.

### 6.2 Re-entrancy and cancellation inside a handler

- How it fails: running another command inside `executing` / `executed`, unregistering the command that just ran, adding or removing handlers.
- How to detect it: `Signal`'s snapshot semantics — an addition this round has no effect, a removal is not called again.
- How to prevent it: notifications happen outside the locks; never rely on "added this round takes effect immediately".

### 6.3 Live chains at shutdown

- How it fails: a command frame still points at `Impl` / `CommandManager` when the manager is destroyed → use-after-free;
  a cancelled worker-hop chain parked on `resumeOnMainThread()` never finishes if the drain blocks the application
  thread without delivering its posted calls, so the drain burns its whole bound and then reports the same warning.
- How to detect it: `~CommandManager` only warns when it finds a live chain; `Application::shutdown()` logs that the drain
  did not stop within the bound.
- How to prevent it: the host calls `cancelAllAndWait()` before destroying; `Application::shutdown()` already does, and
  the drain uses `MainThreadDispatcher::runToCompletion()` so posted application-thread resumes are delivered while
  waiting, with new top-level chains refused for the call
  (`../decisions/ADR-2026-12-27-shutdown-drain-pumps-main-thread-calls.md`). An uncooperative command still hits the
  bound and is reported, not hidden; `HeadlessBootTest.CancelAllAndWaitStaysBoundedWhilePumpingTheApplicationThread`
  pins that.

### 6.4 A message posted to an application that is gone

- How it fails: `reportToUser()` hands the message to the application thread when a command finished on a worker; the application - and with it the `UserIO` - can be destroyed before the queued call runs, so a captured `UserIO*` writes into freed memory.
- How to detect it: a command that finishes during shutdown, and a crash in the queued delivery rather than in the command.
- How to prevent it: the queued call carries the message only and asks `Application::current()` itself. That pointer is cleared before `Application`'s data - the `UserIO` included - is released, so a message delivered too late reaches nobody instead of a dead object.

### 6.5 A view that follows `commandsChanged` and also writes to it

- How it fails: the dialog disables a command, which fires `commandsChanged`, the dialog's own handler refreshes the table from it, and every `QTableWidgetItem` the toggling code still holds - the row it read the name from - is deleted under it.
- How to detect it: a crash immediately after the first toggle, in the few lines that build the confirmation message.
- How to prevent it: take what is needed (the name, the label) out of the widgets before calling into the manager, and treat any model call as able to replace the rows.

### 6.6 A policy name that names nothing

- How it fails: a misspelled `excluded` or `hidden` entry matches nothing, so the command it was meant to narrow stays on the surface.
- How to detect it: the boot reports it - `Application::run()` asks `CommandManager::unmatchedCommandPolicyNames()` after the startup phase and logs one warning per name; a tool or a product test asks the same query.
- How to prevent it: fix the name the warning prints; the lists name canonical commands, so an alias spelling is not a match.

### 6.7 P7 A view command still refused by the global gate

- How it fails: the gate checks `foreground_busy` without the document criterion, so a view-only command (`frame_selection`) is refused at dispatch while its item stays enabled - the exact lie the binding page exists to remove.
- How to detect it: run a view command while a `LongRunning` document command runs; it must be admitted.
- How to prevent it: one predicate decides both the gate and `commandAvailability()` ("declares a document target"), and the test covers both halves.

### 6.8 P8 A background task that shares the document

- How it fails: a command that declares no document target yet reaches `DocumentManager::current()` in its body runs as a background task while a document task mutates the same model.
- How to detect it: a data race under TSan, or a review of every `documentManager()->current()` in a command body.
- How to prevent it: a command acts on `context->target()` (`C3`); reaching ambient state is the defect, not the gate's blind spot.

### 6.9 P9 Closing the document a task mutates

- How it fails: `close()` destroys the document while the worker is inside `kit::simplify(*document->model())`; the command's borrowed target dangles (ASan: heap-use-after-free).
- How to detect it: close the tab of the document being processed and watch the worker.
- How to prevent it: the close gate answers from the live chains' recorded target (`2.8`); the document type's `canClose()` cannot see an uncommitted task and is not the mechanism.

### 6.10 P10 A task body on the application thread

- How it fails: the bar never paints, the cancel button does not respond, and the window stops repainting until the command returns, because the body never suspended and ran inline on the application thread.
- How to detect it: the bar's first paint and the first progress step never appear while the command runs.
- How to prevent it: `co_await vn::async::runOn(pool, ...)` around the heavy call (`2.9`); the acceptance case asserts the bar advances during the run.
## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | A synchronous `executeCommandAndWait()` inside a command | The blocked thread may be the UI or the timer thread, and resuming needs it to pump → deadlock. | — |
| D2 | Exclusion cancelling the foreground chain only | A detached chain pushed out of the foreground keeps running, and the two run concurrently. | — |
| D3 | History storing `Command*` | A command is destroyed as soon as its coroutine returns, so the pointer dangles. | — |
| D4 | `setCommandEnabled()` to express "not applicable" | A user preference is persisted; not-applicable is a temporary fact. | — |
| D5 | The framework carrying `document_types` on a command | It widens the `Command` vtable / ABI, and the command judges more accurately itself. | — |
| D6 | Extracting a `Scheduler` class | The audit found the current shape consistent with the invariants, so the extraction buys nothing. | — |
| D7 | Queueing a refused task | Hidden ordering state, queued cancellation, and no UI entry (the colliding items are greyed), so no consumer (`G8`); a batch that needs order is a command over `executeChild()` | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` |
| D8 | Keeping the global busy refusal (and a global grey-out) | It blocks view-only commands that share nothing with the running task, and greys items whose click would be admitted (`G4`); the document-target criterion is the same declaration the command already makes | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` |
| D9 | A command-level foreground/background mark | The role is dynamic (the same command takes the slot when it is free), so a static mark lies (`G4`); the static fact is the document declaration | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` |
| D10 | The execution owning the document (`sptr` in `CommandTarget`) | It changes the ownership vocabulary every command reads and must answer `commitChange()` after the open-set entry is gone (`G10`); the close gate is smaller | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` |
| D11 | The next task automatically taking over | It silently discards running work; `Exclusive` already declares an intentional takeover and reports the bounded drain (`G4`) | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` |
| D12 | Each caller writes its own "how to show a result" rule (or logs it and shows nothing) | The same answer is presented two ways and drifts; a person never reads a log line (`G1`, `G11`) | `../decisions/ADR-2026-12-10-a-launched-file-is-opened-by-the-command.md` |
| D13 | Waiting in `cancelAllAndWait()` with `Task::result()` and patching each worker-hop command (or making `resumeOnMainThread()` continue inline during shutdown) | The wait would depend on a stopped loop; a per-command/CLI workaround duplicates one rule (`G1`, `G5`), and inline continuation would let shutdown resume on a worker and give `resumeOnMainThread()` two thread contracts (`G4`, `G10`) | `../decisions/ADR-2026-12-27-shutdown-drain-pumps-main-thread-calls.md` |
| D14 | Pumping with a full event loop/`processEvents()`, or pumping without closing admission during the drain | Timers, paint, input and newly started top-level chains would run outside the cancelled snapshot (`G4`, `G10`), making teardown work non-deterministic (`G11`) | `../decisions/ADR-2026-12-27-shutdown-drain-pumps-main-thread-calls.md` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | top-level execution / exception containment | `CommandManager_*` |
| T2 | nested / instance sub-commands | `CommandManager_ExecuteChildRunsACallerSuppliedInstance` |
| T3 | the three `NotApplicable` paths | `DetachedNotApplicableIsExplained...`, `NotApplicableTypedInTheConsole...` |
| T4 | exclusion / cancellation / drain | `ExclusiveStopsEveryLiveChain`, `CancelAllAbortsWaitingTakeOver`, `HeadlessBootTest.ShutdownDrainsACommandWaitingToResumeOnTheApplicationThread`, `HeadlessBootTest.ShutdownDrainRefusesATopLevelCommandStartedByAPostedCall`, `HeadlessBootTest.CancelAllAndWaitStaysBoundedWhilePumpingTheApplicationThread`, `HeadlessBootTest.DrainDoesNotConsiderAnAdmittedChainDrainedBeforeItsRootEnters` |
| T5 | disabling / persistence / the instance entry | `DisableIsAFlagAndIsPersisted`, `DisableBlocksCallerSuppliedInstance` |
| T6 | the dialog | `CommandManagerDialogTest.*` |
| T8 | aliases / the owning instance entry / the owner tag | `CommandManager_RejectsAnAliasThatShadowsOrLoops`, `CommandManager_OwningInstanceEntryOutlivesTheCaller`, `CommandManager_RegistrationTagLivesOnTheApplication` |
| T9 | the product policy: exclusion (command and alias), hiding, the user preference staying apart, and a name that matched nothing being reported | `CommandPolicyTest.*` (`test_appfw`, including `APolicyNameThatMatchesNothingIsReported` and `ANameInBothListsIsMatchedByItsExclusion`), `AppShellCatalogueTest.*`, `MeshStudioRibbonTest.ACommandTheProductHidesGetsNoButtonAndAnEmptyGroupDropsTheTab` and `MeshStudioBackstageTest.ACommandTheProductHidesGetsNoPage` (`test_gui`) |
| T10 | the gate halves: a document command is refused during a document task, a command without a document target is admitted, a non-document `LongRunning` becomes background, a background task never drives the bar, and a nested `LongRunning` child inherits its chain's role | `CommandManager_DocumentCommandsWaitWhileTheSlotIsHeld`, `CommandManager_NonDocumentLongRunningRunsAsBackgroundTask`, `CommandManager_NestedLongRunningChildInheritsItsChainsRole` (`test_gui`; the manager cases live there because the fixture provides the `Application` the gate asks) |
| T11 | the close gate refuses the running task's document and allows another; the answer comes from `isTargetBusy()` | the close-gate half of `CommandManager_DocumentCommandsWaitWhileTheSlotIsHeld` (the application wires the gate in its constructor); quitting drains via `Application::shutdown()`'s `cancelAllAndWait()`, covered by the shutdown cases |
| T12 | the availability answer includes the busy fact and fires one `availabilityChanged` at claim and one at release; an item built while a foreground host no command chain explains is current recovers when that host leaves | the query half of `CommandManager_DocumentCommandsWaitWhileTheSlotIsHeld`; `CommandManager_AvailabilityChangedBracketsTheBusyInterval`; `CommandItemsRecoverWhenTheBootHostLeavesTheForeground` |
| T13 | a task body's progress advances while the application thread stays responsive | not automated end to end: the body-under-test is meshstudio's `SimplifyCommand`, which needs the meshstudio plugin loaded, and `test_gui` loads none. The seam it depends on is covered by `MeshOperationsContextTest.*` (`test_meshstudio`), and the host/worker rule by `async-design.md` F4 (`runOn`) |
| T14 | a programmatic run's failure is shown once and a cancelled one is silent; `NotApplicable` is an explanation; `Success` shows nothing; a run that threw before dispatch classified it still reaches the person who triggered it | `test_gui`'s command cases (`DetachedNotApplicableIsExplained...`); the boot sequence's failure path is covered by `MeshStudioLaunchedFilesTest.AFailedFileDoesNotStopTheRest` |

## 9. Status and Evolution

### 9.1 Current status

The four entries, the chain model, exclusion, cancel / drain, history, disabling, `NotApplicable` and the dialog are all in place; the argument carrier is in `appfw-command-arguments.md`. The product command policy (`AppConfig::commands`) narrows the registry and the generated surface: an excluded name is refused at registration, a hidden one gets no generated item, and a policy name that matched nothing is reported once at the end of the boot.

F10 and F11 landed 2026-12-05: the gate has its two halves (a foreground host no command chain explains is the boot
and refuses everything; a held bar refuses exactly the commands that declare a document target), a non-document
`LongRunning` admitted beside a held bar runs as a background task, a busy refusal is `NotApplicable`, a bound item
re-asks through `availabilityChanged` at claim and release, chains record their target document, and `Application`
composes `isTargetBusy()` as `DocumentManager`'s close gate. The decision, its rejected options and its triggers are
`../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md`.

F12 landed 2026-12-10: `presentCommandResult()` is the one presentation of a programmatic run's answer, used by
`executeDetached()` and by the plugin that runs the shell's `open_document` once per file the GUI process was
launched with. The decision behind it and its rejected alternatives are
`../decisions/ADR-2026-12-10-a-launched-file-is-opened-by-the-command.md`.

### 9.2 Known gaps / backlog

- Declared command parameters are in the tree (`Command::parameterSets()`, validated before instantiation; ABI 16u), generated help and completion are too (ABI 17u), and so are typed child arguments (ABI 18u): parsing, defaults, parameter sets, typed values, generated prompts, `--help` / `help <command>`, declaration-driven completion and `executeChild(name, args)` are `appfw-command-arguments.md` F7-F13.
- Exclusion is not an entry lock; an ordinary top-level command admitted while it runs can still coexist with it.
- `CommandExecutionContext::executeChild(name)` and `executeChild(name, args)` cover a registered child; a child the parent parameterises itself still uses `executeChild(unique_ptr<Command>)`, which carries no validation.
- The read-modify-write of the disable preference is not atomic (only the UI thread calls it, so there is no mutex); disabling or unregistering a command does not change the registry layout, and a plugin that registers again comes back with its preference.
- Per-target serialization (edit document B while a task runs on A): `../backlog/appfw-command-manager.md`.
- A task queue and a `Background` command flag: `../backlog/appfw-command-manager.md` (both trigger-gated).
- Finished-task history for the task list: `../backlog/appfw-progress.md`.

### 9.3 Compatibility / migration

The migration of `askIntAsync` and the other `UserIO` calls is not this page; `CommandStatus` gained `NotApplicable`, so a caller has to distinguish "error" from "not applicable" by status. `AppConfig` gained `CommandPolicy commands` and `Application` gained `commandPolicy()`; both are host-side values and `registerCommand()` is a non-virtual member, so the plugin ABI is unchanged.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/`: `CommandManager.hpp`, `Command.hpp`, `AppConfig.hpp`, `gui/CommandItems.hpp`
- `src/fw/appfw/src/`: `CommandManager.cpp`, `gui/CommandManagerDialog.cpp`
- `tests/test_gui/test_gui.cpp`, `tests/test_appfw/CommandPolicyTest.cpp`, `tests/test_gui/AppShellCatalogueTest.cpp`

### 10.2 Documents and ADRs

- `appfw-userio.md`, `appfw-eventbus.md`, `appfw-command-arguments.md`, `appfw-progress.md`, `appfw-command-binding.md`, `../backlog/`
- `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` (the busy policy, the background role and the close gate)
- `../decisions/ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md` (the first command that reports progress)
- External material: the thread-safe snapshot semantics of `Signal`; the foreground-host semantics of `ProgressHost`.
