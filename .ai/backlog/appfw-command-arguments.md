# Command arguments backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The declared parameter model and the declared output contract are in the tree (see `../design/appfw-command-arguments.md`): one table per command
drives parsing, defaults and prompting for every carrier, a malformed invocation answers `InvalidArguments`
instead of `Failed`, and every result value is checked against the command's declaration before the result
leaves the manager. What follows is what is still not in the tree.

## 1. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T4 | Object parameters | a parameter declared with `object_kind` travels as a stable id, is resolved at dispatch and re-resolved by the command as needed; `document`/`view` fold into `CommandTarget` | a real command that names a document, view or plugin by name/number | `.ai/decisions/ADR-2026-10-24-command-target.md` |
| T9 | Text pipeline | a dispatch-level `a \| b` pipeline for commands without a C++ parent: only serialisable outputs, an explicit receiving parameter, a canonical record with the substituted literal, and a stop on the first non-`Success` | a real chain needs text composition with no C++ parent and the declared outputs (F15) have landed | `../design/appfw-command-arguments.md` §2.10, D7 |
| T20 | Unify the form onto `InputBox` | turn the generated form into an `InputBox` field adapter (add `PathField` with filters and `Point3dField`), so one multi-field widget backs both the `Field` API and the declaration-driven form | a second product wants a declaration-driven form, or a host wants `InputBox` to grow file/point editors independently | `../design/appfw-command-arguments.md` §2.15, 2.16 |
| T21 | A declared output that carries rows | A result that carries rows: the DECLARATION gains a shape (a record = an ordered field table of leaf kinds; a list = one element shape repeated), the VALUE gains one storage alternative beside the leaf kinds, and the produced value is checked against the declaration at the same result funnel as a scalar (§2.13, `D21`). The rows' field schema has ONE owner. Which layer the rows are unified in is the item's first question: the declared shape above, or the `list_*` command becoming the single implementation with `--list-*` as a spelling of it (no new value type; the flag's document contract changes). A serialized-payload kind is out (`D14`, `D20`, `D21`). | A caller with no argv must read a listing's records from a command result - a parent command through `executeChild`, a GUI surface, or a host embedding the manager; `--list-*` is a front-end flag and cannot serve it. | `../design/appfw-command-arguments.md` §2.13, D8, D13, D14, D20, D21; `../design/app-vntest-cli.md` §6.4 |
