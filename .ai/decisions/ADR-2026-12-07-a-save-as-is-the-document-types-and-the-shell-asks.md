# ADR-2026-12-07: A save-as belongs to the document type, and the host asks

- Status: accepted (partly superseded by `ADR-2026-12-22-the-storage-medium-is-apart-from-the-type.md` for the save capability / file suffix split, and by `ADR-2026-12-22-a-document-format-is-a-registered-codec.md` for the codec that writes a save; the save-as decision stands)
- Date: 2026-12-07
- Related: `../design/appfw-document-model.md` 2.6 / `F8`, `../design/robotstudio.md` 2.7 / `F22`,
  `../decisions/ADR-2026-12-07-a-document-type-declares-its-creation-parameters.md`

## Background

`Document::save()` writes back through the source the opener recorded, and `app_shell`'s `save_document` is its console
shape. A document created instead of opened (`create_device`, `create_scene`) has NO source: the command answers
`NotApplicable` with "The document has no source to save to", and the source's own documentation said "a host turns this
into 'save as' on its side".

No host had that side. `Document::source()` documented "the source recorded when the document was opened (or when a
save-as completed)" and `setSource()` documented "again by a successful save-as" - while nothing in the framework could
perform one, and `setSource()` is protected, so no command could either. The product's chain therefore ended one step
short: a new definition could be created and edited but never written to disk, and `canClose()` refused to close a
dirty document that HAD a source with no way to make it clean.

A second fact blocked the obvious fix: a save-as picker needs the format the document writes, and that answer differs
per document type (`.vdevpkg` vs `.vwspkg`). A command's parameter declaration is STATIC (the GUI reads it from the
registration cache, never from an instance), so a declared `path` parameter cannot carry the current document's filter
or suggested name.

A third, smaller fact surfaced while wiring the shell: the "file" source has no framework-owned spelling. MeshStudio
recorded `{u8"file", String(path.u8string())}` and RobotStudio recorded `{u8"file", fromLocal8Bit(path.string())}` -
the same scheme with two addresses, and the local-8-bit one loses (or throws on) a non-ASCII name on Windows, while
the reading side reconstructed the path the same lossy way.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. `Document::saveAs(source)` + `Document::saveExtensions()`, and one shell command that asks with the type's own answers (**adopted**) | The operation lives where the source and the format live; the host carries no product vocabulary; the picker is filtered and named from the document itself; one command serves every type | Three additions to the document surface; the question is a `UserIO` read inside the command rather than a declared parameter |
| B. One command per document type (`save_device_as`, `save_scene_as`) | The declaration can carry that type's extensions | Every type adds a command whose only difference is a suffix; the ribbon binds one Save As button and does not know the current document type; the "record the new source" logic is duplicated per type |
| C. `save_document_as` declares `path` as a `File` parameter | No new document API; testable through values; the GUI form already offers a save dialog for `require_existing = false` | The declaration is static: the filter and the suggestion would be one product's, or none at all. An unfiltered picker offers formats the type refuses and a guess the type then rejects |
| D. Let `save_document` ask when the document has no source | One command, no new name | It merges two meanings into one name: an automation that calls `save_document` on a created document would either hang on a prompt or silently get an ask. The console shape is documented as "the same call a host makes before closing" |
| E. `save()` returns a result carrying a sentence | The command could show the kit's reason | A published signature change for a message the type already logs, and every existing type would have to move; the outcome is what a command needs, the reason is what the type owns |
| F. Each product keeps its own path <-> `DocumentSource` helper | No framework change | Two spellings of one scheme that disagree on non-ASCII names; a third copy was needed by the shell, so the same fact would have had three homes |

## Decision

Adopt **A**, plus the one-spelling helper that F rejects:

- `Document::saveAs(const DocumentSource&)` writes the current content to `source` and records it as the document's
  source ONLY when the write succeeded; a failure leaves both the source and the dirty flag untouched. The default
  refuses, exactly like `save()`: a type that writes nowhere must not look as if it could be written elsewhere.
- `Document::saveExtensions()` answers the suffixes a save of the document writes (no dot, most preferred first) - the
  spelling `CommandParameter::extensions` and `UserIO::FileReadOptions::extensions` already take. An EMPTY list means
  "this document cannot be written to a new place", which is how a host disables the entry instead of asking a question
  with no answer.
