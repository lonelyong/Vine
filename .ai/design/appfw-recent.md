# Recent documents and the last directory

> **Status**: current
> **Last verified**: 2026-12-24
> **Scope**: the two "recent" services an `Application` owns - `RecentDocuments` (a product's recently opened documents and how each type is reopened) and `RecentDirectories` (the directory a product's file pickers open at) - the shell's Backstage "Recent" page built from the list, and the framework file pickers that resolve their start path through the service.
> **Sources**: `RecentDocuments.hpp`, `RecentDirectories.hpp`, `FileDialogDirectory.hpp`, `RecentPage.hpp`, `tests/test_appfw/RecentTest.cpp`, `tests/test_gui/RecentPageTest.cpp`.
> **Backlog**: none

## 1. Overview

### 1.1 Problem and background

A user opens the same mesh, device package or workcell again and again, and every file dialog of every product starts at
the process's default location. Both are mechanisms rather than product vocabulary: every product that opens files wants
them, and a product that keeps its own copy answers the same two questions twice - in one shared configuration file,
because every product of this tree uses `AppConfig::name = "Vine"` (`ProductIdentity.cpp`), so one `dataDirectory()` and
one `Vine.json` serve them all.

Two framework facts meet here. A document records its source as a value (`DocumentSource`: scheme + address), so a list
can outlive the documents it names. Opening a source from the framework's open flow is the document-format registry's
doing (`appfw-document-model.md` 2.12; the shell's `open_document` performs it,
`ADR-2026-12-22-a-document-format-is-a-registered-codec.md`), and it needs the entry's type and its whole
source, scheme included (`appfw-document-model.md` 2.7 / 2.9), or the row can do nothing.

### 1.2 Goals

- One service `RecentDocuments`: the product's recent documents, most recent first, deduplicated by source, bounded,
  persisted through `ConfigManager` and announced through `changed`.
- Recording is automatic (`DocumentManager::opened` and `DocumentManager::saved_as`) and complete (a successful
  save-as announces the source and format it established).
- Reopening is the type's open flow: the entry's type id, recorded format and canonical source (`scheme:address`) - with the document-format registry the shell's `open_document` receives them as `{type, input, format?}`.
- One service `RecentDirectories`: the directory the user last picked a file in - the one rule every framework file
  picker uses, and available to a product's own dialog.
- The shell (`app_shell`) contributes the Backstage "Recent" page; no product builds one.

### 1.3 Non-goals

- No recent-commands history: the command manager's execution history (`CommandManager::historyAt`) is another subject.
- No pruning of entries whose file disappeared: an entry that cannot be opened answers through the open command.
- No list of recent directories and no pinning: one directory - the most recent one (G8).
- No single-instance or launch behaviour: `meshstudio.md` 2.19 keeps a second launch a second process.

### 1.4 One-paragraph conclusion

**The framework owns the mechanism, the shell owns the page and the type's formats are the open door**: `RecentDocuments`
stores the entries it observes through `DocumentManager::opened` and `DocumentManager::saved_as` (source, type id,
recorded format and title), keeps them per product in the shared configuration, and turns an entry into
`RecentReopen { type_id, source, format }` when the type is registered and openable (`DocumentTypeInfo.can_open`);
`RecentDirectories` is the one place every file dialog starts from; and `app_shell` shows the list as ordinary
command items in a Backstage page that is rebuilt whenever the list changes, dispatching `open_document` with the
entry's type, recorded format and `sourceText(entry.source)` - a row is listed only when the file flow resolves the
request (`readerForOpen()`).

## 2. Design Points

### 2.1 Two services, one subject each (G1, G14)

- What: `RecentDocuments` answers "which documents did this product open recently, and how is each one reopened";
  `RecentDirectories` answers "where did the user pick a file last".
- Why: the two facts differ in subject (a document list vs one directory) and in reader (a Backstage page vs a file
  picker); one type holding both would be two owners in one object.
