# appfw's document model

> **Status**: current (the document-format registry 2.12 / F10 landed 2026-12-22; the save-as origin event and dispatch lifetime revised 2026-12-24 as plugin ABI 51u; the current-document window title and source/path command fields landed 2026-12-27; the current-view announcement F11 landed 2026-12-27 in plugin ABI 53u; format read parameters landed 2026-12-27 in plugin ABI 57u, `appfw-format-read-parameters.md`)
> **Last verified**: 2026-12-27
> **Scope**: document identity and lifetime, document source and storage media, document formats, opening and saving, type metadata, the view layer and the central client area.
> **Sources**: `Document.hpp`, `DocumentManager.hpp`, `DocumentView.hpp`, `UserIO.hpp`, `CommandDeclaration.hpp`, `tests/test_appfw` / `tests/test_gui`.
> **Backlog**: none (open items are in `../backlog/`)

## 1. Overview

### 1.1 Problem and background

A `RenderControl` gives one widget = one native surface = one `RenderEngine` = one `SceneView`; the shell owns the widget and the session, and a content plugin fills in the scene.
That is **view content**, not a document: it has no identity and no lifetime, and nothing to close, save or reopen — so an app that needs those invents them again.

### 1.2 Goals

- The framework defines **document identity and lifetime**: `Document` + `DocumentManager`.
- Document types are registered by plugins; opening routes by the payload's type; saving writes back to the document's source.
- A location is an opaque `DocumentSource` (scheme + address) with one canonical text spelling; a storage medium is apart from the document type and the source.
- A **document format** is a registered codec of a document type (`read` a source into a payload its opener builds a
  document from, `write` that payload back to a source); the document records its source and its format, the open
  door and the save facts derive from the formats, and the ordinary Open and Save-As flows are the framework's own,
  reading the formats at call time.
- The view layer is instantiated per document; how the central area is laid out is the host's decision.
- Multiple documents: one tab per open document (the bar is hidden when there is only one); a view may float into a top-level window of its own and can only dock back into the central area.

### 1.3 Non-goals

- Not defining how many areas exist, the tabs, the layout, single vs multiple documents, or the set of display kinds.
- `core` does not learn about `Vfs` or IO; a save names no path or stream - the source is the document's record (`2.6`).
- No storage-medium provider registry yet: only the `file` scheme exists, and the first non-file medium (FTP, HTTP, a cloud drive) is the trigger (`2.8`, `9.2`).
- No `closeAll()`, no `dirtyChanged`, no per-plugin owner.
- Multiple windows (one top-level window per document) are outside this design.
- The default host **shows one** view at a time (tab style); several views side by side (MDI / split) are not done, and several 3D areas side by side are expressed by **the view's own panes** (see `../decisions/ADR-2026-10-24-tabs-not-mdi.md`).
  **Floating** is another top-level window (each window still shows one view), and **a document never enters the docking tree** (see `../decisions/ADR-2026-10-28-document-tabs-and-floating.md`).

### 1.4 One-paragraph conclusion

The framework defines only "a document" (identity + lifetime) and the registration of "document types"; opening = `open(payload)` routed by the payload's C++ type, the location is a `DocumentSource {scheme, address}` whose one canonical text is `scheme:address`, a **document format** is a registered codec of a type (its `read` turns a source into a payload the type's opener builds a document from, its `write` turns that payload back into a source) that the document records beside its source - the readable formats ARE the type's open door and the framework's Open flow resolves a source by its file suffix, while the Save-As dialog offers the writable formats as named type filters - and a storage medium is a separate axis (only `file` exists today); how many areas exist, how they are laid out and what is displayed belongs to the concrete app.

## 2. Design Points

### 2.1 Three different axes

| Axis | Owned by |
| --- | --- |
| surface + device + when to attach (the session) | the shell (one session per window, deciding "where it is drawn") |
| camera + content scene + manipulators (view state) | the view the document type provides |
| identity + lifetime + data (the document) | the framework holds the lifetime, the plugin provides the type |

### 2.2 The framework's surface area

| Layer | Content |
| --- | --- |
| core SDK (no Qt) | `Document` + `DocumentManager` (type registration with its creation declaration and content callback, the format registry, `DocumentSource` text helpers, `DocumentFileFlow`, `create`/`open`/`close`/`current`, five events) |
| gui SDK | `DocumentView` + `DocumentViewRegistry` + `CentralDocumentHost` |
| the concrete app (a shell plugin) | composes around the GUI application's default host: whether opening selects, how many documents may be open, what a close refuses; the host itself is built by `GuiApplication` when a window has a docking area |
| a plugin (a document type) | registers a typeId + a view factory and decides how it is displayed |

One criterion: an app that only opens table documents should not pay for 3D; a multi-document app should not need N devices; a single-document app should not write tab-bar code.

### 2.3 Ownership

- `DocumentManager` is one per process, hung on `Application::documentManager()`, created in `initialize()` before plugins load.
- The manager owns the documents; `current` is one of them or nullptr.
- The view layer lives in `GuiApplication` only; a view is instantiated per document and `content()` is what goes into the central area. The host ADOPTS the window whose docking area it installs into, so `MainWindow::centralDocumentHost()` answers the host directly (`2.7`); the GUI application's own accessor answers the host it built, which is the same object once it installs.
- The central area is a single slot, and `setCentralWidget()` reparents (Qt recreates the native window) ⇒ put a container in it, install it once, and switch pages inside it with a `QStackedWidget`.

### 2.4 A content document owns the dirty fact and one broadcast (G1, G4, G5)

- **What**: `ContentDocument` is the optional base for a document type whose content lives in memory and changes
  under the user's edits. It holds one `dirty_` flag, one `changed` signal, two verbs - `commitChange()` (an edit:
  mark dirty + announce once) and `adoptContent()` (content that now EQUALS its source: clear dirty + announce once) -
  and the override of `Document::markSaved()` (a successful save: clear dirty, announce nothing). `isDirty()` is
  final and reports the flag. `commitChange()` is virtual so a type that derives facts from its content (a count, a
  flattened view, bounds) recomputes them and then calls the base.
- **Why**: `Document` deliberately owns no content, but every editable type in this tree had hand-written the same
  three facts and the same broadcast rule - MeshStudio's mesh document and now RobotStudio's device and scene
  documents. Three copies of one rule is the duplication a framework base removes (`G1`), and the "one edit, one
  broadcast" rule is exactly what a view rebuild and a future undo entry depend on (`G5`).
- **Boundary**: the type still owns its content and its close policy (`canClose()`); the source and the format are the manager's record (`2.12`). The base imposes NO close
  policy: refusing a dirty close is the product's decision (`C12` of `apps-product-template.md`), and a product that
  has no save yet may keep accepting the close. `adoptContent()` is protected because "content now equals its
  source" is a fact only the type can establish. A type that wants the USER's answer does not override `canClose()`:
  the application installs `DocumentManager::setCloseQuestion()`, which the framework asks only when `canClose()`
  refused (`appfw-close-and-quit.md` `F8`, `2.14`).

### 2.5 A type declares what a new one may be told (G1, G4, G6)

- **What**: a type states its creation choice in `DocumentTypeRegistration::creation`, in the command-parameter
  vocabulary: a `Choice` with its `choices`, an optional value with a `default_value`, a `required` one. Its factory
  receives the CHECKED values, and only those (`create(const CommandArguments&)`). `DocumentManager::create(DocumentCreation)`
  looks the type up, checks the values against that declaration with the framework's ONE typed-argument rule
  (`checkArguments`, the same rule command dispatch uses), fills defaults, and calls the factory. `create(type_id)`
  is the "defaults" form. `DocumentTypeInfo::creation` exposes the declaration to whatever lists a type. The
  declaration itself is checked where it enters - at `registerType()`, by the same `declarationProblem()` a command's
  parameter table passes at registration - so a table no call could satisfy is refused before the first `create()`.
- **Why**: two entries make a document - the shell's `create_document` and a product's New surface - and a type that
  could not state its choice forced every product to either hardcode one kind or duplicate the create path. The
  declaration lives with the type, so the shell never learns a product's vocabulary (`G1`), the factory cannot see
  a value the type did not declare (`G4`), and a command's form, a script and a click pass the same check (`G6`).
- **Boundary**: a type that declares nothing receives an empty set and a type whose creation declares a required
  parameter cannot be created by `create(type_id)`; creation still does not touch `current` (`C1`). A refusal
  travels as the manager's `CreationResult.reason` sentence - the shell's `create_document` reports it instead of a
  generic message. The declaration is a vocabulary, not a UI: which entries a New surface shows is that surface's
  decision (see `apps-product-template.md` 2.12). In a GUI the shell registers a `gui::CommandInputForm` for
  `create_document` (`CreateDocumentForm`, `appfw-command-arguments.md` F17): it lists the registered types that
  `create(type_id)` can build by display name and icon and answers `--type <id>`; a console host keeps prompting for
  the id.

### 2.6 A format's write saves the document; a save-as records the new source only on success (G1, G4, G7)

- **What**: saving is a registered format's `write` callback, driven by the framework (`2.12`). The document type
  contributes the content a writer reads - its registration's `content` callback turns the document into the type's
  content payload (`DocumentTypeRegistration::content`), the inverse of an opener - and the manager does the rest:
  `DocumentManager::canSave(document)` answers whether a save in place would write (`document.format()` names a
  writable format of the type AND `document.source()` is valid), `DocumentManager::save(document)` writes back through
  the recorded format at the recorded source, and `DocumentManager::saveAs(document, source, format)` writes the same
  content through the named writable format of the document's type to `source`. Only when the write succeeded does
  `saveAs()` record `source` AND `format` on the document and clear its dirty flag through `Document::markSaved()`
  (the protected virtual hook the manager calls after a successful write; `ContentDocument` overrides it to clear its
  dirty flag without announcing); a failed save-as changes none of the three (the recorded
  source, the recorded format and the dirty flag stay as they were), and a type that follows its source in its title
  updates it in `markSaved()`. A successful `saveAs()` then fires `DocumentManager::saved_as` with the document (its
  source and format are already recorded and `markSaved()` has run); a failed save-as fires nothing.
  `DocumentTypeRegistration` carries no `can_save` / `save_extensions`, and `Document` has
  no `save()` / `saveAs()` / `saveExtensions()` virtuals: `DocumentTypeInfo.can_save` and `.save_extensions` are
  DERIVED from the type's formats (`can_save` = some format is writable; `save_extensions` = the extensions of the
  writable formats in registration order, spelled `stl`, not `.stl`).
- **Why**: a host that offers "save as" needs four answers - can this document be saved in place, is there anything to
  write at all, which formats may it offer for this document, and how do the bytes get written - and every product
  would otherwise answer the middle two itself (a suffix hardcoded in the command, then a second copy in the picker).
  With the formats owning capability, suffix hints and the writer, one registration answers all of them (`G1`), and a
  plugin that registers a format makes the type saveable in that format without touching the type or the shell
  (`G9`). The dirty flag follows the save that actually happened, so a refused save-as never claims to have written
  anything (`G4`). The NAME a picker starts with is `suggestedFileName(title, save_extensions)` - one implementation for
  the hosts that ask.
