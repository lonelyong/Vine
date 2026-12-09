# Command arguments backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The declared parameter model and the declared output contract are in the tree (see `../design/appfw-command-arguments.md`): one table per command
drives parsing, defaults and prompting for every carrier, a malformed invocation answers `InvalidArguments`
instead of `Failed`, and every result value is checked against the command's declaration before the result
leaves the manager. What follows is what is still not in the tree.

## 1. Actionable Now (No Trigger)

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T19 | Product-supplied command form | the mechanism designed in `../research/appfw-command-input-forms-2026-12-08.md`: `CommandInputRequest` (command, title, sets, dispatch target), `CommandInputForm` on a `CommandInputFormRegistry` the host owns, and a visual collector that prefers a registered form over the generated one - which still answers `CommandArguments` for the one validator. Trigger fired: `robotstudio`'s `add_link` needs a parent list from the open definition; implementation pending. | fired: a product command needs UI the declaration cannot express | `../research/appfw-command-input-forms-2026-12-08.md`, `../design/appfw-command-arguments.md` §2.11, §2.15 |

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T4 | Object parameters | a parameter declared with `object_kind` travels as a stable id, is resolved at dispatch and re-resolved by the command as needed; `document`/`view` fold into `CommandTarget` | a real command that names a document, view or plugin by name/number | `.ai/decisions/ADR-2026-10-24-command-target.md` |
| T9 | Text pipeline | a dispatch-level `a \| b` pipeline for commands without a C++ parent: only serialisable outputs, an explicit receiving parameter, a canonical record with the substituted literal, and a stop on the first non-`Success` | a real chain needs text composition with no C++ parent and the declared outputs (F15) have landed | `../design/appfw-command-arguments.md` §2.10, D7 |
| T20 | Unify the form onto `InputBox` | turn the generated form into an `InputBox` field adapter (add `PathField` with filters and `Point3dField`), so one multi-field widget backs both the `Field` API and the declaration-driven form | a second product wants a declaration-driven form, or a host wants `InputBox` to grow file/point editors independently | `../design/appfw-command-arguments.md` §2.15, 2.16 |
