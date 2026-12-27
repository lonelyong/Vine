# ADR-2026-12-27: process options are position-independent common options

- Status: accepted
- Date: 2026-12-27
- Related: `../design/appfw-cli.md` §2.4 / §3.1.3, `../design/app-vntest-cli.md` §3.1.2,
  `../decisions/ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md`

## Background

The CLI parser treated a command line as two disjoint regions: process options before the action and action options
after it. The rule was simple to implement, but it exposed a parser boundary to the user: `--quiet` and
`--result-format` describe the run (common options), while `--format`/`--ratio` belong to one action, yet a user had
to remember which position each family accepted. Common options such as `--quiet` are naturally written beside the
action (`meshstudio-cli simplify in.obj out.stl --quiet`), and an action declaration should own its own options without
forcing the run options to move elsewhere.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep process options before the action only | Parser has two disjoint regions | Leaks the parser layering to every user; common options fail after the action |
| B. Accept process options before or after the action until `--`, reserving their long names and letting a declared action option bind its value first (chosen) | One spelling for a common option wherever it appears; action-specific options stay owned by the action declaration | The parser must distinguish an action option's value from a process option token; actions cannot use process-option names |
| C. Declare every common option in every action's parameter table | One grammar for all options | Duplicates the process vocabulary in every product; host/product scope differences still need a separate rule; handlers would see run options they do not own |

## Decision

- Process options are common CLI options: they are accepted before the action, after the action, and interleaved with
  the action's own options, until `--`. `--` ends both process-option and action-option parsing; remaining tokens are
  action data.
- Scope stays a fact of the option and the selected action kind, never of position: log options (`--quiet`,
  `--verbose`, `--debug`) apply to every executing action; `--result-format` applies to standalone product actions and
  is refused with host actions; host-scoped options apply to host actions and are refused with product actions; pre-boot
  answers refuse every process option.
- A declared action option is matched first, so its value token stays action data (`convert ... --format --quiet`
  reports the format choice error, not a log option). Process-option long names are reserved from action parameter
  declarations and refused by `cliActionTableProblem()`.
- Duplicate detection is global across both positions: a non-repeatable process option given twice is refused even
  when one spelling precedes the action and the other follows it.
- Help calls them process options and says they may appear before or after the action until `--`; action help says the
  log options and `--result-format` may appear before or after the action while host process options are refused.
- New private helper `src/fw/appfw/src/cli/CliProcessOptions.hpp` exposes the reserved-name check from the one process
  option table, so `CliActionTable.cpp` and the parser cannot drift (`G1`).

## Consequences

- Good: a common option has one meaning at either position; users write `action --quiet` or `--quiet action` without
  learning the parser's two regions; action options remain one declared grammar (`G1`, `G4`, `G6`, `G7`).
- Bad / cost: the token-scanning path must know declared action option names to protect their values and reserves
  those names from action parameters; an action may not declare a parameter identical to a process option long name.
- Trigger (when to reopen): an action needs to own a name that collides with a process option; add an explicit
  namespace or rename the option instead of making position choose the meaning.

## Evidence

- `src/fw/appfw/src/cli/CliOptions.cpp`: process-option parsing before/after the action, action-option value binding,
  help text and duplicate detection.
- `src/fw/appfw/src/cli/CliProcessOptions.hpp`, `src/fw/appfw/src/cli/CliActionTable.cpp`: reserved-name validation.
- `tests/test_cli/CliOptionsTest.cpp`: `AProductActionAcceptsProcessLogOptions`,
  `ProcessOptionsAfterTheActionKeepTheirRunScope`, `AnActionOptionValueIsNotANeededProcessOption`,
  `AnOptionAtTheWrongLevelIsRefusedByItsLevel`; `tests/test_cli/CliActionTest.cpp`: reserved parameter validation.
