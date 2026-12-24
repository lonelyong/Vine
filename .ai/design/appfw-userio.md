# appfw's UserIO

> **Status**: current
> **Last verified**: 2026-12-24
> **Scope**: the `UserIO` contract, the console and visual backends, file reading and the input protocol.
> **Sources**: `UserIO.hpp`, `ConsoleUserIO.cpp`, `VisualUserIO.cpp`, `ConsolePanel.hpp`, `src/fw/appfw/src/gui/Console*.hpp`, `tests/test_gui`.
> **Backlog**: none (open items are in `../backlog/`)

## 1. Overview

### 1.1 Problem and background

A command resumes on any thread, yet it has to write to the console, ask the user a question and read a file or directory path.
Output written straight into a `QWidget` crosses threads; a blocking read performed on the waiter's thread stalls shutdown; and two concurrent reads overwrite each other's prompt and result.

### 1.2 Goals

- Every `UserIO` entry may be called from any thread; the implementation does the marshalling.
- One interactive wait at a time, and a cancellation that really releases the wait.
- The headless and GUI backends share the parsing and validation, while their interaction models may differ.
- Headless mode reports progress too (a `LongRunning` command no longer runs silently).

### 1.3 Non-goals

- No drag and drop, no Tab completion of paths, no auto-submit.
- `ConsoleUserIO`'s read does not become a non-blocking `poll`.
- No TTY detection in `ConsoleUserIO::clear()`.

### 1.4 One-paragraph conclusion

`UserIO` gathers "output / ask / read a value / read a path / read a source" behind an implementation: callable from any thread, with the implementation doing the marshalling; one interactive slot plus a cancellable, wakeable wait; the GUI uses `ConsolePanel`, the headless backend a reader thread plus a line buffer. A source read is medium-neutral (`askSourceAsync()`); its base implementation is the local file picker answering a `file:` source, and a host with another medium overrides it. File and source reads take named filters (`FileFilter`) that the picker presents as its type list.

## 2. Design Points

### 2.1 The two backends

| Class | Created by | Output | Input |
| --- | --- | --- | --- |
| `UserIO` (abstract base) | — | `putString` / `clear` | the four `askXxxAsync`, the four file / directory reads and `askSourceAsync` (medium-neutral; base implementation uses the file picker) |
| `ConsoleUserIO` | `Application::createUserIO()`, the default without a GUI | `std::cout` (under a mutex) | a reader thread plus a line buffer |
| `VisualUserIO` (a public SDK class with a private PImpl) | `GuiApplication::createUserIO()` | `ConsolePanel` (marshalled) | `line_entered` / `escape_pressed` plus an `AsyncManualResetEvent` |

Owner: `ApplicationData::user_io` (a `unique_ptr`, torn down before the dispatcher); `Application::shutdown()` calls `cancelPendingInput()` before it drains the command chains.

### 2.2 Threads

- Every entry may be called from any thread; `VisualUserIO` marshals through `MainThreadDispatcher`, `ConsoleUserIO` takes a stdout mutex.
- Marshalling also needs liveness protection: `VisualUserIO` guards the panel with a `QPointer<QWidget>`, and with the panel gone the call is a no-op.
- `cancelPendingInput()` may be called from any thread, including after the event loop has stopped; it only flips an atomic flag and `set()`s an event, and never touches the UI.

### 2.3 Interaction

