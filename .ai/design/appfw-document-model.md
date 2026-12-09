# appfw's document model

> **Status**: current
> **Last verified**: 2026-12-07
> **Scope**: document identity and lifetime, opening and saving, type metadata, the view layer and the central client area.
> **Sources**: `Document.hpp`, `DocumentManager.hpp`, `DocumentView.hpp`, `tests/test_appfw` / `tests/test_gui`.
> **Backlog**: none (open items are in `../backlog/`)

## 1. Overview

### 1.1 Problem and background

A `RenderControl` gives one widget = one native surface = one `RenderEngine` = one `SceneView`; the shell owns the widget and the session, and a content plugin fills in the scene.
That is **view content**, not a document: it has no identity and no lifetime, and nothing to close, save or reopen — so an app that needs those invents them again.

### 1.2 Goals

- The framework defines **document identity and lifetime**: `Document` + `DocumentManager`.
- Document types are registered by plugins; opening routes by the payload's type; saving writes back to the document's source.
- The view layer is instantiated per document; how the central area is laid out is the host's decision.
- Multiple documents: one tab per open document (the bar is hidden when there is only one); a view may float into a top-level window of its own and can only dock back into the central area.

### 1.3 Non-goals

- Not defining how many areas exist, the tabs, the layout, single vs multiple documents, or the set of display kinds.
- `core` does not learn about `Vfs` or IO; `Document::save()` takes no arguments.
- No `closeAll()`, no `dirtyChanged`, no per-plugin owner.
- Multiple windows (one top-level window per document) are outside this design.
- The default host **shows one** view at a time (tab style); several views side by side (MDI / split) are not done, and several 3D areas side by side are expressed by **the view's own panes** (see `../decisions/ADR-2026-10-24-tabs-not-mdi.md`).
  **Floating** is another top-level window (each window still shows one view), and **a document never enters the docking tree** (see `../decisions/ADR-2026-10-28-document-tabs-and-floating.md`).

### 1.4 One-paragraph conclusion

The framework defines only "a document" (identity + lifetime) and the registration of "document types"; opening = `open(payload)` routed by the payload's C++ type, the location is `Vfs + virtual path`, saving writes back through `DocumentSource`; how many areas exist, how they are laid out and what is displayed belongs to the concrete app.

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
| core SDK (no Qt) | `Document` + `DocumentManager` (type registration with its creation declaration, `create`/`open`/`close`/`current`, three events) |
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
  under the user's edits. It holds one `dirty_` flag, one `changed` signal, and three verbs: `commitChange()`
  (an edit: mark dirty + announce once), `adoptContent()` (content that now EQUALS its source: clear dirty +
  announce once), `markClean()` (a successful save: clear dirty, announce nothing). `isDirty()` is final and
  reports the flag. `commitChange()` is virtual so a type that derives facts from its content (a count, a flattened
  view, bounds) recomputes them and then calls the base.
- **Why**: `Document` deliberately owns no content, but every editable type in this tree had hand-written the same
  three facts and the same broadcast rule - MeshStudio's model document and now RobotStudio's device and scene
  documents. Three copies of one rule is the duplication a framework base removes (`G1`), and the "one edit, one
  broadcast" rule is exactly what a view rebuild and a future undo entry depend on (`G5`).
- **Boundary**: the type still owns its content, its source, `save()` and `canClose()`. The base imposes NO close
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
- **Why**: two entries make a document - the shell's `open_document` and a product's New surface - and a type that
  could not state its choice forced every product to either hardcode one kind or duplicate the create path. The
  declaration lives with the type, so the shell never learns a product's vocabulary (`G1`), the factory cannot see
  a value the type did not declare (`G4`), and a command's form, a script and a click pass the same check (`G6`).
- **Boundary**: a type that declares nothing receives an empty set and a type whose creation declares a required
  parameter cannot be created by `create(type_id)`; creation still does not touch `current` (`C1`). The declaration
  is a vocabulary, not a UI: which entries a New surface shows is that surface's decision (see
  `apps-product-template.md` 2.12).