- Boundary: both are built by `Application::initialize()` after the configuration file is loaded and before any plugin
  load, and are reached through `Application::recentDocuments()` / `Application::recentDirectories()`.

### 2.2 The mechanism is the framework's; the open door is the type's formats (G2, G5, G7)

- What: `reopenFor(entry)` reads the entry's type through `DocumentManager::typeInfo()` and, when the type exists and
  has a readable format (`can_open`), answers a `RecentReopen { type_id, source, format }` - the type id, the whole
  source (`scheme:address`) and the recorded format (`RecentDocument::format`; empty for an entry that recorded none).
  The shell's `RecentPage` lists the row only when the file flow resolves that request to a readable format
  (`DocumentFileFlow::readerForOpen()`, `appfw-document-model.md` 2.12), and dispatches the framework's open flow,
  `open_document`, with `{type: type_id, format (when recorded), input: sourceText(source)}`.
- Why: the open door of a document type is its readable formats, so the service turns an entry into the facts the
  framework's open flow takes - the type, its recorded format and its canonical source text (`appfw-document-model.md`
  2.9, 2.12); no product command is named by the type registration or by the shell. The source is spelled with the
  one canonical text rule, so the scheme is never dropped; the recorded format is how the document's bytes were
  opened, so a suffix-less format or a non-`file` source reopens from the list without a suffix to lean on. A second
  medium's entries become reopenable when its provider owns that resolution (`appfw-document-model.md` 9.2).
- Boundary: a type with no readable format has no open door and its entries answer nothing; an entry whose recorded
  format is no longer readable (or whose source the flow cannot resolve) is not listed by the page; the command name
  (`open_document`) is the shell's (`app_shell`), not this service's; a surface that applies a
  `CommandPolicy` hides the whole Recent list when that command is hidden.

### 2.3 Recording comes from the manager's events (G1, G5)

- What: the service listens to `DocumentManager::opened` and `DocumentManager::saved_as` and records every document
  that carries a valid source (`RecentDocuments::remember(Document)` - source, type id, recorded format, title; a
  document without a source is ignored).
- Why: every path into the open set (the open flow, a payload opener) enters through `opened`, and every successful
  save-as enters through `saved_as` after the manager recorded the new origin; one listener covers both, so no command
  carries a "record me" line and no product or plugin can forget it (`G1`, `G5`).
- Boundary: `remember(Document)` remains the explicit verb for a host holding a document outside those events; a
  failed save-as fires nothing and changes no entry; `save()` keeps its origin and does not fire `saved_as`.

### 2.4 The list lives per product in the shared configuration (G14, G6)

- What: `RecentDocuments::configKey(product_id)` answers `files.recent.<product_id>` (`files.recent` for an empty id);
  `RecentDirectories::configKey(product_id)` answers `files.last_directory.<product_id>` (the same rule). The list is a
  string array of the configuration: one element per entry, a compact JSON object naming `scheme`, `address`, `type`,
  `format` and `title` (`format` is optional on read: a record written before it was recorded answers an empty
  format).
- Why: one shared `Vine.json` means an unscoped key would mix meshstudio's meshes with robotstudio's packages; the
  product-scoped key is the rule `PluginManager::productDisabledConfigKey` already sets. The configuration stores scalars
  and their arrays only, so a record is one self-describing text per element - a field a later build adds is read by
  name, not by position.
- Boundary: a VALUE key only, not a `ConfigItem` registration: the list is state, not a setting to edit in the
  `ConfigWindow` (the shape `plugins.disabled` has). An element that does not read back as a recorded entry is skipped
  with a warning; the rest of the list stays the user's history.

### 2.5 The shell builds the page; the entries are ordinary command items (G1, G12)

- What: `app_shell`'s `RecentPage` builds a Backstage page (`vine.backstage.recent`, provider `app_shell.recent`) with
  one `RibbonAction` per reopenable entry, placed after the page with role `Open` (`BackstagePlacement::after`), so the
  file surface reads New -> Open -> Recent -> Save.