- One interactive wait at a time; a second `askXxxAsync` returns `nullopt` immediately plus a warning.
- The slot is released by `ReadScope`: on success, on cancellation, and when the coroutine frame is destroyed early.
- Start, answer and cancellation are one serialized transition (the slot lock in `VisualUserIO`'s `ReadSlot`, the state lock in `ConsoleUserIO`), so a cancel that races with an answer or
  with a starting read can neither lose the wakeup nor discard the answer: the answer slot is the result - claiming the slot, emptying it and arming the wakeup happen together,
  a cancel only wakes the read (which hands back whatever the slot holds), and an answer whose read is gone, or whose slot a different read already owns, is dropped.
- `VisualUserIO`'s slot is its own type (`Impl::ReadSlot`): `claim`, `release`, `waiting`, `complete`, `cancel`, `close`, `ticket` and `wait` live behind its methods under one lock, and
  `read<T>` / `readArguments()` await `slot.wait()`. The claim also stores the read's `ReadUi` (prompt, picker, path options), so `waiting()` hands kind, ticket and UI out
  as one snapshot: a line answered before the queued prompt show runs is parsed against that read's own options and re-prompted with its own prompt. Each claim issues a
  `PromptTicket`; `release()` revokes it. The posted prompt show and the queued form show check it, and answers/cancellations that arrive through stored callbacks (the
  parsed line, a form's OK/close handler) name the ticket of the read that asked - so a stale call is a no-op instead of re-arming the line, answering or cancelling the
  read that took the slot since (C9).
- An implementation's destructor marks the I/O closed and then cancels: a read that the cancellation resumes cannot park again, and the wait state is never destroyed with a
  queued waiter (see `../bugs/appfw-userio-destructor-pending-read.md`).
- `ConsoleUserIO` reads `std::cin` on a background thread; a cancellation sets shared state and wakes the waiter, and an unconsumed line is left for the next read.
- The reader state is `ConsoleUserIO::StdinReader`'s own: the background thread, the line buffer, the cancellation flag and the wake event are reached through its methods (`beginWait`, `requestCancel`, `wake`, `stop`, `readLineAsync`), so the locking order (state lock, then reader lock, and the wake outside both) stays inside that pair.
- `VisualUserIO` marshals every console touch through one helper (`postToConsole`): the unbound-panel no-op and the liveness guard live in one place instead of at each call site. The bound-panel pointer is atomic (written on the application thread by `setConsolePanel()`, read by any posting thread), and a command's result is rendered inside the posted call, on the application thread, where the panel and the width it reports (`columns()`) live - the command may have finished on a worker thread.
- The input line has two modes, and only the caller knows which one applies: `beginInput()` starts a prompt and `endInput()` returns the line to command entry. A line submitted inside that interval is an answer, so it is not command history, opens no completion and is never rewritten into a command name; the accent underline marks the mode, which is why a text read has one too.
- Changing the bound panel (including unbinding it) releases the read that is waiting: its prompt was shown on the old panel, and re-showing it would mean retaining the whole request for a panel that may itself be on its way out. The command sees `nullopt` and may ask again (see D6).
- `ConsoleUserIO` keeps exactly one stdin reader per process: a read that would need a second one is refused with `nullopt` and an error, because two readers compete for the same lines and both block in `getline`. Sequential readers are ordinary - a reader ends at EOF.

### 2.4 Reading a value

- `askIntAsync()` yields an `int`; parsing goes through `UserIO::parseInt()` (`String::toInt()` wraps silently and must not be used on user input).
- `UserIO::parseDouble()` and `UserIO::parsePoint3d()` are the shared answer-text rules beside `parseInt()`: both backends call them, so the finite check and the `x,y,z` split have one home. Each leaves its out-parameter untouched on failure.
- The prompt, picker and path options of the waiting read live in the slot's `ReadUi` from the claim; the marshalled "show the prompt" call only displays them on the application thread, and the application thread reads the same snapshot when it parses a line or re-prompts. The answer is written on the application thread and read by the waiter after `done`.
- `VisualUserIO`'s waiting read owns one typed answer slot (`ReadAnswer`, a `std::variant` over the accepted kinds) claimed, emptied and filled under the slot lock. `parseAnswer()` is the pure "line to answer or refusal" step (with whether a refusal keeps the typed line); `ReadSlot::complete(ticket, answer)` stores the answer and wakes `done`.
- `FileReadOptions.filters` / `SourceReadOptions.filters` are named suffix groups (`FileFilter { label, extensions }`): the prompt presents them as its type list in order (the visual file dialog maps them to its name filters, the first being the default, and appends the selected type's preferred suffix when the user typed none; the console lists the labels), and when non-empty their union is the accepted suffix set (replacing the flat `extensions` rule). Each filter holds at least one suffix - a format with no file suffix contributes no filter. `askSourceAsync()`'s base implementation forwards the filters to `askFileAsync()`.

### 2.5 Output and completion

- `putString` writes one line, `clear` clears the screen; `ConsoleUserIO::clear()` emits the ANSI sequence unconditionally (redirected output collects control characters; recorded and left as is).
- `putString` is the host's output channel, not the result channel: a command answers through `CommandResult`'s `message` and `outputs`, and the HOST renders them - the CLI's text writer and this panel both call `commandResultText()` (`appfw-command-arguments.md` 2.25, C16). `putString` carries output that is not a result (a live note a command streams while it runs), and `clear` is a rendering request a host may honour.
- The WIDTH a result is laid out for is the medium's fact, so the console reports it: `ConsoleUserIO::terminalColumns()` asks stdout, then stderr (`TIOCGWINSZ` on POSIX, `GetConsoleScreenBufferInfo` on Windows), falls back to `COLUMNS`, and answers the documented default 80 when none is a terminal - so a pipe's or a CI log's text stays deterministic. It is a cheap query made once per printed result, never cached, so a resized terminal is honoured. The GUI counterpart is `ConsolePanel::columns()`, which measures its fixed-font viewport (`appfw-command-arguments.md` 2.25).
- The `VisualUserIO` completion list is a snapshot: it is refreshed when the console is bound and follows command-set changes by subscribing to `CommandManager::commandsChanged`.
- The candidates are the panel's: the first word matches a command name or alias, and later words are offered from the declaration cached in the entry (options, choice values, File/Directory paths - `appfw-command-arguments.md` F11). The I/O only supplies the entries.
- The refresh belongs to the application thread, because it reads the bound panel and asks the plugin manager for display names; `commandsChanged` may fire anywhere, so the handler posts (carrying a liveness token) instead of computing on the firing thread.
- Rebinding a panel detaches the old handler first; binding the same panel twice does not run a line twice.

### 2.6 Headless progress

`ConsoleUserIO` owns a `ConsoleProgressReporter` (`start()`ed by its constructor): one line per update, in the localized form "[progress] 42% <phase name>", with a closing line when it ends; the prefix and the fixed lines are UI strings from the `appfw` catalogue, the rest is unchanged.
Nothing is written after `stop()`.
Throttling: `show_delay{500ms}` / `interval{200ms}` (the minimum gap between lines) / `step_percent{5}`; it subscribes to `ProgressHost::changed()` and wakes up zero times while idle, and `poll()` serves self-driven loops and tests.

### 2.7 The console panel's collaborators

`ConsolePanel` is coordination over four private collaborators, each with one job:

| Class | File (`src/gui/`) | Responsibility |
| --- | --- | --- |
| `ConsoleOutputView` | `ConsoleOutputView.hpp/.cpp` | Read-only fixed-pitch output: theme colors per message type, bold command/prompt, bounded scrollback, `columns()` |
| `ConsoleInputLine` | `ConsoleInputLine.hpp/.cpp` | Single-line input routing Tab/Escape/Up/Down/open to callbacks and keeping Tab from moving focus |
| `ConsoleCompletion` | `ConsoleCompletion.hpp/.cpp` | Candidate rows, the frameless `Qt::Tool` popup, positioning, the outside-click filter and acceptance of a row |
| `ConsoleInputPicker` | `ConsoleInputPicker.hpp/.cpp` | The trailing picker button, its file/directory dialog and writing picked paths into the line |
| `CommandCompleter` | `CommandCompleter.hpp/.cpp` | Case-insensitive completion over the command entries and the declaration grammar (names/aliases, options, choice values, paths) |

`ConsolePanel` keeps the two modes (`beginInput()` / `endInput()`), command history, the answering accent and the application-theme hook; every public method delegates. The panel's SDK header carries only the public vocabulary (`ConsoleCommandEntry`, `ConsoleInputKind`, `ConsoleInputAction`). `CommandCompleter` lives beside them in `src/gui/` and carries `VN_APPFW_API` only because `CommandCompleterTest` links the module's DLL (`scripts/check_export_annotations.py` lists it in `APPFW_TEST_HEADERS`).

`ConsoleInputPicker` counts its `setAction()` calls (a generation): a dialog that returns after the action changed drops what it picked, so a path picked for a finished read - even one replaced by another read of the same kind - never lands in the new input line.

The output view's context menu and the console log level are `appfw-console.md` §2.1–2.6; this page owns the panel's input/output protocol and its collaborators.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Output | `putString` / `clear` callable from any thread, marshalled by the implementation | landed |
| F2 | Asking / reading a value | `getString/Int/Double/BoolAsync`; a single slot | landed |
| F3 | File / directory reads | four separate interfaces; `;` separates several paths; a browse button; named filters (`filters`) are the picker's type list | landed |
| F4 | Completion | the snapshot is refreshed when the command set changes | landed |
| F5 | Headless progress | `ConsoleProgressReporter`, one line per update | landed |
| F6 | Command history | Up/Down recall the lines that ran as commands; an answer is not one | landed |

### 3.1.1 F1 Output

- **Behaviour**: `putString` writes one line, `clear` clears the screen.
- **Constraints** (C1): callable from any thread; `VisualUserIO` marshals to the application thread, `ConsoleUserIO` takes a stdout mutex.
- **Requirements** (R1): with the panel already destroyed, output is a no-op.
- **Acceptance** (T1): `UserIOTest.OutputFromAWorkerThreadIsMarshalledToTheApplicationThread`.
- **Caveat** (N1): `ConsoleUserIO::clear()` emits the ANSI sequence unconditionally.

### 3.1.2 F2 Asking / reading a value

- **Behaviour**: the four `askXxxAsync`; one wait at a time.
- **Constraints** (C2): a second read returns `nullopt` immediately plus a warning; the slot is released by `ReadScope`.
- **Requirements** (R2): `askIntAsync()` only yields values in the `int` range and never wraps; `toDouble` must be finite, and a point read applies the same rule to each coordinate - `nan` and `inf` parse, so they have to be refused explicitly.
- **Acceptance** (T2): `SecondReadIsRefusedWhileOneIsPending`, `IntReadKeepsItsValueAndRepromptsOnOverflow`, `UserIOTest.PointReadRefusesANonFiniteCoordinate`.
- **Caveat** (N2): the prompt text is read and written on the application thread only.

### 3.1.3 F3 File / directory reads

- **Behaviour**: four separate interfaces (file / folder × single / multiple); several paths go on one line separated by `;`; the GUI offers a browse button. The browse button follows the same options the answer is checked by: `require_existing = true` opens a file dialog, `require_existing = false` opens a save dialog, so a read that names a file the caller will write is not asked to pick an existing one. Every entry of a list is checked against the read's own kind: a directory list refuses a file with the directory message, not the file one. `askSourceAsync()` is the medium-neutral source read: the base implementation calls `askFileAsync()` with the same options and answers `fileSource(path)` (a `file:` source), and a host with a medium chooser overrides it (`appfw-document-model.md` 2.10). Named filters (`FileFilter { label, extensions }` on `FileReadOptions` / `SourceReadOptions`) are the picker's type list: the visual dialog shows them in order (first = default) and appends the selected type's preferred suffix when the user typed none, the console lists the labels, each filter holds at least one suffix (a format with no file suffix contributes no filter), and a non-empty `filters` makes the union of its extensions the accepted suffix set (replacing the flat `extensions`).
- **Constraints** (C3): the options travel with the request (`FileReadOptions` / `DirectoryReadOptions` / `SourceReadOptions`); the validation is shared in the base class.
- **Requirements** (R3): the headless side does not re-prompt; a bad path returns `nullopt`.
- **Acceptance** (T3): `ConsoleUserIOReadTest.*` and the GUI browse end-to-end cases.
- **Caveat** (N3): the negated `require_existing` reads as "save as", and is not named `must_exist`.

### 3.1.4 F4 Completion

- **Behaviour**: `VisualUserIO` refreshes the completion when it binds a console and subscribes to `commandsChanged`.
- **Constraints** (C4): the completion list is a snapshot; the per-key path filters the local snapshot only and never touches the registry lock.
- **Requirements** (R4): rebinding a panel detaches the old handler first.
- **Acceptance** (T4): `CommandsChangedReportsRegistryAndAliasEdits`, `RebindingTheConsoleDoesNotRunALineTwice`.
- **Caveat** (N4): the O(N) registry copy happens in `refreshCompletion()` only.

### 3.1.5 F5 Headless progress

- **Behaviour**: `ConsoleUserIO`'s constructor attaches a `ConsoleProgressReporter`; one line per update plus one closing line.
- **Constraints** (C5): nothing is written after `stop()`; the consumer is the last member and is destroyed before `output_mutex_`.
- **Requirements** (R5): zero wake-ups while idle; `poll()` does not need a preceding `start()`.
- **Acceptance** (T5): `ConsoleProgressReporterTest.*`.
- **Caveat** (N5): the virtual `putString` must not be called during destruction; the sink goes through the non-virtual `writeLine`.

### 3.1.6 F6 Command history

- **Behaviour**: Up/Down navigate the lines submitted as commands; an empty line is dropped; an answer to a read is never recorded, and the completion popup is off while the line answers. The list keeps the newest 256 lines, so a session that runs for days does not grow one entry per command.
- **Constraints** (C7): the panel decides membership from the mode it was given (`beginInput` / `endInput`), never from what the text looks like.
- **Requirements** (R6): the completion refresh runs on the application thread whatever thread changed the command set.
- **Acceptance** (T8): `UserIOTest.AnAnswerIsNotACommandLine`, `UserIOTest.CompletionRefreshFromAWorkerThreadReachesThePanel`, `CommandHistoryTest.DropsTheOldestEntryAtTheBound`.
- **Caveat** (N6): the answering mode is ended by the read, not by the submission: a prompt that is never ended leaves history and completion off.

## 4. Public Interface

### 4.1 `UserIO`

| Interface | Contract | Note |
| --- | --- | --- |
| `putString` / `clear` | callable from any thread | the implementation marshals |
| `askStringAsync` / `askIntAsync` / `askDoubleAsync` / `askPoint3dAsync` | a single slot | range-checked for `int`; a member that asks the user is a COMMAND, so it takes a verb - `get*` stays for a cheap accessor |
| `FileFilter` | `{ label, extensions }`: one named suffix group of a file / source prompt; `extensions` holds at least one suffix | `FileReadOptions.filters` / `SourceReadOptions.filters`; when non-empty the filters are the prompt's type list in order (first = default) and their union is the accepted suffix set (`F3`); a format with no file suffix contributes no filter | <!-- drift-ok --> |
| `askFileAsync` / `askFilesAsync` / `askDirectoryAsync` / `askDirectoriesAsync` | file / directory reads | `;` separates several paths |
| `askSourceAsync` / `SourceReadOptions` | medium-neutral source read; the base implementation is the local file picker answering `fileSource(path)` | `extensions` / `filters` / `require_existing` travel with the request; a host with another medium overrides |
| `cancelPendingInput()` | callable from any thread | only flips an atomic flag and `set()`s |
| `FileReadOptions` / `DirectoryReadOptions` | options | `extensions` / `filters` / `require_existing` / `suggested_path` |
| `SourceReadOptions` | options of `askSourceAsync` | `extensions` / `filters` / `require_existing` (hints the file medium honours; no `suggested_path`, another medium decides its own) |

### 4.2 The backends

| Interface | Contract | Note |
| --- | --- | --- |
| `ConsoleUserIO` | headless; a reader thread plus a line buffer | a stdout mutex |
| `VisualUserIO` | GUI; a public class with a private PImpl | `setConsolePanel` binds it |
| `ConsoleProgressReporter` | headless progress | subscribes to `ProgressHost::changed()` |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | Callable from any thread; the implementation marshals. |
| C2 | At most one interactive wait at a time; the slot is released by `ReadScope`. |
| C3 | The file / directory options travel with the request; the validation is shared in the base class, and each entry of a list is checked against the kind the read asked for (file or directory). |
| C4 | The completion list is a snapshot; the per-key path never touches the registry lock. |
| C5 | Nothing is written after `stop()`; the consumer is destroyed before `output_mutex_`. |
| C6 | An implementation's destructor releases the read that is waiting and refuses later ones; the wait state is never destroyed with a waiter queued. |
| C7 | The panel records a line as command history only while the line is not answering a read; only `beginInput` / `endInput` set that mode. |
| C8 | Console output and its command history are bounded (10k output blocks, 256 history entries): a session that runs for days has a fixed cost. |
| C9 | A queued show or a stored answer/cancellation acts only on the read it was issued for: `ReadSlot::claim()` issues a `PromptTicket` and `ReadSlot::release()` revokes it; the posted prompt show and the queued form show check it, and `complete` / `cancel` from a stored callback require the ticket of the read that asked, so a stale call is a no-op rather than touching the read that took the slot since. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | With the panel destroyed, output is a no-op. |
| R2 | `askIntAsync` yields only values in the `int` range; `toDouble` is finite. |
| R3 | The headless side does not re-prompt; a bad path returns `nullopt`; an answer outside the accepted suffix set (`extensions`, or the `filters`' union when non-empty) returns `nullopt`. |
| R4 | Rebinding a panel detaches the old handler first. |
| R5 | Progress wakes up zero times while idle; `poll()` needs no preceding `start()`. |
| R6 | The completion refresh runs on the application thread, whichever thread changed the command set. |
| R7 | A prompt's accepted suffix set is `extensions`, or the union of the `filters`' extensions when `filters` is non-empty (every filter holds at least one suffix); an answer outside it returns `nullopt`. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | Once `cancelPendingInput()` has returned, the pending read has been released: it reports the answer when one had already arrived, `nullopt` otherwise. |
| N2 | A read may start on any thread; the prompt bookkeeping and the panel writes happen on the application thread only. |
| N3 | Completion agrees with `CommandManager::commandInfos()`. |
| N4 | While a foreground progress exists, the headless output carries a progress line. |
| N5 | A cancellation never discards an answer that arrived first. |
| N6 | Up/Down only recall commands: a submitted answer never becomes one. |
| N7 | A prompt's named filters are presentation plus the accepted suffix set; the answer is still a path or a source, never a filter index. |

## 6. Caveats and Traps

### 6.1 The panel's lifetime after marshalling

- How it fails: a posted callback sits on the event loop while the panel is destroyed → a write into freed memory.
- How to detect it: output left undelivered at the end of a test crashes the next `deliverPostedCalls()`.
- How to prevent it: guard with `QPointer<QWidget>`; with the panel gone the call is a no-op.

### 6.2 A blocking read and cancellation

- How it fails: `std::getline` blocks on the waiter's thread, `cancelPendingInput()` has no effect, and shutdown hangs.
- How to detect it: the read never returns after a cancellation, and shutdown times out.
- How to prevent it: a reader thread plus a line buffer plus a wakeable `AsyncManualResetEvent`; an unconsumed line is left for the next read.
- How it also fails: the I/O is destroyed while a command is still parked on a read, so the completion event dies under a queued waiter (debug: assertion; release: a
  coroutine frame left on freed state).
- How to prevent that: the destructor closes the I/O (a later read answers `nullopt`), cancels the one that is waiting, and logs when a read is still pending - draining the
  command stays the host's job, which is why `Application::shutdown()` cancels before it drains.

### 6.3 `String::toInt()` wraps silently

- How it fails: the user types 1000 and the value becomes -24.
- How to detect it: `static_cast<int8_t>(1000)`; a value beyond `int` wraps.
- How to prevent it: `UserIO::parseInt()` range-checks, and `toDouble` checks for finite.

### 6.4 A prompt that is never ended

- How it fails: a host calls `beginInput()` and never `endInput()`, so every later line is treated as an answer - it is not recorded in history and offers no completion.
- How to detect it: Up stays empty although commands ran, and typing a command prefix shows no popup.
- How to prevent it: end the prompt when the read ends, answered or cancelled - `VisualUserIO` does it in `endRead()`, which runs from the read's RAII scope.

### 6.5 A second headless reader on stdin

- How it fails: two `ConsoleUserIO` instances each start a reader thread; both block in `getline(std::cin)` and whichever reads first takes the line, so one instance answers a line meant for the other - or waits forever.
- How to detect it: the second instance's read never returns, and its prompt sits above a line that the first instance consumed.
- How to prevent it: one reader per process. `ConsoleUserIO::beginRead()` counts the live readers and refuses a read that would start a second one, with `nullopt` and an error in the log. That is also the reason the reader thread ends at EOF rather than being cancelled: it can only be woken by a line.

## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | A "current completion entry" getter on `ConsolePanel` | Widening the public API for a test is not worth it. | — |
| D2 | A non-blocking `poll` for `ConsoleUserIO`'s read | High cross-platform cost; a reader thread plus a line buffer already gives cancellability without losing a line. | — |
| D3 | TTY detection in `ConsoleUserIO::clear()` | It needs a platform branch; recorded and left as is. | — |
| D4 | A "storage type" accessor on `UserIO` | The shared answer parsing is the `parseInt` / `parseDouble` / `parsePoint3d` helpers beside each other; exposing a storage type would hand callers a representation the answer does not own. | — |
| D5 | Merging the two backends' pending-read state machines | Their waiting mechanisms are structurally different; only about 15 lines of slot protocol are shareable. | — |
| D6 | Re-showing a waiting prompt on the newly bound panel | It would mean retaining the whole `ReadUi` (prompt, options, picker) for a panel that may itself be going away; the read ends with `nullopt` instead, and the command decides whether to ask again. | — |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | output marshalled across threads | `UserIOTest.OutputFromAWorkerThreadIsMarshalledToTheApplicationThread` |
| T2 | the single slot / the `int` range | `SecondReadIsRefusedWhileOneIsPending`, `IntReadKeepsItsValueAndRepromptsOnOverflow` |
| T3 | headless read / cancellation / parsing / directory lists | `ConsoleUserIOReadTest.*`, `UserIOTest.PathCheckTable` |
| T4 | completion refresh / rebinding | `CommandsChangedReportsRegistryAndAliasEdits`, `RebindingTheConsoleDoesNotRunALineTwice` |
| T5 | headless progress | `ConsoleProgressReporterTest.*` (3 cases) |
| T6 | the `String::toInt` range | `test_core String.NumericConversions` |
| T7 | a waiting read is released by the destructor | `UserIOTest.DestroyingTheIoWithAPendingReadReleasesIt` |
| T8 | an answer is not a command line; the refresh lands from any thread | `UserIOTest.AnAnswerIsNotACommandLine`, `UserIOTest.CompletionRefreshFromAWorkerThreadReachesThePanel` |
| T9 | a rebind releases the waiting read; a non-finite point is refused | `UserIOTest.RebindingTheConsoleReleasesAReadThatWasWaiting`, `UserIOTest.PointReadRefusesANonFiniteCoordinate` |
| T10 | a prompt whose read was cancelled before the posted show ran never reaches the panel | `UserIOTest.AQueuedPromptFromACancelledReadDoesNotReachThePanel` |
| T11 | a line answered before the queued prompt show runs is checked against that read's own options | `UserIOTest.ALineEnteredBeforeTheQueuedPromptShowsIsCheckedAgainstItsOwnRead` |
| T12 | a command that finishes on a worker thread renders its result on the application thread | `UserIOTest.ACommandFinishingOnAWorkerThreadRendersItsResultOnTheApplicationThread` |
| T13 | named filters: the options carry the filters, the first is the default, an answer outside the union is refused | `UserIOTest.FileFiltersCarryTheNamedTypes` |

## 9. Status and Evolution

### 9.1 Current status

The two backends, the single slot, the file / directory reads, the completion refresh and the headless progress are all in place.
Named file / source filters (`FileFilter`, `filters` on `FileReadOptions` / `SourceReadOptions`) are in the tree (2026-12-22, plugin ABI 47u).
The input line distinguishes a command from an answer by the mode its caller sets, so history and completion stay out of a read. The console's output and history are bounded, a rebind releases a waiting read, and the headless backend keeps one reader on stdin.

### 9.2 Known gaps / backlog

- Drag and drop, Tab completion of paths and auto-submit are not done.
- With no interactive panel, `askXxxAsync` hangs until shutdown; changing that means first defining in `UserIO` what "there is no interactive surface" counts as.

### 9.3 Compatibility / migration

The prompt methods are commands and are named for it: `askStringAsync` / `askIntAsync` / `askDoubleAsync` /
`askPoint3dAsync` and `askFileAsync` / `askFilesAsync` / `askDirectoryAsync` / `askDirectoriesAsync` (ABI **36u**;
they were `get*Async` and `DirReadOptions`). `askIntAsync` returns an `int` (not an `int8_t`); the four file /
directory read virtuals are appended at the end of the vtable. `FileFilter` and the `filters` fields of
`FileReadOptions` / `SourceReadOptions` changed those option structs' layouts in the document-format batch (plugin ABI
47u, landed 2026-12-22); no virtual was added to `UserIO`.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/UserIO.hpp`
- `src/fw/appfw/src/ConsoleUserIO.hpp`
- `src/fw/appfw/sdk/vine/appfw/gui/VisualUserIO.hpp`
- `src/fw/appfw/sdk/vine/appfw/ConsoleProgressReporter.hpp`
- `src/fw/appfw/src/gui/ConsoleOutputView.hpp`, `ConsoleInputLine.hpp`, `ConsoleCompletion.hpp`, `ConsoleInputPicker.hpp` (and their `.cpp` units)
- `src/fw/appfw/src/gui/CommandCompleter.hpp`, `CommandCompleter.cpp`
- `tests/test_gui/test_gui.cpp`

### 10.2 Documents and ADRs

- `appfw-progress.md`
- `appfw-command-manager.md`
- `../backlog/`

### 10.3 External material

- The contracts of `String::toInt()` / `toDouble`.
- `ConsolePanel`'s `line_entered` / `escape_pressed`.