- **The save-as flow (`app_shell`'s `save_document_as`)**:
  - candidates = the file flow's `DocumentFileFlow::saveFilters(type_id, document.format())` (`2.12`): the type's writable
    formats that have a file suffix (`formats(type_id)` with `can_write` and non-empty `extensions`), the recorded
    format first; none -> `NotApplicable` (a format with no file suffix is not offered by a file picker);
  - the picker is ONE `UserIO::askFileAsync()` call whose options carry `filters` (`appfw-userio.md` F3): one
    `FileFilter { label = format name, extensions = format extensions }` per candidate, the document's recorded format
    first when it is a candidate (so the dialog's default type is the one the file already is); the suggestion is
    `suggestedFileName(title, first-filter.extensions)` and `require_existing = false`;
  - the picked path's suffix is the ONE selector: `formatForExtension(type_id, suffix)` must name a writable format
    of the type (the dialog appends the selected type's preferred suffix when the user typed none; a console user
    types the suffix); a suffix that names no writable format - including none at all - is a `Failed` result naming
    the writable formats' suffixes before anything is written;
  - `saveAs(document, fileSource(path), format->name)` is called with that format; a refused write leaves the
    source, the format and the dirty flag unchanged;
  - a successful write fires `DocumentManager::saved_as`, and `RecentDocuments` records the document from that event
    (`appfw-recent.md` 2.3); no caller repeats the record.
- **Boundary**: asking is the application's business, exactly as it is for `canClose()`: `saveAs()` takes a source
  and a format and never opens a dialog, and `Document` still has no path (`fileSource()` / `fileSourcePath()` are
  the `file` scheme's helpers, 2.8). Writing to a medium is the medium's transport (2.8); a format writes the bytes
  of a source with the API of whoever implements it, and the `file` host resolves a chosen path's suffix with
  `formatForExtension()` before it calls `saveAs()`. A format that is not writable refuses `saveAs()`; an empty
  `save_extensions` is a list with nothing to offer a local file picker - never "no restriction" (`can_save` is the
  derived capability, and it is false when the type has no writable format). A close question's save answer asks
  `canSave()`: true -> `save()`; false with writable file formats -> the save-as flow; false with none -> only discard
  and cancel are offered. The suffix is the one selector: the dialog's type list decides what it writes and appends,
  and the returned path's suffix decides the format the command passes to `saveAs()`.

### 2.7 A type states its identity, a creation declaration and its content - never an open door, a save fact or a format (G1, G4, G9)

- **What**: `DocumentTypeRegistration` declares the type's identity (`type_id`, `display_name`, `description`,
  `icon`), what a new one may be told (`creation` + the factory), and an optional content callback `content`
  (document -> payload): the type's content payload (`2.12`) a format's `write` receives, the inverse of the opener.
  It declares no open door, no save facts and no format. `DocumentTypeInfo` is the record `DocumentManager::typeInfo()`
  builds on demand from the type's registration and `formats(type_id)` (the registry stores no derived copy):
  `type_id`, `display_name`, `description`, `icon`, `owner`, `can_create`, `can_open`, `can_save`, `save_extensions`,
  `creation`; the last three are DERIVED from `formats(type_id)` - `can_open` = some format is readable, `can_save` =
  some format is writable, `save_extensions` = the extensions of the writable formats in registration order (spelled
  `stl`, not `.stl`). A type with no `content` callback cannot register a writable format (`registerFormat()` refuses
  it), so "a writable format exists" implies "the type can produce content". A type's user-facing open door IS its
  readable formats: there is no `open_entry` command binding to declare (a type with no readable format has no open
  door and can still be built from payloads through `registerOpener()` - an **opener** is the code route from a
  payload to a document). It stores no second copy of an exposed fact (no `payload_types` / `source_schemes` /
  formats list - formats are asked for, not projected) and no opener-registry projection. Opener registrations are
  listed apart: `DocumentManager::openers()` answers `DocumentOpenerInfo { type_id, payload_type, priority }`, and
  `DocumentOpenerRegistration::source_scheme` is gone (`2.8`). `DocumentManager::types_changed` fires after a
  successful `registerType()` and after a successful `registerFormat()` (the derived facts may have changed).
- **Why**: "can this type be opened / saved", "by which suffixes", and "how do the bytes get read and written" are
  all facts of its formats; stating each once, where it actually lives, keeps a host's Backstage pages and the Recent
  page working with no product code in the shell and no command name in the type registration (`G1`, `G5`). A
  separate `open_entry` naming a product command would be a second declaration of the same door and would make a
  plugin format reachable only if that command were migrated to use the registry - a convention instead of a
  guarantee (`G9`). `content` is the type owner's one way to hand its content to a writer without publishing its
  document class: a format for a type its author does not own reads the type owner's payload and writes the type
  owner's content payload (`2.12`), and the product SDK stays free of appfw. `types_changed` lets a surface derived
  from the registry follow plugins that register types or formats after the shell loaded (`G9`).
- **Boundary**: the manager validates the declaration where it enters (a duplicate id, an empty id, and a creation
  declaration the framework's declaration rule rejects are refused at `registerType()`). A type with no readable
  format has no open door (`can_open` false), and the file flow opens a type only when one of its readable
  formats has a file suffix (`2.12`); a type whose writable formats have no file suffix has `save_extensions`
  empty while `can_save` is true; a type with no `content` callback has no writable format (`can_save` false), and a
  read-only payload type (a memory payload, a generated document) stays read-only. The shell's `FilePages` and the
  `icon` bridge (`Icon::fromSvg()`, 2.6) render the facts and own no product vocabulary. `registerOpener` does not
  fire `types_changed`: an opener changes `openers()`, not the type's facts; `registerFormat` does.

### 2.8 A storage medium is a third axis, apart from the type and the source (G1, G5, G9, G14)

- **What**: three concepts answer three different questions: the **document type** declares a class of documents
  (identity, presentation, creation, content; its open door and save facts derive from its formats), the **document source** is an opaque
  reference `{scheme, address}` naming where the content lives, and the **storage medium** is the party that reads
  and writes the bytes of a scheme (today `file`; later FTP, HTTP, a cloud drive). Neither `DocumentTypeRegistration`
  nor `DocumentTypeInfo` names a medium or a scheme: the only medium-flavoured facts are the file-suffix hints of
  the formats registered for the type (2.12), and the source's `scheme` is the only place a scheme appears. The document
  model never parses a source; today a format's `read` / `write` and the file flow (`DocumentFileFlow`) interpret the
  scheme (they check `isFileSource()` and call `fileSourcePath()`), and moving that behind a scheme provider is the
  deferred work of 9.2 (`G1`, `G14`). The file scheme's helpers (`fileSource()`, `fileSourcePath()`, `isFileSource()`,
  `DocumentFileFlow`) are the file medium's spelling, not a rule for other schemes.
- **Why**: adding a storage medium must be adding one provider (and its picker), not editing a document-type
  registration, `DocumentTypeInfo` or the recent list (`G5`, `G9`); today a format's `read` / `write` and the file
  flow call `isFileSource()` / `fileSourcePath()`, and moving them onto the provider is the first non-file medium's work (`9.2`). A document format does not care whether its bytes came from a file,
  an HTTP response or a cloud drive; tying registration or `DocumentTypeInfo` to `source_scheme` or path semantics
  makes every type re-declare the transport (`G1`). A medium also has its own lifetime and handles (connections,
  credentials) that a persisted `DocumentSource` must not carry: the source stays a value of two strings, and the
  medium owns the session.
- **Boundary**: no medium-provider registry is built now - the only scheme in the tree is `file`, and the first
  non-file medium is its trigger (`G8`, `9.2`). Until then the framework's guarantee is structural: a medium adds a
  provider and a source picker or command handling, and the document type's registration stays as it is. Today's gap
  is named in `9.2`: a format's `read` / `write` calls `fileSourcePath(source)` directly, so a non-file source is
  refused until a source provider owns the bytes.

### 2.9 A source has one canonical text spelling (G1, G4)

- **What**: a valid `DocumentSource` is spelled `scheme:address`: `sourceText(source)` answers
  `scheme + ":" + address` (empty when the source is invalid or its scheme contains `':'`); `sourceFromText(text)`
  splits at the FIRST colon into the scheme and the address (the address keeps every later colon, so
  `file:C:\dir\a.stl` round-trips), and answers `std::nullopt` when the text has no colon or the scheme is empty. The
  scheme grammar is what makes the spelling unambiguous: a scheme is non-empty and carries no `':'`.
- **Why**: the source has to survive a persisted recent list and a command argument; the code already spelled it two
  ways (`DocumentManagerDialog` built `scheme:address`, `RecentDocuments::reopenFor()` passed only the address,
  losing the scheme; `G1`). One pair of functions gives the command argument, the panel and the recent reopen the
  same spelling, and the scheme is what separates two media that share an address (`G4`).
- **Boundary**: `fileSource()` / `fileSourcePath()` / `isFileSource()` remain the one vocabulary of the `file`
  scheme's value; they do not parse arbitrary schemes. `DocumentSource` itself stays a two-string value (no URI parser, no URL class, no scheme
  interpretation); a scheme-specific meaning of the address belongs to the medium provider (2.8). A scheme is matched
  as exact text (case-sensitive): `FILE:x` names scheme `FILE`, not `file`, and no case normalisation is designed.

### 2.10 A source is a command parameter kind with a medium-neutral prompt (G1, G4, G6)

- **What**: `CommandParameterKind::Source` is the kind of a declared parameter whose value is the canonical source
  text: its converters (token and typed value) require a text that `sourceFromText()` accepts, the same way
  `File`/`Directory` require a non-empty path; `extensions` / `require_existing` stay picker policy, read only by the
  file medium's prompt; the generated expectation says `source`. `UserIO::askSourceAsync(prompt, SourceReadOptions)`
  is the one prompt a `Source` parameter names: the base implementation delegates to the local file picker
  (`askFileAsync()`) and answers `fileSource(chosen)` (a `file:` source), and a host with a medium chooser overrides
  it. The shell's `open_document` declares `type` (optional `String`), `input` (optional `Source`) and `format`
  (optional `String`, named only): it uses `input` when given and asks through `askSourceAsync(prompt,
  SourceReadOptions{ filters })` when absent.
  `RecentDocuments::reopenFor()` answers the entry's type id, source and recorded format, and the shell's Recent
  page spells `sourceText(entry.source)` into the `input` value (and passes the recorded `format` when it has one),
  so a scheme is never dropped.
- **Why**: the open entry must carry a location, not a path, without every product inventing a string convention
  (`G1`). A kind is the declaration's home for a value's grammar and its prompt (the same shape `File` and `Choice`
  have): `Source` differs from `String` in its parse invariant and its prompt, unlike the rejected `Reference` kind
  that added only a prompt (`appfw-command-arguments.md` D20). The base `UserIO` implementation keeps the one existing
  medium working with no product change, while `askSourceAsync()` is the seam a non-file medium overrides (`G6`,
  `G7`); `G8` is paid by building no provider registry yet.
- **Boundary**: the value stays text in `CommandValue` (no new value arm); `String` parameters remain plain text and
  `File`/`Directory` remain local paths. The prompt's options are the file medium's picker facts, not validation; a
  source whose scheme the command does not accept is refused by the command with a sentence. The `Source` prompt of
  a type's open door filters by the readable formats that have a file suffix, read at call time
  (`openFilters(documents)` app-wide, `openFilters(documents, type_id)` for one type, `2.12`): the shell's
  `open_document` passes them as `SourceReadOptions.filters` (`FileFilter { label, extensions }`, `appfw-userio.md`
  F3). A format's `read` decides which schemes it accepts; today's formats read `file:` sources only, until a
  medium provider exists (2.8).

### 2.11 A loader library is a built-in tool library, not a format registry (G5, G13)

- **What**: `vn::meshio` and `vn::brepio` stay libraries of the built-in formats they implement (`MeshFormat`'s
  closed table with `MeshLoader` / `MeshExporter`; `BrepFormat` and its loaders): no registration, no process-wide
  state, no plugin code inside them. A format a plugin adds is registered on the document model
  (`DocumentManager::registerFormat()`, 2.12); its reading and writing are the plugin's own API behind the format's
  `read` / `write` callbacks. A built-in format a product exposes is registered there too, by the product - a
  MeshStudio plugin registers the meshio formats for the `mesh` type, RobotStudio registers its `.rsdev` /
  `.rscell` packages for `device` / `scene`.
- **Why**: `G13` - parsing and writing belong to whoever implements them; `G1` - one registration point for a type's
  formats (the format registry) instead of a second registry beside it in a loader library (`meshio-brepio-design.md`
  D10); `G11` - a built-in tool library must not carry process-wide plugin state nobody owns.
- **Boundary**: a format whose content is its own model (not the target type's content) is a document type of its
  own (`DocumentTypeRegistration` + `Document`), not a format of another type. A foreign format for the `model`
  type reads and writes through the one payload the type owner publishes (`meshstudio::Kit`'s
  `MeshDocumentPayload`, the `read` payload and the `content` payload alike; `meshstudio.md` 2.20) - the type
  owner's document class stays private and appfw stays out of the SDK. `meshio`'s closed
  table remains the one vocabulary of the built-in mesh formats (`meshio-brepio-design.md` §1).

### 2.12 A document format is a registered codec of a document type (G1, G4, G5, G9, G13)

- **What**: `DocumentManager::registerFormat(DocumentFormatRegistration)` registers one serialization format of one
  registered document type:

  | Field | Meaning |
  | --- | --- |
  | `type_id` | the type whose documents the format reads and writes |
  | `name` | a stable format name, unique within the type (`stl`, `rsdev`, `acme.xyz`) |
  | `extensions` | FILE-MEDIUM hints without the dot (`stl`, not `.stl`), most preferred first; unique across the whole manager (one suffix names one format in an application); may be empty (a format reached by its name - a memory payload or a non-`file` source - takes no part in the suffix table) |
  | `read` | optional, `std::function<std::unique_ptr<vn::Object>(const DocumentSource&, vn::progress::ProgressRange)>`: reads the source into a payload a registered opener of the type accepts; null is a refusal (the callback states why in a log line) |
  | `write` | optional, `std::function<bool(const vn::Object& content, const DocumentSource&)>`: writes the type's content payload to the source; true when the source now holds it; runs on the application thread |

  A format is readable when `read` is set and writable when `write` is set - the capability is the callback's
  presence, with no second boolean to contradict it. The **content a writer receives is the type's content payload**
  (`DocumentTypeRegistration::content`, `2.7`): the framework obtains it from the document and hands it to `write`,
  so a format never sees a `Document` and never needs the type's document class. Lookups:
  - `formats(type_id)` answers `std::vector<DocumentFormatInfo>` in registration order;
  - `findFormat(type_id, name)` and `formatForExtension(type_id, extension)` answer `std::optional<DocumentFormatInfo>`
    (ASCII case-insensitive on the suffix; a single leading `.` is accepted); the type-scoped `formatForExtension()`
    is the SAVE-AS selector (the document's type is known there);
  - `formatForExtension(extension)` and `readerForExtension(extension)` (without a type id) answer the format claiming
    the suffix across EVERY registered type - the file-first open selector, unambiguous because registration refuses
    a suffix another type claims;
  - `readerForFormat(type_id, name)` and `readerForExtension(type_id, extension)` answer
    `std::optional<DocumentFormatReader>` - the readable codec value (`type_id`, `name`, `read`) a `LongRunning`
    command carries to a worker; a suffix-less format is reached by its name (`readerForFormat()`), never through
    the suffix table; 
  - `DocumentFormatInfo` is the registry's metadata record: `type_id`, `name`, `extensions`, `owner`, `can_read`,
    `can_write` - it carries no callback, so a listing cannot call a codec behind the manager's back.
  `registerFormat()` refuses (logged) an empty or unregistered `type_id`, an empty `name` or one already registered
  for the type, a suffix that is empty or carries a dot, `:`, white space or a path separator, a suffix repeated within
  the registration or already belonging to another format of ANY registered type (the app-wide suffix table), a
  registration with neither callback, and a writable format (`write` set) whose type registered no `content` callback; the owner
  is `Application::registrationOwner()`; `types_changed` fires after a successful registration (the type's derived
  save facts may have changed); there is no unregister (as for types and openers - a format callback must stay valid
  for the process lifetime). `Document` gains `format()` - the name of the format its bytes are in, empty for a
  created or payload-built document - beside `source()`; the manager records source and format on the document and
  clears dirty through `Document::markSaved()` (`2.6`).

- **Opening**: `openFormat(type_id, format, source, progress)` looks the format up (must be readable), runs
  `read(source, progress)` -> payload, opens the payload through the registered openers as `open(payload)` does (the
  type's opener builds the document and applies its acceptance rule), records `source` and `format` on the document
  before `opened` fires, and returns it (borrowed; does not touch `current`). `openFormatPayload(const
  DocumentFormatReader& reader, const DocumentSource& source, std::unique_ptr<vn::Object> payload)` is the install
  half of that for a read that ran on a worker: it takes the codec value the read ran from, records the reader's
  `type_id` and `name` (through `Document::recordOrigin()`) and restricts the openers to that type, so the payload
  and its recorded format stay tied to one identity. Both refuse an invalid `DocumentSource` (see
  `DocumentSource::valid()`), as `saveAs()` does. `read` is worker-safe and takes a value source plus the progress
  range.

- **Opening through the ordinary Open flow** - the framework owns it once, and the file flow (`DocumentFileFlow`,
  in appfw beside the `file` scheme's source helpers) is the one resolver of the file scheme. It reads the registry
  at call time in TWO SCOPES: app-wide (`openFilters(documents)` = every readable format with a file suffix in
  registry order, `readerForSource(documents, source)` = the suffix through the app-wide `readerForExtension()`,
  `readableSuffixText(documents)`) for the file-first open door, and per type (`openFilters(documents, type_id)`,
  `readerForSource(documents, type_id, source)`, and the named-format `openFilters(documents, type_id, format)`) for
  a caller that already named the type; `readerForOpen(documents,
  source, type_id, format)` is the ONE open-request ladder over both scopes (a named format first - within its type,
  any scheme, suffix not read - otherwise the file suffix; a recorded format that no longer answers a readable codec
  does not fall back to the suffix); `saveFilters(type_id, recorded_format)` (the writable formats with a file suffix,
  the recorded format first when it is one of them),
  `writableFormatForPath(type_id, path)` (the picked path's suffix -> the writable format it names, or nullopt) and
  `writableSuffixText()` stay type-scoped. A `FileFilter` is one `{ label = format name, extensions = format
  extensions }` group; a scope with none has no file open flow.
  - One shell command, `open_document` (`type` optional, `input` optional `Source`, `format` optional String, named
    only), is the open door. THE SUFFIX IS ONLY THE FILE-MEDIUM SELECTOR, never a format's identity, so how the
    format is chosen is the file flow's one ladder (`readerForOpen(documents, source, type_id, format)`):
    1. `format` names the codec (with `type`, because a format name is unique within its type): the suffix is not
       read and the source's scheme is handed to the format's `read` - the door for an in-memory or other non-`file`
       source and for a suffix-less format.
    2. Otherwise a `file` source's suffix selects the format: within `type` when it was named, app-wide when it was
       not (the suffix table is unique in the manager, so the answer is unambiguous).
    With no `input` the command asks through `UserIO::askSourceAsync(prompt, SourceReadOptions{ filters,
    require_existing = true })` (`appfw-userio.md` F3) with the same scope's filters - the named format's own
    suffixes, the type's readable file formats, or every type's; with `input` it uses that source. While the prompt
    waits the command marks its progress surface waiting (`OperationProgress::waiting()`), so the status bar shows
    no bar or cancel for the prompt; the read phase after it runs with the normal two-stage scale and observes
    cancellation at the reader's checkpoints. A type with no readable format having a file suffix (or no readable
    file format anywhere, with no `type` named) is refused ("the 'model' type has no file format"); so is `format`
    without `type` and an unknown format name.
  - A source that does not resolve is refused with a sentence: a non-`file` scheme names the scheme ("the open flow
    opens file sources, not 'ftp'") and says to name the type and format (`--format`), and a suffix no readable
    format claims names the readable suffixes ("no readable format for '.xyz' (readable: .stl, .obj)").
  - The command is `LongRunning`: `read` runs on a worker (`runOnWorker()` inside `workerStage()` of the command's
    one scale), `openFormatPayload()` + `setCurrent()` run on the application thread in `installStage()`, and it
    outputs `document` (the title) and `type` (the type id). A cancelled run leaves the open set unchanged.
  - The format's `read` is the party that accepts or refuses a scheme; `open_document` passes the source as it
    is.
  - A payload already in memory (no source, no format) is opened through `DocumentManager::open(payload)` by the
    code that owns it; a readable format with no suffix list and a non-`file` scheme are reached through
    `openFormat()` (or `open_document` with `type` + `format`) (`N15`), never by guessing a format; the
    source-to-format resolution of another scheme belongs to the medium provider when it exists (`9.2`).
  - Surfaces use the same flow and the same resolver: `FilePages`'s Open page is ONE entry ("Open…", bound to
    `open_document` with no fixed values) whenever `openFilters(documents)` is non-empty, and the shell's
    `OpenDocumentForm` (registered for `open_document` in a GUI host) presents the file picker itself with the
    app-wide filters and answers `{input: "file:<path>"}` - the suffix then selects the type and format;
    `RecentDocuments::reopenFor()` answers the entry's `{type_id, source, format}` for a type with `can_open`, and the
    shell's Recent page lists a row only when `readerForOpen(type_id, source, format)` answers a reader, dispatching
    `{type, format (when recorded), input: sourceText(source)}`; launched files and a CLI dispatch it with both
    values (`open_document type=mesh input=file:<path>`), and the CLI/script form `open_document
    input=file:<path>` leaves the type to the suffix. No product writes an open command; the product's formats are
    the door.

- **Saving**: `save(document)` checks `canSave(document)` (recorded format is writable, source is valid), asks the
  type's `content` callback for the content payload (null -> refusal), calls the recorded format's `write(content,
  source)`, and on success calls `Document::markSaved()`; `saveAs(document, source, format)` does the same
  through the named writable format of the document's type and on success records `source` + `format` through
  `Document::recordOrigin()`, calls `markSaved()`, and fires `saved_as`; failure changes nothing and fires nothing
  (`2.6`). `DocumentTypeInfo.can_open`, `can_save` and `.save_extensions` are
  derived from the formats: `can_open` = some format is readable; `can_save` = some format is writable;
  `save_extensions` = the extensions of the writable formats in registration order.

- **Why**: `G9` - a plugin adds a format by registering it, with no edit to a loader library, a product command, the
  shell or the type; `G1` - one home for "how are this type's bytes read and written" (the format registry), one door
  for the payload-to-document conversion (the opener), one for the document-to-payload conversion (`content`), one
  list for the picker (`formats()` at call time); `G5` - reading and writing a type's files stay inside its owner (or
  the plugin that registered the format), the framework carries no content type; `G4` - what `read` and `write` take
  and answer is stated in appfw's own vocabulary (`DocumentSource`, `vn::Object` payload, `DocumentSource` +
  content payload).

- **Boundary**:
  - **Content stays the type owner's**: the framework never learns a content type. `read` returns a payload a
    registered opener of the type accepts (a format never constructs a `Document`); `write` receives the type's
    content payload, never the document. A format for a type its author does not own uses the payloads the type
    owner publishes for both directions: MeshStudio publishes `MeshDocumentPayload` in `meshstudio::Kit`
    (`meshstudio.md` 2.20) - its `read` payloads and its `content` payload are that one type - so a foreign plugin
    writes a `mesh` document without knowing `MeshDocument` and without appfw entering the SDK.
  - **Threads**: `read` is worker-safe (a value source, a payload result, no manager or document state); `write` runs
    on the application thread, because the content payload comes from the document (callbacks touch no manager
    state), and is not handed out as a value - `save()` / `saveAs()` run it between the type's `content` callback
    and the origin record + `Document::markSaved()`. `openFormat()` runs `read` on its caller's thread; a UI path
    takes `readerFor*()` to a worker and calls `openFormatPayload(reader, ...)` with the same reader value back on
    the application thread. A background save is not part of this design - the trigger is a format that must write
    off the application thread, which would need `write` to take an immutable content value.
  - **One registry**: no format registry lives in a loader library (`meshio-brepio-design.md` D10) or in a product.
  - **A format is not a storage medium**: the source stays opaque; a suffix is a hint the file flow reads through
    `isFileSource()` / `fileSourcePath()`, never something the document model parses out of a source.
  - **Failure**: a null payload / a `false` write is a refusal; the callback states the reason in a log line, the
    manager logs the refusal, and the command reports its own sentence. `save()` / `saveAs()` leave source, format
    and dirty untouched on failure; `openFormat()` returns nullptr and leaves the open set, `current` and the
    events untouched.

- **Price**: `G10` - one value type per role (`DocumentFormatRegistration`, `DocumentFormatInfo`,
  `DocumentFormatReader`), five lookups and six verbs (`4.1`) and the derived facts on the type record; `G14` - the
  format entry lives in the document model, the codecs live where the format is implemented.

Per-open read parameters of a format (declaration, runtime defaults provider, prompt and canonical value carrier)
are in `appfw-format-read-parameters.md`; that contract extends the format registry and open flow above.

### 2.13 A document stays alive through the event dispatch a handler closes it in (G4, G10)

- **What**: `DocumentManager` defers the destruction of a document closed from inside one of its event dispatches
  (`opened`, `current_changed`, `saved_as`, `closed`) until the outermost dispatch ends; every remaining handler of
  that dispatch still reads a valid document. A close from outside dispatch still destroys on return. `setCurrent()`
  reports `false` when a `current_changed` handler closed the selected document (or selected another), instead of
  claiming the selection that no longer exists.
- **Why**: `DocumentEventArgs` carries a borrowed pointer, the contract promises the document is readable during the
  event, and a handler closing the document it was just told about is an explicitly supported case (`create()` /
  `open()` return null after it). Without deferral the first handler's `close()` destroyed the object while the
  signal loop went on to the next handler with a dangling pointer (`G4`, `G10`).
- **Boundary**: only destruction is deferred, not removal: the document leaves `documents()` and `current()` at once,
  `closed` fires once with the same order as a close outside an event, and a later handler that asks the manager for
  the document finds it gone. The deferral queue is drained at the outermost dispatch; a close from a destructor or a
  handler invoked outside dispatch is not deferred.

### 2.14 The window title is the current document's title beside the application name (G1, G4, G12)

- **What**: `MainWindow` owns the composition rule: its title is `Application::appInfo().name` when no document title
  is set, and `<document title> — <application name>` when one is (`MainWindow::setDocumentTitle()` /
  `MainWindow::documentTitle()`). `CentralDocumentHost` derives the presented title from
  `DocumentManager::current()->title()` in its one sync path (`current_changed`, construction, `setFloating`) and
  re-reads it on `saved_as`, so opening, switching, closing and a title that follows a save-as update the main
  window title without product code. Tabs and floating windows re-read the same `Document::title()` source; the
  document type remains the one owner of "what this document is called" (file name for a file-opened document,
  document name for a created one). The document model keeps the medium-neutral `source()` as the location fact;
  a consumer that needs a file path derives it with `fileSourcePath()` (`2.8`), never a second path field on
  `Document`.
- **Why**: the title bar, the tab strip and a floating window are three presentations of one document identity; if
  each derived a name, one would show a stale path or a product-specific label (`G1`, `G12`). The application name
  stays the one `appInfo().name` fact (`appfw-app-info.md` 2.4), and the document title stays the type's
  `Document::title()` (`G4`). The host already owns the current-document derivation loop, so moving the title into
  the same sync keeps it in step with the selected tab and the shown view.
- **Boundary**: `MainWindow` formats the title and owns no document knowledge; `CentralDocumentHost` selects the
  current document and calls the window setter, never composing display text itself. A custom document host sets
  the document title itself, and an empty title restores the application name. The title shows no side facts such
  as the dirty flag; those stay in the document's own surfaces until a consumer states their presentation. The
  title is re-read on `current_changed` and `saved_as` only: a type whose title changes for another reason
  announces it through no framework event yet (`G8`).

### 2.15 The current view is announced after the host has synced it (G1, G4, G11)

- **What**: `CentralDocumentHost` exposes `Event<CentralDocumentHost, CurrentViewEventArgs> currentViewChanged`
  (`CurrentViewEventArgs::view()` returns the view borrowed, `nullptr` when there is none). It emits once per actual
  change of the host's current view identity, from the one sync path after `syncToCurrentDocument()` has resolved
  (and lazily created) the view, deactivated the previous view, activated the new one and assigned its own
  `current_view`; the event therefore always carries the view `currentView()` answers. It fires on `current_changed`
  when the view identity changes and on the host's `closed`-driven replacement switch; it does not fire before a
  subscriber can exist (the constructor's initial sync establishes the view and `currentView()` answers it), and it
  does not fire on `saved_as`, on content changes, or when floating/docking keeps the same current view. The event is
  not replayed: a consumer connects and reads `currentView()` once for the initial state. A view handed out is valid
  until its document closes (`closed`); closing the current document produces `current_changed(nullptr)` and this
  event with null before `closed` destroys the view, so a consumer that releases its view connections on every
  announcement never holds a destroyed view.
- **Why**: `G1`, `G4` - the host already derives the current view in one place; a status surface or panel that follows
  the current document needs that derived answer, not a second walk of the layout or a `findView()` call that
  depends on being subscribed after the host's `current_changed` handler. The lazy view creation is exactly what
  makes handler order observable: a subscriber connected before the host sees `current_changed` before the view
  exists, and `appfw-status-bar.md`'s registered items (including framework-owned ones created in
  `GuiApplication::createWindows()`) can connect before the host is built. One announcement after the sync removes
  that order contract (`G11`); the no-replay rule plus one initial read removes the opposite order assumption for a
  subscriber built after the host.
- **Boundary**: the host still owns view creation and activation; the event is a notification, not a request. It
  carries no selection/domain state and does not change `Widgets`/headless behaviour (a headless host has no
  `CentralDocumentHost`). Producers of view state keep their own signals; consumers rebind on the announced view.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Document semantics | `Document` is pure data + lifetime; `DocumentManager` holds the set, the current one and the events | landed |
| F2 | Type registration | `registerType()` states a type's identity, creation declaration and optional content callback (document -> payload); a duplicate or an invalid declaration is refused; the open door and the save facts come from the formats (F10) | landed |
| F3 | Opening | `open(payload)` routes by the payload's C++ type | landed |
| F4 | Saving | `DocumentManager::save()` writes the document back through its recorded format at its recorded source | landed (F10) |
| F5 | The view layer | `DocumentView` + the registry + the central host (tab bar, floating windows, current-document window title) | landed |
| F6 | Type metadata / panel | `DocumentTypeInfo` is the registered type's fact snapshot; opener facts come from `DocumentManager::openers()`; `DocumentManagerDialog` lists both | landed |
| F7 | Content document | `ContentDocument`: dirty flag + `changed` + `commitChange` / `adoptContent` (+ the `markSaved()` override with F10) for an in-memory editable type | landed |
| F8 | Saving as | `save_document_as` offers the type's writable file formats as the dialog's named type list, resolves the picked path's suffix to a writable format and calls `saveAs()`, which records source + format only on success | landed (F10) |
| F9 | Source text and the Source parameter | `sourceText()` / `sourceFromText()`, `CommandParameterKind::Source`, `UserIO::askSourceAsync()` (the file picker as the base implementation) | landed |
| F10 | Document formats | a format registered per document type carries its codec (`read` source -> payload; `write` content payload -> source) and file-suffix hints; the readable formats are the type's open door (`can_open`), the writable ones its save facts; the framework's `open_document` flow and the save-as dialog offer them | landed (2026-12-22, plugin ABI 47u) |
| F11 | Current-view announcement | `CentralDocumentHost::currentViewChanged` fires once after the host syncs a changed current view, carrying the synced view or null; not replayed (consumers read `currentView()` once) | landed |

### 3.1.1 F1 Document semantics

- **Behaviour**: `Document` has `typeId/title/isDirty/canClose` + `source()` / `format()` and the protected `markSaved()` hook (F10); `DocumentManager` has `create`/`open`/`close`/`current`, `findByTitleOrTypeId()` (title first, returning every match) and the five events.
- **Constraints** (C1): `create` does not touch `current`; `setCurrent` accepts only a document this manager owns; no event when the value does not change. A document closed inside an event dispatch stays alive until the outermost dispatch ends (`2.13`, `N1`); `setCurrent` answers false when a handler closed or replaced the selected document.
- **Requirements** (R1): `close(doc)` asks the close gate, then `canClose()`, then - only when that refused - the
  application's close question; a refusal returns its `CloseResult` and leaves the set and `current` alone (the gate
  and the question are the application's composition, see `appfw-close-and-quit.md` `F1`, `F8`).
- **Acceptance** (T1): `tests/test_appfw/DocumentTest.cpp`.
- **Caveat** (N1): a closing document leaves the set before the event fires; the object is still alive during the event; `currentChanged(null)` comes before `closed`.

### 3.1.2 F2 Type registration

- **Behaviour**: `registerType(DocumentTypeRegistration)` registers one type per id; the registration carries its
  identity (`type_id`, `display_name`, `description`, `icon`), what a new one may be told (`creation`), and its
  optional content callback `content` (document -> payload, F10). `types_changed` fires after the type enters the
  registry. The registration states no open door and no save facts: `DocumentTypeInfo.can_open`, `can_save` and
  `save_extensions` derive from the formats (F10).
- **Constraints** (C2): a duplicate is refused; an empty id is refused; a creation declaration the framework's
  declaration rule rejects (C11 of `appfw-command-arguments.md`) is refused at registration. A creation value the
  declaration does not state, a value of the wrong kind and a missing required value are refused by `create()` with
  the sentence (`C9`).
- **Requirements** (R2): a factory whose document reports a `typeId()` that differs from the registration ⇒ nullptr
  plus a warning. The factory receives the canonical values (defaults filled), never the caller's raw set (R9).
- **Acceptance** (T2): the registration / duplicate-registration cases in `tests/test_appfw/DocumentTest.cpp`; the
  format-registration rules are `DocumentFormatTest.FormatRegistrationRules`; `ATypeDeclaresWhatANewOneMayBeTold`,
  `CreationValuesThatDoNotFitAreRefusedWithASentence`, `AnInvalidCreationDeclarationIsRefusedAtRegistration`,
  `TheTypeRegistryAnnouncesANewType` remain.
- **Caveat** (N2): registration must happen in the plugin's `load()`; the manager exists before plugins load.

### 3.1.3 F3 Opening

- **Behaviour**: `open(payload)` takes a `rptr<const Object>` only; the key is `payload->getType()`; the opener is found by the payload's type.
- **Constraints** (C3): the payload derives from `Object` and has its own `desc()`; the framework does not interpret, copy or hold the payload object.
- **Requirements** (R3): most specific first → `refine` score → `priority` → registration order; with nobody accepting, nullptr plus a warning.
- **Acceptance** (T3): `AnOpenerBuildsADocumentFromAPayload…`, `TheFrameworkDoesNotCopyAPayload`.
- **Caveat** (N3): a temporary payload needs a local variable first so its address can be taken; `open()` only considers the openers registered when it starts.

### 3.1.4 F4 Saving

- **Behaviour**: `DocumentManager::canSave(document)` is true when `document.format()` names a writable format of the
  document's type and `document.source()` is valid; `DocumentManager::save(document)` writes the document back
  through the recorded format at the recorded source: the type's `content` callback turns the document into its
  content payload, the format's `write` writes it to the source, and on success the document's dirty flag is cleared
  (`Document::markSaved()`); a document with no format, no source or no `content` callback cannot save. A successful
  `saveAs()` fires `saved_as` after `recordOrigin()` and `markSaved()`; a failed one changes nothing and fires
  nothing. `Document` has no save virtuals: the type owns content and close policy, a format owns writing (`2.6`, `2.12`).
- **Constraints** (C4, C13): `DocumentSource` is a value type `{scheme, address}` and is not derived from; "no
  source" is an empty value; its one text spelling is `scheme:address`, split at the first colon (`2.9`); the format
  registry is the one home of read/write.
- **Requirements** (R4, R15): `core` knows nothing about `Vfs`; the framework drives save through the type's
  `content` callback and the format's `write`; a storage medium is not a document-type fact (`2.8`).
- **Acceptance** (T4): the save / source cases in `DocumentTest` (the manager verbs).
- **Caveat** (N4): a failed write states its reason in a log line and the command reports its own sentence; a
  format's interface may use `io::Result` / `IoError` for its own reasons.

### 3.1.5 F5 The view layer

- **Behaviour**: `gui::DocumentView` (a thin `Control` wrapper + `document()` + `content()` + `activate()` / `deactivate()`); `DocumentViewRegistry` (type_id → factory, one per type); `gui::CentralDocumentHost`.
  The host gives each open document one tab (order = the order of opening or dragging, and the bar is hidden when there is only one); `setFloating()` moves the page widget into a top-level window of its own, and `setFloating(..., false)` takes it back.
  **The places that show something have one source**: `DocumentManager::current()` ⇒ the selected tab / the central content / the view that is `activate()`d / the main window title `<document title> — <application name>`, all derived in one place, `syncToCurrentDocument()`, and the titles re-read on `saved_as`. The central area is either the current document's page or an explanation page (no current document / the current document is in its own window / the type has no view), and it never shows a non-current document's page. The tab's context menu offers float / dock / close, and all three are only requests to the manager.
  After the current document closes, the host requests the successor tab in `closed` (a non-empty `QTabBar` cannot express "nothing selected", so this is the only way to keep the two in step).
  The host ADOPTS its window when it installs into that window's central slot, so `MainWindow::centralDocumentHost()` answers the host itself (nil before adoption) instead of casting the docking layout at every call site (`2.7`).
  A page that moves between the tab stack and its floating window is detached while hidden (`6.7` below): Qt hides a
  visible widget as part of `setParent()`, so the page is never mapped as a top-level one (the black box of
  `appfw-dock-panels.md` 2.9 comes from a path that shows the detached widget); the gate requires every observed detach
  to have happened while hidden.
- **Constraints** (C5, C7): a view is instantiated per document; `content()` is what goes into the central area; 2D and 3D both return themselves; a document never enters the docking tree of DockingPanes.
- **Requirements** (R5, R7): the host owns the view objects and the floating windows, the container owns the page widgets; the tab selection and `DocumentManager`'s current are decided by the manager alone (both sides are "requests", and it selects back).
- **Acceptance** (T5): `tests/test_gui/DocumentViewTest.cpp` (17 cases, including tabs / floating / activation / invariants / a refused close / the successor after a close / theme following / the page-move gate).
- **Caveat** (N5, N6, N7, N8): the central area is a single slot and `setCentralWidget()` reparents; put a container in it, install it once and switch pages inside; the central area never shows a non-current document.

### 3.1.6 F6 Type metadata / panel

- **Behaviour**: `DocumentTypeInfo` (type_id / display_name / description / icon / owner / can_create / can_open /
  can_save / save_extensions / creation; `can_open` derives from the readable formats) is the record `typeInfo()`
  builds on demand from the registration and `formats(type_id)` (declared facts plus `owner`, `can_create` and the
  derived capability); `DocumentManager::openers()` lists the opener registrations
  as `DocumentOpenerInfo` (type_id / payload_type / priority) separately. The panel
  `gui::DocumentManagerDialog` shows both lists, plus the `app_shell` commands: `show_document_types` (a read-only
  panel), `switch_document` (switch by title or type id, refusing an ambiguity) and `close_document` (close the
  dispatch target once its own execution has ended, so the gate answers about other work; the command declares
  `CommandFlags::TopLevelOnly`, because only a top-level execution is ordered against its chain; see
  `appfw-close-and-quit.md` `F3`).
- **Constraints** (C6): a type has no enable / disable switch; the owner comes from `Application::registrationOwner()`.
- **Requirements** (R6): the panel shows "creatable / can open / can save / file suffix hints" truthfully and
  pretends nothing; opener payload names come from `openers()`, not from `DocumentTypeInfo`.
- **Acceptance** (T6): `DocumentManagerDialogTest`.
- **Caveat** (N6): a dock panel is a live instance the plugin registers with the window's `DockPanelManager`
  (`createPanel` / `addPanel`, keyed by its id); there is no document-type → panel declaration, so the panel
  follows the current document itself.

### 3.1.7 F7 Content document

- **Behaviour**: `ContentDocument` declares `changed` (a `Signal<ContentDocument&>`), a final `isDirty()` reading one
  flag, and the verbs `commitChange()` (public virtual) and `adoptContent()` (protected); it overrides the protected
  `Document::markSaved()` hook to clear its dirty flag without announcing (F10).
  `ContentDocument` itself is abstract: `typeId()` and `title()` stay the type's.
- **Constraints** (C8): exactly one `commitChange()` per committed edit; `adoptContent()` is "content equals its
  source", never an edit; `markSaved()` announces nothing.
- **Requirements** (R8): a type that derives facts from its content overrides `commitChange()`, recomputes, then calls
  `ContentDocument::commitChange()`.
- **Acceptance** (T7): `tests/test_appfw/ContentDocumentTest.cpp`.
- **Caveat** (N9): `changed` carries the DOCUMENT (the base type), not a diff; a subscriber that needs the typed
  document casts, and the two products' documents publish through this one signal.

### 3.1.8 F8 Saving as

- **Behaviour**: `DocumentManager::saveAs(document, source, format)` writes the document's content payload through
  the named writable format of its type to `source` and, only on success, records `source` and `format` (through
  `Document::recordOrigin()`), clears the dirty flag (`Document::markSaved()`) and fires `saved_as`; failure leaves
  all three untouched and announces nothing. `DocumentTypeInfo.save_extensions` /
  `can_save` derive from the type's formats (`2.6`, `2.12`). `app_shell`'s `save_document_as` is the FILE-MEDIUM
  flow: candidates are the type's writable formats with a non-empty suffix list
  (`DocumentFileFlow::saveFilters()`); none -> `NotApplicable`. Its ONE
  `UserIO::askFileAsync()` call carries `filters` (`appfw-userio.md` F3): one `FileFilter { label = format name,
  extensions = format extensions }` per candidate, the document's recorded format first when it is a candidate, with
  `require_existing = false` and `suggestedFileName(title, first-filter.extensions)` as the suggestion. The picked
  path's suffix is the one selector: it resolves through `DocumentFileFlow::writableFormatForPath()` and must name a
  writable format (the dialog appends the selected type's preferred suffix when the user typed none; a console user
  types the suffix); a suffix that names no writable format - including none - is a `Failed` result naming the
  writable formats' suffixes before anything is written. The resolved format's name goes to
  `saveAs(..., fileSource(path), name)`; a refused write leaves the source and dirty flag unchanged. A successful
  save-as fires `DocumentManager::saved_as`; `RecentDocuments` records the document from that event (`appfw-recent.md`
  2.3).
- **Constraints** (C10): a save-as changes the source, the format and the dirty flag ONLY on a successful write. An
  empty `save_extensions` means "no file suffix hint for a local-file picker" - never "no restriction" and not the
  save capability (`can_save` is the derived capability). A writable format with no suffix list is not offered by the
  file save-as flow.
- **Requirements** (R10, R15, R17): the writable formats' extensions are the picker's named filters; the spelling
  matches `CommandParameter::extensions` and `UserIO::FileReadOptions::extensions`; the picked path's suffix names
  the format.
- **Acceptance** (T8): `ASaveAsRecordsTheNewSourceAndThenSaveWritesThere`, `AFailedSaveAsKeepsTheSourceItAlreadyHad`,
  `AFileSourceRoundTripsThePathsUtf8Text` and `ATypeWithNoSaveFormatOffersNothingToSaveAs` in
  `tests/test_appfw/DocumentTest.cpp` and the save-as dialog/format suite in `tests/test_gui/SaveDocumentAsFormatTest.cpp`.
- **Caveat** (N10): the question is not a declared parameter, so a script cannot hand the path in: the ask is a
  `UserIO` read inside the command, which a console answers by prompting and a non-interactive host refuses
  (Cancelled). `save_document_as` grows a path parameter set when a scripting front end exists.

### 3.1.9 F9 Source text and the Source parameter

- **Behaviour**: `sourceText(source)` answers the canonical `scheme:address` text (empty for an invalid source or a
  scheme containing `:`), `sourceFromText(text)` splits at the first colon into the scheme and the address and
  answers `std::nullopt` when the text has no colon or the scheme is empty. `CommandParameterKind::Source` makes a
  declared parameter a source text: both converters require a text `sourceFromText()` accepts; `parameterExpectation()`
  words it `source`; the generated prompt reads it through `UserIO::askSourceAsync(prompt, SourceReadOptions)` whose
  base implementation uses the local file picker (`askFileAsync()`, with `extensions` / `require_existing`) and wraps
  the answer with `fileSource()`. `DocumentManagerDialog` shows a document's source with `sourceText()`;
  the shell's `open_document` declares `type` (optional `String`), `input` (optional `Source`) and `format` (optional
  `String`, named only), takes `sourceFromText()` of `input` when given and asks through `askSourceAsync()`
  otherwise; the shell's Recent page spells `sourceText(entry.source)` into the `input` value; a CLI call spells
  the source (`open_document type=mesh input=file:<path>`), and a launched file wraps its path with `fileSource()`
  before `sourceText()` sends it. Without a named `format` the command resolves the request through
  `DocumentFileFlow::readerForOpen()` (a `file` source by its suffix); a non-`file` source needs `type` + `format`.
- **Constraints** (C11, C12): a source text is parsed at the first colon only; the address is the remainder verbatim;
  the conversion refuses a text with no scheme, and the canonical text refuses a scheme containing `:`; `Source`
  never replaces `File` / `Directory` for a real local path (`File` stays for a path a command reads or writes;
  `Source` is for a location a document came from).
- **Requirements** (R12, R13): `sourceFromText(sourceText(source)) == source` for every valid source whose scheme has
  no `:`; `sourceText(sourceFromText(text))` answers the input text when it is canonical; reopening a recent entry
  preserves its scheme; a `Source` parameter's prompt is `askSourceAsync()` (base implementation = local file picker +
  `fileSource`).
- **Acceptance** (T10): `DocumentTest.ASourceHasOneCanonicalTextSpelling` (round-trip of `file:C:\...` and a scheme
  with a colon address), `CommandArgumentsManagerTest.ASourceParameterTakesOnlyCanonicalSourceText` (the `Source`
  converter refuses a text with no scheme and an empty scheme; a Windows path parses as scheme `C`),
  `OpenDocumentTest.*` (command suite: a raw path and a non-file scheme are refused),
  `RecentDocumentsTest.ReopeningIsTheTypesRegisteredOpenCommand` (an `ftp` entry's source keeps the `ftp:` scheme;
  the reopen carries `{type_id, source, format}` and the Recent page lists only a row the file flow resolves),
  `UserIOPromptTest.ASourceParameterPromptsThroughAskSourceAsync` (the prompt calls `askSourceAsync` on the
  base implementation), `DocumentManagerDialogTest.ListsWhatIsRegisteredAndWhatIsOpen` (shows `scheme:address`).
- **Caveat** (N11): a Windows path is NOT a source (`C:\dir\a.stl` parses scheme `C`); every producer must build
  `fileSource(path)` / `sourceText(...)`. A CLI or script handing a raw path to an open command gets a refusal; it
  spells `file:<path>`.

### 3.1.10 F10 Document formats

- **Behaviour**: `DocumentManager::registerFormat(DocumentFormatRegistration)` registers `{ type_id, name,
  extensions, read, write }` for a registered document type; `formats(type_id)`, `findFormat(type_id, name)` and
  `formatForExtension(type_id, extension)` answer `DocumentFormatInfo`; `formatForExtension(extension)` and
  `readerForExtension(extension)` answer them across EVERY type (the file-first open selector, unambiguous because a
  suffix is unique in the manager); `readerForFormat()` / `readerForExtension()` answer the readable codec value
  `DocumentFormatReader`. `DocumentTypeRegistration::content` turns a document into the type's content payload;
  `Document::format()` answers the format name the document's bytes are in; the manager records `source` + `format`
  through `Document::recordOrigin()` on `openFormat()` / `openFormatPayload()` (before `opened` fires) and after a
  successful `saveAs()`. `openFormat(type_id, format, source, progress)` runs the format's `read` (source -> payload)
  on the caller's thread, opens the payload through the registered openers, and returns the document;
  `openFormatPayload(reader, source, payload)` is the install half for a read that ran on a worker, taking the
  `DocumentFormatReader` value the read ran from (the payload and the recorded format stay tied to one identity). The
  type's open door is its readable formats (`DocumentTypeInfo.can_open`): the file flow (`DocumentFileFlow`, in appfw
  beside the `file` scheme's source helpers) reads the registry at call time for `openFilters(documents)` (every
  readable format with a file suffix: the file-first open prompt's filters and the Open page's one entry),
  `openFilters(documents, type_id)` (one type), `readerForSource(documents, source)` (a `file` source's path suffix
  -> the app-wide readable format, carrying its type id) / `readerForSource(documents, type_id, source)`,
  `readerForOpen(documents, source, type_id, format)` (the one open-request ladder: a named format first, else the
  file suffix, with no suffix fallback for a named format that does not resolve), `saveFilters()` (the writable
  formats with a file suffix, the recorded format first), `writableFormatForPath()` (a picked path's suffix -> a
  writable format, or nullopt), and `readableSuffixText()` / `writableSuffixText()` (the suffixes joined for a
  refusal sentence). The framework's one open flow is the shell command `open_document` (`type` optional, `input`
  optional, `format` optional named only), whose format selector is that ladder: a named `format` (with `type`)
  names the codec and skips the suffix (any scheme - a memory or other non-`file` source - is the format's `read`
  to judge); otherwise a `file` source's suffix selects the format, within `type` when named and app-wide when not.
  It asks with `SourceReadOptions.filters` of the same scope, runs the reader on a worker, installs through
  `openFormatPayload(reader, ...)` and selects the document; `FilePages`'s Open page is ONE entry bound to
  `open_document` with no values (the shell's `OpenDocumentForm` presents the file picker with the app-wide filters
  and answers `{input: "file:<path>"}`), and `RecentDocuments::reopenFor()` answers `{type_id, source, format}` for
  the shell's Recent page, which lists a row only when `readerForOpen()` answers a reader and dispatches `{type,
  format (when recorded), input}`. `canSave()` / `save()` /
  `saveAs()` drive saving; `save_document_as` passes `saveFilters()` as `FileReadOptions.filters` and resolves the
  picked path through `writableFormatForPath()` (suffix rules in `F8`). `DocumentTypeInfo.can_open` / `can_save` /
  `save_extensions` derive from the formats; `types_changed` fires after a successful `registerFormat()`.
  `open_entry` / `DocumentOpenEntry` are removed.
- **Constraints** (C13, C14, C15, C16): one format registry - in the document model - is the only home of a type's
  formats; a format's `read` returns a payload the type's opener accepts (a format never builds a `Document`); the
  `write` receives the type's content payload, never the `Document`; `read` is worker-safe and `write` runs on the
  application thread (neither touches manager or document state); the manager's verbs run on the application thread.
  The open picker's filters, the Open page's entry, the Recent page's rows and the open-request resolution
  (`readerForOpen()`) come from the file flow at call time, never from a static suffix list on a command or a type;
  a suffix is a file-medium hint only (the format's identity is `(type_id, name)`; a suffix-less format is absent
  from the file flow and reached by its name); the save-as dialog's filters are the writable formats and the picked
  path's suffix names the format (`writableFormatForPath()`).
- **Requirements** (R11, R14, R16, R17): registration refuses an unregistered or empty type, an empty or duplicate
  name, an empty, dotted or duplicate suffix, and a suffix another type already claims, a format with neither
  callback and a `write` whose type has no `content` callback; open refuses an unknown or unreadable format, a
  failed read and a payload no opener accepts, and does not touch `current`; a source the file flow cannot resolve is
  refused with a sentence (unknown suffix: the readable suffixes; non-`file` scheme: the scheme and the `--format`
  remedy); save-as offers the writable formats and resolves the suffix as `F8` states.
- **Acceptance** (T11-T18): `DocumentFormatTest` and `DocumentFileFlowTest` (`test_appfw`) for the registry, the
  manager verbs and the file flow; `OpenDocumentTest` / `OpenDocumentFormTest` / `SaveDocumentAsFormatTest` /
  `FilePagesTest` / `RecentPageTest` (`test_gui`) for the shell flows.
- **Caveat** (N12, N13, N14, N15): a document built from a payload (no format) can only save through a save-as naming
  a writable format; a format's `read` returns a payload, not a document; a format's `write` receives the type's
  content payload, not the document; a suffix-less format and a non-file scheme are reached through `openFormat()`
  or `open_document` with `type` + `format`, not the suffix flow; a recent entry whose recorded format no longer
  answers a readable codec is not offered (no suffix fallback) - opening the file again records its current format.

### 3.1.11 F11 Current-view announcement

- **Behaviour**: `CentralDocumentHost::currentViewChanged` (`Event<CentralDocumentHost, CurrentViewEventArgs>`,
  `view()` borrowed or null) is emitted from the host's one sync path after the current view has been resolved, the
  previous view deactivated, the new view activated and the host's `current_view` assigned. It fires for document
  open/switch/close/replacement when the view identity changes, carries the new view borrowed (null when none), and
  stays silent for `saved_as`, content changes, floating/docking with an unchanged view and the constructor's
  initial sync. The event is not replayed: a consumer connects and reads `currentView()` once for the initial state.
  A subscriber can immediately bind the announced view's own signals and read its current state. Closing the
  current document announces null from `current_changed(nullptr)` before `closed` destroys the view.
- **Constraints** (C5, C7): one event per actual view switch; borrowed pointer; no state or selection knowledge in
  the host; the announced view always equals `currentView()`.
- **Requirements** (R18): a consumer of the current view does not depend on subscription order relative to the
  host's `current_changed` handler and never receives a view before it exists; it reads `currentView()` once after
  connecting because the event does not replay an already-synced view.
- **Acceptance** (T20): `DocumentViewTest.CurrentViewChangeIsAnnouncedAfterTheViewIsSynced`.
- **Caveat** (N17): the announced view is borrowed and dies with its document's `closed`; a subscriber disconnects
  its view connections on the next announcement or before deleting its widget, and must read `currentView()` for
  the initial state (the constructor's sync emits no event).

## 4. Public Interface

### 4.1 core

| Interface | Contract | Note |
| --- | --- | --- |
| `Document` | `typeId/title/isDirty/canClose` + `source()` / `format()`; protected virtual `markSaved()` | pure data + lifetime; `format()` is the name of the format its bytes are in (empty for a created / payload-built document); the manager records a manager-established origin through one private `recordOrigin()`, and `markSaved()` is its hook after a successful write and the origin record (the default does nothing; `ContentDocument` overrides it to clear its dirty flag without announcing) (`2.12`) |
| `suggestedFileName()` | a title + a type's formats -> the name a save-as picker starts with | free function beside `fileSource()` / `fileSourcePath()` (`2.6`) |
| `fileSource` / `fileSourcePath` / `isFileSource` | the `file` scheme's one vocabulary: `{u8"file", <the path's UTF-8 text>}`, the path back, and "is this a file source?" | so two products cannot disagree about what a file source holds (`2.8`) |
| `DocumentFileFlow` | the `file` scheme's flow over the format registry: app-wide `openFilters(documents)`, `readerForSource(documents, source)`, `readableSuffixText(documents)`; per type `openFilters(documents, type_id)`, named format `openFilters(documents, type_id, format)`, `readerForSource(documents, type_id, source)`, `saveFilters`, `writableFormatForPath`, `readableSuffixText(type_id)`, `writableSuffixText`; the open-request ladder `readerForOpen(documents, source, type_id, format)`; `suffixOf` | the one resolver the shell's open flow, the Recent page, a reloader and a product's close question share; reads the registry at call time (`2.12`); `readerForOpen()` is the file-first open door (suffix uniqueness makes the app-wide answer unambiguous) and never falls back to the suffix for a named format |
| `sourceText` / `sourceFromText` | the canonical `scheme:address` text of a source and the inverse (`nullopt` without a scheme) | free functions beside `fileSource` (`2.9`) |
| `DocumentTypeInfo` | `type_id/display_name/description/icon/owner/can_create/can_open/can_save/save_extensions/creation` | the record `typeInfo()` builds on demand from the registration and `formats(type_id)`; `can_open`, `can_save` and `save_extensions` derive from the formats (`2.7`); `open_entry` is removed (`F10`) | <!-- drift-ok --> |
| `DocumentOpenerInfo` | one opener registration's type, payload type name and priority | returned by `DocumentManager::openers()`; `source_scheme` is removed (`2.7`) |
| `CommandParameterKind::Source` | a declared parameter whose value is canonical source text | converts through `sourceFromText()`; prompted with `askSourceAsync()` (`2.10`) |
| `ContentDocument` | `changed` + final `isDirty()` + `commitChange` / `adoptContent`; protected `markSaved()` override | an editable type's base; its `markSaved()` override clears the dirty flag without announcing (`markClean()` is gone); close stays the type's |
| `DocumentManager::registerType` | one type per id, with its creation declaration and optional `content` (document -> payload); the open door and the save facts are derived from the formats (`F10`) | a duplicate / empty id / invalid creation declaration is refused |
| `DocumentManager::typeInfo` | looks one registered type up | `std::optional<DocumentTypeInfo>`; nullopt when unregistered |
| `DocumentManager::create(DocumentCreation)` | create through the type's declaration; the values are checked and defaults filled | `CreationResult {document, reason}`; does not touch `current` |
| `DocumentManager::create/open/close/current` | the set and the current document | the events are in §5 |
| `DocumentManager::findByTitleOrTypeId` | look up the open set by title (first) or type id | returns every match; an empty text or no match gives an empty result |
| `DocumentManager::registerOpener<Payload>` | register by payload type | `DocumentOpenerRegistration` (no `source_scheme`) |
| `DocumentManager::openers` | lists the opener registrations | `std::vector<DocumentOpenerInfo>` in registration order |
| `DocumentFormatRegistration` | `{ type_id, name, extensions, read_parameters, read_defaults, read, write }`: one serialization format of one document type (`2.12`, `appfw-format-read-parameters.md` 2.1-2.2) | `read`: `std::unique_ptr<vn::Object>(const DocumentSource&, const CommandArguments& canonical_values, vn::progress::ProgressRange)`, worker-safe, null = refusal; `read_parameters` / `read_defaults` declare optional per-open parameters and their application-thread runtime defaults; `write`: `bool(const vn::Object& content, const DocumentSource&)`, application thread; readable when `read` is set, writable when `write` is set | <!-- drift-ok --> |
| `DocumentFormatInfo` | the registry's record of one format: `type_id`, `name`, `extensions`, `owner`, `can_read`, `can_write` | returned by `formats()` / `findFormat()` / `formatForExtension()` (both scopes); carries no callback (`2.12`) | <!-- drift-ok --> |
| `DocumentFormatReader` | the readable codec value: `type_id`, `name`, `read_parameters`, `read_defaults`, `read` | returned by `readerForFormat()` / `readerForExtension()` (both scopes); run `read` on a worker with canonical read values, hand this value with the payload to `openFormatPayload()` (`2.12`, `appfw-format-read-parameters.md` 2.3) | <!-- drift-ok --> |
| `DocumentReadPreparation` / `DocumentReadResolution` | prepared effective read-parameter declaration (`declaration`) and canonical read values (`values`) / refusal sentences | prepared on the application thread and resolved through one invocation validator (`appfw-format-read-parameters.md` F2) |
| `DocumentManager::registerFormat` | `bool registerFormat(const DocumentFormatRegistration&)`: registers one format of a registered type; `types_changed` fires | refuses an unknown type, an empty or duplicate name, a suffix that is empty or carries a dot, `:`, white space or a path separator, a suffix repeated within the registration or claimed by another format of any type (the app-wide suffix table), neither callback and a `write` whose type has no `content` callback | <!-- drift-ok --> |
| `DocumentManager::formats` / `findFormat` / `formatForExtension` | `std::vector<DocumentFormatInfo> formats(const String& type_id) const`; `std::optional<DocumentFormatInfo> findFormat(const String& type_id, const String& name) const`; `std::optional<DocumentFormatInfo> formatForExtension(const String& type_id, const String& extension) const`; `std::optional<DocumentFormatInfo> formatForExtension(const String& extension) const` (app-wide) | registration order; suffix ASCII case-insensitive, a leading `.` accepted; the app-wide overload is the file-first open selector (`2.12`) | <!-- drift-ok --> |
| `DocumentManager::readerForFormat` / `readerForExtension` | `std::optional<DocumentFormatReader> readerForFormat(const String& type_id, const String& name) const`; `std::optional<DocumentFormatReader> readerForExtension(const String& type_id, const String& extension) const`; `std::optional<DocumentFormatReader> readerForExtension(const String& extension) const` (app-wide) | nullopt for unknown or non-readable; a suffix-less format is reached by its name (`2.12`) | <!-- drift-ok --> |
| `DocumentManager::openFormat` / `openFormatPayload` | `rptr<Document> openFormat(const String& type_id, const String& format, const DocumentSource& source, vn::progress::ProgressRange progress = {})`; `rptr<Document> openFormat(const String& type_id, const String& format, const DocumentSource& source, const CommandArguments& supplied_read_values, vn::progress::ProgressRange progress = {})`; `rptr<Document> openFormatPayload(const DocumentFormatReader& reader, const DocumentSource& source, std::unique_ptr<vn::Object> payload)` | prepare/resolve read parameters (defaults or explicit) -> read -> payload -> opener -> document, recording source + format before `opened`; never prompts; does not touch `current`; the payload form is the application-thread install half and takes the reader the read ran from (`2.12`, `appfw-format-read-parameters.md` 2.5) | <!-- drift-ok --> |
| `DocumentManager::prepareReadParameters` / `resolveReadValues` | prepare the effective declaration with runtime defaults; resolve a supplied token or typed carrier into canonical `CommandArguments` | one snapshot and one validator for prompt and programmatic paths (`appfw-format-read-parameters.md` F2) | <!-- drift-ok --> |
| `DocumentManager::canSave` / `save` / `saveAs` | `bool canSave(const Document&) const`; `bool save(Document&)`; `bool saveAs(Document&, const DocumentSource& source, const String& format)` | `canSave` = recorded format writable and source valid; `save`/`saveAs` run the type's `content` callback and the format's `write`, record source + format (through `Document::recordOrigin()` on save-as), call `Document::markSaved()` only on success, and `saveAs` then fires `saved_as` (`2.6`) | <!-- drift-ok --> |
| `UserIO::askSourceAsync` / `SourceReadOptions` | asks for a source; the base implementation uses the local file picker and answers a `file:` source | the base UserIO seam a medium chooser overrides; `filters` / `extensions` / `require_existing` travel with the request (`2.10`) |
| `UserIO::FileFilter` | `{ label, extensions }`: a named suffix group of a `FileReadOptions` / `SourceReadOptions` prompt (`appfw-userio.md` F3); `extensions` holds at least one suffix | the prompt shows the filters as its type list in order (first = default); when non-empty their union is the accepted suffix set; a format with no file suffix contributes no filter | <!-- drift-ok --> |
| `opened/closed/current_changed/saved_as/types_changed` | events | application thread; `saved_as` fires after a successful `saveAs()` recorded the new source and format and called `markSaved()`; `types_changed` fires after a successful `registerType()` and after a successful `registerFormat()`; a document closed inside a dispatch stays alive until the outermost dispatch ends (`2.13`) |

### 4.2 gui

| Interface | Contract | Note |
| --- | --- | --- |
| `DocumentView` | `document()` / `content()` / `activate()` / `deactivate()` | instantiated per document |
| `DocumentViewRegistry` | type_id → factory | a duplicate / empty id / empty factory is refused |
| `CentralDocumentHost` | the central page container + the tab bar | one current, tab / central content / active view / window title agreeing; the contract is in the header |
| `CentralDocumentHost::currentViewChanged` | `Event<CentralDocumentHost, CurrentViewEventArgs>` whose `view()` carries the newly synced current view (borrowed, null when none) | emitted once after sync on an actual view change; not replayed — consumers read `currentView()` once after connecting and bind view signals on the announcement |
| `CurrentViewEventArgs` | `DocumentView* view() const`: the newly synced current view, borrowed, or `nullptr` when there is no current document / no view; valid only while the document stays open | emitted payload of `currentViewChanged` |
| `MainWindow::setDocumentTitle()` / `documentTitle()` | sets the document title this window presents, or clears it; the title is `<document title> — <application name>`, or the application name alone | non-virtual, source-compatible addition (`2.14`); `CentralDocumentHost` sets it from the current document |
| `MainWindow::centralDocumentHost()` | the host that adopted this window when it installed its central area, or null before | the one answer to "which host presents this window's documents"; `GuiApplication::centralDocumentHost()` answers the host the application built (the same object once installed), not the window's current state |
| `documentCount()` / `documentAt(i)` | a projection of the open set (one tab per document) | order = the order after opening or dragging |
| `isFloating(doc)` / `setFloating(doc, bool)` | float into its own top-level window / dock back into the central area | not docking: the window has no dock target |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | `create` does not touch `current`; `setCurrent` accepts only this manager's documents. |
| C2 | A type id is unique; an empty id and a creation declaration the framework's declaration rule rejects are refused at `registerType()`. A type declares no open door, no save facts and no format; its optional `content` callback (document -> payload) is the one content door a writer reads. |
| C3 | The payload derives from `Object` and has a `desc()`; the framework does not interpret, copy or hold it. |
| C4 | `DocumentSource` is a value type and is not derived from; no source = an empty value; its one text spelling is `scheme:address`, split at the first colon. |
| C5 | A view is instantiated per document; `content()` is what goes into the central area. |
| C6 | A type has no enable / disable switch; the owner comes from `registrationOwner()`. |
| C7 | A document never enters the docking tree of DockingPanes: its place is either a central-area tab or its own floating window. |
| C8 | A content document commits once per edit (`commitChange`), adopts only content equal to its source (`adoptContent`) and clears dirty after a save without announcing (its `markSaved()` override). |
| C9 | A document type's creation values are checked against its OWN declaration; the factory is only called with the canonical form, and a refusal names the parameter. |
| C10 | A save-as records the new source and format, and clears dirty, only on a successful write; a failed one leaves the source, the format and the dirty flag untouched. `can_save` and `save_extensions` are derived from the registered formats (`can_save` = a writable format exists; empty `save_extensions` = no file suffix hint to offer). |
| C11 | A source text is `scheme:address`: the scheme is non-empty and carries no `:`; `sourceText()` / `sourceFromText()` round-trip valid sources and reject what has no scheme. |
| C12 | No document-type fact names a storage medium: registration and `DocumentTypeInfo` carry no scheme or path; a scheme appears only in `DocumentSource` and in a medium provider. |
| C13 | One registry - `DocumentManager`'s formats - holds a type's formats: `DocumentTypeRegistration` states none and `Document` has no save or format virtuals. A registration is refused for an unregistered type, an empty or duplicate name, a suffix that is empty or carries a dot, `:`, white space or a path separator, a suffix repeated within the registration or claimed by another format of ANY type (one file suffix names one format in the manager), a format with neither `read` nor `write`, and a `write` whose type registered no `content` callback. A suffix is a file-medium hint only: the format's identity is `(type_id, name)` and a suffix-less format takes no part in the suffix table. |
| C14 | A format's `read` returns a payload a registered opener of the type accepts and never builds a `Document`; the opener is the only construction door; `write` receives the type's content payload (the `content` callback's result), never the `Document`. `read` is worker-safe and touches no manager or document state; `write` runs on the application thread, is never handed out as a value (only `save()` / `saveAs()` run it, between the type's `content` callback and the origin record + `Document::markSaved()`) and touches no manager state; the manager's format verbs run on the application thread. |
| C15 | The open door of a type is its readable formats: `DocumentTypeInfo.can_open` is derived, and the file flow (`DocumentFileFlow`) reads the registry at call time for the app-wide `openFilters(documents)` (every readable format with a file suffix: the file-first prompt's filters and the Open page's one entry), `readerForSource(documents, source)` (a `file` source's path suffix -> the readable format, carrying its type), `readableSuffixText(documents)` and the open-request ladder `readerForOpen(documents, source, type_id, format)` (a named format first, else the file suffix), and for the type-scoped `openFilters(documents, type_id)`, `readerForSource(documents, type_id, source)`, `saveFilters(type_id, recorded_format)` (writable formats with a file suffix, the recorded format first), `writableFormatForPath(type_id, path)` (a picked path's suffix -> a writable format) and the suffix texts - never a static list on a command or on a type. A type with no readable format having a file suffix has no file open flow: the Open page is absent (no file format anywhere) and `open_document` refuses it; a suffix-less readable format is reached by name (`readerForFormat()` / `open_document --type --format`). |
| C16 | One open request is resolved by the file flow's ladder (`readerForOpen()`): a named `format` (with `type`) selects the codec by name - no suffix is read, and the source's scheme is the format's `read` to judge (an in-memory or other non-`file` source, or a suffix-less format) - and a named format that no longer answers a readable codec resolves to nothing (no suffix fallback: the recorded format is how the document was opened); otherwise a `file` source's path suffix selects the format (`readerForSource()` -> `readerForExtension()`, type-scoped when `type` was named and app-wide otherwise). A suffix no readable format claims is refused naming the readable suffixes, and a non-`file` source without a named `format` is refused naming the scheme and saying to name the type and format. The save-as dialog's named filters are the writable formats; the picked path's suffix names the format (`writableFormatForPath()`), and a suffix that names no writable format - including none - is refused naming the writable suffixes. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | `close` asks the close gate, then `canClose()`; a refusal returns its `CloseResult` and leaves the set and `current` alone. |
| R2 | The `typeId()` a factory returns must match the registration. |
| R3 | Opener selection order: most specific first → refine → priority → registration order. |
| R4 | `core` knows nothing about `Vfs`; a save names no path or stream - the source is the document's record. |
| R5 | The host owns the view objects and the container owns the page widgets; `owns=false`. |
| R6 | The panel shows creatable / open-only truthfully. |
| R7 | The tab selection and `current` are decided by `DocumentManager` alone: both sides are only requests, and it selects the other back (no two truths). |
| R8 | A content type that derives facts from its content overrides `commitChange()`, recomputes them, then calls the base; `isDirty()` is not overridden. |
| R9 | A declaration and its values are one grammar: `checkArguments()` is the one check a typed command call and a document creation share. |
| R10 | A type's `save_extensions` is the extension list of its writable formats, spelled as `CommandParameter::extensions` / `UserIO::FileReadOptions::extensions` take it; `can_save` is derived (a writable format exists). |
| R11 | `DocumentTypeInfo` answers the type's single-source facts (`can_open`, `can_save` and the file hints derived from the formats); `DocumentManager::types_changed` fires once after a successful `registerType()` and after a successful `registerFormat()`. |
| R12 | `DocumentSource` has one canonical text spelling; the recent reopen and the document-manager panel both use `sourceText()`. |
| R13 | A `Source` parameter's value is canonical source text; its prompt is `UserIO::askSourceAsync()` and its base implementation is the local file picker producing a `file:` source. |
| R14 | A registered format is reachable by suffix (`formatForExtension()`, ASCII case-insensitive, a leading `.` accepted; type-scoped or app-wide for the file-first open door) and by `formats()` (registration order); `readerForFormat()` / `readerForExtension()` answer a readable codec value and nullopt for unknown or non-readable (a suffix-less format is reached by its name); a readable format opens through `openFormat()` / `openFormatPayload(reader, ...)` and a writable one writes through `save()` / `saveAs()`; opening records `source` + `format` through `Document::recordOrigin()` before `opened` fires and does not touch `current`. |
| R15 | `canSave(document)` is true exactly when `document.format()` names a writable format of its type and `document.source()` is valid; `save()` writes through that format at that source and refuses otherwise; `saveAs()` requires a writable format of the document's type; both call the type's `content` callback and the format's `write`, record source + format (save-as, through `Document::recordOrigin()`) and call `Document::markSaved()` only on a successful write; a successful `saveAs()` then fires `saved_as`, and a failed one fires nothing. |
| R16 | The ordinary open flow reaches a registered format: `open_document` (`type` optional, `input` optional, `format` optional named only) selects the format through `readerForOpen()` - a named `format` with `type` skips the suffix and hands the source to the format's `read` (any scheme), otherwise a `file` source's suffix resolves (app-wide when `type` is absent, type-scoped when it is named). It asks with `SourceReadOptions.filters = openFilters()` of the same scope (app-wide, one type, or the named format's suffixes), reads on a worker and installs through `openFormatPayload(reader, ...)`, and refuses a source it cannot resolve with a sentence (unknown suffix: the readable suffixes; non-`file` scheme without `format`: the scheme and the `--format` remedy); `FilePages`'s Open page is one file-first entry (`open_document` with no values), the shell's `OpenDocumentForm` presents the file picker with the app-wide filters, and the Recent page lists an entry only when `readerForOpen()` answers a reader (reopening with the entry's recorded `format`, when it has one). |
| R17 | `save_document_as` offers the type's writable formats as `FileReadOptions.filters` (the recorded format first), resolves the picked path with `writableFormatForPath()` and calls `saveAs()` with that format; an empty candidate list answers `NotApplicable`, and a suffix that names no writable format is refused before anything is written. |
| R18 | A view-following consumer reads `currentView()` once after connecting for the initial state (the event is not replayed) and then binds the current view from `CentralDocumentHost::currentViewChanged` after the host synced it; it never depends on being subscribed after the host's `DocumentManager::current_changed` handler and never receives an unbuilt view. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | A closing document leaves the set before the event fires; the object is still alive during it. A close requested from an event handler keeps the document alive until the outermost dispatch ends (`2.13`). |
| N2 | `Vfs` is borrowed and outlives the document; one instance is never touched by two threads at once. |
| N3 | A payload is valid only during `open()`; a document must not keep a pointer to it. |
| N4 | A view is instantiated per document; switching back reuses the same one and only closing destroys it. |
| N5 | The central area is a single slot that reparents; the container is installed once. |
| N6 | A floating window is not a dock pane: it has no dock target and cannot be dragged to an edge or an auto-hide strip; the only way back is the dock button / API / closing the document. |
| N7 | A page moves once between the tab (`QStackedWidget`) and the floating window: two parent windows exist, never both attached, and the page is detached while hidden - Qt hides a visible widget as part of `setParent()`, and the gate requires every observed top-level transition to have happened while hidden (`appfw-dock-panels.md` 2.9). |
| N8 | The central area always shows the current document's page or the explanation page; the tab selection, `current()` and the central content never disagree. Activating a floating window is only a `setCurrent()` request. After the current document closes, the host requests the successor tab to become current (closing a non-current document leaves `current` alone). |
| N9 | `ContentDocument::changed` carries the document as `ContentDocument&`; a typed subscriber casts to its own type, and no type adds a second change signal. |
| N10 | `save_document_as` asks through `UserIO` rather than a declared parameter: a console prompts, a non-interactive host answers Cancelled and writes nothing, and a script cannot pass the path until the command grows a parameter set. |
| N11 | A source is not a path: `C:\dir\a.stl` is a file path, not a source (it parses as scheme `C`); a source's canonical text always carries a non-empty, colon-free scheme, so a CLI open spells `file:<path>`. |
| N12 | `Document::format()` is empty for a created or payload-built document; such a document can only be saved through a save-as naming a writable format. A source's suffix is matched by the file flow (through `isFileSource()` / `fileSourcePath()`), never parsed out of `DocumentSource` by the document model (`2.8`, `2.12`). |
| N13 | A format's `read` returns a payload, not a document: the type's opener builds every document and applies the type's acceptance rule; a payload no opener accepts refuses the open (null + warning). |
| N14 | A format's `write` receives the type's content payload, never the `Document`; a registered writable format implies the type registered a `content` callback, and a `content` callback that returns nullptr refuses the save. |
| N15 | The file flow resolves an open request through `readerForOpen()` (a named format first, else a `file` source's path suffix - app-wide or type-scoped; `open_document`, the Recent page and the reloaders all ask it - `reload_document` with the document's recorded `format()`, so a document opened through an explicit format reloads through that codec, and a recorded format that no longer answers a readable codec resolves to nothing rather than falling back to the suffix). A readable format with no suffix list and a non-`file` scheme are reached by NAME - `openFormat()`, or `open_document` with `type` + `format` - never by guessing a format, and a payload already in memory (no source) is opened through `open(payload)`. |
| N16 | `write` is run only by the manager: `save()` / `saveAs()` run it on the application thread, between the type's `content` callback and the origin record + `Document::markSaved()`; no caller receives the write callback. |
| N17 | `CentralDocumentHost::currentViewChanged` fires at most once per actual current-view switch, always carries the view `currentView()` answers (null when none), is not emitted by the constructor's sync and is never replayed; its pointer is borrowed and valid only while the document is open; a current document's close announces null before `closed` destroys the view. |

## 6. Caveats and Traps

### 6.1 Payload lifetime

- How it fails: the document keeps a payload pointer, the payload is a temporary once `open()` returns → use-after-free.
- How to detect it: ASan; a `rptr<const Payload>` member inside a document.
- How to prevent it: the opener copies the pointer or handle it needs into the document or the source; bulk data goes into a payload field and a `shared_ptr` is copied.

### 6.2 Event order when a document closes

- How it fails: `closed` picks the next current document and the following `currentChanged` overwrites it.
- How to detect it: `currentChanged(null)` must come before `closed`.
- How to prevent it: implement the order of §3.1.1; the object is destroyed only after `close()` returns (or, when a
  handler closed it during a dispatch, after that dispatch ends - §2.13). This order is exactly what lets the host
  request the successor tab to become current inside `closed`, so the tab bar and the central area never disagree
  (§3.1.5, N8).

### 6.3 `Vfs` lifetime and threads

- How it fails: the `Vfs` is destroyed when the document closes, and the document's `save()` still needs it.
- How to detect it: `Vfs` is borrowed and has no internal lock.
- How to prevent it: the host closes the documents first and destroys the `Vfs` afterwards; one `Vfs` never crosses threads.

### 6.4 Floating = reparenting

- How it fails: assuming that moving a 3D page into a floating window means a new render session (and so calling `init()` again), or the opposite — that the widget can be moved without the native window being recreated.
- How to detect it: after the native window is recreated `RenderControl` goes back to `Pending` and then to `Presenting`; the session / device / pipeline do not change (`appfw-render-surface.md` F3/C3).
- How to prevent it: floating moves the page widget only and leaves the session alone; never create a `RenderControl` for floating.

### 6.5 Two "current"s

- How it fails: the tab bar remembers its own selection while the manager has another current, so one switch desynchronises them (and a command lands on the wrong document).
- How to detect it: `documentAt(strip->currentIndex()) == documents.current()` must hold after every operation.
- How to prevent it: a tab selection only calls `setCurrent()`, and `currentChanged` selects the tab back (`R7`); installing or removing a tab uses `QSignalBlocker` so Qt's "auto-select the first one" does not become a selection.

### 6.6 A floating document is not "still in the central area"

- How it fails: assuming floating only opens an extra window while the central area keeps showing its page — so the selected tab says A, the central area shows B, and the command target may be a third (`resolveCommandTarget()` takes the current view).
- How to detect it: with the current document floating, `shownContent()` is the explanation page and `currentView()` is still that document; after docking back, `shownContent()` is its page again.
- How to prevent it: ask `shownContent()` / `currentView()` for "what is on screen"; never infer it from a tab index or from "the page shown last time".

### 6.7 Moving a page detaches it

- How it fails: a page that is mapped while it is a top-level one dies unpainted when it is reparented again in the
  same turn - the black box of `appfw-dock-panels.md` 2.9. Moving a page always detaches it (`setParent(nullptr)`; Qt
  has no reparent in place).
- How to detect it: an application event filter recording `QEvent::ParentChange` where `isWindow()` holds,
  `parentWidget()` is null and the widget is not hidden
  (`DocumentViewTest.MovingAPageBetweenTabAndWindowNeverShowsItAsAWindow`, which also requires that at least one such
  detach was observed - an empty watch proves nothing).
- How to prevent it: a page move never SHOWS the page while it is parentless: `setParent(nullptr)` detaches it, and Qt
  hides a visible widget as part of that call, so the page is never mapped as a window. The gate observes every
  top-level transition and requires each to have happened while hidden - a future `show()` between the two parents
  fails it. (An explicit `hide()` before the detach is therefore not needed; measured on Qt 6 with the window on
  screen.)

### 6.8 A path is not a source

- How it fails: a bare Windows path handed to `sourceFromText()` parses its drive letter as the scheme (`C:\dir\a.stl`
  becomes scheme `C`), so a command opens the wrong source and an error names a scheme nobody meant; an open command
  that received a path from a `File` picker and an address-only reopen are the same defect from the two sides.
- How to detect it: a source text whose scheme is a drive letter; a recent entry whose `scheme` is empty; a command
  whose `Source` parameter receives a text with no colon.
- How to prevent it: build every source with `fileSource(path)` and pass `sourceText(source)`; `File` remains the kind
  for a path parameter; `Source`'s converters refuse a text with no scheme (C11, N11).

### 6.9 A format's read returns a payload, not a document

- How it fails: a format that constructs its own `Document` (a second constructor outside the opener) skips the type's
  acceptance rule and duplicates "how does content become this document" (`G1`); a plugin cannot build another
  type's document class anyway. The same mistake on the writing side is a format that casts the `Document` to the
  type's document class: it links a plugin-internal class, and the type owner's document stays a public surface for
  no reason.
- How to detect it: the type's opener stops running for that type; two code paths that build the same document; a
  format callback that mentions a document class.
- How to prevent it: `read` returns the payload the type's opener accepts, `write` receives the content payload the
  type's `content` callback produced (the type owner publishes both in its SDK; MeshStudio: `MeshDocumentPayload`),
  and `openFormat()` is the only caller that opens a payload.

### 6.10 A format registered later than the picker's list

- How it fails: a picker filter built once from a built-in loader table (or from a command's declared `extensions`,
  cached in `CommandInfo` at registration) misses a format a plugin registers afterwards; the file dialog hides the
  plugin's `.acme` files, and the user cannot pick them without typing a name.
- How to detect it: a picker filter that names suffixes the format registry does not know, or misses one it does.
- How to prevent it: the filters come from `formats(type_id)` at call time - the shell's `open_document`
  passes the readable formats as `SourceReadOptions.filters`, `save_document_as` passes the writable ones as
  `FileReadOptions.filters` - and neither a command nor a type declares a static suffix list.

## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | A `path` instead of `Vfs + virtual path` | Network, database and private formats cannot be expressed that way. | — |
| D2 | Deriving `DocumentSource` | Two kind hierarchies, lost value semantics, and the burden pushed onto every document type. | — |
| D3 | A `shared_ptr` for the payload | What is kept alive is the descriptor, not the `Vfs` or buffer it points at, and the framework does not know how long it should live. | — |
| D4 | A per-plugin owner | Add it when a real need appears. | — |
| D5 | A `dirtyChanged` event | A document type raises its own change event and the host subscribes to it. | — |
| D6 | `closeAll()` | Three lines of loop in the host, and the "partial failure" policy belongs to the host. | — |
| D7 | Keeping the last docked page in the central area while floating | It produces two "what is current"s: the tab selection, the central content and the command target each say something different; with an explanation page there is one answer (N8). | `../decisions/ADR-2026-10-28-central-area-shows-current-document.md` |
| D8 | A save-as declared as a command parameter (`path`) | The declaration is static, but the filter and the suggested name are per DOCUMENT TYPE: a declaration carrying one product's suffix would either offer the wrong format or none. The command asks with the type's own answer instead (N10). | `../decisions/ADR-2026-12-07-a-save-as-is-the-document-types-and-the-shell-asks.md` |
| D9 | `save()` returning a result carrying a sentence | It would change a published signature for a message the type already logs, and every existing type would have to move. The type logs the reason; the command reports the outcome (F8). | same |
| D10 | A document-host factory per application (a product supplies its own host) | No consumer: the GUI application builds the one default host and both products compose around it; a product that needs another document UI is the trigger to design that seam (`G8`). | — |
| D11 | A `can_save` derived from a non-empty `save_extensions` (the pre-refactor rule) | Makes a file suffix the definition of save capability and forces a non-file save to invent one (`G1`, `G4`). | `../decisions/ADR-2026-12-22-the-storage-medium-is-apart-from-the-type.md` |
| D12 | `open_command` + `open_argument` as two independent strings receiving a path | Allows a half-stated door and bakes a file path into the type contract; replaced by `DocumentOpenEntry` (source text) and then by the readable formats themselves as the open door (`2.7`, `2.12`). | same |
| D13 | `DocumentManager::openSource(DocumentSource)` + a provider registry now | No non-file medium consumer yet and a second open mechanism beside payloads (`G8`); trigger: the first non-file medium. | same |
| D14 | A `source` flag on a `String` parameter instead of `CommandParameterKind::Source` | The value has a grammar both converters must enforce, and the prompt belongs to the kind (the rule `appfw-command-arguments.md` D20 applied to `Reference`, which added only a prompt); `G1`, `G4`. | same |
| D15 | A format's `read` returning `std::unique_ptr<Document>` (the format builds the document) | A second construction door beside the opener: the type's acceptance rule could be skipped and a plugin cannot construct another type's document class; the payload keeps the opener the one door (`G1`). | `../decisions/ADR-2026-12-22-a-document-format-is-a-registered-codec.md` |
| D16 | Keeping `can_save` / `save_extensions` on `DocumentTypeRegistration` beside the formats | Two homes for one fact (a suffix list on the type and a format's extensions) that drift; `DocumentTypeInfo` derives both from the formats instead (`G1`, `G4`). | same |
| D17 | Keeping `Document::save()` / `saveAs()` / `saveExtensions()` virtuals on the type | A plugin-registered format would be unreachable through the save flows and the document type would still implement the format; the framework's verbs call the format's `write` (`G1`, `G9`). | same |
| D18 | A static list of formats on `DocumentTypeRegistration` (no registry) | A plugin could not add a format to a type it does not own; the registry lets any plugin register one for a registered type (`G9`). | same |
| D19 | A format registry inside a loader library (`vn::meshio`) | A built-in tool library would carry process-wide plugin state and force every format through its content type; the document model's registry is the one home (`G5`, `G11`, `G13`) - `meshio-brepio-design.md` D10. | same |
| D20 | A format's `write` receiving the `Document` (and running on a worker) | The document is an application-thread object: a worker write would read document state off its thread, and a type owner would have to publish its document class (or an appfw-aware accessor library) for a foreign format to reach content; the type's content payload keeps `write` off document state and the SDK appfw-free (`G10`, `G13`). | `../decisions/ADR-2026-12-22-a-document-format-is-a-registered-codec.md` |
| D21 | `read` / `write` callbacks inside the listing record (`DocumentFormatInfo`) | A listing or UI value would hold callables a caller could run behind the manager's back, skipping the source/format record and the opener; the metadata record (`DocumentFormatInfo`) and the codec value (`DocumentFormatReader`) are separate. | same |
| D22 | The open-door picker filter from a command's declared `extensions` | The declaration is cached at registration, so it can only state the product's built-in list and drifts from a format a plugin registers later; the framework's open flow builds the filters from `formats()` at call time (`C15`). | same |
| D23 | Save-as with no format list (the typed suffix is the only selector) | The user cannot choose among several writable formats without knowing their suffixes; the file dialog's named type filters (`FileFilter`) name the formats and the picked path's suffix still selects one (`R17`). | same |
| D24 | A document-to-content accessor published by the type owner (an appfw-aware library or the document class) for a foreign `write` | It puts appfw into the product SDK or links a plugin-internal class, and leaves `write` touching document state; the `content` callback in the type registration keeps the hand-off a payload the owner already publishes for `read`. | same |
| D25 | Each host deriving "can this document be saved in place" from `formats()` / `format()` / `source()` | The same rule in every command and close question (`G1`); `DocumentManager::canSave(document)` is the one answer. | same |
| D26 | Keeping `open_entry` (a command + argument) beside the formats, with a shell command that asks the source and then dispatches the type's open command | The open door is declared twice (a command binding and the formats) and a plugin format is reachable only if every product's open command follows the read/install recipe; the formats are the door and the framework's open flow is one command (`G1`, `G9`). | `../decisions/ADR-2026-12-22-a-document-format-is-a-registered-codec.md` |
| D27 | `UserIO::askChoiceAsync()` - a list prompt before the save-as file dialog | Two conversations where the file dialog's own type list is the standard single-dialog answer; it would add a prompt kind and a virtual to `UserIO` for one caller; the named filters carry the same information (`C16`). | same |
| D28 | A format prompt (or a single-format fallback) for a source with no file suffix | One source maps to one format by its suffix; asking would add a second conversation (the rejected `D27` shape) and guessing breaks a type with several suffix-less formats - those are opened by naming the format (`N15`). | `../decisions/ADR-2026-12-22-a-document-format-is-a-registered-codec.md` |
| D29 | Choosing a document type before picking a file (a per-type Open page / type picker) | The suffix is unique in the application, so it already names the format and its type; asking for the type first adds a step the user cannot answer better than the file picker, and it makes an in-memory source (no suffix, format named) look like a second kind of open. Rejected in favour of the file-first entry + last-resort type-first picker; a non-file source names `type` + `format` instead. | `../decisions/ADR-2026-12-23-file-first-open-and-an-explicit-format.md` |
| D30 | Reopening a recent entry by the file suffix when its recorded format no longer resolves (or not recording a format at all) | The recorded format is how the document's bytes were opened (a non-file source or a suffix-less format has no suffix to lean on); substituting another codec is a different request. An entry whose format no longer resolves is simply not listed until the user opens the file again (which records the current format), and an entry persisted without a format (older builds) still resolves by suffix. | `../decisions/ADR-2026-12-24-a-recent-entry-reopens-with-its-format.md` |
| D31 | Each save-as success path calls `RecentDocuments::remember()` itself (no manager event) | Every save-as implementation repeats the bookkeeping and a plugin calling `saveAs()` directly silently loses the entry (`G1`, `G5`, `G7`); the manager announces the established origin through `saved_as` and `RecentDocuments` listens. | `../decisions/ADR-2026-12-24-a-save-as-announces-its-origin.md` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | document semantics / event order / closing | `tests/test_appfw/DocumentTest.cpp` |
| T2 | type registration / duplicate / empty; creation validation | `tests/test_appfw/DocumentTest.cpp` (registration, duplicate and creation cases) |
| T3 | opener selection / no copy | `AnOpenerBuildsADocumentFromAPayload…`, `TheFrameworkDoesNotCopyAPayload` |
| T4 | saving / source | `DocumentTest.ADocumentWithoutAFormatCannotBeSaved`, `DocumentTest.ASaveAsRecordsTheNewSourceAndThenSaveWritesThere`, `DocumentTest.AFailedSaveAsKeepsTheSourceItAlreadyHad`, `DocumentTest.ASuccessfulSaveAsAnnouncesItsEstablishedOrigin`, `DocumentTest.ATypeWithNoSaveFormatOffersNothingToSaveAs` |
| T5 | the view layer / the central host / the current-document window title | `tests/test_gui/DocumentViewTest.cpp` (including `TheWindowTitleFollowsTheCurrentDocument`, `ASavedAsTitleChangeReachesTabsAndTheWindowTitle`), `MainWindowTest.TheWindowTitleComposesTheApplicationNameAndTheDocumentTitle` |
| T6 | the type metadata panel | `DocumentManagerDialogTest` |
| T7 | a content document: clean start, one commit = dirty + one announcement, adoption = clean + one announcement, a save = clean + silence | `tests/test_appfw/ContentDocumentTest.cpp` |
| T8 | saving as a new source, a refused save-as, the `saved_as` event and the recent entry it feeds, the file suffix hints, the `can_save` capability and the file-source spelling | `DocumentTest.ASaveAsRecordsTheNewSourceAndThenSaveWritesThere`, `DocumentTest.AFailedSaveAsKeepsTheSourceItAlreadyHad`, `DocumentTest.ASuccessfulSaveAsAnnouncesItsEstablishedOrigin`, `DocumentTest.ATypeWithNoSaveFormatOffersNothingToSaveAs`, `DocumentFormatTest.SaveFactsFollowTheFormats`, `RecentDocumentsTest.ASuccessfulSaveAsIsRecordedFromTheManagerEvent`, `SaveDocumentAsFormatTest.*` |
| T9 | moving a page between the tab stack and its floating window never maps it as a window | `DocumentViewTest.MovingAPageBetweenTabAndWindowNeverShowsItAsAWindow` |
| T10 | source text round-trip, the `Source` parameter kind and the source prompt | `DocumentTest.ASourceHasOneCanonicalTextSpelling`, `CommandArgumentsManagerTest.ASourceParameterTakesOnlyCanonicalSourceText`, `UserIOPromptTest.ASourceParameterPromptsThroughAskSourceAsync`, `RecentDocumentsTest.ReopeningIsTheTypesRegisteredOpenCommand`, `DocumentManagerDialogTest.ListsWhatIsRegisteredAndWhatIsOpen`, `OpenDocumentTest.*` |
| T11 | format registration: a valid format is listed and resolvable by suffix (case-insensitive, leading dot accepted); refused for an unknown type, an empty or duplicate name, an empty, dotted or duplicate suffix, a suffix another type already claims, neither callback and a `write` for a type with no `content` callback; `types_changed` fires; the app-wide suffix lookup names the owning type and a suffix-less format is reachable by its name only | `DocumentFormatTest.FormatRegistrationRules`, `DocumentFormatTest.FileSuffixLookupsSearchEveryType` |
| T12 | derived save facts: `DocumentTypeInfo.can_save` / `save_extensions` follow the writable formats (order, spelling, a suffix-less format excluded from the hints) | `DocumentFormatTest.SaveFactsFollowTheFormats` |
| T13 | open through a format: `openFormat()` / `openFormatPayload(reader, ...)` refuse an invalid source and record source + format before `opened`; a failed read, an unknown format, a reader naming no registered readable format and a payload with no opener answer null; `current` untouched; `readerForFormat()` / `readerForExtension()` answer a readable codec or nullopt | `DocumentFormatTest.OpeningAFormatRecordsItsSourceAndFormat` |
| T14 | save / save-as through a format: `canSave()` requires a recorded writable format and a valid source; `save()` / `saveAs()` run the type's `content` callback and the format's `write`, record source + format before `markSaved()` on save-as and call `Document::markSaved()` only on success; failure changes nothing; a `content` callback returning null refuses | `DocumentFormatTest.SavingThroughAFormatRecordsAndCleans` |
| T15 | a registered format reaches the ordinary open door: `open_document` selects the format by the ladder (a named `format` with `type` skips the suffix and hands any scheme to the format's `read`; otherwise a `file` source's suffix resolves type-scoped when `type` is named and app-wide when not), asks with `SourceReadOptions.filters = openFilters()` of the same scope, opens through the format, selects the document and outputs `document` / `type`; an unknown suffix is refused naming the readable suffixes and a non-`file` scheme without `format` names the scheme and the `--format` remedy; the Open page is one file-first entry bound to `open_document` with no values, the `OpenDocumentForm` presents the file picker with the app-wide filters and answers `--input file:<path>`, and the Recent page lists an entry only when `readerForOpen()` answers a reader (reopening with its recorded format) | `OpenDocumentTest.AReadableFormatReachesTheOpenCommandAndSelectsTheDocument`, `OpenDocumentTest.AFileSuffixAloneSelectsTheTypeAndFormat`, `OpenDocumentTest.ANamedFormatOpensASourceWithNoFileSuffix`, `OpenDocumentTest.AnUnknownSuffixANonFileSchemeAndATypeWithoutOpenFlowAreRefused`, `OpenDocumentFormTest.OffersEveryReadableFileFormatAndNoOther`, `OpenDocumentFormTest.ChoosingAFileAnswersItsCanonicalSourceText`, `FilePagesTest.OpenAndSavePagesAreBuiltFromTheTypeRegistry`, `RecentPageTest.OneItemPerReopenableEntryAndAnEmptyListIsNoPage`, `RecentPageTest.ARecordedFormatReopensASuffixlessEntryAndAStaleFormatIsNotOffered` |
| T16 | save-as dialog and suffix rules: `FileReadOptions.filters` = the writable formats (recorded format first); the picked path's suffix selects a writable format and calls `saveAs()`; a suffix that names no writable format - including none - is refused before any write; a suffix-less writable format is not offered | `SaveDocumentAsFormatTest.ThePromptListsTheWritableFormatsRecordedFirstAndTheChosenSuffixSelectsTheFormat`, `UserIOTest.FileFiltersCarryTheNamedTypes`, `SaveDocumentAsFormatTest.*` |
| T17 | the open door is a format fact: `DocumentTypeInfo.can_open` follows the readable formats and `open_entry` is gone from `DocumentTypeRegistration` | `DocumentFormatTest.CanOpenFollowsTheReadableFormats` |
| T18 | the file flow: app-wide and type-scoped open/save filters follow the readable/writable formats with a file suffix (recorded format first for a save; app-wide in registry order), the named-format filter carries only that format's suffixes, a `file` source or picked path resolves by its suffix (app-wide names the type, type-scoped guards it), `readerForOpen()` resolves one open request (named format first, any scheme; otherwise the file suffix; a named format that does not resolve does not fall back), and suffix texts name the same constraints | `DocumentFileFlowTest.FiltersFollowTheFormatsAndCapabilities`, `DocumentFileFlowTest.SourceAndPathResolutionUseTheFileSuffix`, `DocumentFileFlowTest.GlobalFiltersAndReaderFollowEveryType`, `DocumentFileFlowTest.ReaderForOpenPrefersANamedFormatAndOtherwiseReadsTheFileSuffix` |
| T19 | a document closed during an event dispatch stays alive for the rest of that dispatch; `setCurrent` reports false when a handler closed or replaced the selected document | `DocumentTest.ADocumentClosedDuringOpenedStaysAliveForTheRestOfTheDispatch`, `DocumentTest.ACurrentChangedHandlerClosingTheSelectedDocumentIsReported` |
| T20 | the host announces a changed current view once after syncing it (open, switch, close, replacement; silent for `saved_as`, unchanged floating state and initial construction), never replays it (the initial state is `currentView()`), announces null before `closed` destroys a closing current view, and a subscriber with no ordering assumption receives the resolved view or null | `DocumentViewTest.CurrentViewChangeIsAnnouncedAfterTheViewIsSynced` |

## 9. Status and Evolution

### 9.1 Current status

The core document model, opening and saving, the type metadata, the view layer and the central host are all in place.
Saving as a new file (2.6, F8) is in place too: the type states the formats a save of it writes and records a new
source only when the write succeeded, and `app_shell`'s `save_document_as` is the host half that asks.

The source-and-medium model (2.7-2.10, F2 / F6 / F8 / F9, `T10`) is in the tree: `DocumentSource` has one text
spelling, `DocumentTypeInfo` carries the type's facts derived from its formats, `DocumentManager::openers()` lists
opener registrations, and the `Source` parameter kind with `UserIO::askSourceAsync()` is the one parser and prompt
the shell's open flow uses. The readable formats are the type's open door (`2.12`); `open_entry` and the declared
`can_save` / `save_extensions` facts are gone, derived from the formats instead.

The document-format registry (2.12, F10) is in the tree (2026-12-22; the file flow and reader install revised in
plugin ABI 48u): a format is registered per type with its `read` / `write` codec and suffix hints; the shell's
`open_document` is the one open flow, the save-as dialog offers the writable formats, and the products
register their formats and content callbacks. `DocumentFileFlow` lives in appfw as the one resolver of the `file`
scheme beside `fileSource()` / `fileSourcePath()` / `isFileSource()`; `openFormatPayload()` takes the
`DocumentFormatReader` the read ran from. The per-open read parameters of a format landed on 2026-12-27 in plugin ABI 57u
(`appfw-format-read-parameters.md`): `DocumentFormatRegistration` declares `read_parameters` and an application-thread
`read_defaults` provider, `DocumentManager::prepareReadParameters()` / `resolveReadValues()` prepare a snapshot and
resolve canonical `CommandArguments`, and `open_document` asks interactive formats through the generated parameter
form.

The file-first open revision (2026-12-23) splits format identity from file suffix: suffixes are unique across the
manager (`registerFormat()` refuses a suffix another type claims), `DocumentManager` and `DocumentFileFlow` gain the
app-wide suffix lookups, `open_document` makes `type` optional and adds the named-only `format` (the door for a
suffix-less format and an in-memory/non-file source), `FilePages`'s Open page collapses to one "Open…" entry, and
the shell registers `OpenDocumentForm` (the file picker) for `open_document`.

The recent-format revision (2026-12-24, plugin ABI 50u) closes the loop between the open flow and the Recent page:
each recent entry records the format its document was opened with (`RecentDocument::format`, persisted, carried by
`RecentReopen`), `DocumentFileFlow::readerForOpen()` is the one open-request ladder both `open_document` and the
Recent page call, and a recorded format that no longer resolves is not replaced by the file suffix.

The review revision (2026-12-24, plugin ABI 51u) closes the identity and lifetime gaps around that model:
`DocumentManager::saved_as` announces the origin a successful `saveAs()` recorded, so `RecentDocuments` follows it
from the event instead of every caller repeating `remember(Document)` (`ADR-2026-12-24-a-save-as-announces-its-origin.md`);
a document closed inside an event dispatch stays alive until the outermost dispatch ends (`2.13`); `openFormat()` /
`openFormatPayload()` refuse an invalid source; the reloaders resolve the document's recorded format through
`readerForOpen()` and RobotStudio's `reload()` goes through the registered format's `read`; `DocumentFileFlow` carries
the named-format `openFilters(documents, type_id, format)`; and `create()` names a factory type-id mismatch in
`CreationResult.reason`.

### 9.2 Known gaps / backlog

- `MeshLoader::load()` / `loadMerged()` take a path or a stream and have no `Vfs` entry ⇒ a model file addressed as `Vfs` + virtual path cannot be read.
- The storage-medium provider seam (2.8) is not built: the only medium is `file`, and the file flow
  (`DocumentFileFlow`), the product format callbacks (including the reloaders that route through them) call
  `fileSourcePath()` directly. Trigger: the first
  non-file medium (FTP, HTTP, a cloud drive) or a type that must save without a file suffix. Then a provider
  registered by scheme reads and writes the bytes of a `DocumentSource`, `UserIO::askSourceAsync()` is the picker
  seam, and the type's format stops interpreting the scheme.
- The visual command parameter form (`gui::CommandParameterDialog`) prompts `File`/`Directory` with its own Qt file
  dialog and does not call `UserIO`; its `Source` row is therefore a second prompt site beside `askSourceAsync()` -
  when a non-file medium exists the form's Browse must ask the host's source chooser, not a file dialog.
- With no panel registry, a plugin can only build and mount a panel itself.
- Multiple windows are outside this design.
- The GUI application's document host cannot be replaced: it is built with the main window and a product composes
  around it (`D10`). The first product that needs another document UI is the trigger for that seam (`G8`).

### 9.3 Compatibility / migration

`DocumentSource` is a value type; a save names no path or stream (`2.6`); new code uses the interface of §4.
`fileSource()` / `fileSourcePath()` name the `file` scheme's one spelling.

The current-document window-title revision (2026-12-27) is source-compatible and keeps
`VN_APPFW_PLUGIN_ABI_VERSION` 52u: it adds the non-virtual `MainWindow::setDocumentTitle()` / `documentTitle()`
and has `CentralDocumentHost` derive the title from `Document::title()` on construction, `current_changed` and
`saved_as`; no class layout or vtable changes. The shell's document rows add `source` and file `path` fields in
`app-vntest-cli.md` (`documentRowShape()` / `documentRowValue()`), which is a command output schema change, not a
plugin ABI change.

The current-view announcement (2.15, F11) landed in `VN_APPFW_PLUGIN_ABI_VERSION` 53u together with the
`SelectionDomains` ability (`appfw-selection.md` 9.3). It adds `CentralDocumentHost::currentViewChanged`,
`CurrentViewEventArgs` and the host's emitted event to the gui SDK; `CentralDocumentHost` gains an event member and
new ABI surface, so every plugin is rebuilt.

The source-facts refactor changes the `DocumentTypeRegistration` and `DocumentTypeInfo` layouts, adds
`DocumentOpenerInfo` / `DocumentManager::openers()`, `sourceText()` / `sourceFromText()`,
`CommandParameterKind::Source` and `UserIO::askSourceAsync()` / `SourceReadOptions`, and removes `open_command`,
`open_argument`, `can_open`, `payload_types`, `source_schemes` and `DocumentOpenerRegistration::source_scheme`.
It landed as `VN_APPFW_PLUGIN_ABI_VERSION` 46u; every plugin is rebuilt.

The document-format registry (2.12, F10) landed 2026-12-22 as `VN_APPFW_PLUGIN_ABI_VERSION` 47u. It removes the save facts and
`open_entry` from `DocumentTypeRegistration` (they derive from or are the formats), removes `Document::save()` /
`saveAs()` / `saveExtensions()` (replaced by `DocumentManager::canSave()` / `save()` / `saveAs()` and by a format's
`write`), removes `DocumentOpenEntry`, adds `DocumentTypeRegistration::content`, `Document::format()` / `markSaved()`,
removes `ContentDocument::markClean()` (its act is the `markSaved()` override), adds `DocumentTypeInfo.can_open`, `DocumentFormatRegistration` / `DocumentFormatInfo` / `DocumentFormatReader`,
`DocumentManager::registerFormat()` / `formats()` / `findFormat()` / `formatForExtension()` / `readerForFormat()` /
`readerForExtension()` / `openFormat()` / `openFormatPayload()`, `UserIO::FileFilter` and the `filters` field of
`FileReadOptions` / `SourceReadOptions`, and derives `DocumentTypeInfo.can_open` / `can_save` / `save_extensions`
from the formats. `types_changed` also fires on `registerFormat()`. Every product registers its formats and its
content callback (MeshStudio: the meshio formats for `mesh`, `content` = `MeshDocumentPayload`; RobotStudio:
`.rsdev` / `.rscell` for `device` / `scene` with a content payload per type) and retires its open commands
(`open_mesh`, `open_device`, `open_scene`): the shell's `open_document` is the one open flow (its `input` is
an optional `Source`, so `type=<id> input=<source>` replaces the old command line), the file-flow module
(`DocumentFileFlow`) resolves `file` sources and builds the filters for both pages and both commands, `FilePages`'s
Open page listed the types with a file open flow and bound it with the type id (collapsed to one file-first entry by
  the 2026-12-23 revision below), `RecentDocuments::reopenFor()`
answers `{type_id, source}` (the shell's Recent page lists a row only when the resolver answers a reader and
dispatches `open_document`), and `save_document` / `save_document_as` and the close questions call the
manager's verbs (`save_document_as` passes `saveFilters()` as the picker's named filters, resolves the picked path's
suffix and records a success with `RecentDocuments::remember()`). The change alters `Document`'s vtable, `DocumentTypeRegistration`'s and
`DocumentTypeInfo`'s layouts, `RecentReopen`, `UserIO`'s option structs and the plugin ABI, so it is a plugin ABI
revision (47u) and every plugin is rebuilt.