- Why: an item bound to a command is the Backstage's one item vocabulary - its enabled state and tooltip follow the
  command manager, and choosing it closes the Backstage before the command runs (`appfw-backstage.md` 2.10). The shell
  owns the standard UI and the standard document vocabulary (`appfw-app-hosts.md` 2.17), so the page is the shell's.
- Boundary: an entry whose type is not registered, has no readable format, or whose open request the file flow
  cannot resolve (`readerForOpen()`), or the product's `CommandPolicy` hides `open_document`, is not offered
  - a row that reopens nothing is not an entry; a page left with no row is never added.

### 2.6 The page is rebuilt when the list changes (G1, G7)

- What: `RecentPage` connects to `RecentDocuments::changed`; remembering an entry, clearing the list and registering a
  document type or a readable format for it all fire it (`RecentDocuments` follows `DocumentManager::types_changed`
  for the last), and the page is withdrawn by its provider and rebuilt from the list as it is now.
- Why: the persisted list is loaded before a product plugin registers its types (the shell loads before the products),
  and documents are opened while the application runs - the page's rows are a projection of the list at one moment.
- Boundary: the withdrawal is `Backstage::removePages(provider)` with the page's own provider, so a rebuild touches no
  other shell page; the page's items are owned by `RecentPage` (the page never owns an item) and are released with it.

### 2.7 One rule for where a file dialog opens (G1, G4)

- What: `RecentDirectories::startPath(suggested)`: a suggestion that carries a directory stands as it is (a file path
  in it makes the dialog select that file); a bare name (a save-as suggestion) is joined to the last directory; no
  suggestion falls back to the last directory; an empty answer is the platform's default. `remember(picked)` stores a
  picked directory itself, or a picked file's parent directory.
- The framework's pickers call `fileDialogPathStart` / `rememberFileDialogPick` (`FileDialogDirectory.hpp`):
  `CommandParameterDialog`'s Browse button and `ConsoleInputPicker` (the console line's picker, which is also what
  `VisualUserIO`'s file reads use). A product's own dialog asks the same service - robotstudio's close-time save dialog
  and its geometry file picker.
- Boundary: `lastDirectory()` answers empty when the recorded directory no longer exists, so a picker falls back to the
  platform default instead of opening at a place that is gone.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | The list | `RecentDocuments` keeps entries most recent first, one row per source, at most `kMaxEntries`, and fires `changed` only when something changed | landed |
| F2 | Automatic recording | a document opened with a valid source enters the list (with its recorded format); a successful save-as announces its new origin and enters the list from that event | landed |
| F3 | Reopeners | the type's readable formats are its open door; `reopenFor` answers `{type_id, source, format}` for a type with `can_open`, and the Recent page lists a row only when the file flow resolves the request | landed |
| F4 | Persistence | the list and the last directory are stored per product in the shared configuration | landed |
| F5 | The last directory | `RecentDirectories::startPath` / `remember` / `lastDirectory` | landed |
| F6 | The Backstage Recent page | `app_shell`'s `RecentPage`: command items from the list, rebuilt on change, absent when empty | landed |
| F7 | The pickers' start path | the framework's file pickers resolve where they open through the last directory and record the pick | landed |

### 3.1.1 F1 The list

- **Behaviour**: `remember(entry)` moves the entry for the same source to the front (or inserts it), truncates to
  `kMaxEntries`, persists and fires `changed`; an entry with no valid source is ignored; remembering the newest entry
  unchanged does nothing; `clear()` empties a non-empty list, persists and fires `changed` once.
- **Constraints** (C1): the list belongs to the application thread; `entries()` is borrowed and valid until the next
  change.
- **Requirements** (R1): one source is one row; the newest entry comes first; the list holds at most `kMaxEntries`.
- **Acceptance** (T1): `RecentDocumentsTest.RememberingMovesToFrontDeduplicatesAndBounds`,
  `RecentDocumentsTest.ChangedFiresOnlyWhenTheListChanged`.
- **Caveat** (N1): deduplication is by `DocumentSource` (scheme and address), not by title - the same file opened again
  under another title is the same row.

