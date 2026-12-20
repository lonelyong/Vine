# ADR-2026-12-10: A launched file is opened by the command, after the boot

- Status: accepted
- Date: 2026-12-10
- Related: `../design/appfw-startup-phases.md` (F8), `../design/appfw-app-hosts.md` (2.18, F11),
  `../design/appfw-command-manager.md` (2.11, F12), `../design/meshstudio.md` (2.19, F17);
  `tests/test_appfw/HeadlessBootTest.cpp`, `tests/test_appfw/GuiOptionsTest.cpp`,
  `tests/test_gui/MeshStudioLaunchedFilesTest.cpp`

## Background

`MeshStudio` is a GUI executable a file manager can be asked to launch with a path, and the question
was whether the process opens that file. It did not: the GUI front end forwarded `argc/argv` to Qt and
read nothing; the only command-line behaviour in the tree was `app_shell`'s `--open <type-id>`, which
creates an EMPTY document by type, and a product plugin could not observe the end of the boot - the
serving beat is a host virtual.

Two facts constrained every option. First, the startup progress sink is a foreground `ProgressHost`, so
a top-level command dispatched during `startup()` is refused by the serialization gate. Second, the
product already owns exactly one way a file becomes a document - the `open_mesh` command, which reads
on a worker with byte-level progress, a cancel button, a history entry and a failure sentence - and a
second reading path would be a second answer to what a file becomes.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Read the file synchronously in the product's `postLoad` through the existing `MeshFilePayload` opener | no framework change; the document exists before the first show (off-screen pre-warm) | no progress bar and no cancel (the splash freezes for the whole read); a second reading path beside the command; the product must know the boot's timing |
| B. Product posts a call or a `0 ms` timer and waits for `isBusy()` to become false | no framework change | the guess races the startup sink and is refused at the gate; every product writes it again; the framework's own rule ("the beat, not the timing") is broken |
| C. Framework announces the end of the boot; the GUI command line gets one parser; the product dispatches `open_mesh` once per file | one reading path; progress, cancel, history and the failure sentence come from the command; the boot does not wait; one argv grammar shared by the shell and every product | one new public signal, one new public header and one new free function |
| D. `DocumentManager::openSource(DocumentSource)` so the shell opens a path for any product | the shell needs no product knowledge; drag-and-drop and recent files could reuse it | a second open mechanism beside payloads; the framework cannot build a product payload from a path; only one in-tree consumer today |
| E. `AppConfig` declares the command name and its `input` parameter | the product writes no handler | command grammar leaks into the product manifest (an unwritten convention) |

## Decision

Option C.

1. `Application::bootFinished()` is a signal fired once by `startupSequence()`, after
   `endStartupProgress()` and before `co_await started()`. That is the moment the main window is already
   up (`startupEnd()` ran), the reporting door is closed and a top-level command is admitted. The storage
   lives in `ApplicationData`, so `Application`'s layout and the plugin ABI do not change; a handler's
   exception is logged and the boot continues, the same containment the manager events apply.
2. `appfw::gui::parseGuiInvocation()` is the GUI front end's one parser, the counterpart of
   `parseCliInvocation()`: `--open` consumes its value as a type id, `--` ends option parsing, any other
   `-` token is an unknown option, and every remaining token is a file in order. It reads
   `QCoreApplication::arguments()` - the raw `argv()` still carries options Qt already consumed.
3. `presentCommandResult()` lifts the presentation that lived inside `executeDetached()`'s lambda into
   one public rule: `Failed` / `InvalidArguments` with the command's sentence, `NotApplicable` as its own
   explanation, `Cancelled` and `Success` silently, marshalled to the application thread.
4. The Mesh Studio plugin connects to `bootFinished()` in a windowed host, parses the files, and starts
   one coroutine that awaits `executeCommandAsync("open_mesh", {input})` per file in order. A failed file
   does not stop the rest; a cancelled run stops the sequence; the last file that opened stays current.

## Consequences

- Good: a launched file and a click in the Open page run the same command, so they cannot diverge in
  what a file becomes, in progress, cancellation, history or the sentence a person reads. The boot never
  waits for the file, and the plugin needs no timer, no `isBusy()` poll and no custom reader.
- Bad / cost: one more public signal, header and free function to keep; the launched file opens one beat
  later than an in-window pre-warm, so its first frame is rendered after the window is up (a loaded file
  is not the thing the boot's occupancy gate was protecting); files are opened sequentially, so the
  second one waits for the first.
- Trigger: (a) a desktop hands the process a `file://` URI rather than a path -> teach the parser URI
  decoding; (b) a second launch must hand its files to the running instance -> single-instance forwarding,
  a separate capability; (c) drag-and-drop or a recent-files list also needs path -> document -> introduce
  `DocumentManager::openSource` (option D) and move the loop into the shell.

## Evidence

- `HeadlessBootTest.TheServingBeatIsAnnouncedOnceAndAdmitsATopLevelCommand`: the notification fires once,
  after `startupEnd()` and before `started()`, `isBusy()` is false inside the handler, and a top-level
  command started there answers `Success`.
- `GuiOptionsTest.*`: the option value and the unknown options are not files, `--` makes the rest files,
  order is kept, a non-ASCII path survives.
- `MeshStudioLaunchedFilesTest.*`: one command per file in order, a failed file does not stop the rest, a
  cancelled run stops the sequence.
- `scripts/check_*` gates green (design, cross-reference, API style, public docs, diagnostics).