### 2.6 A save-as is the type's, and the type states the suffix it writes (G1, G4, G7)

- **What**: `Document` has two save verbs. `save()` writes back through the recorded `DocumentSource` (F4).
  `saveAs(source)` writes the same content to a location the document did not come from and, only when the write
  succeeded, records that location as its source; a failed one changes neither the source nor the dirty flag. The
  type also answers `saveExtensions()`: the suffixes a save of it writes (`stl`, not `.stl` - the spelling
  `CommandParameter::extensions` and `UserIO::FileReadOptions::extensions` take), most preferred first, and an EMPTY
  list means "this document cannot be written to a new place".
- **Why**: a host that offers "save as" needs three answers - is there anything to write, which formats may it offer
  for THIS document, and where does the type put the bytes - and every product would otherwise answer the middle one
  itself (a suffix hardcoded in the command, then a second copy in the picker). The type owns the format because it
  owns the writer (`G1`), and the host asks it instead of learning a product's extension (`G7`). The dirty flag
  follows the save that actually happened, so a refused save-as never claims to have written anything (`G4`).
  The NAME a picker starts with is `suggestedFileName(title, saveExtensions())` - one implementation for the two hosts
  that ask (the shell's save-as command and a product's close question).
- **Boundary**: asking is the application's business, exactly as it is for `canClose()`: `saveAs()` takes a source
  and never opens a dialog, and `Document` still has no path (`fileSource()` / `fileSourcePath()` are the one
  spelling of "a document that came from this file"). What a type ACCEPTS stays its own rule - this tree's kit
  refuses a device written under any name but `.rsdev` - so a host may always hand over a path the document then
  rejects, with the type's own sentence carrying the reason.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Document semantics | `Document` is pure data + lifetime; `DocumentManager` holds the set, the current one and the events | landed |
| F2 | Type registration | `registerType(type_id, display_name, factory)`; a duplicate is refused | landed |
| F3 | Opening | `open(payload)` routes by the payload's C++ type | landed |
| F4 | Saving | `save()` writes back through `DocumentSource` with no arguments; the base class refuses by default | landed |
| F5 | The view layer | `DocumentView` + the registry + the central host (tab bar, floating windows) | landed |
| F6 | Type metadata / panel | `DocumentTypeInfo` + `DocumentManagerDialog` | landed |
| F7 | Content document | `ContentDocument`: dirty flag + `changed` + `commitChange` / `adoptContent` / `markClean` for an in-memory editable type | landed |
| F8 | Saving as | `saveAs(source)` writes to a new source and records it on success; `saveExtensions()` states the formats a save writes | landed |

### 3.1.1 F1 Document semantics

- **Behaviour**: `Document` has `typeId/title/isDirty/canClose` + `source()` / `save()`; `DocumentManager` has `create`/`open`/`close`/`current`, `findByTitleOrTypeId()` (title first, returning every match) and the three events.
- **Constraints** (C1): `create` does not touch `current`; `setCurrent` accepts only a document this manager owns; no event when the value does not change.
- **Requirements** (R1): `close(doc)` asks the close gate, then `canClose()`, then - only when that refused - the
  application's close question; a refusal returns its `CloseResult` and leaves the set and `current` alone (the gate
  and the question are the application's composition, see `appfw-close-and-quit.md` `F1`, `F8`).
- **Acceptance** (T1): `tests/test_appfw/DocumentTest.cpp`.
- **Caveat** (N1): a closing document leaves the set before the event fires; the object is still alive during the event; `currentChanged(null)` comes before `closed`.

### 3.1.2 F2 Type registration

- **Behaviour**: `registerType(type_id, display_name, factory, creation)`; one type per id. `creation` is the
  parameter set a new document of the type may be told (empty: nothing to choose).
- **Constraints** (C2): a duplicate is refused; an empty id or an empty factory is refused; a creation declaration
  the framework's declaration rule rejects (C11 of `appfw-command-arguments.md`) is refused at registration. A
  creation value the declaration does not state, a value of the wrong kind and a missing required value are refused
  by `create()` with the sentence (`C9`).
