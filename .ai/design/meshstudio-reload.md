# Mesh Studio — reloading the current document from its source

> **Status**: implemented
> **Last verified**: 2026-12-30
> **Scope**: how the product discards a document's edits by reading its source again: the source record the
> document needs, the one reading rule reload shares with the shell's open flow, what a successful and a failed reload do to
> the document, and where the action lives in the GUI. Undo/redo and the close/quit question are in
> `meshstudio-workbench.md`; this page excludes a prompt before reload, file watching, and importing another document
> (`M12`).
> **Sources**: `Document.hpp`, `DocumentManager.hpp`, `MeshDocument.hpp`, `MeshRead.hpp`, `MeshDocumentOpeners.hpp`,
> `ReloadDocumentCommand.cpp`, `appfw/CommandProgress.hpp`, `MeshStudioRibbon.cpp`,
> `MeshStudioBackstage.cpp`, `MeshRenderView.hpp`, `Command.hpp`,
> `ADR-2026-12-04-meshstudio-reload-reads-the-source.md`.
> **Backlog**: `../backlog/meshstudio.md` (`M22` reload confirmation).

## 1. Overview

### 1.1 Problem and background

A model opened from a file is edited in memory: `simplify`, `generate_normals`, `delete_triangles` and `merge`
rewrite the document's model and mark the document dirty (`meshstudio.md` 2.3). The document can now be saved
through the shell's formats (`appfw-document-model.md` 2.12) and undone/redone through the document history
(`meshstudio-workbench.md`), but undo only walks the edit history and cannot pick up a file that changed on disk, so
the way back to the file's CURRENT content is still to read it again in the same document instead of closing it and
opening a new one (a new tab, a new view, a camera that resets to the whole model).

Every editor has the missing action under a name of its own: Revert in Photoshop, Blender, GIMP and FreeCAD;
Revert File in Visual Studio Code; Reload in mesh tools. Their shape is the same:

| Tool | Action | What it reads | Unsaved edits |
| --- | --- | --- | --- |
| Photoshop | File - Revert | the saved file | warned, then discarded; history cleared |
| Blender | File - Revert | the file on disk | warned, then discarded; undo cleared |
| GIMP | Image - Revert | the file on disk | warned, then discarded |
| Visual Studio Code | File - Revert File | the file on disk | warned, then discarded |
| FreeCAD | File - Revert | the document file | warned, then discarded |