### 3.1.2 F2 Automatic recording

- **Behaviour**: a document that enters the open set with a valid source is recorded (its source, type id, recorded
  format and title); a document with no source is not; a successful save-as records the document again from
  `DocumentManager::saved_as`, after the new source, format and clean state are recorded; `remember(Document)` is the
  explicit verb for a host's document outside those manager events.
- **Constraints** (C2): recording happens on the application thread, from the manager's `opened` and `saved_as` events.
- **Requirements** (R2): an opened document with a source and no opener is still recorded; a save-as called by any
  path (command, close question, plugin) enters the list without caller bookkeeping; a failed save-as records nothing;
  the list never holds a pointer to a document.
- **Acceptance** (T2): `RecentDocumentsTest.AnOpenedDocumentWithASourceIsRecorded`,
  `RecentDocumentsTest.AFormatOpenedDocumentRecordsItsFormatAndReopenCarriesIt`,
  `RecentDocumentsTest.ASuccessfulSaveAsIsRecordedFromTheManagerEvent`,
  `RecentDocumentsTest.RememberingADocumentRecordsItsSourceTypeAndTitle`.
- **Caveat** (N2): a successful save-as fires `saved_as` only after the write, origin record and `markSaved()`; a
  refused save-as changes nothing and announces nothing, so the list keeps its previous entry.

### 3.1.3 F3 Reopeners

- **Behaviour**: `reopenFor(entry)` reads the entry's type through `DocumentManager::typeInfo()` and, when the type
  exists and has a readable format (`DocumentTypeInfo.can_open`), answers `RecentReopen{ type_id = entry.type_id,
  source = entry.source, format = entry.format }`; nothing when the type is unknown, has no readable format, or has
  no valid source. The shell's `RecentPage` lists the row only when the file flow resolves the request
  (`readerForOpen()`), and dispatches `open_document` with `{type: type_id, format (when recorded), input:
  sourceText(source)}`, so the scheme is preserved.
- **Constraints** (C3): the service names no command; reopenability is `DocumentTypeInfo.can_open` (a type fact
  derived from its readable formats), and whether the page offers the entry is a (type, source, format) fact the
  shell's file flow answers (`readerForOpen()`, `appfw-document-model.md` 2.12); the source text is the canonical
  `scheme:address`; a recorded format that no longer resolves is not replaced by the suffix (`appfw-document-model.md`
  D30).
- **Requirements** (R3): a reopened entry carries `type_id`, the recorded `format` and `sourceText(source)` (the whole
  source), never the address alone.
- **Acceptance** (T3): `RecentDocumentsTest.ReopeningIsTheTypesRegisteredOpenCommand`;
  `RecentPageTest.OneItemPerReopenableEntryAndAnEmptyListIsNoPage` (an entry whose source the file flow cannot resolve
  is not listed), `RecentPageTest.ARecordedFormatReopensASuffixlessEntryAndAStaleFormatIsNotOffered`.
- **Caveat** (N3): the open flow's own resolution (`readerForOpen()`) and its prompt belong to the file flow
  (`DocumentFileFlow`, in appfw); this service names only the type, the source and the recorded format.

### 3.1.4 F4 Persistence

- **Behaviour**: the list is read at construction from `files.recent.<product_id>` and written on every change as a
  string array of compact JSON objects (`scheme`, `address`, `type`, `format`, `title`; a record without `format`
  reads back with an empty format); `RecentDirectories` reads and writes `files.last_directory.<product_id>` as one
  string path.
- **Constraints** (C4): the configuration file is written by `Application::shutdown()` (the one save every value key
  shares); `RecentDocuments` reads its list at construction, so the configuration file must be loaded before it.
- **Requirements** (R4): a product's key holds only its own entries; an element that does not read back is skipped.
- **Acceptance** (T4): `RecentDocumentsTest.TheListIsPersistedPerProduct`,
  `RecentDirectoriesTest.TheDirectoryIsProductScopedAndPersisted`.
