# ADR-2026-12-27: process options follow the action

- Status: accepted
- Date: 2026-12-27
- Related: `../design/appfw-cli.md` §2.4 / §3.1.3, `../design/app-vntest-cli.md` §3.1.2,
  `../decisions/ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md`

## Background

A previous revision let process options appear before or after the action. The intent was to keep common options
position-independent relative to an action's own options, but letting them precede the action creates a second option
region before the action name: the parser has to scan a global option area before it knows which action's grammar
applies, and a user can write a common option on either side of the action slot. Action options belong after their
action; common options should be accepted anywhere among those action options without moving the action boundary.

With no action at all, `--help` is still the one useful top-level request: it prints the grammar without requiring the
`help` action word.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep process options before or after the action | Common options accepted on both sides of the action name | Two option regions; the action slot is hidden behind a global option scan and the grammar exposes parser layering |
| B. Process options only before the action | The action options form one area | Common options cannot be written beside the action options, the previous defect |
| C. Action first; process options interleaved after the action until `--`, with top-level `--help` when no action is given (chosen) | One action slot and one option area; common options stay position-independent relative to action options; top-level help remains direct | A process option before the action is a usage error; `--help` is the one accepted no-action spelling |

## Decision

- The grammar is `app <action> [options] [arguments]`. The action token comes first; process options appear after the
  action, interleaved with the action's own options until `--`, and are refused before the action.
- Scope stays a fact of the option and the selected action kind, never of position: log options (`--quiet`,
  `--verbose`, `--debug`) apply to every executing action; `--result-format` applies to standalone product actions and is
  refused with host actions; host-scoped options apply to host actions and are refused with product actions; pre-boot
  answers refuse every process option.
- A declared action option is matched first, so its value token stays action data (`convert ... --format --quiet`
  reports the format choice error, not a log option). Process-option long names are reserved from action parameter
  declarations and refused by `cliActionTableProblem()`.
- Duplicate detection is global across the action's option area: a non-repeatable process option given twice is refused
  even when action options sit between the two spellings.
- With no action, `--help` alone is accepted as the top-level help request (the `Help` invocation with no topic); other
  process options without an action are refused.
- Help calls them process options and says they appear after the action until `--`; action help says the log options
  and `--result-format` may appear after the action while host process options are refused.
- Private `src/fw/appfw/src/cli/CliProcessOptions.{hpp,cpp}` owns the process-option table, lookup, parse state and
  reserved-name check; `CliOptions.cpp` owns the action-first parser and `CliHelp.cpp` renders help/version from the same
  table, so parser, help and table validation cannot drift (`G1`).

## Consequences

- Good: the action slot is unambiguous; common options have one meaning within the action's option area; users write
  `action --quiet` or interleave `--quiet` with action options without learning two regions (`G1`, `G4`, `G6`). Top-level
  `--help` works without an action word.
- Bad / cost: a process option before the action is a usage error; the token-scanning path must know declared action
  option names to protect their values and reserves those names from action parameters.
- Trigger (when to reopen): a real need for global options that cannot be spelled after the action; add a deliberate
  top-level phase rather than making position choose the meaning.

## Evidence

- `src/fw/appfw/src/cli/CliOptions.cpp`: action-first parsing, process-option scanning after the action, action-option
  value binding and top-level `--help`.
- `src/fw/appfw/src/cli/CliProcessOptions.{hpp,cpp}`, `src/fw/appfw/src/cli/CliActionTable.cpp`: process option table,
  duplicate/scope/conflict handling and reserved-name validation; `src/fw/appfw/src/cli/CliHelp.cpp`: generated help.
- `tests/test_cli/CliOptionsTest.cpp`: `ProcessOptionsComeAfterTheAction`,
  `TopLevelHelpIsAcceptedWithoutAnAction`, `AProductActionAcceptsProcessLogOptions`,
  `ProcessOptionsAfterTheActionKeepTheirRunScope`, `AnActionOptionValueIsNotANeededProcessOption`,
  `AnOptionAtTheWrongLevelIsRefusedByItsLevel`; `tests/test_cli/CliActionTest.cpp`: reserved parameter validation.