The common part is the important one: **none of them keeps a second pristine copy of the document in memory.**
The file is the original; "revert" means "read it again". That is also the only shape that picks up a file that
changed outside the application (a re-export from CAD, a colleague's edit).

The framework already has half the vocabulary. `appfw::Document::source()` is "where this document came from and
where `save()` writes it back" (`appfw-document-model.md` 3.1.4), but `MeshDocument` records nothing, so a model
document cannot say what to read again.

### 1.2 Goals

- Discard the current document's edits and make its content equal to the file it was opened from, in the SAME
  document: same tab, same view, same camera.
- Read the file through the format `read` the shell's open flow already uses, so a reloaded document and a freshly
  opened one hold the same model (normals filled, non-triangle sources refused).
- Leave the document untouched when the file cannot be read.
- Offer the action to the GUI and the console as ONE command (the product's rule, `meshstudio.md` 2.10).

### 1.3 Non-goals

- No undo of a reload: reload is not an edit and clears the document's history, establishing a new baseline
  (`meshstudio-workbench.md` 2.2).
- No in-memory pristine copy of the model (`D1`).
- No prompt before the action in this round (`D3`), and no file watcher that reloads by itself.
- No "reload another document" and no "append another file" (`M12`).
- No change to the close rule here: a dirty document refuses silent close through the product's installed close
  question (`meshstudio-workbench.md` 2.4); reload itself remains a deliberate reset without a prompt (`P5` there).

### 1.4 Conclusion in one sentence

**Reload installs a model the opener just read from the document's own source into the same document, in one
broadcast, and leaves the document clean; the document keeps no copy of the model, because the file is the
original.**

## 2. Design Points

### 2.1 Reload replaces the content of the SAME document

- **What**: the command resolves the current mesh document and replaces its `models::Model` with a model read
  from the document's source. The document object, its tab, its view and its camera survive; only the content
  changes, through the one broadcast every other content change uses (`MeshDocument::changed`).
- **Why**: `G1`, `G3`, `G4` - the user asked to reset *this* document. Close-then-open (`D2`) is a different
  action: it destroys the document and its view and creates another, which the tab strip shows as a new tab and
  the view shows as the default camera. One request, one answer.
- **Boundary**: the model and nothing else. The title, the source and the document identity are unchanged.

### 2.2 The original is the source; the document keeps no copy

- **What**: the framework's format-open flow records where the document came from
  (`DocumentSource{ u8"file", <UTF-8 path> }`) when `DocumentManager::openFormatPayload()` adopts the payload; the
  document stores that runtime source and nothing else interprets it. The document then holds ONE model, the one
  being edited; a reload holds the new model only between reading it and adopting it.
- **Why**: `G1`, `G10`, `G14` - the file is the original, so a copy in memory is a second answer to "what the
  document was" with no reader the file cannot serve. It is also the expensive answer: a model is O(vertices) and
  the copy would last the whole session. And it is unsound today: `generate_normals --mode smooth` mutates a mesh
  in place (`kit/src/GenerateNormals.cpp`), so a shared "pristine" mesh would rot under the first smooth re-author. `G14`
  settles it: a copy kept so that "reload is faster" is a boundary drawn by cost, and a reload is a click.
- **Boundary**: the source is the framework's value - `DocumentManager` records the address on format open, the
  document stores it, and neither interprets the other half. The transient model belongs to the command until `adoptSourceModel()` takes
  it.

### 2.3 One reading rule, and its failure travels with it

- **What**: the format read is split into `readMeshFile(path)` and `readMeshFormatPayload(source, progress)` that
  packages it as the `mesh` type's payload. `readMeshFile()` runs `kit::loadModel()`, then the viewer's ONE acceptance
  rule (`prepareModelForViewer()`: refuse a model with no triangle entry, fill missing normals), and answers
  `MeshFileReadResult{ model, display_name, reason }`: the model and the display name, or the sentence that says why
  there is none. `readMeshFormatPayload()` logs that reason and returns null; `reload_document` puts the same reason
  in its `Failed` result. The rule lives in `MeshRead.hpp` and every document door applies it - the format read and
  the payload opener - so a payload producer cannot hand the document a model the viewer cannot draw.
- **Why**: `G1`, `G4`, `G6`, `G7` - "what a model file becomes" is one rule, so a reload cannot drift from an
  open the day the opener learns a new refusal (the same defect the retired duplicate payload openers already had once,
  `meshstudio.md` 3.8). The reason travels because the caller has to show it: a failure that exists only in the
  log is not a stated failure mode, and `vn::io::Result` carries an `IoError` with no sentence while "holds no
  triangle mesh" is a product refusal with no `IoError` class - so the read answers with the sentence instead of
  stretching the enum.
- **Boundary**: `readMeshFile()` knows files and models; it knows no document, view or command. The normal fill
  stays `kit::smoothNormals()` - the reader decides WHEN, not HOW.

### 2.4 A failed reload changes nothing

- **What**: reload reads first and installs second. If the read fails (file gone, unreadable, no triangle mesh)
  the command answers `Failed` with the reader's reason, and the document keeps its model, its dirty flag and its
  source.
- **Why**: `G10`, `G11` - a failed action must not destroy what it was asked to replace; "reload" on a file a
  colleague deleted must not empty the editor.
- **Boundary**: the command reports the refusal; there is no fallback copy to fall back to (2.2).

### 2.5 A successful reload makes the document equal to its source, in one broadcast

- **What**: `MeshDocument::adoptSourceModel(model)` takes the model the source produced, recounts, clears both
  history stacks, makes the adopted content the new baseline, clears the dirty flag and triggers `changed` once. It
  sits beside `replaceModel()` (an edit, which marks dirty and records history) as the other way content arrives. A
  reload is not an edit: no history entry, and the existing history is cleared.
- **Why**: `G1`, `G4` - "content now equals the source" is one fact and is announced as one; `replaceModel()` +
  `markSaved()` would publish a `changed` whose content is new while `isDirty()` still says true. The verb names
  the ORIGIN of the content rather than the action, because origin is what the flag records.
- **Boundary**: a save clears dirty WITHOUT changing content - the reverse operation - through the manager's
  `markSaved()` hook (`appfw-document-model.md` `2.6`); the two are not one function with a parameter.

### 2.6 The action is a command, and the Edit tab's Document group binds it

- **What**: `reload_document` declares `document_types = { MeshDocument::kTypeId }` and no parameters. Its
  availability is "a mesh document", not "a dirty one": a clean document still reloads, because the file may
  have changed. The product's Edit tab carries a `Document` group holding `Undo`, `Redo` and `Reload` (the reload
  entry is bound to `reload_document` and sits with the document's own history actions, before the Modify, Refine
  and Cleanup groups; `meshstudio-workbench.md` F5). (The tab is editing only: the navigation preference is the shell's,
  `graphics-navigation.md` 2.13.)
- **Why**: `G4`, `G6`, `G8` - a command is the one surface both front ends share, and an item bound to a command
  name inherits enablement, tooltip and the refusal reason (`meshstudio.md` 2.10). The PLACEMENT names what the
  action changes: undo/redo and reload all act on the document being edited and choose no file of their own, so they
  share the `Document` group rather than sitting behind a menu that picks a file. The label is the verb alone: the
  source is stated by the command's description ("the file it was opened from"), which is what the tooltip shows.
  The Backstage keeps the file pages whose entries choose a file: the shell's `Open` page (built from the model
  type's readable formats with a file suffix) and the product's `Export` page.
- **Boundary**: the GUI entry carries no logic. The refusal reasons (no document, no readable source) are the
  command's and reach the user through the binding and the result.

### 2.7 The read runs on a worker, so the bar reports and Cancel works (G3, G10)

- **What**: `reload_document` declares `CommandFlags::LongRunning`. `execute()` copies the source path on the
  application thread, resolves the readable format through `DocumentFileFlow::readerForOpen()` with the document's
  recorded `format()` first and the type-scoped file suffix as its fallback (the same resolver the shell's open flow
  uses), runs that format's `read` on
  a worker with the command's stop and a stage label naming the file, and installs the model through
  `adoptSourceModel()` after `MainThreadDispatcher::resumeOnMainThread()`. The run is ONE scale in two stages: the read reports into the worker
  stage and the install - `adoptSourceModel()`, whose `changed` makes the view rebuild its scene and draw - into the
  install stage, so the bar reaches 100 % with the picture rather than at the end of the parse (`meshstudio.md` 2.17,
  `N12`). The fractions `readMeshFile()` already reports reach the command's ambient `ProgressHost`, so the status
  bar shows a real percentage; a loader that reports none leaves
  the position at zero, which every presenter draws as its indeterminate (scrolling) bar
  (`appfw-progress.md` 2.7), so a read of an unknown length is visibly busy instead of a frozen window.
- **Why**: `G3`, `G10`, `G11` - the read is the slow half and it touches no document, so it is what moves off the
  thread; on the application thread it would stop the loop, and the bar (or its Cancel button) could be served
  only after the file was already loaded. The presenters already derive "real or indeterminate" from the same
  answer, so the command contributes a label and the fractions the reader produces - there is no second progress
  channel to keep in step (`G1`).
- **Boundary**: the bar belongs to the framework (`appfw-command-manager.md` 2.3, `appfw-progress.md`).
  `LongRunning` is also the admission role: while a reload runs it holds the foreground slot, and the chain's
  recorded target makes the document busy, so a second document-target command is refused and the document cannot
  be closed under the read (`ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md`). Cancellation stays
  cooperative: the read stops between 256 KiB slices and the build between meshes, while a parse step that reads
  nothing (assimp's post-processing, the normal fill) runs to its end (`P5`).

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Reload from the source | `reload_document` re-reads the current document's source and installs the model in the same document; a failure leaves it untouched | implemented |
| F2 | The document records its source | the framework format flow stores `DocumentSource{u8"file", <path>}`; a payload-opened document stores none | implemented |
| F3 | Progress and cancellation | the read runs on a worker and reports into the first stage of one scale, the install (scene rebuild, first frame) into the second; the bar shows the loader's real fraction, or its indeterminate form when none is reported, and Cancel stops the run | implemented |

### 3.2 F1 Reload from the source

- **Behaviour**: `reload_document` (group `Document`, `document_types = { "mesh" }`) resolves the target document
  and reads `source()`. A source this reader cannot open - none, or a scheme other than `file` - answers
  `NotApplicable` naming it. The readable format is resolved through `DocumentFileFlow::readerForOpen()` (the
  document's recorded format first, else the type-scoped suffix). `readMeshFormatPayload()` then supplies either the model,
  which `adoptSourceModel()` installs (`Success`), or the reason (`Failed`, document unchanged).
- **Constraints**: `C1`, `C2`, `C3`, `C6`.
- **Requirements**: `R1`, `R2`, `R3`, `R4`.
- **Acceptance**: `T1`, `T2`, `T3`, `T4`, `T5`, `T6`.
- **Caveats**: `P1`, `P2`, `P3`, `P4`, `P5`.

### 3.3 F2 The document records its source

- **Behaviour**: a format-opened document receives its `DocumentSource` from the framework's format flow
  (`DocumentManager::openFormatPayload()` records the origin before `opened` fires). The address is the UTF-8
  spelling of the path (`path.u8string()`), unnormalized, so the same bytes turn back into the path. A document
  built from a bare `MeshDocumentPayload` has no source; the source is a runtime value of the document
  (`DocumentSource {scheme, address}`), not a declaration on the opener or the type (`appfw-document-model.md`
  2.7-2.8). The title stays the file name the reader chose; `export` never changes the source.
- **Constraints**: `C4`, `C5`.
- **Requirements**: `R5`.
- **Acceptance**: `T7`.
- **Caveats**: `P3`, `P6`.

### 3.4 F3 Progress and cancellation

- **Behaviour**: `reload_document` is `LongRunning`, so the manager builds its ambient host. The read runs on a
  worker through `runOnWorker()` inside the command's `workerStage`; within the worker stage the loader owns
  `kLoaderShare` (`0.9`, its own byte-level
  read and per-mesh build inside it) and validation plus normal authoring own the rest, and with no fraction reported
  the bar is indeterminate. The install stage then covers `adoptSourceModel()` and the scene rebuild its `changed`
  triggers, so the bar is still below 100 % while the application thread makes the picture. A stop request that the
  read observes answers `Cancelled` and installs nothing; a fast reload finishes under the bar's show delay and
  shows no bar at all.
- **Constraints**: `C7`, `C8`.
- **Requirements**: `R6`, `R7`.
- **Acceptance**: `T8`, `T9`.
- **Caveats**: `P5`, `P7`.

## 4. Public Interface

| Interface | Contract | Notes |
| --- | --- | --- |
| `Document` | `source()`, `format()`, protected `setSource()` / `markSaved()` | a source is a value; an invalid one means "nothing to write back"; the manager's `save()` / `saveAs()` write through the registered formats |
| `DocumentSource` | `{scheme, address}`, comparable, `valid()` | the framework records it on format open; the document stores it |
| `MeshDocument` | the content owner: `model()`, `beginEdit()`/`commitEdit()`, `undo()`/`redo()`, `adoptSourceModel()`, baseline dirty state, `changed` | stores the framework-recorded source; `adoptSourceModel()` is the one "content from the source" verb and clears history (`meshstudio-workbench.md` 4.1) |
| `MeshDocumentPayload` / `openMeshDocumentPayload` | display name + model; the one payload the opener accepts | file reads go through the registered `mesh` format (`readMeshFormatPayload`), not a second payload |
| `MeshStudioBackstage` | the product's Backstage page (`Export`); the shell's `FilePages` builds `Open` | the Export page holds the command that chooses a file |
| `installMeshStudioRibbon` | the product's Edit, Select and View tabs (`Document`/`Modify`/`Refine`/`Cleanup`, `Selection`, `Navigate`/`Visibility`/`Panels`) | the `Document` group carries Undo, Redo and Reload |
| `addBackstageCommand` | one command-bound entry unless the policy hides the command | the entry owns no logic |

The surface this design adds:

```
// meshstudio::MeshDocument  (the plugin's own header, MeshDocument.hpp)
MeshDocument(vn::String name, vn::sptr<vn::models::Model> model);
void adoptSourceModel(vn::sptr<vn::models::Model> model);  // content = the source's; clean; one changed()

// meshstudio  (the product plugin, MeshRead.hpp / MeshDocumentOpeners.hpp)
struct MeshFileReadResult {
    vn::sptr<vn::models::Model> model;        // null when the read was refused
    vn::String                  display_name; // file name on success
    vn::String                  reason;       // why it was refused; empty when model is set
};
MeshFileReadResult readMeshFile(const std::filesystem::path& path);
std::unique_ptr<vn::Object> readMeshFormatPayload(const DocumentSource& source, ProgressRange progress);

// meshstudio::ReloadDocumentCommand  (the product plugin, commands/)
// name u8"reload_document"; group "Document"; document_types = { MeshDocument::kTypeId }; no parameters
```

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

- `C1` `reload_document` acts on `CommandExecutionContext::target()`, declares the mesh document type, and
  never takes a path parameter.
- `C2` Reload reads through `readMeshFile()`; it does not call `MeshLoader` itself.
- `C3` A failed read leaves the model, the dirty flag and the source unchanged, and answers `Failed` with the
  reader's reason.
- `C4` The source is set once, by the opener that built the document; `export` never changes it; the source is a
  runtime `DocumentSource` value, not a registration declaration.
- `C5` Recording a source does not change `canClose()`: a dirty document refuses silent close through the base rule
  and the product's close question (`meshstudio-workbench.md` 2.4, C7).
- `C6` `adoptSourceModel()` is the only "content from the source" entry: one recount, clean, one `changed`
  trigger; a reload creates no history entry, clears both history stacks and makes the adopted content the new
  baseline (`meshstudio-workbench.md` 2.2).
- `C7` `reload_document` is `LongRunning` and does its file read on a worker; only the install touches the
  document, and it runs on the application thread after `resumeOnMainThread()`.
- `C8` Progress is reported through `runOnWorker()` into the command's ambient `ProgressHost`; the command owns no
  bar, no timer and no show delay - "real or indeterminate" is the presenter's one rule.

### 5.2 Requirements

- `R1` A source this reader cannot open - none, or a scheme other than `file` - answers `NotApplicable` and names
  it.
- `R2` A successful reload leaves vertex, triangle and part counts equal to those of the same file freshly
  opened.
- `R3` A successful reload leaves the document clean.
- `R4` A failed reload answers `Failed`, and the document still holds the model it held before the call.
- `R5` A file-opened document's `source()` reports scheme `file` and an address that round-trips to the path the
  opener read; a memory-opened document's source is invalid; `sourceText()` answers `file:<path>` for the former and
  empty for the latter.
- `R6` The read's fraction reaches the status bar; with no fraction reported the bar is the indeterminate form
  rather than nothing (the application thread is not blocked either way).
- `R7` A stop request the read observes answers `Cancelled` and leaves the document's model, dirty flag and source
  unchanged.

### 5.3 Invariants

- `N1` The document keeps one model: no second copy of the loaded content.
- `N2` The model a document holds is one the opener could have produced: the same normal fill and the same
  triangle-entry refusal as an open.
- `N3` A dirty document refuses silent close; the product's close question settles it, and reload itself is a
  deliberate reset without a prompt (`meshstudio-workbench.md` P5).
- `N4` A reload is not an edit: it sets no dirty flag, creates no history entry and clears the existing history.
- `N5` The content a reload installs is the file's CURRENT content, not the content at open time.

## 6. Caveats and Traps

### 6.1 P1 The file is gone or unreadable

- **How it fails**: reload answers `Failed`; an implementation that replaced the model before reading would leave
  an empty document.
- **How to detect it**: delete the file, call reload, check the counts and the dirty flag.
- **How to prevent it**: read first, install second (`C3`); a test asserts the document is unchanged after a
  failed call.

### 6.2 P2 The source is the OPEN, not the last export

- **How it fails**: two expectations of one value. A file that changed on disk is what reload reads (that is the
  feature); a user who exports to `out.stl` and then reloads gets the opened file, not `out.stl`.
- **How to detect it**: overwrite the file between an open and a reload, and the counts follow the file; export
  to a second path and reload, and the counts do not.
- **How to prevent it**: one rule for both halves - `export` is serialization and never touches the source
  (`meshstudio.md` 2.4); the shell's `save_document_as` is what moves a source, and reload then follows it. The
  entry's label is the verb alone, and the command's description - shown as the tooltip - says the file it was
  opened from.

### 6.3 P3 A memory-opened document cannot reload

- **How it fails**: a bare `MeshDocumentPayload` carries no location, so there is nothing to read; the command
  answers `NotApplicable` and a user may read that as "broken".
- **How to detect it**: reload on an in-memory payload document answers `NotApplicable` naming the missing source.
- **How to prevent it**: the message says the document was not opened from a file (`R1`); a producer that wants
  reloadable content writes a file and opens it.

### 6.4 P4 View state is addressed by index

- **How it fails**: a reloaded file may have a different node tree; the view keeps the part index and the hidden
  set, so a different part can appear selected or hidden, while the triangle selection is always cleared on a
  content change.
- **How to detect it**: reload a file whose parts a re-export reordered; the highlighted part changes.
- **How to prevent it**: this is the existing rule for content changes (`meshstudio.md` `C12`;
  `meshstudio-editing.md` `C3`), and the view already clears a selection whose part disappeared. Reload adds no
  second rule; a user who cares re-picks.

### 6.5 P5 A stop lands between slices, not inside a parse step

- **How it fails**: a Cancel clicked during a large read is observed by the IO proxy before the next 256 KiB slice and
  by the build between meshes, so it lands within a slice rather than at the end of the file. What it cannot reach is a
  phase that reads nothing: assimp's post-processing of an already-read file and the smooth-normal fill run to their
  end, and an in-memory parse answers only when it returns.
- **How to detect it**: cancel a very large load; the command ends `Cancelled` after the current slice, and a cancel
  during a long post-process still waits for that step.
- **How to prevent it**: `readMeshFile()` checks the token before and after the read, and the loader observes it on
  the paths it runs itself (`meshstudio.md` `N11`). The residual is stated, not hidden: a third-party importer's parse
  step is not interruptible from here.

### 6.6 P6 Recording a source and the close question

- **How it fails**: a dirty document cannot close silently and the source record must not trap it; the close question
  must be installed together with the base refusal, and an unattended host must answer cancel instead of hanging.
- **How to detect it**: edit a file-opened document and close it in a widget host (Save/Discard/Cancel appears) or
  in a console host (close is refused with a sentence).
- **How to prevent it**: `C5` - the refusal comes from the base rule and the product installs `MeshCloseQuestion`
  in the same widget-host branch (`meshstudio-workbench.md` 2.4, C7).

### 6.7 P7 A fast reload shows no bar

- **How it fails**: it does not fail; a read that finishes in a few milliseconds stays under the presenter's show
  delay (400 ms), so nothing appears - the same rule every short command follows (`appfw-progress.md` 2.6). A test
  that expects a visible bar on a tiny file would be flaky rather than wrong.
- **How to detect it**: reload a small file and watch the status bar; nothing shows, and the command still
  finishes `Success`.
- **How to prevent it**: none is needed, and none may be added here: a bar that flashes for every 50 ms command is
  noise, and the delay is the presenter's one policy. A read long enough to matter is also long enough to cross
  it.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Keep the loaded model in memory and restore it on reload | a second answer to "what was the original" (stale after a save, and unsound while smooth normals still mutate a mesh in place), priced O(vertices) for the session (`G1`, `G10`, `G14`) | `../decisions/ADR-2026-12-04-meshstudio-reload-reads-the-source.md` |
| D2 | Close the document and open the source again | a new document, tab and view, a camera that resets, and a close a dirty document will soon refuse - and the user asked to reset this document (`G3`, `G4`) | `../decisions/ADR-2026-12-04-meshstudio-reload-reads-the-source.md` |
| D3 | Ask "discard the edits?" before running | the close path asks a THREE-way question (save / discard / cancel), so a two-way prompt invented here would be replaced by it; the product discards without a prompt today (`meshstudio-workbench.md` P5), and the entry's description names the file it re-reads (`G6`, `G8`) | `../decisions/ADR-2026-12-04-meshstudio-reload-reads-the-source.md` |
| D4 | A `--force` / `--confirm` parameter | a grammar for a presentation question, asked even when the document is clean, and it makes a script spell its intent twice (`G4`, `G8`) | `../decisions/ADR-2026-12-04-meshstudio-reload-reads-the-source.md` |
| D5 | Restore the oldest undo snapshot (the document history) | bounded, shared-mesh (so it depends on the replace-only rule), blind to a changed file, and it is undo - "take back N edits" - not reload (`G1`, `G10`) | `../decisions/ADR-2026-12-04-meshstudio-reload-reads-the-source.md` |
| D6 | Keep the entry on the Backstage Open page | the Backstage is where a file is CHOSEN; reload chooses none and resets the content of the document being edited, so a user recovering from a bad edit had to leave the tab that holds the edits and pass through a page that asks a different question (`G3`, `G5`). The earlier placement is in git; this row records why it was dropped | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | Open, edit, reload: the counts and the dirty flag match a fresh open, and `changed` fired exactly once | `MeshStudioTest.AReloadedDocumentMatchesTheFileItWasOpenedFrom` |
| T2 | Reload after the file was overwritten picks up the new content | `MeshStudioTest.AReloadSeesAFileThatChangedOnDisk` |
| T3 | A failed reload answers `Failed` and leaves the model and the dirty flag unchanged | `MeshStudioTest.AFailedReloadLeavesTheDocumentAsItWas` |
| T4 | A document without a source answers `NotApplicable` with a reason | `MeshStudioTest.ReloadWithoutASourceIsNotApplicable` |
| T5 | Reload after `export` to another path still reads the opened path | `MeshStudioTest.ExportDoesNotMoveTheSource` |
| T6 | The Edit tab's `Document` group carries Undo, Redo and the reload entry bound to `reload_document` (whose document-type declaration is what greys it out without a mesh document), and the product's Backstage Export page holds `export` only (Open is the shell's FilePages over the type's readable formats with a file suffix) | `MeshStudioRibbonTest.AddsTheEditSelectAndViewTabsAfterTheShellsViewTab`, `MeshStudioRibbonTest.ACommandTheProductHidesGetsNoButtonAndAnEmptyGroupDropsTheTab`, `MeshStudioBackstageTest.AddsTheExportPageWithACommandBoundEntry` |
| T7 | The format-opened document records `file` + the path; a payload-opened document records nothing, and the type lists `file` only | `MeshStudioTest.AFileDocumentRecordsItsSource` |
| T8 | Reload is `LongRunning` and its read leaves the application thread (the tests drive it through the dispatcher pump, which only completes if the worker's resumption is delivered) | the flags assertion plus `reloadDocument()` in `MeshStudioTest.AReloadedDocumentMatchesTheFileItWasOpenedFrom` (and the other reload cases, which use the same driver) |
| T9 | A command's scale keeps its install stage below the worker stage, so 100 % is not reported while the application thread is still working | `MeshStudioTest.ACommandScaleKeepsItsInstallStageBelowTheWorkerStage` (`meshstudio.md` `T28`) |

## 9. Status and Evolution

### 9.1 Current status

Implemented (2026-12-04; source recording moved to the framework format flow on 2026-12-27). A format-opened
document records `DocumentSource{u8"file", <UTF-8 path>}`, a payload-opened document records none,
`readMeshFile()` is the one reading rule the format `read` and `reload_document` share,
`MeshDocument::adoptSourceModel()` is the one clean install and clears the document's undo/redo history into a new
baseline, and the Edit tab's `Document` group carries the command-bound Undo, Redo and reload entries (the shell's
`FilePages` keeps the Open and Save pages). `MeshDocument::canClose()` now follows the base dirty rule, and the
product installs its close/quit question (`meshstudio-workbench.md` 2.4).

Since 2026-12-05 it is `LongRunning` like the shell's open flow (F3): the read runs on a worker while the status bar
reports the loader's fraction - or scrolls when the loader reports none - and Cancel stops the run, so the
application thread stays free for the bar, the Cancel click and the task list. The scale has two stages (the read
and the install), so a large file's bar does not reach 100 % before its scene exists.

### 9.2 Known gaps and backlog

- Undo/redo, the saved baseline and the close/quit question are implemented (`meshstudio-workbench.md`); a reload
  remains a non-undoable reset that clears history.
- No prompt before reloading a dirty document (`D3`): the one shared close question exists, and reuse for reload is
  a deferred trigger-gated item (`../backlog/meshstudio.md` M22).
- No file watcher: reload is explicit.
- A stop lands between read slices and between meshes, and a phase that reads nothing (assimp's post-processing, the
  normal fill) is not interruptible from here (`P5`, `meshstudio.md` `N11`).

### 9.3 Compatibility and migration

Everything here is in-tree product code, and `meshstudio::Kit` states no compatibility promise
(`meshstudio.md` 2.11). `MeshDocument` gained a source-bearing constructor (the two existing constructors are
unchanged); its callers are the opener and the suites. `readMeshFile()` and the acceptance rule it applies
(`prepareModelForViewer()`) live in `MeshRead.hpp`, and `reload_document` is a new command. No framework type
changes; no plugin ABI change. One observable
metadata no longer lists a source scheme: the opener registration's `source_scheme` and `DocumentTypeInfo`'s
`source_schemes` are removed with the source-facts refactor (`appfw-document-model.md` 2.7-2.8), because a document's
scheme is the runtime `DocumentSource::scheme`.

`reload_document` now declares `CommandFlags::LongRunning`, which is also an admission change: a reload holds the
foreground slot and makes its target document busy, so a second document-target command is refused while it runs
and the document cannot be closed under the read (the same rule the shell's open flow follows from the gate, not
  a new one).

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/Document.hpp`
- `src/fw/appfw/sdk/vine/appfw/DocumentManager.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshDocument.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshRead.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshDocumentOpeners.hpp`
- `src/apps/meshstudio/plugins/meshstudio/src/commands/ReloadDocumentCommand.cpp`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshStudioRibbon.cpp`
- `src/apps/meshstudio/plugins/meshstudio/src/MeshStudioBackstage.cpp`

### 10.2 Documents and ADRs

- `meshstudio.md` 2.3 / 2.4 / 2.10 / 9.2
- `meshstudio-editing.md` 2.2
- `appfw-document-model.md` 3.1.4 / 6.1
- `../decisions/ADR-2026-12-04-meshstudio-reload-reads-the-source.md`
- `../decisions/ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` 4

### 10.3 External Sources

- Adobe Photoshop (File - Revert), Blender (File - Revert), GIMP (Image - Revert), FreeCAD (File - Revert),
  Visual Studio Code (File - Revert File): each re-reads the source, warns when there are unsaved changes, and
  discards the edit history.