- **Caveat** (N4): an entry beyond `kMaxEntries` in a hand-edited file is ignored (the loader stops at the bound).

### 3.1.5 F5 The last directory

- **Behaviour**: `lastDirectory()` answers the stored directory while it exists; `startPath(suggested)` applies the rule
  of 2.7; `remember(picked)` stores a directory or a file's parent, and writes nothing when the directory is unchanged.
- **Constraints** (C5): one directory per product; an empty path records nothing.
- **Requirements** (R5): a suggestion with a parent is not overridden; a bare name lands in the last directory; an
  empty answer means the platform default.
- **Acceptance** (T5): `RecentDirectoriesTest.TheStartPathPrefersTheSuggestionThenTheLastDirectory`.
- **Caveat** (N5): the existence check happens in `lastDirectory()`, so a deleted directory answers empty.

### 3.1.6 F6 The Backstage Recent page

- **Behaviour**: `RecentPage::install(window, policy)` builds the page from the list (`vine.backstage.recent`, provider
  `app_shell.recent`), one item per reopenable entry (title as text; `open_document` with the type, recorded format
  and source text from `reopenFor`, listed only when the file flow resolves that request through `readerForOpen()`),
  placed after the page with role `Open`; a change to the list withdraws and rebuilds the page; a list with nothing
  reopenable leaves no page; `uninstall()` (and the destructor) withdraws it.
- **Constraints** (C6): the shell names only the framework's open command; the policy hides the list when that
  command is hidden.
- **Requirements** (R6): the newest entry is the first row; the page is not added when it would be empty; a rebuild
  withdraws only this page (its provider).
- **Acceptance** (T6): `RecentPageTest.OneItemPerReopenableEntryAndAnEmptyListIsNoPage`.
- **Caveat** (N6): the page is rebuilt from the list without a second copy; a page removed and re-added stops being the
  Backstage's selected page (the command that changed the list closed the Backstage first).

### 3.1.7 F7 The pickers' start path

- **Behaviour**: `CommandParameterDialog`'s Browse button and `ConsoleInputPicker` resolve the dialog's start with
  `fileDialogPathStart(field text)` and record the pick with `rememberFileDialogPick(chosen)`; robotstudio's own
  dialogs (close-time save, geometry picker) call `RecentDirectories` the same way.
- **Constraints** (C7): the rule lives in `RecentDirectories::startPath`; the pickers carry no directory state.
- **Requirements** (R7): a picker built outside an Application falls back to the field's text as it stands.
- **Acceptance** (T7): `RecentDirectoriesTest.TheStartPathPrefersTheSuggestionThenTheLastDirectory` pins the rule; the
  pickers call it.
- **Caveat** (N7): a dialog outside the framework's picker (a raw `QFileDialog` in a product) does not reach the service
  unless it asks for it.

## 4. Public Interface

### 4.1 RecentDocuments

| Interface | Contract | Note |
|---|---|---|
| `RecentDocuments::kMaxEntries` | how many entries the list keeps | 10 |
| `RecentDocuments::changed` | fired after an entry was remembered, the list was cleared or a type / format that makes an entry reopenable was registered | `Event<RecentDocuments, EventArgs>` |
| `RecentDocuments::entries` | the entries, most recent first | borrowed until the next change |
| `RecentDocuments::empty` | whether the list holds no entry | |
| `RecentDocuments::remember` | records an entry, or a document the application holds | ignores a missing source |
| `RecentDocuments::clear` | empties the list | fires `changed` once, only when it was non-empty |
| `RecentDocument` | `{ source, type_id, format, title }`: one recorded recent entry | `format` is `Document::format()` at record time; empty = resolved by the file suffix | <!-- drift-ok --> |
| `RecentDocuments::reopenFor` | the type id, source and recorded format that reopen an entry | `std::nullopt` when the entry's type is not openable (no readable format); the shell's Recent page lists the row only when `DocumentFileFlow::readerForOpen()` resolves the request | <!-- drift-ok --> |
| `RecentReopen` | `{ type_id, source, format }`: the open request that reopens one entry | the shell dispatches `open_document` with them (`format` only when recorded) | <!-- drift-ok --> |
| `RecentDocuments::configKey` | the configuration key of a product's list | `files.recent.<product_id>` |