- `app_shell` gains `save_document_as`: it resolves the dispatch target, refuses with `NotApplicable` when the type
  states no format, asks through `UserIO::getFileAsync(..., require_existing = false)` with the type's list and a name
  built from the document's title, answers `Cancelled` when nothing was chosen, and otherwise calls
  `saveAs(fileSource(path))`. The question is a conversation, not the command's contract: no caller supplies it.
- `Document::save()` in both products becomes `saveAs(source())`, so a document has one write path and "write back" and
  "write elsewhere" cannot drift.
- The framework owns the file-source spelling: `appfw::fileSource(path)` = `{u8"file", <the path's UTF-8 text>}` and
  `appfw::fileSourcePath(source)` = the path back. Both products' openers, reload commands and payloads use them;
  the two private `pathText`/`pathOf` helpers are gone.

## Consequences

- The create -> edit -> save chain closes: a created document is written with Save As, and after that Save writes back
  to the same file, so `canClose()`'s refusal finally has an answer.
- A new document type gets a correct Save As without touching the shell: it implements `saveAs()` and states its
  suffixes, and the picker follows.
- The kit states its save formats once (`deviceSaveExtensions()` / `workcellSaveExtensions()`), and both the writer and
  the document's answer read that list - a picker can no longer offer a format the writer refuses.
- The `file` scheme's address is UTF-8 everywhere. This is a compatibility note for any stored source a product
  compares: RobotStudio's old addresses were local-8-bit, which is the same bytes on Linux/macOS for ASCII and differs
  on Windows; no persisted document stores a `DocumentSource`, so nothing has to migrate.
- Cost accepted: `save_document_as` is not scriptable (no path parameter). The trigger for adding a parameter set is a
  script consumer (`RS8` in `../backlog/robotstudio.md`), which is exactly the test `G8` asks for.

## Amendment (2026-12-08)

The decision is unchanged; the suffixes it names were later rebranded: a device saves as `.rsdev` and a scene as
`.rspkg` (`../design/robotstudio.md` 2.7). The rest of the record is unaffected.

## Amendment (2026-12-10)

The decision is unchanged; the scene suffix was renamed after the object it stores: a device saves as `.rsdev` and a
scene as `.rscell` (`../design/robotstudio.md` 2.7). The zip container and the kit's two extension lists did not change
shape, so no signature, layout or ABI changed; a saved `.rspkg` file migrates by renaming it. The rest of the record is
unaffected.

## Amendment (2026-12-22)

The decision is unchanged; `save_extensions` no longer states the capability. `DocumentTypeRegistration::can_save`
states whether a type can be saved at all, and `save_extensions` is only the FILE-medium suffix hint for a local file
picker (non-empty requires `can_save`, and it may be empty while `can_save` is true). An empty list therefore no
longer means "this document cannot be written to a new place" - `can_save` (and a document that refuses `saveAs()`) is
that fact. `Document::saveExtensions()` still answers the hint list, and `save_document_as` is still the file-medium
flow. The storage-medium axis and the source-facts refactor are `ADR-2026-12-22-the-storage-medium-is-apart-from-the-type.md`.

## Amendment (2026-12-22, document formats)

The save-as decision stands; the verb and the format facts moved. `DocumentManager::saveAs(document, source, format)`
writes through a registered document format's `write` and records source + format on success; the suffix hints and
the save capability derive from the formats (`DocumentTypeInfo.save_extensions` / `can_save`), and
`Document::saveAs()` / `saveExtensions()` are no longer type virtuals; `save_document_as` still asks through `UserIO`
and resolves the chosen path's suffix with `DocumentManager::formatForExtension()`. The format registry is
`ADR-2026-12-22-a-document-format-is-a-registered-codec.md` (implemented 2026-12-22, plugin ABI 47u).

The same amendment adds the format question: `save_document_as` passes the type's writable formats to the file dialog
as named filters (`FileFilter`, `FileReadOptions.filters` - the dialog's type list, the recorded format first), and the
picked path's suffix is the one selector: it resolves the format through `DocumentManager::formatForExtension()` and
must name a writable format of the type (`appfw-document-model.md` 2.6 / F8, `appfw-userio.md` F3). The rest of the
record is unaffected.
