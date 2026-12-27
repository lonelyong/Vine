# ADR-2026-12-27: standalone CLI actions are not commands

- Status: accepted
- Date: 2026-12-27
- Related: `../design/app-vntest-cli.md` 2.15, `../design/appfw-app-hosts.md` 2.8, `../design/brepstudio.md` F8,
  `../design/meshstudio.md` 2.7, `tests/test_cli/CliOptionsTest.cpp`

## Background

The console front end mapped a first positional token that named no process action to an implicit `exec`, so a
registered `CommandManager` command could be invoked directly as a top-level action. `convert` in BrepStudio and
MeshStudio was registered that way: a `Command` subclass with no document requirement, exposed as a command, while
most commands act on the currently open document or view and require a document/GUI context.

That conflates two different jobs:

- a **session command** transforms or queries the currently open document/view; it is reached through `exec`/the
  REPL and is meaningful only inside a running application session; and
- a **standalone action** is a complete job with explicit input, output and configuration (for example
  `brepstudio-cli convert <input> <output> [--format] [--encoding]`), owns its orchestration of the product library and
  must work headless without a document, plugin host or GUI.

Mapping command names to actions advertised document/GUI commands as CLI jobs and forced a file-based job to
masquerade as a document command. The product CLI had no explicit action surface; its standalone behavior was an
implicit consequence of the command registry.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep the implicit bare-command action and register `convert` as a target-free `Command` (status quo) | One registry, declaration-driven parsing/result | Blurs session commands with standalone jobs (`G1`, `G12`); advertises document/GUI commands as top-level actions; `convert` depends on plugin/command machinery rather than owning its complete input/output/configuration behavior (`G4`, `G7`) |
| B. Add separate standalone executables under `tools/` | Each job is independent | Duplicates product identity and the process/CLI grammar; a second binary to install; no shared process contract (`G1`, `G5`, `G6`) |
| C. Let each product front end declare explicit standalone `CliProductAction`s, run before the host; commands remain session operations reached only through `exec`/REPL (chosen) | One product binary and process grammar; standalone actions are visible in the front end's action table and help; they run with no Application/plugins/QCoreApplication/document; the command registry stays session-only; `G1`, `G2`, `G4`, `G7` | Product actions do not use command parameter declarations, history, command result JSON or plugin translations; each front end owns its action parser/result text; currently no command stop source in a pre-host action |
| D. Keep one generic command registry and filter/exclude console-unavailable commands by policy | No new CLI API | The product still has to maintain a negative list and `convert` still looks like a document command; the distinction remains implicit (`G1`, `G8`, `G12`) |

## Decision

- **A top-level CLI action is a built-in process action or an explicitly declared product action.** A
  `CommandManager` command name is never accepted as a top-level action; an unknown first token is refused as an
  unknown action and names the `exec <name>` spelling. The CLI parser no longer maps bare command names to `exec`.
- **`CliProductAction` is the explicit product-action contract.** The console front end passes its action table to
  `runCliFrontEnd()`: each entry has a name, usage, one-line summary and a runner taking the tokens after the action
  name verbatim. Product actions join `help`/`help <name>` and `<action> --help`; they take no process option because
  they are complete standalone jobs with their own arguments/configuration.
- **A product action runs before the host exists.** `runCliFrontEnd()` invokes its runner before constructing
  `Application`/`QCoreApplication`, loading plugins or reading configuration/document state. It returns a process exit
  code plus optional stdout/stderr text.
- **`convert` is a standalone action, not a command.** BrepStudio and MeshStudio each declare `convert` in their own
  `cli/CliActions.*` table; the action parses input/output/format/encoding (and MeshStudio's simplify/normals
  configuration) explicitly and orchestrates the product kit directly. `BrepConvertCommand` and
  `meshstudio::ConvertCommand` are deleted from the content plugins; `exec convert` is an unknown command.
- **Commands stay session operations.** Existing document/view commands remain `CommandManager` entries reachable
  through `exec` or the REPL on an open document; the command registry, history, declared arguments and result
  renderer keep their contract.

## Consequences

- Good: the CLI's standalone surface is explicit and reviewable in one table per product; document/GUI commands are
  no longer presented as top-level actions; `brepstudio-cli convert` and `meshstudio-cli convert` run without
  documents, plugins, GUI capabilities or configuration.
- Good: the kit stays the single implementation of the operation (`convertBrepFile()`, `kit::convert()`); the front end
  explicitly owns input/output/configuration validation and orchestration.
- Bad / cost: product actions bypass the command declaration engine's generated usage and `--json` result document
  until a product action needs them; their diagnostics/usage are owned by the front end. They have no command stop
  source today (the kit's progress/cancellation contract remains for callers that pass a range).
- Trigger (when to reopen): a product action needs interactive prompting, history, a machine result document shared
  across products, or a second product action whose declaration would duplicate a larger grammar; then promote the
  action runner onto a shared declaration contract rather than returning command names to the action slot.

## Evidence

- `src/fw/appfw/sdk/vine/appfw/cli/CliOptions.hpp` and `src/fw/appfw/src/cli/CliOptions.cpp`: `CliProductAction`,
  `CliAction::ProductAction`, parser/help behavior, no command-registry lookup for action selection.
- `src/apps/common/vine/apps/ProductRun.hpp` / `src/apps/common/src/ProductRun.cpp`: action table passed explicitly and
  served before the host.
- `src/apps/brepstudio/cli/CliActions.*` and `src/apps/meshstudio/cli/CliActions.*`: explicit `convert` action tables;
  `BrepConvertCommand` / `ConvertCommand` removed.
- `tests/test_cli/CliOptionsTest.cpp`, `CliApplicationTest.cpp`, `BrepStudioConvert.cmake`,
  `MeshstudioConvert.cmake`, `MeshstudioActions.cmake`.

## Erratum (2026-12-27)

The product-action contract clauses saying a product action receives raw tokens and owns its argument parser, result
text and process exit code are superseded by
`ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md` and `../design/appfw-cli.md`: actions now declare
`CommandParameterSet` parameters, declared outputs and a typed handler returning `CommandResult`, and the framework
process runner owns parsing, help/usage, output rendering, exit codes and the pre-host lifecycle. The action-vs-command
separation, the explicit action table, the pre-host execution boundary and `convert` as a standalone action remain in
force.

The clause saying a product action takes no process option is refined by the same design: process options carry a
scope, the run-wide log options (`--quiet`/`--verbose`/`--debug`) apply to every executing action including a product
action, and only the host-scoped options (plugin policy, configuration, interaction, quit policy) are refused because
the product action answers before that host exists.

## Correction (appended 2026-12-27)

The CLI later removed the one-shot `exec` action: session commands remain a distinct concept but run only in the REPL
(or a GUI host), because most need the open document/view
(`ADR-2026-12-27-cli-has-no-one-shot-exec-action.md`). MeshStudio's standalone surface is now `convert` (format-only),
`simplify` and `generate-normals` (`ADR-2026-12-27-convert-is-format-conversion-not-processing.md`). The
action-vs-command separation and the explicit pre-host product-action table stand.
