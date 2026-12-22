# meshstudio

> Current design and decisions: `../design/meshstudio.md`, `../design/base-progress.md`,
> `../decisions/ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`.

- The kit's binary contract is `MESHSTUDIO_KIT_ABI_VERSION` **3**: revision 2 was the `OperationContext`
  progress/cancellation seam, revision 3 replaced that context with `vn::progress::ProgressRange` (passed by value,
  consumed by the call; the callee opens its own `ProgressScope`). Adding `kit::resolveFormat()` is additive, so the
  revision is unchanged.
- The product reads UNCACHED: `kit::loadOptions()` sets `MeshLoader::Options::content_cache = false`. A hit answers
  the same mutable model the document edits in place, so a shared loader would hand a reload the edited model; and
  with the cache off the content fingerprint is skipped, so an open reads the file once instead of twice
  (`meshstudio.md` 2.18 / `N13`).
- The plugin's open chain: `ModelRead.hpp` owns "a file becomes a viewer model" (`readModelFile()` plus the one
  acceptance rule `prepareModelForViewer()`: at least one triangle entry, smooth normals where missing, and the
  `kLoaderShare` 0.9/0.1 split); `MeshFileOpener.hpp` owns the three document doors and re-applies that rule at each,
  so a payload producer cannot bypass it. Commands include `ModelRead.hpp`, not the opener header.
- `meshio::MeshLoader` reports REAL byte-level read progress and honours cancellation through the same
  `ProgressRange`: an assimp `IOSystem` proxy counts read bytes against the main file's size and checks the stop
  before each 256 KiB slice (assimp's own `ProgressHandler` only fires for importers that call it - OBJ does, STL
  and the rest do not), and the build checks it per mesh and per 64 Ki items of a channel, answering null rather
  than a partial model. A stopped read answers the new `IoError::Cancelled` and caches nothing. Current design:
  `../design/meshstudio.md` 2.16 / 2.17.
- The open flow's COMMAND half is the shell's `open_document_source`: it resolves the source's readable format
  through the appfw file flow (`DocumentFileFlow::readerForSource()`), runs that format's `read` on a worker and
  installs the payload through `openFormatPayload(reader, ...)` + `setCurrent()`; `reload_document` resolves the same
  reader through `DocumentFileFlow::readerForSource()` and runs the same `read` + `adoptSourceModel()`
  (`meshstudio.md` 2.17).
- An in-place edit's ANSWER has one home: `commitModelEdit()` (`commands/ModelCommandSupport.hpp`) reads
  `kit::OperationResult` as the command result (not implemented -> `NotApplicable`, refusal -> `Failed`, `ok` with
  nothing done -> `Success` carrying the kit's message, changed -> `Success` after ONE announcement); the
  two-argument overload's announcement is `ModelDocument::commitChange()`. `generate_normals` and `delete_triangles`
  use it as-is; `simplify` (the install band opens BEFORE the commit) and `merge` (the produced node is selected
  AFTER the rebuild) pass their own `announce` instead of copying the mapping (`meshstudio.md` 2.5 / T29).

- **A launched file is opened by `open_document_source`, after the boot**: `MeshStudioPlugin::subscribeLaunchedFiles()`
  connects to `Application::bootFinished()` (`load()` calls it only inside its `Widgets` branch and the helper does
  not re-ask that capability), and the handler starts
  `openLaunchedFiles()` (`LaunchedFiles.hpp`, header-only so `test_gui` drives it): one awaited
  `executeCommandAsync("open_document_source", {type = "model", input = sourceText(fileSource(path))})` per path in
  command-line order, each answer shown through `presentCommandResult()`. A failed file continues, a `Cancelled`
  run stops the sequence, and the last file that opened is current. The point is the command's worker read,
  progress bar, cancel and history - there is no second reader (`meshstudio.md` 2.19 / F17).
- The arguments come from `appfw::gui::parseGuiInvocation()` (`QCoreApplication::arguments()`, not `argv()`);
  the CLI host must not use them, because `meshstudio-cli open_document_source ...` would open the file twice.
- `convert`'s format rule is `kit::resolveFormat()` (option, else the output extension), and its success result
  declares `output` and `format`. `--encoding text` for a format whose `MeshFormatInfo::has_encoding` is false is
  `InvalidArguments`, refused before any work. `--json convert` prints one document `{schema,status,message,outputs}`;
  a text command's `putString` goes to stderr under `--json`. The kit's own "no format" diagnostic names no command
  flag - the command adds "pass --format" (`meshstudio.md` 2.4 / F6 / C4).
- A conversion the caller stops writes NO file: `kit::convert()` reads the stop from the `ProgressScope` it opened
  over the caller's range (never from a step's message, per ADR-2026-12-05 `D14`) and answers not-ok, and the command
  maps its own `context->isCancelled()` to `Cancelled` (exit 130) before the failure mapping
  (`meshstudio.md` C16 / T32).
