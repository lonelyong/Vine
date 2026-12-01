# Command arguments backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The declared parameter model and the declared output contract are in the tree (see `../design/appfw-command-arguments.md`): one table per command
drives parsing, defaults and prompting for every carrier, a malformed invocation answers `InvalidArguments`
instead of `Failed`, and every result value is checked against the command's declaration before the result
leaves the manager. What follows is what is still not in the tree.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T4 | Object parameters | a parameter declared with `object_kind` travels as a stable id, is resolved at dispatch and re-resolved by the command as needed; `document`/`view` fold into `CommandTarget` | a real command that names a document, view or plugin by name/number | `.ai/decisions/ADR-2026-10-24-command-target.md` |
| T9 | Text pipeline | a dispatch-level `a \| b` pipeline for commands without a C++ parent: only serialisable outputs, an explicit receiving parameter, a canonical record with the substituted literal, and a stop on the first non-`Success` | a real chain needs text composition with no C++ parent and the declared outputs (F15) have landed | `../design/appfw-command-arguments.md` §2.10, D7 |
| T19 | Product-supplied command editor | a product registers its own panel for one command (a preview, format-specific options) that `UserIO::readInputAsync()` (visual) prefers over the generated form; the panel still returns `CommandArguments` for the one validator | a product command needs UI the declaration cannot express (a preview, a multi-step wizard) | `../design/appfw-command-arguments.md` §2.11, §2.15 |
| T20 | Unify the form onto `InputBox` | turn the generated form into an `InputBox` field adapter (add `PathField` with filters and `Point3dField`), so one multi-field widget backs both the `Field` API and the declaration-driven form | a second product wants a declaration-driven form, or a host wants `InputBox` to grow file/point editors independently | `../design/appfw-command-arguments.md` §2.15, 2.16 |
| T21 | One modeless collector with a view pick | route the GUI item through `UserIO::readInputAsync()` so it shares one collector with console prompting, make the visual collector non-modal, and give the `Point3d` row a pick-in-view producer routed by `InputRouter` that writes canonical `x,y,z` through the one validator | a command needs a point picked in the 3D view rather than typed | `../decisions/ADR-2026-12-01-parameter-collection-is-one-modeless-seam.md` |