The file-flow and reader-install revision landed the same day as `VN_APPFW_PLUGIN_ABI_VERSION` 48u.
`DocumentFileFlow` moves from `app_shell` into the appfw SDK (with `writableFormatForPath()`,
`readableSuffixText()` / `writableSuffixText()` and the shared `saveFilters()` the product close question now uses),
`isFileSource()` is added beside `fileSource()` / `fileSourcePath()`, and `DocumentManager::openFormatPayload()`
takes the `DocumentFormatReader` value instead of `type_id` + `format` (`openFormat()` / `openFormatPayload()`
return `rptr<Document>`). `Document` records a manager-established origin through one private `recordOrigin()`
before `markSaved()` runs. Every plugin and product is rebuilt.

The file-first open revision (2026-12-23) is SOURCE-COMPATIBLE for plugins and keeps `VN_APPFW_PLUGIN_ABI_VERSION`
49u: it adds non-virtual `DocumentManager` overloads (`formatForExtension(extension)`, `readerForExtension(extension)`),
static `DocumentFileFlow` functions (`openFilters(documents)`, `readerForSource(documents, source)`,
`readableSuffixText(documents)`), and moves `UserIO::filterGroupText()` to public; no class layout or vtable changes.
The rule it changes is behavioural: `registerFormat()` now refuses a suffix another type already claims (a product
that registered one suffix in two types is refused at load and logs the claimant), `open_document` makes `type`
optional and adds the named-only `format`, `FilePages`'s Open page is one entry, and the shell registers
`OpenDocumentForm`. A world built before the rule can be read after it - a suffixless format is unaffected, and a
file whose suffix two types claimed was already ambiguous; the second format is now refused rather than left to
registration order.