### 4.2 RecentDirectories

| Interface | Contract | Note |
|---|---|---|
| `RecentDirectories::lastDirectory` | the directory the user last picked a file in | empty when none or gone |
| `RecentDirectories::startPath` | where a file dialog opens for a caller's suggestion | see 2.7 |
| `RecentDirectories::remember` | records what the user picked | a file contributes its parent directory |
| `RecentDirectories::configKey` | the configuration key of a product's directory | `files.last_directory.<product_id>` |

### 4.3 Application and the shell

| Interface | Contract | Note |
|---|---|---|
| `Application::recentDocuments` | the application's recent-documents service | built in `initialize()` |
| `Application::recentDirectories` | the application's last-directory service | built in `initialize()` |
| `RecentPage::install` | installs the Backstage "Recent" page and follows the list | app_shell |
| `RecentPage::uninstall` | withdraws the page and stops following the list | app_shell |
| `fileDialogPathStart` | the path a framework file picker opens at | appfw GUI, private |
| `rememberFileDialogPick` | records what a framework file picker returned | appfw GUI, private |

## 5. Constraints, Requirements and Invariants

- C1: the recent services are application-thread objects, like the document manager and the configuration they read.
- C2: an entry holds a value (`DocumentSource`, type id, title), never a pointer to a document.
- C3: reopenability is `can_open` (a readable format exists); a reopen is the framework's open flow with the entry's type id, recorded format and canonical source text (`scheme:address`); the page lists a row only when the file flow resolves that request (`readerForOpen()`), and a recorded format that no longer resolves is not replaced by the file suffix.
- C4: the list and the directory are stored per `product_id`; an unscoped key is used only by a host with an empty id.
- C5: an entry without a valid source is never recorded; a document without a source is never recorded.
- R1: the list is bounded by `kMaxEntries`, deduplicated by source and ordered most recent first.
- R2: a change to the list (remember, clear, a document type registered, a successful save-as) is announced once
  through `changed`; an equal state is not announced.
- R3: a surface never copies the list: the shell reads `entries()` and `reopenFor()` when it builds the page; a reopen carries `type_id`, the recorded `format` (when non-empty) and `sourceText(entry.source)`, never the address alone.
- N1: the stored list is skipped, entry by entry, when it does not read back; nothing throws.
- N2: a directory the user deleted answers empty from `lastDirectory()`.

## 6. Caveats and Traps

### 6.1 A save-as event arrives after the write

- How it fails: a listener assumes `saved_as` can veto the write or that it fires before the document's origin changed;
  it fires only after the format wrote, the manager recorded source + format and `Document::markSaved()` ran, so a
  failed save-as never announces anything.
- How to detect it: a `saved_as` handler that reads `document.source()` sees the new source; a refused save-as fires
  no event and the recent entry stays what it was.
- How to prevent it: listen to `saved_as` to observe an established origin (as `RecentDocuments` does), not to gate a
  write; a gate belongs before the call to `saveAs()`.

### 6.2 An open entry registered after the page was built

- How it fails: persisted entries exist, the shell builds the page before a product registers its document type, every
  entry is skipped and the page never appears.
- How to detect it: a list with entries shows no Recent page.
- How to prevent it: registering a document type or a readable format for it fires `DocumentManager::types_changed`;
  `RecentDocuments` re-announces `changed`, and `RecentPage` rebuilds on it (2.6).

### 6.3 A rebuild moves the selected page

- How it fails: the Recent page is the Backstage's current page while it is withdrawn and re-added; the selection moves
  to a neighbour.
- How to detect it: opening a document from the Recent page leaves the Backstage on another page (it is closed first,
  so the user does not see it).
- How to prevent it: a command started from the UI closes the Backstage before it runs (`appfw-backstage.md` C16), so
  the rebuild happens while the overlay is closed.

