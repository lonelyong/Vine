# ADR-2026-12-22: The storage medium is apart from the document type

- Status: accepted
- Date: 2026-12-22
- Related: `../design/appfw-document-model.md` 2.6-2.10 / F2 / F6 / F8 / F9, `../design/appfw-recent.md` F3,
  `../design/appfw-command-arguments.md` 2.27, `../design/appfw-userio.md`,
  `../decisions/ADR-2026-12-07-a-save-as-is-the-document-types-and-the-shell-asks.md`,
  `../decisions/ADR-2026-12-10-a-launched-file-is-opened-by-the-command.md`

## Background

The document model started with a medium-neutral seed: `DocumentSource` is a `{scheme, address}` value and
`Document::save()` / `saveAs()` take no path. Three later additions pulled the local file medium back into the
framework's type contract.

First, `DocumentTypeRegistration` described the open door as `open_command` + `open_argument`, "a command that receives
the path". `DocumentTypeInfo::can_open` repeated that as an open-from-a-path fact, and the product commands
(`open_mesh`, `open_device`, `open_scene`) declare their `input` as `CommandParameterKind::File`. Opening from FTP,
HTTP or a cloud drive would have to change every type registration and every open command.

Second, `save_extensions` was the definition of save capability: `DocumentTypeInfo::can_save` was derived as
`!save_extensions.empty()`. A type that saves to a medium without a file suffix could not be saveable without inventing
one, while a suffix list said nothing about a type that cannot write at all.

Third, `RecentDocuments::reopenFor()` passed `entry.source.address` alone to the open command, dropping the scheme.
The value the recent list persists is already a `DocumentSource`; the one place that turns it back into an open lost
half of it. `DocumentManagerDialog` spelled a source as `scheme:address` while the recent path spelled it as the
address alone.

`DocumentTypeInfo` also carried two different owners' facts: `payload_types` and `source_schemes` were projections of
the opener registry, and `can_open` / `can_save` restated `open_command` / `save_extensions`. The opener registration's
`source_scheme` was a declaration of a runtime outcome (which scheme the document will record); it could not be
enforced and was already incomplete for a payload that carries the source its producer read.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep the file surface on the type and add medium fields per medium (`ftp_command`, `http_command`, ...) | no change today | every medium edits every document type, registration and surface; registration becomes a per-medium table (`G1`, `G5`, `G9`) |
| B. Let each document type own its transport (the current `saveAs` shape) | simple while only a file exists | every type implements every medium or duplicates a writer; the type couples to the medium (`G1`, `G5`) |
| C. Type states format facts; `DocumentSource` states the reference; a storage medium is a provider axis; one canonical source text and one `Source` command parameter kind | type registration stays medium-independent; a new medium adds a provider and a picker; recent opens keep the scheme; `DocumentTypeInfo` is a single-owner snapshot | one new parameter kind and UserIO read; open commands parse a source; the provider registry is deferred (`G8`) |
| D. `DocumentManager::openSource(DocumentSource)` plus a provider registry now | the shell would not name a product command | no non-file medium exists yet; a second open mechanism beside payloads; the product's reading flow moves into the framework (`G8`) |
| E. Keep `open_command` / `open_argument` as a path and add a scheme-only field | smallest textual change | the path semantics stay; the scheme field is a medium declaration on the type; recent still reconstructs a path |

## Decision

Adopt **C**.

1. **Three axes.** A document **type** states the format (identity, creation, user-facing open entry, save
   capability); a **document source** is an opaque `{scheme, address}` reference; a **storage medium** is the party
   that reads and writes the bytes of a scheme (`file` today; FTP, HTTP and a cloud drive later). No document-type
   fact names a medium, a scheme or a path. The provider registry is NOT built now; the first non-file medium is its
   trigger (`G8`).
2. **Registration and snapshot.** `DocumentTypeRegistration` carries an optional `DocumentOpenEntry { command;
   argument; }` whose `argument` names the command parameter receiving the **canonical source text** (`sourceText()`,
   below), not a path; `can_save` is the save capability; `save_extensions` is only the file medium's suffix hint
   (non-empty requires `can_save`, may be empty when `can_save` is true). `DocumentTypeInfo` carries the registered
   type's single-source facts (`type_id`, `display_name`, `description`, `icon`, `owner`, `can_create`, `open_entry`,
   `can_save`, `save_extensions`, `creation`) and no derived boolean or opener projection. Opener registrations are
   listed separately by `DocumentManager::openers()` (`DocumentOpenerInfo { type_id, payload_type, priority }`);
   `source_scheme` is removed from `DocumentOpenerRegistration`.
