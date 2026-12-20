# ADR-2026-12-04: Reload reads the document's source; the document keeps no pristine model

- Status: accepted
- Date: 2026-12-04
- Related: `../design/meshstudio-reload.md`, `../design/meshstudio.md` 2.3 / 2.4 / 9.2,
  `../design/appfw-document-model.md` 3.1.4,
  `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` 4

## Background

A model document is edited in memory (`simplify`, `generate_normals`, `delete_triangles`, `merge`) and marked
dirty, but the product has no `save` and no undo. The only way back to the file today is to close the document
and open it again, which changes the thing the user is working on: a new document, a new view, a camera reset to
the whole model.

Every editor that has the missing action calls it Revert (Photoshop, Blender, GIMP, FreeCAD) or Revert File
(Visual Studio Code), and all of them implement it the same way: re-read the source file, warn if there are
unsaved changes, discard the edit history. None of them keeps a second pristine copy of the document in memory.

The framework already has the vocabulary: `appfw::Document::source()` is "where this document came from and
where `save()` writes it back" (`appfw-document-model.md` 3.1.4), and `DocumentManager.hpp` states that a type
which wants to re-read later copies the fields it needs into itself or into its source. `ModelDocument` records
nothing today.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A **Reload re-reads the source through the opener, in the same document; no copy kept** | One truth (the file); picks up a file that changed outside the application; no extra memory; the same reader as `open_mesh`, so the normal-fill and triangle-entry rules cannot drift; `save` (M5) reads the same source | Needs the source record (which M5 needs anyway); a memory-payload document cannot reload; a deleted file is a refusal, not a hidden fallback; a big file is read again |
| B Keep the loaded model in memory and restore it on reload (revert without I/O) | Instant; works with no file | A second answer to "what was the original" (stale after a save; which copy is the truth?); O(vertices) resident for the whole session, for the largest object the process holds; only sound while every edit replaces meshes, and `generate_normals --mode smooth` still mutates in place |
| C Close the document and open the source again | No new code | A new document, tab and view; a camera that resets; a close a dirty document will soon refuse; the user asked to reset this document, not to open another |
| D Restore the oldest undo snapshot (the M5 stack) | Reuses the history that is already designed | Bounded (evicted); shared-mesh, so it depends on the replace-only rule; does not see a changed file; and it is undo ("take back N edits"), not reload |

## Decision

**Option A.** `reload_document` resolves the current model document's `source()`, reads the file through the
same `readModelFile()` the file opener uses, and installs the model in the SAME document through one
`adoptSourceModel()` call that recounts, clears the dirty flag and triggers `changed` once. The verb names the
ORIGIN of the content, because origin is what the dirty flag records: `replaceModel()` brings an edit, this one
brings the source. A failed read answers `Failed` with the reader's reason (`readModelFile()` answers
`ModelFileRead{ model, reason }`, not a null that only the log explains) and leaves the model, the dirty flag and
the source untouched. A document without a valid source (a memory payload) answers `NotApplicable`: its original
is a producer, not a location.

The source is recorded by the opener that built the document (`DocumentSource{u8"file", <UTF-8 path>}`) and by
nothing else; `export` does not move it. A registration's `source_scheme` states what its opener puts there, so
the memory opener - whose document has no source - declares none; `memory` described a payload, not a source.
Recording a source does not change `canClose()`: that tightening belongs to `M5`, together with `save` and its
prompt, and doing it earlier would trap a dirty document that cannot be saved and cannot be closed.

## Consequences

- Good: one truth for "what the document was" — the file; reload picks up an external change, which is the
  reason the action exists; no session-length copy of the mesh; one reading rule for both doors; the source
  record pulls forward the half of `M5` that `save` needs too.
- Bad / cost: a memory-payload document has no reload (by design, and the message says so); a reload of a large
  file re-reads it, on the dispatching thread exactly like `open_mesh` (one shared fix when a measurement asks
  for it); there is no "discard the edits?" prompt in this round, so the Backstage entry states the consequence
  instead.
- Bad / cost (deferred, not paid): keeping a pristine copy would have made reload instant. That is rejected for
  the reasons in B, not for lack of time. If a user later asks for "revert without touching the file", that is a
  different feature (an in-memory baseline) and gets its own ADR, because it re-opens the truth question.
- Trigger (when to reopen): `M5` lands (save + undo) — its close prompt is the first prompt seam in `UserIO`, and
  reload reuses it instead of inventing a second one; or a user reports that reload must not discard edits.

## Evidence

- `src/fw/appfw/sdk/vine/appfw/Document.hpp` — `DocumentSource` (`scheme` + `address`, `valid()`), `source()`,
  protected `setSource()`, `save()` refusing by default.
- `src/fw/appfw/sdk/vine/appfw/DocumentManager.hpp` — `registerOpener()`: the opener is what turns a payload
  into an address; "a type that wants to re-read later copies the fields it needs into itself or into its
  source"; `source_scheme` is "the scheme this opener produces", which is why an opener whose document has no
  source declares none.
- `src/apps/meshstudio/plugins/meshstudio/src/ModelDocument.hpp` - no source recorded; `replaceModel()`
  marks dirty; `canClose()` accepts every document.
- `src/apps/meshstudio/plugins/meshstudio/src/MeshFileOpener.hpp` — `openMeshFilePayload()` holds the two rules
  a reload must not duplicate (`ensureSmoothNormals`, "needs at least one triangle entry").
- `src/apps/meshstudio/plugins/meshstudio/src/MeshStudioBackstage.cpp` — command-bound Backstage entries; the
  Open page is where the reload entry lands. (Correction 2026-12-04: the entry now lives on the product's Edit tab,
  in its `Document` group, as the tab's first entry; the Backstage keeps the pages that choose a file.
  `../design/meshstudio-reload.md` 2.6 / `D6` state the current placement.)
- `src/apps/meshstudio/kit/src/Normals.cpp` - `generateNormals(..., smooth)` calls
  `smoothNormals(*mesh)` in place, the fact that makes a shared "pristine" mesh rot today.
- `Command.hpp`'s `NotApplicable` note uses "reload the current document with no document open" as its own
  example, so the status this design uses for "no source" is the one the framework already names.

## Amendment (2026-12-11)

The decision is unchanged; the type the reader answers was renamed after the fact that it IS an answer.
`readModelFile()` now answers `ModelFileReadResult{ model, reason }` - the same two exclusive fields, the same
one reading rule in `ModelRead.hpp` (`../design/meshstudio-reload.md` 2.3). No signature, ownership or call
order changed. The structure, ownership and reasoning of this record are unaffected.
