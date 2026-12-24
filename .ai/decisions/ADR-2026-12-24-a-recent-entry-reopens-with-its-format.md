# ADR-2026-12-24: A recent entry keeps the format it was opened with, and one resolver answers every open request

- Status: accepted (implemented 2026-12-24; plugin ABI 50u)
- Date: 2026-12-24
- Related: `../design/appfw-recent.md` 2.2 / 2.3 / 2.4 / F2 / F3 / F4 / F6 / C3 / R3 / T2 / T3 / T6,
  `../design/appfw-document-model.md` 2.10 / 2.12 / F10 / C15 / C16 / R16 / N15 / D30 / T15 / T18,
  `../decisions/ADR-2026-12-23-file-first-open-and-an-explicit-format.md`

## Background

The file-first open revision (ADR-2026-12-23) made a file suffix a file-medium hint only and added a named `format`
as the selector for a suffix-less format or a non-`file` source. The recent list still recorded only
`{type_id, source}`, so an entry opened through a named format was not reopenable from the Recent page: the page
listed a row only when the file flow resolved the source by its suffix (`readerForSource()`) and dispatched
`open_document` with `{type, input}`. A document opened from memory (`mem:`) or through a suffix-less format was
recorded but never shown; a file opened through a named format lost which codec read it.

The same split showed up between the open command and the Recent page: `OpenDocumentCommand` carried the selection
ladder inline (named format, then the suffix of the named type or app-wide), and `RecentPage` carried a partial copy
of it. Adding the format to the page would have written a third answer to "which reader opens this request".

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Record the format on the recent entry, carry it in `RecentReopen`, and add one `DocumentFileFlow::readerForOpen(documents, source, type_id, format)` ladder that both `open_document` and the Recent page call; a recorded format that no longer resolves is not replaced by the suffix | closes the loop for explicit-format, suffix-less and non-file opens; one rule for "which reader opens this request"; an old entry without a format still resolves by suffix | `RecentDocument` / `RecentReopen` layouts change (plugin ABI 50u); an entry whose recorded format is gone is hidden until opened again |
| B. Record the format but fall back to the file suffix when it no longer resolves | a renamed format keeps the row for a file source | reopens the document through a different codec than the recorded one, or guesses a codec for a non-file source (`G4`); a stale format looks valid although the bytes were read differently |
| C. Keep `{type_id, source}` and let the page resolve by suffix (the 2026-12-23 state) | no ABI change | a non-file source and a suffix-less format are recorded but never reopened; a file opened through a named format loses that choice |
| D. Keep the ladder duplicated in `OpenDocumentCommand` and `RecentPage` | no new function | two answers to "which reader opens this request" that can drift (`G1`) |

## Decision

Adopt **A**.

1. **`RecentDocument` records the format.** Add `format` (the document's `Document::format()` at record time). The
   persisted compact JSON object names it as `format`; the reader treats the key as optional, so a record written
   before it reads back with an empty format. `RecentDocuments::remember(Document)` copies the document's format, and
   `RecentReopen` carries the same `format` from `reopenFor()`.
2. **One open-request ladder.** `DocumentFileFlow::readerForOpen(documents, source, type_id, format)` is the one
   resolver: a non-empty `format` names the codec within `type_id` (the suffix is not read; any scheme is the format's
   `read` to judge; a format without a type resolves to nothing), otherwise a `file` source's path suffix selects
   the format (within `type_id` when named, app-wide when empty). A named format that no longer answers a readable
   codec resolves to nothing - there is no suffix fallback.
3. **The Recent page asks the same resolver and dispatches what it resolved.** The page lists an entry only when
   `readerForOpen()` answers a reader, and its `open_document` command carries `type`, `format` (when recorded) and
   `input: sourceText(source)`. `OpenDocumentCommand` uses the same resolver for its suffix rung; its named-format
   rung is validated before the prompt (for the filters and the early refusal) and supplies the reader directly.

## Consequences

- `VN_APPFW_PLUGIN_ABI_VERSION` moves to 50u: `RecentDocument` and `RecentReopen` change layout, so every plugin is
  rebuilt. A caller that builds a `RecentDocument` by position must insert the `format` field (or assign by name);
  `RecentDocuments::remember(Document)` needs no change at the call site.
- The Recent page lists an entry whose recorded format no longer resolves as absent until the document is opened
  again (which records the current format). An entry persisted before the format was recorded reopens by its file
  suffix, exactly as before.
- `DocumentFileFlow::readerForOpen()` is a new static function; the existing `readerForSource()` overloads stay and
  are what the ladder calls.
- `create_document` now reports the manager's `CreationResult.reason` sentence (a missing required creation value, a
  factory refusal, an `opened` handler that closed the new document again) instead of a generic refusal.

## Evidence

- Code: `src/fw/appfw/sdk/vine/appfw/RecentDocuments.hpp`, `src/fw/appfw/src/RecentDocuments.cpp`,
  `src/fw/appfw/sdk/vine/appfw/DocumentFileFlow.hpp`, `src/fw/appfw/src/DocumentFileFlow.cpp`,
  `src/plugins/app_shell/src/commands/OpenDocumentCommand.cpp`, `src/plugins/app_shell/src/RecentPage.cpp`,
  `src/fw/appfw/sdk/vine/appfw/Plugin.hpp` (50u).
- Tests: `RecentDocumentsTest.AFormatOpenedDocumentRecordsItsFormatAndReopenCarriesIt`,
  `RecentDocumentsTest.TheListIsPersistedPerProduct`,
  `DocumentFileFlowTest.ReaderForOpenPrefersANamedFormatAndOtherwiseReadsTheFileSuffix`,
  `RecentPageTest.ARecordedFormatReopensASuffixlessEntryAndAStaleFormatIsNotOffered`.
