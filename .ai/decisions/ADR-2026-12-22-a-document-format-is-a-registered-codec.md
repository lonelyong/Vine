# ADR-2026-12-22: A document format is a registered codec of a document type

- Status: accepted (implemented 2026-12-22, plugin ABI 47u)
- Date: 2026-12-22
- Related: `../design/appfw-document-model.md` 2.6 / 2.7 / 2.10 / 2.11 / 2.12 / F4 / F8 / F10,
  `../design/appfw-userio.md` F3, `../design/appfw-recent.md` F3,
  `../design/meshio-brepio-design.md` D10, `../design/meshstudio.md` 2.20 / F18,
  `../decisions/ADR-2026-12-07-a-save-as-is-the-document-types-and-the-shell-asks.md`,
  `../decisions/ADR-2026-12-22-the-storage-medium-is-apart-from-the-type.md`

## Background

The document model has no format axis. Save facts are declared on the type registration (`can_save`,
`save_extensions`), a `Document` subclass implements `save()` / `saveAs()` through its own kit, an open door is an
`open_entry` command name plus argument on the type registration, and that product command reads a file through a
product library (`open_mesh` calls meshio). A plugin can neither add a serialization format to a document type it
does not own, nor keep a format's implementation out of the document type or command it brings - and an open flow
that must be told each type's command cannot reach a format a plugin registered later.

Two earlier rounds shaped this decision. A format registry inside `vn::meshio` (a `MeshFormat` value type plus
`registerMeshFormat(MeshFormatProvider)`) was designed and then rejected: a built-in loader library must not carry
process-wide plugin state, and it forced every format through `vn::models::Model`. A second round made the
registering plugin's document type the format registration: that cannot express "one document type, a format a
plugin adds", and it leaves the document type implementing the format - the opposite of "the registered thing reads
and writes" (`G13`).

Design reviews of two earlier drafts shaped the adopted form. The first draft gave `write` a `Document&` and
expected an owner-published document-to-content accessor (rejected: a worker save reads document state off its
thread and appfw would enter the product SDK), left the ordinary Open flow unreachable for a plugin format (the
picker list came from a cached command declaration) and left save-as without a format choice. A second draft added a
shell command that asked the source and dispatched the type's open command, and a `UserIO::askChoiceAsync()` prompt
for save-as. Both were rejected on review as convention-by-recipe and two-conversation designs: the open door was
still declared twice (`open_entry` and the formats) and reachable only if every product's open command followed a
read/install recipe, and the save-as format question belongs to the file dialog's own type list, not a second
prompt.