- **Requirements** (R2): a factory whose document reports a `typeId()` that differs from the registration ⇒ nullptr
  plus a warning. The factory receives the canonical values (defaults filled), never the caller's raw set (R9).
- **Acceptance** (T2): the registration / duplicate-registration cases in `DocumentTest`, plus
  `ATypeDeclaresWhatANewOneMayBeTold`, `CreationValuesThatDoNotFitAreRefusedWithASentence` and
  `AnInvalidCreationDeclarationIsRefusedAtRegistration`.
- **Caveat** (N2): registration must happen in the plugin's `load()`; the manager exists before plugins load.

### 3.1.3 F3 Opening

- **Behaviour**: `open(payload)` takes a `raw_ptr<const Object>` only; the key is `payload->getType()`; the opener is found by the payload's type.
- **Constraints** (C3): the payload derives from `Object` and has its own `desc()`; the framework does not interpret, copy or hold the payload object.
- **Requirements** (R3): most specific first → `refine` score → `priority` → registration order; with nobody accepting, nullptr plus a warning.
- **Acceptance** (T3): `AnOpenerBuildsADocumentFromAPayload…`, `TheFrameworkDoesNotCopyAPayload`.
- **Caveat** (N3): a temporary payload needs a local variable first so its address can be taken; `open()` only considers the openers registered when it starts.

### 3.1.4 F4 Saving

- **Behaviour**: `Document::save()` takes no arguments and writes back through its own `DocumentSource`; the base class refuses by default.
- **Constraints** (C4): `DocumentSource` is a value type `{scheme, address}` and is not derived from; "no source" is an empty value.
- **Requirements** (R4): `core` knows nothing about `Vfs`; save-as belongs to the type's own interface.
- **Acceptance** (T4): the save / source cases in `DocumentTest`.
- **Caveat** (N4): do not throw information away with a bool on failure; a type's interface may use `io::Result` / `IoError`.

### 3.1.5 F5 The view layer

- **Behaviour**: `gui::DocumentView` (a thin `Control` wrapper + `document()` + `content()` + `activate()` / `deactivate()`); `DocumentViewRegistry` (type_id → factory, one per type); `gui::CentralDocumentHost`.
  The host gives each open document one tab (order = the order of opening or dragging, and the bar is hidden when there is only one); `setFloating()` moves the page widget into a top-level window of its own, and `setFloating(..., false)` takes it back.
  **The three places that show something have one source**: `DocumentManager::current()` ⇒ the selected tab / the central content / the view that is `activate()`d, all derived in one place, `syncToCurrentDocument()`. The central area is either the current document's page or an explanation page (no current document / the current document is in its own window / the type has no view), and it never shows a non-current document's page. The tab's context menu offers float / dock / close, and all three are only requests to the manager.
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

- **Behaviour**: `DocumentTypeInfo` (owner / icon / can_create / payload_types / source_schemes) + `gui::DocumentManagerDialog` + the `app_shell` commands: `show_document_types` (a read-only panel), `switch_document` (switch by title or type id, refusing an ambiguity) and `close_document` (close the dispatch target once its own execution has ended, so the gate answers about other work; the command declares `CommandRequirements::top_level_only`, because only a top-level execution is ordered against its chain; see `appfw-close-and-quit.md` `F3`).
- **Constraints** (C6): a type has no enable / disable switch; the owner comes from `Application::registrationOwner()`.
- **Requirements** (R6): the panel shows "open only / creatable" truthfully and pretends nothing.
- **Acceptance** (T6): `DocumentManagerDialogTest`.
- **Caveat** (N6): a dock panel is a live instance the plugin registers with the window's `DockPanelManager`
  (`createPanel` / `addPanel`, keyed by its id); there is no document-type → panel declaration, so the panel
  follows the current document itself.

### 3.1.7 F7 Content document

- **Behaviour**: `ContentDocument` declares `changed` (a `Signal<ContentDocument&>`), a final `isDirty()` reading one
  flag, and the verbs `commitChange()` (public virtual), `adoptContent()` and `markClean()` (protected).
  `ContentDocument` itself is abstract: `typeId()` and `title()` stay the type's.
