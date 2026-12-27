# ADR-2026-12-27: the CLI has no one-shot exec action

- Status: accepted
- Date: 2026-12-27
- Related: `../design/appfw-cli.md` §2.1 / §2.4 / §2.5, `../design/app-vntest-cli.md` §2.4 / §2.9,
  `../decisions/ADR-2026-12-27-standalone-cli-actions-are-not-commands.md`

## Background

The CLI exposed `exec <command> [tokens...]` as a built-in process action. Session commands are `CommandManager`
operations on the open document/view; a one-shot process starts with no document and no view, so most commands refuse
with `NotApplicable` or act on an empty session. The option also kept a second command entry beside the REPL and the
GUI, with its own `--format`/`--json` result format path.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep `exec` | Scripts can invoke context-free commands and query their results | Advertises operations that need context as one-shot jobs; duplicates the command result format path; blurs session vs process boundaries |
| B. Remove `exec`; session commands run only in `repl` and a GUI host; standalone jobs are product actions (chosen) | One command entry per host; one-shot argv addresses only queries and product actions; no command result format flag to maintain | No one-shot CLI invocation of a session command; the host signal/quit CTest scripts that used `exec` are removed |
| C. Keep `exec` but only for commands declaring no requirements | Still lets scripts run a subset | The allowed subset is a second command classification; future context-free commands must decide whether to enter it, and the action still competes with product actions |

## Decision

- Remove `CliAction::Exec`, its built-in action row and its help entry. The built-in actions are `list-commands`,
  `list-plugins`, `repl`, `version` and `help`; product front ends add their declared actions.
- Remove the one-shot command payload and format fields from `CliInvocation` (`command`, `arguments`, `format`) and
  the action options `--format` / `--json` that belonged to `exec`. A query/version action retains its own `--json`;
  a standalone product action selects a machine document with the process-level `--result-format <name>`.
- `CliApplication::started()` serves only `list-commands`, `list-plugins` and `repl`. Session commands run from the
  `repl` host command on its current document/view; `list-commands` still reports every registered command and its
  requirements/availability so a caller can see what the session supports.
- A command name or `exec` in the action slot is refused as an unknown action pointing at the `repl` action. `help`
  answers about actions; session command help is available inside `repl`.
- `CliApplicationTest` keeps the query/plugin/config and REPL-refusal coverage; the old one-shot command tests and
  the `exec`-based CTest signal/open scripts are removed. Command behavior remains covered by the framework command
  suites and the GUI/plugin suites.

## Consequences

- Good: the CLI no longer advertises document-dependent commands as runnable one-shot jobs (`G1`, `G4`, `G12`); one
  command entry keeps routing, history and session state consistent; the machine result contract has one home on
  product actions.
- Bad / cost: a script that wants to create a document, modify it and save it must use the `repl` session or a product
  action; `exec --format`/`--json` command result documents are no longer a CLI surface. The two CTest scripts that
  drove a fixture command through `exec` (`vntest_cli_sigint`, `vntest_cli_stop_policies`) and the CLI open/needs-doc
  scripts are removed; the pre-host signal test remains in `CliFrontEndTest`.
- Trigger (when to reopen): a real consumer needs scripted session commands; add an explicit host-stage/batch action
  with a declared context instead of returning a generic `exec`.

## Evidence

- `src/fw/appfw/sdk/vine/appfw/cli/CliAction.hpp`, `CliOptions.hpp`, `CliApplication.hpp`: action set, invocation
  fields and host leaf contract.
- `src/fw/appfw/src/cli/CliActionTable.cpp`, `CliOptions.cpp`, `CliApplication.cpp`: built-in table, parser/help and
  host dispatch.
- `tests/test_cli/CliOptionsTest.cpp`, `CliApplicationTest.cpp`: removed action, refusal messages and query/REPL
  coverage; `tests/test_cli/CMakeLists.txt`: remaining CLI CTests.
- `.ai/design/app-vntest-cli.md`: session-only command dispatch and updated acceptance criteria.