A final review closed three gaps in the adopted form. The file scheme's resolution is one shell module
(`app_shell`'s `DocumentFileFlow`): `openFilters()`, `readerForSource()` and `saveFilters()` are asked by the open
command, the save-as command, the Open page and the Recent page alike, so an entry whose source the flow cannot
resolve is not listed and a non-`file` source is refused by name. A successful save-as still records the document in
the recent list (`RecentDocuments::remember`), because no manager event announces a source moving. And
`Document::markSaved()` is the one save hook: `ContentDocument` overrides it, and its separate `markClean()` verb is
removed.

What the document model already has to build on: document types, the opener (payload -> document, the one
construction door and acceptance rule), the source (`DocumentSource`), the `Source` command-parameter kind with
`UserIO::askSourceAsync()`, and `DocumentManager` as the one registry.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. A document-format registry in the document model whose formats ARE the open door and the save facts: `DocumentFormatRegistration { type_id, name, extensions, read, write }` on `DocumentManager`, `DocumentTypeRegistration::content`, the framework's one open flow (`open_document_source`), named file/source prompt filters, `Document::format()`, derived `can_open` / `can_save` / `save_extensions` | one home for "how this type's bytes are read and written"; a plugin adds a format with one registration and it is reachable by construction; the open flow and the save-as dialog read the formats at call time; appfw stays content-blind; the product SDK stays appfw-free | removes `open_entry`, the save facts from `DocumentTypeRegistration` and the save virtuals from `Document`; a plugin ABI revision (`47u`) |
| B. A format registry inside a loader library (`vn::meshio`) | one query surface | the built-in tool library carries process-wide plugin state (`G11`); forces every format through `vn::models::Model`; a second registry beside the type registration (`G1`) - rejected, `meshio-brepio-design.md` D10 |
| C. A static format list on `DocumentTypeRegistration` | no new registry | a plugin cannot add a format to a type it does not own; every format needs the type owner's registration (`G9`) |
| D. Keep the `Document::saveAs()` / `saveExtensions()` virtuals and register formats only for opening | smallest change | two homes for "how is this document written"; a plugin format is unreachable through save; the type still implements formats (`G1`, `G9`) |
| E. A format's `read` returns a `std::unique_ptr<Document>` | the format is self-contained | a second construction door beside the opener - the type's acceptance rule can be skipped and a foreign plugin cannot construct the type's document class (`G1`) |
| F. A format registry in a product SDK (e.g. `meshstudio::Kit`) | product-controlled | binds a process-wide format list to one product; other products and types repeat it (`G5`, `G13`) |
| G. `write(Document&, ...)` with the type owner publishing a document-to-content accessor | the writer reads the document directly | a worker save reads document state off its thread; appfw enters the product SDK or a plugin-internal class is linked; asymmetric with `read` (`G2`, `G5`, `G10`) |
| H. `read` / `write` callbacks inside the listing record (`DocumentFormatInfo`) | one value type | a listing or UI value would hold callables a caller could run behind the manager's back; split into `DocumentFormatInfo` (metadata) and `DocumentFormatReader` (codec) (`G4`) |
| I. The open picker and suffix resolution from a command's declared `extensions` | no shell command | the declaration is cached at registration (`CommandInfo`), so it can only state the product's built-in list and drifts from a later plugin format (`G1`) |
| J. Save-as with no format list (the typed suffix is the only selector) | no filter support | the user cannot choose among several writable formats without knowing their suffixes; a flat filter list loses the format-to-suffix pairing (`G7`) |
| K. Keep `open_entry` (command + argument) beside the formats, and a shell command that asks the source then dispatches the type's open command | the open flow stays in the product command | the open door is declared twice and reachable only if every product's open command follows the read/install recipe; the flow is split across two commands (`G1`, `G9`) |
| L. A `UserIO::askChoiceAsync()` list prompt before the save-as file dialog | the format is a separate question | two conversations where the file dialog's type list is the standard single-dialog answer; a new prompt kind and virtual for one caller (`G7`) |
| M. A format prompt (or a single-format fallback) for a source with no file suffix | a suffix-less format could be opened through the same flow | a second conversation for one case and guessing among several suffix-less formats; those are opened through `openFormat()` by the code that owns their scheme (`N15`) |

## Decision

Adopt **A**.

1. **A format is a registered codec of a document type.** `DocumentManager::registerFormat(DocumentFormatRegistration)`
   registers `{ type_id, name, extensions, read, write }` for a registered document type:
   - `read` (optional): `std::function<std::unique_ptr<vn::Object>(const DocumentSource&, vn::progress::ProgressRange)>`
     - reads a source into a payload a registered opener of the type accepts; null (reason logged) is a refusal;
     - worker-safe: it takes a value source and reports progress, touching no manager or document state; it decides
       which schemes it accepts.
   - `write` (optional): `std::function<bool(const vn::Object& content, const DocumentSource&)>`
     - writes the type's **content payload** (below) to a source; true when the source now holds it; runs on the
     application thread (the manager calls it between the type's `content` callback and `Document::markSaved()`; it
     is not handed out as a value).
   A format is readable when `read` is set, writable when `write` is set. `DocumentFormatInfo { type_id, name,
   extensions, owner, can_read, can_write }` is the registry's metadata record (no callback); `DocumentFormatReader
   { type_id, name, read }` is the readable codec value a `LongRunning` command carries to a worker.
   `formats(type_id)` lists in registration order; `findFormat(type_id, name)` and `formatForExtension(type_id,
   extension)` find one (suffix ASCII case-insensitive, a single leading `.` accepted); `readerForFormat()` /
   `readerForExtension()` answer the readable codec. `registerFormat()` refuses (logged) an empty or unregistered
   type, an empty or duplicate name, a suffix that is empty or carries a dot, white space or a path separator, a
   suffix already belonging to another format of the type, a registration with neither callback, and a `write` whose
   type registered no `content` callback. The owner
   is `Application::registrationOwner()`; `types_changed` fires after a successful registration; there is no
   unregister (a callback must stay valid for the process lifetime).
2. **The type states its content once.** `DocumentTypeRegistration::content` is an optional callback
   `std::unique_ptr<vn::Object>(const Document&)` (document -> payload): the inverse of an opener, the payload every
   format's `write` receives. The type owner publishes the payload type (MeshStudio: `ModelDocumentPayload`, used
   for `read` and `content` alike), so a foreign format needs neither the document class nor an appfw-aware library.
3. **The formats ARE the open door; the framework owns the open flow.**
   - `DocumentTypeInfo` derives `can_open` (a readable format exists), `can_save` (a writable one) and
     `save_extensions` (the writable formats' extensions, registration order) from the formats; `open_entry` /
     `DocumentOpenEntry` and the save facts leave `DocumentTypeRegistration`.
   - The shell's file flow (`app_shell`'s `DocumentFileFlow`) is the one reader of the file scheme, asking
     `formats(type_id)` at call time: `openFilters(type_id)` = one `FileFilter { label = format name, extensions =
     format extensions }` per readable format that has a file suffix; `readerForSource(type_id, source)` = a `file`
     source's path suffix resolved by `readerForExtension()`, nullopt for a non-`file` scheme, no suffix or an
     unknown suffix; `saveFilters(type_id, recorded_format)` = the writable formats with a file suffix, the recorded
     format first.
   - One shell command, `open_document_source` (`type` required, `input` an optional `Source`), is the open door of
     every type with a file open flow: no `input` asks through `UserIO::askSourceAsync()` with
     `SourceReadOptions.filters = openFilters(type_id)`; the source resolves through `readerForSource()` (a non-`file`
     scheme, a path with no suffix and an unknown suffix are refused with a sentence naming the scheme / the readable
     suffixes); `read` runs on a worker in the worker stage of the command's one progress scale;
     `openFormatPayload()` records source + format and opens the payload through the opener on the application
     thread; `setCurrent()` selects the document; the command outputs `document` and `type`. A format with no suffix
     and a non-`file` scheme are opened through `openFormat()` by the code that owns that scheme.
   - `FilePages`'s Open page lists the types with `openFilters()` non-empty and binds `open_document_source` with the
     type id; `RecentDocuments::reopenFor()` answers `{type_id, source}` for a type with `can_open`, and the shell's
     Recent page lists a row only when `readerForSource()` answers a reader, dispatching the command with `{type,
     input: sourceText(source)}`; launched files and the CLI use the same command (`open_document_source type=model
     input=file:<path>`). No product registers an open command.
4. **Named prompt filters choose the format; the suffix is the one selector.**
   - `UserIO` option structs gain named filters: `FileFilter { String label; std::vector<String> extensions; }`,
     `FileReadOptions.filters` and `SourceReadOptions.filters`. When non-empty, the union of the filters' extensions
     is the accepted suffix set (replacing the flat `extensions`) and the prompt presents the filters as its type
     list in order - the visual file dialog as its name filters (first = default, appends the selected type's
     preferred suffix when the user typed none), the console as the listed labels. Each filter holds at least one
     suffix (a format with no file suffix contributes no filter). `UserIO` gains no virtual.
   - `save_document_as` offers the type's writable formats with a suffix as those filters (the recorded format
     first), suggests `suggestedFileName(title, first-filter.extensions)` and asks once through
     `UserIO::askFileAsync()` with `require_existing = false`. The picked path's suffix resolves the format through
     `formatForExtension()` and must be writable; a suffix that names no writable format - including none - is
     refused naming the writable suffixes before anything is written. The chosen format's name goes to
     `saveAs(document, fileSource(path), name)`; a successful save-as is recorded with
     `RecentDocuments::remember(*document)` (no manager event announces a source moving).
5. **Saving**: `DocumentManager::canSave(document)` (recorded format is writable AND source is valid);
   `save(document)` writes back through the recorded format at the recorded source; `saveAs(document, source, format)`
   writes through a named writable format and, only on success, records `source` + `format` and clears dirty through
   the protected virtual `Document::markSaved()` hook (`ContentDocument` overrides it, clearing its dirty flag without
   announcing; `markClean()` is removed); failure changes nothing.
6. **A loader library is a built-in tool library.** `vn::meshio` / `vn::brepio` keep their closed built-in format
   tables; a built-in format a product exposes is registered on the document model by the product (MeshStudio: the
   meshio formats for `model`; RobotStudio: `.rsdev` / `.rscell` for `device` / `scene`).
7. **Compatibility.** `Document`'s vtable changes (three virtuals removed; the protected virtual `markSaved()` added)
   and its layout gains `format_`; `DocumentTypeRegistration` and `DocumentTypeInfo` change layout (`content` and
   `can_open` added, save facts and `open_entry` removed); `DocumentOpenEntry` is removed; `ContentDocument::markClean()`
   is removed (its act is the `markSaved()` override); `RecentReopen` becomes `{type_id, source}`;
   `FileReadOptions` / `SourceReadOptions` gain `filters` and `FileFilter` is new; `DocumentManager` gains
   `registerFormat` / `formats` / `findFormat` / `formatForExtension` / `readerForFormat` / `readerForExtension` /
   `openFormat` / `openFormatPayload` / `canSave` / `save` / `saveAs`; `DocumentFormatRegistration`,
   `DocumentFormatInfo` and `DocumentFormatReader` are new SDK types; the shell gains `open_document_source` and
   retires `open_mesh`, `open_device` / `open_scene` as open doors; `VN_APPFW_PLUGIN_ABI_VERSION` moves 46u -> 47u.
   `UserIO`'s vtable is unchanged.

## Consequences

- Good: a plugin adds a readable and writable format by registering it - `read` and `write` both work against one
  payload type the type owner publishes in its SDK - and the ordinary Open flow, the save-as dialog, Save, Recent
  and launched files reach it by construction: the type's open door is its readable formats, the open flow builds
  its picker and resolves the source's suffix from `formats()` at call time through one shell resolver shared with
  the Recent page (a row the flow cannot open is not listed), and the save-as dialog shows the writable formats as its
  type list; `write` never touches document state and `read` is worker-safe.
- Cost: `open_entry` / `DocumentOpenEntry` are removed and every product's open command retires (its CLI shape
  becomes `open_document_source type=<id> input=<source>`, and launched files dispatch the framework command);
  `Document` loses its save virtuals and `DocumentTypeRegistration` its save fields; every saveable type registers a
  `content` callback; `ContentDocument::markClean()` gives way to its `markSaved()` override; `RecentReopen` and
  the `UserIO` option structs change layout; a background save is not part of
  this batch (it would need `write` to take an immutable content value); the visual dialog maps the named filters to
  its type list (the console lists them and validates by suffix).
- Trigger (when to reopen): the first non-file medium (then the picker and the suffix lookup gain a medium chooser,
  `appfw-document-model.md` 2.8); a format that must stream or must write off the application thread (a content-value
  `write` is added when a consumer exists); an explicit "open with" choice (one source accepted by several formats).

## Evidence

- Design: `../design/appfw-document-model.md` 2.6 / 2.7 / 2.10 / 2.11 / 2.12 / F4 / F8 / F10; `../design/appfw-userio.md`
  F3; `../design/appfw-recent.md` F3; `../design/meshio-brepio-design.md` D10; `../design/meshstudio.md` 2.20 / F18.
- Code locations that motivated the decision: `Document::save()` / `saveAs()` / `saveExtensions()` (virtuals on the
  document class), `DocumentTypeRegistration::can_save` / `save_extensions` / `open_entry`, `DocumentManager::registerType()`
  (the save-fact and open-entry validation), `RecentDocuments::reopenFor()` (builds a command call from `open_entry`),
  `OpenMeshPathCommand::parameterSets()` (static filter from `MeshLoader::supportedExtensions()`) and `execute()`
  (reads through meshio), `RoboticsDocument::saveAs()` / `writeSource()`, `SaveDocumentAsCommand::execute()` (asks with
  `document->saveExtensions()`), `FilePages::rebuild()` (binds the product open command directly), and
  `UserIO::FileReadOptions` (flat `extensions` only).
- Rejected designs: the meshio format registry (`meshio-brepio-design.md` D10); the document-type-as-the-format-
  registration decision (superseded, its ADR deleted); and options G-M of this record (`write` on the `Document`,
  callback-carrying listings, static suffix lists, suffix-only save-as, `open_entry` + a dispatching shell command, an
  `askChoiceAsync` prompt, and a format prompt for a suffix-less source).

## Amendment (2026-12-22, file flow and reader install)

The format registry, one open flow and named filters stand. The file scheme's resolution moved from `app_shell`'s
`DocumentFileFlow` into the appfw SDK (`DocumentFileFlow` beside `fileSource()` / `fileSourcePath()` /
`isFileSource()`), so the shell and a product's close question share one implementation (`saveFilters()`,
`writableFormatForPath()`, `readableSuffixText()` / `writableSuffixText()`); `DocumentManager::openFormatPayload()`
now takes the `DocumentFormatReader` value the read ran from instead of `type_id` + `format`, and `Document` records
a manager-established origin through one private `recordOrigin()` before `markSaved()` runs. Plugin ABI 48u
(`appfw-document-model.md` 2.12, 9.3).
