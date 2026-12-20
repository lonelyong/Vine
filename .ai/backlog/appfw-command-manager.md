# appfw CommandManager backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The current policy is `../design/appfw-command-manager.md` 2.3 (the two halves of the gate and the background role),
decided in `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md`.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| B1 | Per-target serialization | The busy gate refuses a document command by DECLARATION, so a task on document A blocks edits on document B. Compare the resolved document identity instead - the chain already records its target for the close gate, so the fact exists. | A user edits document B while a long task runs on A (two documents open, which the tab strip already allows). | `../design/appfw-command-manager.md` 2.3, `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` |
| B2 | A task queue | Park a refused document command and start it when the slot frees, with a visible order and a way to cancel a queued item. | A product needs "run these in order" and has a task-list UI to show the queue. | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` D7 |
| B3 | A `Background` command flag | A command declares "never take the front even when the slot is free" (a periodic sync, a precompute), so the main bar stays reserved for document work. Today the background role is only the slot-busy fallback for a non-document `LongRunning`. | Such a command appears; a product wants a task that must never steal the main bar. | `../design/appfw-command-manager.md` 2.3 |
| B4 | A distinct busy refusal reason | The busy refusal is `NotApplicable` with a detail; a separate `CommandAvailabilityReason` would let a non-UI consumer tell it from another `NotApplicable`. | A CLI script or a notification needs to distinguish "wait for the running operation" from "does not apply". | `../design/appfw-command-manager.md` 3.1.10 |
| B5 | Announce every gate transition, not only a slot claim | `availabilityChanged` fires at claim and release, but the command half also reads a foreground host the manager never claimed (a nested `LongRunning` child under a non-`LongRunning` root, or an embedder-created host). Those close the gate silently until the next refresh. A narrower registry signal (foreground push/pop, not every percent step) plus a gate-state comparison would close it without polling. | A command nests a `LongRunning` child under a non-`LongRunning` root, or an embedder creates a foreground host mid-run. | `../design/appfw-command-manager.md` 2.3 |
| B6 | A stage form of the instance overload | `executeChild(unique_ptr<Command>, portion)` for a child the parent parameterises itself and wants as a stage. The name and values overloads already have both shapes; this one has only the task shape. | A command that both builds its child and reports it inside one share of its own scale (a runtime-assembled batch). | `../design/appfw-progress.md` 2.8, `../decisions/ADR-2026-12-06-a-nested-child-is-a-task-or-a-stage.md` |