## 7. Rejected Options

| # | Option | Reason | ADR |
|---|---|---|---|
| D1 | Each product keeps its own recent list and last directory | the same fact in N places, in one shared file; the framework's pickers would have to ask each product (G1, G5) | — |
| D2 | The shell (`app_shell`) owns the list and the directory memory | the configuration and the document manager are the framework's, and a product plugin cannot reach a shell service (G2, G7) | — |
| D3 | The list records the opening command + arguments instead of the type and an opener | the command that ran is not known to `DocumentManager::opened`, and a save-as has no command to name; a mapping from type to command is needed either way (G1) | — |
| D4 | Record every document an opener builds (payload without a source) | an entry that cannot be reopened has no use; a source is what the entry is (G8) | — |
| D5 | Add `DocumentManager::openSource(DocumentSource)` and let the list call it | rejected by `ADR-2026-12-10-a-launched-file-is-opened-by-the-command.md`: the framework cannot build a product payload from a path | `ADR-2026-12-10-a-launched-file-is-opened-by-the-command.md` |
| D6 | A recent-directories list and a per-dialog-kind split | no consumer; one directory answers where the dialog opens (G8) | — |
| D7 | Store the list as a `ConfigItem` (visible in the `ConfigWindow`) | the list is state, not a setting a user edits by hand (G1) | — |
| D8 | A body page widget listing the files | the Backstage's item vocabulary is a command-bound `RibbonAction`; a second list widget repeats it (`appfw-backstage.md` F7, G1) | — |
| D9 | `open_entry` as the reopen target beside the readable formats | the open door would be declared twice and a plugin format would reopen only if the registered command followed a recipe; the formats are the door (`appfw-document-model.md` 2.7) | `../decisions/ADR-2026-12-22-a-document-format-is-a-registered-codec.md` |
| D10 | Recording no format on a recent entry, or falling back to the file suffix when the recorded format is gone | The recorded format is how the document was opened (a non-file source or a suffix-less format has no suffix to lean on); substituting another codec is a different request. An entry whose format no longer resolves is not listed until opened again; an entry persisted without a format (older builds) still resolves by suffix. | `../decisions/ADR-2026-12-24-a-recent-entry-reopens-with-its-format.md` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
|---|---|---|
| T1 | remember moves to front, deduplicates by source, bounds the list, fires `changed` only on change | `RecentDocumentsTest.RememberingMovesToFrontDeduplicatesAndBounds`, `RecentDocumentsTest.ChangedFiresOnlyWhenTheListChanged` |
| T2 | an opened document with a source is recorded (with its format); one without a source is not; a successful save-as is recorded from `saved_as` with its new source/format and a refused one records nothing; `remember(Document)` records a document explicitly; an old record without a format reads back with an empty format | `RecentDocumentsTest.AnOpenedDocumentWithASourceIsRecorded`, `RecentDocumentsTest.AFormatOpenedDocumentRecordsItsFormatAndReopenCarriesIt`, `RecentDocumentsTest.ASuccessfulSaveAsIsRecordedFromTheManagerEvent`, `RecentDocumentsTest.RememberingADocumentRecordsItsSourceTypeAndTitle`, `RecentDocumentsTest.TheListIsPersistedPerProduct` |
| T3 | `reopenFor` answers the type id, source and recorded format for a type with `can_open`; the page lists a row only when the file flow resolves the request and dispatches the recorded format | `RecentDocumentsTest.ReopeningIsTheTypesRegisteredOpenCommand`, `RecentPageTest.ARecordedFormatReopensASuffixlessEntryAndAStaleFormatIsNotOffered` |
| T4 | the list and the directory are per product, persisted, and a malformed entry is skipped | `RecentDocumentsTest.TheListIsPersistedPerProduct`, `RecentDirectoriesTest.TheDirectoryIsProductScopedAndPersisted` |
| T5 | the start path rule and the stored directory's existence check | `RecentDirectoriesTest.TheStartPathPrefersTheSuggestionThenTheLastDirectory` |
| T6 | the shell's Recent page: one item per reopenable entry, newest first, after the Open page, policy-filtered, absent when empty; a recorded format reopens a suffix-less entry and a stale format is not offered | `RecentPageTest.OneItemPerReopenableEntryAndAnEmptyListIsNoPage`, `RecentPageTest.ARecordedFormatReopensASuffixlessEntryAndAStaleFormatIsNotOffered` |

