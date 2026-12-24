# ADR-2026-12-23: The file suffix is a file-medium hint; open is file-first and names a format explicitly

- Status: accepted (implemented 2026-12-23; source-compatible, plugin ABI stays 49u)
- Date: 2026-12-23
- Related: `../design/appfw-document-model.md` 2.10 / 2.12 / F9 / F10 / C13 / C15 / C16 / R14 / R16 / N15 / T11 / T15 / T18,
  `../decisions/ADR-2026-12-22-a-document-format-is-a-registered-codec.md`,
  `../decisions/ADR-2026-12-22-the-storage-medium-is-apart-from-the-type.md`,
  `../design/apps-product-template.md` 2.6, `../design/meshstudio.md` 2.14, `../design/robotstudio.md`

## Background

The document-format registry (ADR-2026-12-22) made `open_document` take a required `type` and resolve the type's
formats by the source's path suffix; its Open page listed one row per document type, and every open named the type
before the file. That asked the user a question the file already answers: within one application a suffix is meant
to identify a document, and picking the type first is an extra step before picking the file.

Two facts pulled the design apart. First, a suffix is a hint of the **file medium only**: a format's identity is
its `(type_id, name)` pair, and a document opened from memory has no suffix at all - either the content is already
a payload (`open(payload)`), or the bytes/stream come through a non-`file` source whose format the caller already
knows (`openFormat()`). Second, if two types of one application could each register a format claiming `.stl`, the
answer to "which type is this picked file?" would depend on registration order, so a file-first open flow cannot be
unambiguous unless suffix uniqueness is a manager-wide rule.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. App-wide unique suffixes in `DocumentManager`, file-first `open_document` (`type` optional, named-only `format` for a suffix-less/non-file source), one Open entry + `OpenDocumentForm` file picker | one suffix names one format and its type, so picking a file is enough; an in-memory/non-file source names `type` + `format`; the Open page needs no type list | `registerFormat()` refuses a suffix another type already claims (a product that registered one suffix in two types is refused at load); `format` is a new named-only parameter |
| B. Keep `type` required and per-type Open rows (the 2026-12-22 state) | no new rule | asks for the type before the file; an in-memory/non-file source stays unreachable through the command (`G3`, `G7`) |
| C. A global `format` without `type` | shorter call | format names are unique only within a type, so the name would be ambiguous across types (`G4`) |
| D. Guess the format (single readable format fallback, or a format prompt) when there is no suffix | one call shape for every source | wrong for a type with several suffix-less formats; a second conversation (`D27` / `D28` of `appfw-document-model.md`, `G4`) |
| E. Keep suffix uniqueness per type and let the open flow search every type by suffix | no registration rule change | the answer to "which type is this file?" depends on registration order (`G1`) |
| F. A first-registration-wins or per-collision exemption policy | every registration succeeds | makes an ambiguous file flow look like a valid state (`G1`, `G4`) |

## Decision

Adopt **A**.

1. **One suffix names one format in the manager.** `DocumentManager::registerFormat()` refuses a suffix any format
   of any registered type already claims (logged with the claimant's format and type). `formatForExtension(extension)`
   and `readerForExtension(extension)` (no type id) answer that format across every type; the type-scoped overloads
   stay for a caller that already knows the type (the save-as selector, an explicit `type`, the Recent page).
2. **Suffix is a file-medium hint, not a format's identity.** A format is `(type_id, name)`; `extensions` may be
   empty. A suffix-less format is absent from the suffix table and from every file picker, and is reached by its
   name (`readerForFormat()`, `openFormat()`, or `open_document --type <id> --format <name>`).
3. **`open_document` is file-first.** It declares `type` (optional `String`), `input` (optional `Source`) and
   `format` (optional `String`, named only). How the format is chosen is one ladder:
   - `format` names the codec (with `type`, because a format name is unique within a type): the suffix is not read
     and the source's scheme is handed to the format's `read` - the door for an in-memory or other non-`file`
     source and for a suffix-less format;
   - otherwise a `file` source's suffix selects the format: `readerForSource(documents, type_id, source)` when
     `type` was named, `readerForSource(documents, source)` app-wide when it was not.
   With no `input` the prompt's filters follow the same scope (`openFilters(documents)` app-wide, `openFilters(documents,
   type_id)`, or the named format's own suffixes); a non-`file` scheme without `format` is refused naming the scheme
   and the `--format` remedy; a suffix no readable format claims is refused naming the readable suffixes.
4. **One Open entry, file-first.** `FilePages`'s Open page is ONE entry ("Open…", bound to `open_document` with no
   fixed values) whenever the app-wide `openFilters(documents)` is non-empty; in a GUI host the shell registers
   `OpenDocumentForm` (the `QFileDialog` itself, with the app-wide named filters) for `open_document`, which answers
   `--input file:<path>` and lets the command resolve the suffix. `DocumentFileFlow` gains the app-wide
   `openFilters(documents)`, `readerForSource(documents, source)` and `readableSuffixText(documents)` beside the
   type-scoped functions.
5. **Memory and known-format sources keep their doors.** A payload already in memory opens through
   `DocumentManager::open(payload)`; a known-format or non-`file` source opens through `openFormat()` or through
   `open_document` naming `type` + `format`. Neither guesses a format (`N15`).

## Consequences

- Every product keeps its open flow without writing a command: MeshStudio's meshio formats and RobotStudio's
  `rsdev` / `rscell` already declare disjoint suffixes, so file-first opening resolves `model`, `device` and
  `scene` by suffix alone. Launched files, the Recent page and CLI scripts keep naming `type` + `input`; the CLI
  also accepts `open_document --input file:<path>` with the suffix selecting the type.
- `registerFormat()` becomes stricter: a product that registered one suffix in two types is refused at load and
  logs the claimant. A suffix-less format is unaffected.
- `UserIO::filterGroupText()` becomes public so a product-supplied form renders the same group spelling as the
  framework picker instead of a second normalization rule (`G1`).
- No plugin ABI revision: the change adds non-virtual `DocumentManager` overloads and static `DocumentFileFlow`
  functions and moves one static helper to public; no layout or vtable changes. `VN_APPFW_PLUGIN_ABI_VERSION`
  stays 49u.
- Rejected options B-F above stay rejected: they either keep the type-first step (`G3`, `G7`), guess a format
  (`G4`), make the suffix answer depend on registration order (`G1`), or turn a naming ambiguity into a
  first-wins policy.

> **Correction (2026-12-24)**: the Recent page no longer dispatches `{type, input}` alone - a recent entry now
> records the format it was opened with and reopens through `DocumentFileFlow::readerForOpen()`, which carries
> the recorded `format` when present and does not fall back to the suffix for it
> (`ADR-2026-12-24-a-recent-entry-reopens-with-its-format.md`). The rest of this record stands.
