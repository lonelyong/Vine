# Command arguments backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The declared parameter model and the declared output contract are in the tree (see `../design/appfw-command-arguments.md`): one table per command
drives parsing, defaults and prompting for every carrier, a malformed invocation answers `InvalidArguments`
instead of `Failed`, and every result value is checked against the command's declaration before the result
leaves the manager. What follows is what is still not in the tree.

## 1. Actionable Now (No Trigger)

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T22 | One result renderer, and no answer is painted | The human rendering of a result is ONE function in appfw's public surface - the message, then one `name: value` line per leaf output, then a table for a list of records whose headers are the declared field names - called by the CLI's `cliPrintResult` and by the console panel after a dispatch (`VisualUserIO` already holds the result when it appends the message), so the panel shows a declared answer it cannot show today. The six `list_*` commands and `show_render_backends` stop painting their table; `show_help` and `toggle_console_log` move their sentence to `message`; `UserIO::putString` keeps only output that is not a result, and `clear` stays a rendering request. Cost, stated: the generic table replaces a bespoke line, so a phrasing such as `No plugin matches 'x'` is lost or becomes the message. | None - a defect of the result contract: two partial renderers (the CLI's private one and the panel's message-only one) answer one question, and the panel's consumer exists today (`../design/appfw-command-arguments.md` 2.25, 6.17, 9.2). | `../design/appfw-command-arguments.md` 2.25, C16, 6.17, 9.2; `../design/appfw-userio.md` 2.5; `../design/app-vntest-cli.md` 2.8 |

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T4 | Object parameters | a parameter declared with `object_kind` travels as a stable id, is resolved at dispatch and re-resolved by the command as needed; `document`/`view` fold into `CommandTarget` | a real command that names a document, view or plugin by name/number | `.ai/decisions/ADR-2026-10-24-command-target.md` |
| T9 | Text pipeline | a dispatch-level `a \| b` pipeline for commands without a C++ parent: only serialisable outputs, an explicit receiving parameter, a canonical record with the substituted literal, and a stop on the first non-`Success` | a real chain needs text composition with no C++ parent and the declared outputs (F15) have landed | `../design/appfw-command-arguments.md` §2.10, D7 |
| T20 | Unify the form onto `InputBox` | turn the generated form into an `InputBox` field adapter (add `PathField` with filters and `Point3dField`), so one multi-field widget backs both the `Field` API and the declaration-driven form | a second product wants a declaration-driven form, or a host wants `InputBox` to grow file/point editors independently | `../design/appfw-command-arguments.md` §2.15, 2.16 |