3. **One source spelling.** `sourceText(source)` answers `scheme + ":" + address` for a valid source whose scheme
   contains no `':'`; `sourceFromText(text)` splits at the first colon (the address keeps every later colon, so
   `file:C:\dir\a.stl` round-trips) and answers `std::nullopt` when there is no scheme. `fileSource()` /
   `fileSourcePath()` remain the `file` scheme's helpers and are not a general parser. `RecentDocuments::reopenFor()`
   passes `sourceText(entry.source)`, so a scheme is never dropped.
4. **A source is a command parameter kind.** `CommandParameterKind::Source` is a declared parameter whose value is
   canonical source text: both converters require a text `sourceFromText()` accepts, and the generated expectation
   says `source`. Its prompt is `UserIO::askSourceAsync(prompt, SourceReadOptions)`: the base implementation delegates
   to the local file picker (`askFileAsync()`) and answers `fileSource(chosen)`, and a host with a medium chooser
   overrides it. Product open commands declare their `input` as `Source`; today they accept only the `file` scheme
   (through `fileSourcePath()`) and refuse any other scheme with a sentence.
5. **Compatibility.** The refactor changes `DocumentTypeRegistration` and `DocumentTypeInfo` layouts, adds
   `DocumentOpenerInfo` / `DocumentManager::openers()`, `sourceText()` / `sourceFromText()`,
   `CommandParameterKind::Source`, `UserIO::askSourceAsync()` / `SourceReadOptions`, and removes `open_command`,
   `open_argument`, `can_open`, `payload_types`, `source_schemes` and `DocumentOpenerRegistration::source_scheme`;
   `VN_APPFW_PLUGIN_ABI_VERSION` moved to 46u and every plugin is rebuilt (implemented 2026-12-22).

## Consequences

- Good: a new storage medium is a provider and a picker, not an edit to every type registration; a document type
  cannot accidentally declare a medium; the recent reopen and the panel use one source spelling, and the scheme is
  preserved; `DocumentTypeInfo` has one owner per fact; the shell's Open/Save pages keep reading type facts.
- Bad / cost: one new parameter kind and one UserIO read to maintain; each product open command parses the source and
  refuses an unsupported scheme with its own sentence; the medium-provider seam is not built, so the product writers
  still call `fileSourcePath(source)` directly (`appfw-document-model.md` §9.2).
- Trigger (when to reopen): the first non-file medium (FTP, HTTP, a cloud drive), or a document type that must save
  without a file suffix. Then add a provider registered by scheme (read/write bytes for a `DocumentSource`), override
  `UserIO::askSourceAsync()` with a medium-aware chooser, and move the document type's writer off `fileSourcePath()`.
  `DocumentManager::openSource()` stays rejected until a consumer exists (`ADR-2026-12-10` option D).

## Evidence

- Design: `../design/appfw-document-model.md` 2.6-2.10 / F2 / F6 / F8 / F9; `../design/appfw-recent.md` 2.2 / F3;
  `../design/appfw-command-arguments.md` 2.27; `../design/appfw-userio.md` F3.
- Code locations that motivated the decision: `RecentDocuments::reopenFor()` (address-only argument),
  `DocumentTypeRegistration::open_command` / `open_argument` / `save_extensions`, `DocumentTypeInfo`'s derived
  `can_open` / `can_save` and opener projections, `RoboticsDocument::saveAs()` (calls `fileSourcePath()`).
- Acceptance: the source-text / `Source` parameter cases in `DocumentTest`, `RecentTest`, `UserIOPromptTest`,
  `DocumentManagerDialogTest` and the product open commands are listed in `appfw-document-model.md` §8 `T10`.

## Amendment (2026-12-22, document formats)

The three axes, the source spelling and the `Source` parameter kind stand. The save facts the type registration
declared (`can_save`, `save_extensions`) move to the document-format registry: `DocumentTypeRegistration` declares no
save facts and `DocumentTypeInfo.can_save` / `.save_extensions` derive from the type's writable formats
(`appfw-document-model.md` 2.12; `ADR-2026-12-22-a-document-format-is-a-registered-codec.md`, implemented
2026-12-22, plugin ABI 47u). The provider registry stays deferred as stated.

## Amendment (2026-12-22, document formats - the open door)

The source facts stand (a type declares no storage medium; `DocumentSource` has one canonical text spelling; the
`Source` parameter kind and `UserIO::askSourceAsync()` carry a location). `DocumentTypeInfo.can_open` (removed in this
record's refactor) returns as a derived fact - a readable format exists - and `DocumentOpenEntry` / `open_entry` are
removed: the readable formats are the type's open door and the framework's open flow (`open_document_source`) reads
them at call time (`appfw-document-model.md` 2.7 / 2.12). The format registry is
`ADR-2026-12-22-a-document-format-is-a-registered-codec.md` (implemented 2026-12-22, plugin ABI 47u).