- **Constraints** (C8): exactly one `commitChange()` per committed edit; `adoptContent()` is "content equals its
  source", never an edit; `markClean()` announces nothing.
- **Requirements** (R8): a type that derives facts from its content overrides `commitChange()`, recomputes, then calls
  `ContentDocument::commitChange()`.
- **Acceptance** (T7): `tests/test_appfw/ContentDocumentTest.cpp`.
- **Caveat** (N9): `changed` carries the DOCUMENT (the base type), not a diff; a subscriber that needs the typed
  document casts, and the two products' documents publish through this one signal.

### 3.1.8 F8 Saving as

- **Behaviour**: `Document::saveAs(const DocumentSource&)` writes the current content to a new source and records it
  on success; `Document::saveExtensions()` answers the suffixes a save of the document writes. Both default to
  "cannot write anywhere" (refuse / empty list), so a read-only type says so in one place. `app_shell`'s
  `save_document_as` asks through `UserIO::getFileAsync()` with `require_existing = false` (the save polarity), the
  type's list as the filter and the document's title as the suggestion, then calls `saveAs()` with
  `fileSource(chosen)`; a file the type refuses is a `Failed` result and the document keeps the source it had.
- **Constraints** (C10): the recorded source changes ONLY on a successful write; a failed save-as leaves the source
  and the dirty flag as they were. An empty `saveExtensions()` means "no writable format" - a host disables the
  entry - never "no restriction".
- **Requirements** (R10): the list is the one the type's writer enforces, so a host's picker and the type's writer
  cannot disagree; the spelling matches `CommandParameter::extensions` and `UserIO::FileReadOptions::extensions`.
- **Acceptance** (T8): `ASaveAsRecordsTheNewSourceAndThenSaveWritesThere`,
  `AFailedSaveAsKeepsTheSourceItAlreadyHad`, `ATypeWithNoSaveFormatOffersNothingToSaveAs` and
  `AFileSourceRoundTripsThePathsUtf8Text` in `tests/test_appfw/DocumentTest.cpp`; the command layer's
  `SaveDocumentAsWithoutASaveFormatIsNotApplicable` and `SaveDocumentAsIsCancelledWhenNoFileIsChosen` in
  `tests/test_cli/CliApplicationTest.cpp`.
- **Caveat** (N10): the question is not a declared parameter, so a script cannot hand the path in: the ask is a
  `UserIO` read inside the command, which a console answers by prompting and a non-interactive host refuses
  (Cancelled). `save_document_as` grows a path parameter set when a scripting front end exists.

## 4. Public Interface

### 4.1 core

