# ADR-2026-12-24: A save-as announces its established origin to the manager's listeners

- Status: accepted (implemented 2026-12-24; plugin ABI 51u)
- Date: 2026-12-24
- Related: `../design/appfw-document-model.md` 2.6 / F8 / C10 / R15 / D31 / T8,
  `../design/appfw-recent.md` 2.3 / F2 / N2 / 6.1 / T2

## Background

`DocumentManager::saveAs()` records a new source and format on a live document, clears its dirty flag and returns true.
`RecentDocuments` listened only to `DocumentManager::opened`, so a document saved to a new file was invisible to the
recent list unless every save-as success path called `RecentDocuments::remember(Document)` itself. Two callers did
(`app_shell`'s `SaveDocumentAsCommand` and RobotStudio's synchronous close question); a plugin or a future command
calling `DocumentManager::saveAs()` would silently lose the entry. The framework owns both ends of the fact, yet the
consistency duty sat in every caller's code (`G1`, `G5`, `G7`).

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. The manager fires `saved_as` after a successful `saveAs()` recorded source + format and called `markSaved()`; `RecentDocuments` subscribes and records the document; save-as callers drop their `remember()` call | one place announces the change, every save-as path (command, close question, plugin, headless host) reaches the recent list; no caller bookkeeping to forget; one event per successful save-as | `DocumentManager` gains an event member, so its layout changes (plugin ABI 51u); a handler may close the document during the event (covered by the dispatch lifetime rule) |
| B. Keep per-caller `remember(Document)` | no ABI change | every save-as implementation must repeat the same bookkeeping, and a new plugin or command that forgets leaves no trace in the recent list; the two copies already existed (`G1`) |
| C. `RecentDocuments` watches a command/UI event | no manager API change | the recent service would have to know which command or product performed the write, while a plugin can call `saveAs()` directly (`G2`, `G5`) |
| D. `DocumentManager` calls `RecentDocuments` directly | no public event | core services would depend on each other in both directions (`G2`); a standalone manager would carry a recent-list dependency it has no application for |

## Decision

Adopt **A**.

1. **`DocumentManager::saved_as`** (`Event<DocumentManager, DocumentEventArgs>`) fires after a successful `saveAs()`
   recorded the new source and format and called `Document::markSaved()`. A failed `saveAs()` fires nothing and changes
   nothing; `save()` keeps its origin and does not fire it.
2. **`RecentDocuments` subscribes to `opened` and `saved_as`** and records the document from both (`remember(Document)`
   remains the explicit form for a caller that has a document outside the manager events).
3. **Save-as callers carry no recent-list bookkeeping**: `SaveDocumentAsCommand` and RobotStudio's close question call
   `DocumentManager::saveAs()` and nothing else.

## Consequences

- Good: a successful save-as from any caller enters the recent list with the new source, format and title; a refused
  save-as announces nothing and records nothing; the shell and the product close question shrink to their own rules.
- Bad / cost: `VN_APPFW_PLUGIN_ABI_VERSION` moves to 51u because `DocumentManager`'s layout gained the event member;
  every plugin is rebuilt. A `saved_as` handler sees the document after the write, origin record and clean state.
- Trigger: a listener that needs to veto a save-as (this event is after the write, an announcement only) or a save
  path whose origin changes without a format (`saveAs` is the only one today).

## Evidence

- Code: `src/fw/appfw/sdk/vine/appfw/DocumentManager.hpp`, `src/fw/appfw/src/DocumentManager.cpp`,
  `src/fw/appfw/sdk/vine/appfw/RecentDocuments.hpp`, `src/fw/appfw/src/RecentDocuments.cpp`,
  `src/plugins/app_shell/src/commands/SaveDocumentAsCommand.cpp`,
  `src/apps/robotstudio/plugins/robotstudio/src/documents/CloseQuestion.cpp`.
- Tests: `DocumentTest.ASuccessfulSaveAsAnnouncesItsEstablishedOrigin`,
  `RecentDocumentsTest.ASuccessfulSaveAsIsRecordedFromTheManagerEvent`.
