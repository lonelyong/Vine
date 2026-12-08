# appfw close and quit backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The current rules are `../design/appfw-close-and-quit.md`; the decision is
`../decisions/ADR-2026-12-06-close-refuses-and-quit-asks-the-product.md`. The admission half of the busy policy and
its own items are `appfw-command-manager.md`.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T3 | The abandonment warning is a test | Assert that a command ignoring its stop token makes `shutdown()` warn and continue rather than hang. | The first report of a shutdown that hung, or a command that sleeps without observing its token. | `../design/appfw-close-and-quit.md` `T6`, `P8` |
| T5 | A product installs the window close gate | A product that owns state it must not discard silently asks its own question in the window gate (unsaved documents, running work) and acts before answering it. The mechanism is landed; RobotStudio now asks at a DOCUMENT close (`robotstudio.md` `F28`) but not at quit, so closing its window still discards a dirty document. | A user quits with unsaved documents and expects the same question the document close asks. | `../design/appfw-close-and-quit.md` `F5`, `2.7`, `P7` |
| T6 | An automated GUI host declares itself unattended | The GUI leaf calls `VisualUserIO::setNonInteractive()` when nothing can answer, so rules keyed on `isInteractive()` fire. Both overrides exist; only the leaf wiring is missing. | A product's GUI is driven without a person (screenshots, automation). | `../design/appfw-close-and-quit.md` `P10` |
| T7 | A close reports its outcome | `close_document` answers when the close is REQUESTED, and whether it closed arrives later through the step; a caller that must branch on the outcome needs a channel of its own (a second result, or an event carrying the `CloseResult`). | The first caller that must branch on whether the document actually closed - a script or an agent driving `close_document`. | `../design/appfw-close-and-quit.md` `P14` |