| Interface | Contract | Note |
| --- | --- | --- |
| `Document` | `typeId/title/isDirty/canClose` + `source()` / `save()` / `saveAs()` / `saveExtensions()` | pure data + lifetime; the base refuses both save verbs |
| `suggestedFileName()` | a title + a type's formats -> the name a save-as picker starts with | free function beside `fileSource()` / `fileSourcePath()` (`2.6`) |
| `fileSource` / `fileSourcePath` | the `file` scheme's one spelling: `{u8"file", <the path's UTF-8 text>}` and the path back | so two products cannot disagree about what a file source holds |
| `ContentDocument` | `changed` + final `isDirty()` + `commitChange` / `adoptContent` / `markClean` | an editable type's base; save and close stay the type's |
| `DocumentManager::registerType` | one type per id, with its creation declaration | a duplicate / empty id / empty factory / invalid creation declaration is refused |
| `DocumentManager::create(DocumentCreation)` | create through the type's declaration; the values are checked and defaults filled | `CreationResult {document, reason}`; does not touch `current` |
| `DocumentManager::create/open/close/current` | the set and the current document | the events are in §5 |
| `DocumentManager::findByTitleOrTypeId` | look up the open set by title (first) or type id | returns every match; an empty text or no match gives an empty result |
| `DocumentManager::registerOpener<Payload>` | register by payload type | `DocumentOpenerRegistration` |
| `opened/closed/currentChanged` | events | application thread |

### 4.2 gui

| Interface | Contract | Note |
| --- | --- | --- |
| `DocumentView` | `document()` / `content()` / `activate()` / `deactivate()` | instantiated per document |
| `DocumentViewRegistry` | type_id → factory | a duplicate / empty id / empty factory is refused |
| `CentralDocumentHost` | the central page container + the tab bar | one current, three places agreeing; the contract is in the header |
| `MainWindow::centralDocumentHost()` | the host that adopted this window when it installed its central area, or null before | the one answer to "which host presents this window's documents"; `GuiApplication::centralDocumentHost()` answers the host the application built (the same object once installed), not the window's current state |
| `documentCount()` / `documentAt(i)` | a projection of the open set (one tab per document) | order = the order after opening or dragging |
| `isFloating(doc)` / `setFloating(doc, bool)` | float into its own top-level window / dock back into the central area | not docking: the window has no dock target |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | `create` does not touch `current`; `setCurrent` accepts only this manager's documents. |
| C2 | A type id is unique; an empty id or an empty factory is refused. |
| C3 | The payload derives from `Object` and has a `desc()`; the framework does not interpret, copy or hold it. |
| C4 | `DocumentSource` is a value type and is not derived from; no source = an empty value. |
| C5 | A view is instantiated per document; `content()` is what goes into the central area. |
| C6 | A type has no enable / disable switch; the owner comes from `registrationOwner()`. |
| C7 | A document never enters the docking tree of DockingPanes: its place is either a central-area tab or its own floating window. |
| C8 | A content document commits once per edit (`commitChange`), adopts only content equal to its source (`adoptContent`) and clears dirty after a save without announcing (`markClean`). |
| C9 | A document type's creation values are checked against its OWN declaration; the factory is only called with the canonical form, and a refusal names the parameter. |
| C10 | A save-as records its new source only on a successful write; a failed one leaves the source and the dirty flag untouched, and an empty `saveExtensions()` means "no writable format". |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | `close` asks the close gate, then `canClose()`; a refusal returns its `CloseResult` and leaves the set and `current` alone. |
| R2 | The `typeId()` a factory returns must match the registration. |
| R3 | Opener selection order: most specific first → refine → priority → registration order. |
| R4 | `core` knows nothing about `Vfs`; `save()` takes no arguments. |
| R5 | The host owns the view objects and the container owns the page widgets; `owns=false`. |
| R6 | The panel shows creatable / open-only truthfully. |
| R7 | The tab selection and `current` are decided by `DocumentManager` alone: both sides are only requests, and it selects the other back (no two truths). |
| R8 | A content type that derives facts from its content overrides `commitChange()`, recomputes them, then calls the base; `isDirty()` is not overridden. |
| R9 | A declaration and its values are one grammar: `checkArguments()` is the one check a typed command call and a document creation share. |
| R10 | A type's `saveExtensions()` is the list its writer enforces, spelled as `CommandParameter::extensions` / `UserIO::FileReadOptions::extensions` take it. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | A closing document leaves the set before the event fires; the object is still alive during it. |
| N2 | `Vfs` is borrowed and outlives the document; one instance is never touched by two threads at once. |
| N3 | A payload is valid only during `open()`; a document must not keep a pointer to it. |
| N4 | A view is instantiated per document; switching back reuses the same one and only closing destroys it. |
| N5 | The central area is a single slot that reparents; the container is installed once. |
| N6 | A floating window is not a dock pane: it has no dock target and cannot be dragged to an edge or an auto-hide strip; the only way back is the dock button / API / closing the document. |
| N7 | A page moves once between the tab (`QStackedWidget`) and the floating window: two parent windows exist, never both attached, and the page is detached while hidden - Qt hides a visible widget as part of `setParent()`, and the gate requires every observed top-level transition to have happened while hidden (`appfw-dock-panels.md` 2.9). |
| N8 | The central area always shows the current document's page or the explanation page; the tab selection, `current()` and the central content never disagree. Activating a floating window is only a `setCurrent()` request. After the current document closes, the host requests the successor tab to become current (closing a non-current document leaves `current` alone). |
| N9 | `ContentDocument::changed` carries the document as `ContentDocument&`; a typed subscriber casts to its own type, and no type adds a second change signal. |
| N10 | `save_document_as` asks through `UserIO` rather than a declared parameter: a console prompts, a non-interactive host answers Cancelled and writes nothing, and a script cannot pass the path until the command grows a parameter set. |

## 6. Caveats and Traps

### 6.1 Payload lifetime

- How it fails: the document keeps a payload pointer, the payload is a temporary once `open()` returns → use-after-free.
- How to detect it: ASan; a `raw_ptr<const Payload>` member inside a document.
- How to prevent it: the opener copies the pointer or handle it needs into the document or the source; bulk data goes into a payload field and a `shared_ptr` is copied.

### 6.2 Event order when a document closes

- How it fails: `closed` picks the next current document and the following `currentChanged` overwrites it.
- How to detect it: `currentChanged(null)` must come before `closed`.
- How to prevent it: implement the order of §3.1.1; the object is destroyed only after `close()` returns. This order is exactly what lets the host request the successor tab to become current inside `closed`, so the tab bar and the central area never disagree (§3.1.5, N8).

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

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | document semantics / event order / closing | `tests/test_appfw/DocumentTest.cpp` |
| T2 | type registration / duplicate / empty | same |
| T3 | opener selection / no copy | `AnOpenerBuildsADocumentFromAPayload…`, `TheFrameworkDoesNotCopyAPayload` |
| T4 | saving / source | `DocumentTest` |
| T5 | the view layer / the central host | `tests/test_gui/DocumentViewTest.cpp` (17 cases) |
| T6 | the type metadata panel | `DocumentManagerDialogTest` |
| T7 | a content document: clean start, one commit = dirty + one announcement, adoption = clean + one announcement, a save = clean + silence | `tests/test_appfw/ContentDocumentTest.cpp` |
| T8 | saving as a new source, a refused save-as, the format list, and the file-source spelling | `DocumentTest` (4 cases) + `CliApplicationTest` (2 cases) |
| T9 | moving a page between the tab stack and its floating window never maps it as a window | `DocumentViewTest.MovingAPageBetweenTabAndWindowNeverShowsItAsAWindow` |

## 9. Status and Evolution

### 9.1 Current status

The core document model, opening and saving, the type metadata, the view layer and the central host are all in place.
Saving as a new file (2.6, F8) is in place too: the type states the formats a save of it writes and records a new
source only when the write succeeded, and `app_shell`'s `save_document_as` is the host half that asks.

### 9.2 Known gaps / backlog

- `MeshLoader::load()` / `loadMerged()` take a path or a stream and have no `Vfs` entry ⇒ a model file addressed as `Vfs` + virtual path cannot be read.
- With no panel registry, a plugin can only build and mount a panel itself.
- Multiple windows are outside this design.
- The GUI application's document host cannot be replaced: it is built with the main window and a product composes
  around it (`D10`). The first product that needs another document UI is the trigger for that seam (`G8`).

### 9.3 Compatibility / migration

`DocumentSource` is a value type; `Document::save()` takes no arguments; new code uses the interface of §4.
`saveAs()` and `saveExtensions()` are additive: a type that overrides neither keeps the read-only behaviour it had,
and `fileSource()` / `fileSourcePath()` only name a pair every file-opening product already recorded by hand.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/Document.hpp`
- `src/fw/appfw/sdk/vine/appfw/DocumentManager.hpp`
- `src/fw/appfw/sdk/vine/appfw/gui/DocumentView.hpp`
- `src/fw/appfw/sdk/vine/appfw/gui/CentralDocumentHost.hpp`
- `tests/test_appfw/DocumentTest.cpp`, `tests/test_gui/DocumentViewTest.cpp`

### 10.2 Documents and ADRs

- `appfw-render-view.md`
- `appfw-userio.md`
- `../backlog/`

### 10.3 External material

- `src/base/iobase`'s `Vfs` / `Result` / `IoError`.
- The reference implementation in `src/apps/meshstudio/plugins/meshstudio/`.