## 9. Status and Evolution

### 9.1 Current status

F1-F7 are landed: `RecentDocuments` and `RecentDirectories` are built by `Application::initialize()`; the products
register their formats (meshstudio the meshio formats for `model`, robotstudio `.rsdev` / `.rscell`); the shell's
`RecentPage` sits in `app_shell`; the framework's pickers (`CommandParameterDialog`, `ConsoleInputPicker`) and
robotstudio's two own dialogs use the last directory. `reopenFor()` answers `{type_id, source, format}` - reopenable
is `can_open` - and the shell's Recent page lists a row only when the file flow resolves the request
(`readerForOpen()`) and dispatches `open_document` with `{type, format (when recorded), input: sourceText(source)}`.

### 9.2 Known gaps / backlog

- No "clear recent" command or button yet.
- A recent entry whose file was deleted is not pruned; the open command reports the failure when it is chosen.
- `PluginManagerDialog`'s plugin install pickers do not consult the last directory (they are not document dialogs).

### 9.3 Compatibility / migration

- `Application` gains `recentDocuments()` / `recentDirectories()`; additive, no layout change of existing SDK types.
- The configuration keys `files.recent.<product_id>` and `files.last_directory.<product_id>` are new; no migration.
- The document-format registry landed 2026-12-22 (plugin ABI 47u): `RecentReopen` is `{type_id, source}` and
  `DocumentTypeRegistration::open_entry` is removed (`appfw-document-model.md` 9.3); the Recent page lists a row only
  when `DocumentFileFlow` (appfw) resolves the source.
- The recent-format revision (2026-12-24, plugin ABI 50u) adds `format` to `RecentDocument` and `RecentReopen` (an
  older persisted record reads back with an empty format and reopens by suffix) and `DocumentFileFlow::readerForOpen()`
  (`appfw-document-model.md` 9.3).
- The review revision (2026-12-24, plugin ABI 51u) adds `DocumentManager::saved_as`: `RecentDocuments` subscribes to it
  beside `opened`, so the save-as callers (`SaveDocumentAsCommand`, robotstudio's close question) no longer call
  `remember(Document)` themselves (`ADR-2026-12-24-a-save-as-announces-its-origin.md`).

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/RecentDocuments.hpp`, `src/fw/appfw/src/RecentDocuments.cpp`
- `src/fw/appfw/sdk/vine/appfw/RecentDirectories.hpp`, `src/fw/appfw/src/RecentDirectories.cpp`
- `src/fw/appfw/src/gui/FileDialogDirectory.hpp`, `src/fw/appfw/src/gui/FileDialogDirectory.cpp`
- `src/plugins/app_shell/src/RecentPage.hpp`, `src/plugins/app_shell/src/RecentPage.cpp`
- `src/plugins/app_shell/src/commands/SaveDocumentAsCommand.cpp`; `src/apps/robotstudio/plugins/robotstudio/src/documents/CloseQuestion.cpp`

### 10.2 Documents and ADRs

- `appfw-backstage.md` (F8)
- `appfw-document-model.md` (`DocumentSource`, 2.7 / 2.9)
- `appfw-config.md`
- `ADR-2026-12-10-a-launched-file-is-opened-by-the-command.md`
- `ADR-2026-12-22-the-storage-medium-is-apart-from-the-type.md`
- `ADR-2026-12-24-a-recent-entry-reopens-with-its-format.md`
- `ADR-2026-12-24-a-save-as-announces-its-origin.md`

### 10.3 External material

- Office Backstage "Recent" page: a whole-window file surface with a recent-files column.