The recent-format revision (2026-12-24) is `VN_APPFW_PLUGIN_ABI_VERSION` 50u: `RecentDocument` and `RecentReopen`
gain `format` (a persisted record written before it is read back with an empty format, so it still reopens by the
file suffix), `RecentDocuments::remember(Document)` records `Document::format()`, and `DocumentFileFlow::readerForOpen()`
is added as a static function. The struct layouts changed, so every plugin is rebuilt.

The review revision (2026-12-24) is `VN_APPFW_PLUGIN_ABI_VERSION` 51u: `DocumentManager` gains the `saved_as` event
(its layout changed, so every plugin is rebuilt), `RecentDocuments` subscribes to it and the save-as callers drop
their `remember()` calls, and a document closed during an event dispatch is destroyed after the outermost dispatch.
`DocumentFileFlow` gains the named-format `openFilters(documents, type_id, format)` overload; `readerForOpen()` now
also resolves the reloaders' recorded format. `openFormat()` / `openFormatPayload()` refuse an invalid source and
`create()` reports a factory type-id mismatch in its sentence.

The format read-parameter mechanism (`appfw-format-read-parameters.md`, F1-F4) landed 2026-12-27 as
`VN_APPFW_PLUGIN_ABI_VERSION` 57u: `DocumentFormatRegistration` / `DocumentFormatReader` gain `read_parameters`,
`read_defaults` and the canonical `CommandArguments` read parameter; `DocumentReadPreparation` /
`DocumentReadResolution` and `DocumentManager::prepareReadParameters()` / `resolveReadValues()` are added; `openFormat()`
gains a supplied-read-values overload. The struct layouts and callback signatures changed, so every plugin is rebuilt;
formats without read parameters pass an ignored empty record and keep their behavior.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/Document.hpp`
- `src/fw/appfw/sdk/vine/appfw/DocumentFileFlow.hpp`
- `src/fw/appfw/sdk/vine/appfw/DocumentManager.hpp`
- `src/fw/appfw/sdk/vine/appfw/gui/DocumentView.hpp`
- `src/fw/appfw/sdk/vine/appfw/gui/CentralDocumentHost.hpp`
- `tests/test_appfw/DocumentTest.cpp`, `tests/test_gui/DocumentViewTest.cpp`

### 10.2 Documents and ADRs

- `appfw-render-view.md`
- `appfw-userio.md`
- `appfw-command-arguments.md`
- `../decisions/ADR-2026-12-22-the-storage-medium-is-apart-from-the-type.md`
- `../decisions/ADR-2026-12-22-a-document-format-is-a-registered-codec.md`
- `../decisions/ADR-2026-12-24-a-save-as-announces-its-origin.md`
- `../backlog/`

### 10.3 External material

- `src/base/iobase`'s `Vfs` / `Result` / `IoError`.
- The reference implementation in `src/apps/meshstudio/plugins/meshstudio/`.
