# appfw progress backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The current design is `../design/appfw-progress.md`; the busy policy that gives the background role its consumer is
`../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md`.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| P1 | Finished-task history in the task list | Keep the last few finished tasks (title, outcome) by subscribing to `CommandManager::executed`; today a row disappears when its host unregisters. | A user asks "did the last operation finish, and how" after the bar and the list cleared. | `../design/appfw-progress.md` 3.1.7, 1.3 |
| P2 | The badge locates its row | Clicking the badge opens the task list focused on a background row (today it opens the list at the top). | Several background tasks run and the count alone does not tell which is which. | `../design/appfw-progress.md` 3.1.6, 3.1.7 |
| P3 | Elapsed time per row | A `started_at` on the snapshot and a duration column. | A user needs to see how long a task has been running. | `../design/appfw-progress.md` 3.1.7 |
| P4 | A per-task cancel for the console | `ConsoleProgressReporter` reports the foreground only; a background task in a console host is silent and cancellable only by `cancelAll()`. | A console host ever runs a command as a background task. | `../design/appfw-progress.md` 3.1.6 |
