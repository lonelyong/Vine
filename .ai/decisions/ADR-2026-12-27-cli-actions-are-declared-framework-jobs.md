# ADR-2026-12-27: CLI actions are declared framework jobs

- Status: accepted
- Date: 2026-12-27
- Related: `../design/appfw-cli.md`, `../decisions/ADR-2026-12-27-standalone-cli-actions-are-not-commands.md`,
  `../design/app-vntest-cli.md`, `../design/appfw-app-hosts.md`, `tests/test_cli`

## Background

The previous action decision separated standalone CLI actions from session commands, but gave a product action only a
name, a hand-written usage line, a summary and a callback receiving raw tokens. The two in-tree products consequently
carried near-identical token parsers and output text, while the framework already owned a declared parameter grammar for
commands. The same gap left the CLI runner in `src/apps/common` instead of `appfw`, duplicated process-output helpers,
and gave pre-host actions no stop token or progress surface.

The trigger stated in the previous ADR for promoting the action runner onto a shared declaration contract has been met:
a second product action duplicated the grammar, and the action result/help/stream contract was drifting.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep the raw-token callback and hand-written per-product parsers (status quo) | Smallest immediate API | Duplicates token grammar, validation, help and output in every product; already diverged (`G1`, `G5`, `G7`, `G11`) |
| B. Register standalone actions as `CommandManager` commands | Reuses command declaration and result machinery | Conflates session operations with standalone jobs, makes actions require a host/plugin registry, breaks pre-host execution (`G1`, `G12`) |
| C. Declare standalone actions with the shared `CommandParameterSet` grammar, typed `CommandResult` results and an `appfw` process runner/hooks/lifecycle (chosen) | One grammar, one helper/usage generator, one result/stream/exit contract, one boot sequence; products declare jobs over their kit (`G1`, `G2`, `G4`, `G7`, `G12`) | Public CLI SDK API changes require rebuilding in-tree apps; framework must own a no-Qt stop watcher and pre-host progress lifecycle; no machine-result option until a consumer needs it |
| D. Add a separate action-only argument declaration/parser | Keeps commands untouched | Creates a second grammar and error vocabulary that drifts at the first new kind or constraint (`G1`, `G6`) |

## Decision

- A standalone action remains a pre-host process job, never a `CommandManager` command and never a command name in the
  action slot. Its declaration (`CliProductAction`) owns `name`, required `summary`, optional `description`, owning
  `parameters` (`CommandParameterSet`), `outputs` (`CommandOutput`) and `run`.
- `cliActionTableProblem()` validates the action table before parsing/pre-boot: declaration-token names, exact lookup,
  case-insensitive collision refusal against built-ins and siblings, required summary/runner and valid parameter/output
  declarations. The runner reports a malformed table as process setup failure (`CliExitCode::Failed`, 1) before any
  pre-boot answer; `parseCliInvocation()` applies the same check for direct callers.
- Action tokens parse through the shared `CommandParameterSet` grammar. Validation returns a bare problem and canonical
  `CommandArguments` at the shared `detail::validateInvocation()` seam; each surface appends the usage it renders
  (command dispatch for commands, the CLI runner for declared actions). Handlers receive canonical typed values and never
  parse raw tokens. An option-word `--help`/`-h` before `--` prints generated action help without invoking the handler;
  token positions after `--` and option values are data. Empty parameter lists mean no arguments; multiple sets follow
  the shared set-selection rules.
- A handler returns `CliActionResult` (`CommandResult`): status, message and declared outputs. The runner validates
  produced outputs with the shared `detail::outputsProblem()`, appends generated usage to `InvalidArguments`, renders
  through the shared result renderer with the process terminal width, routes success to stdout and non-success to
  stderr, and maps status to 0/1/2/3/130. A received SIGINT/SIGTERM overrides the exit code with 130/143.
- Process-level options are defined once in a private option table read by the parser and `cliHelpText()`. Value options
  accept both `--name value` and `--name=value`; non-repeatable options refuse duplicates; `--skip-plugin` and flags are
  repeatable; conflicts remain post-parse rules. Built-in action options stay in the built-in action grammar while
  product action options are declared parameters.
- `appfw::runCliFrontEnd()` owns the process sequence: parse/table validation, pre-boot answers, product-action help,
  `CliProcessHooks::prepare` (product crash identity only), framework console logging, product action or host run, the
  exception boundary and exit code. `apps::runCliFrontEnd()` keeps the product-facing signature and delegates with a
  crash-identity hook. `CliApplication` serves host actions only and refuses a pre-boot invocation constructed directly.
- A pre-host action runs with a `CliActionContext` carrying program name, a `std::stop_token` from a shared
  `std::stop_source` and `OperationProgress` backed by a foreground `ProgressHost`; the framework starts a console
  progress reporter on stderr. A shared platform `CliSignalSource` feeds both the host's Qt notifier and the pre-host
  watcher thread, so signals work without a `QCoreApplication` event loop. The first signal requests cooperative stop;
  a second request exits immediately with 130/143. Product handlers check `context.isCancelled()` after kit calls rather
  than matching diagnostic prose.
- BrepStudio and MeshStudio declare `convert` with positional input/output, format/encoding choices and MeshStudio's
  ratio/normals parameters; handlers map typed values to kit options and call the kit with the action progress range.
  Output names remain `output` and `format`, preserving the existing `output: ...` / `format: ...` text.

## Consequences

- Good: products no longer carry argv parsers, usage strings, format choice lists, result-text builders or exit-code
  mappings; the framework has one grammar, one help/usage generator, one result/stream contract and one process runner.
- Good: malformed action tables fail as setup errors before touching pre-boot paths; pre-host actions gain cancellation,
  progress and exception containment without a host or Qt event loop.
- Bad / cost: `CliProductAction` layout/runner, `CliInvocation::product_arguments`, and `CliApplication` pre-boot
  behavior are public SDK changes; in-tree front ends are rebuilt in this batch. The appfw plugin ABI is unchanged
  because no CLI type crosses the plugin boundary.
- Bad / cost: standalone actions still have no host-stage product action; adding one needs a consumer and an explicit
  contract. (Their machine result document landed later the same day: `--result-format <name>` is recorded by
  `ADR-2026-12-27-standalone-action-results-have-a-machine-document.md`.)
- Trigger (when to reopen): a product action needs a host/plugin-backed action or a boolean/switch parameter kind.
  Then extend the declared action/context contract; do not return command names to the action slot.

## Evidence

- `src/fw/appfw/sdk/vine/appfw/cli/CliAction.hpp`, `CliFrontEnd.hpp`, `CliOptions.hpp`;
  `src/fw/appfw/src/cli/CliOptions.cpp`, `CliFrontEnd.cpp`, `CliProcess.*`, `CliSignalSource.*`,
  `CliActionStopWatcher.*`, `CliListingJson.cpp`.
- `src/fw/appfw/src/CommandGrammar.*` and `CommandManager.cpp`: shared validation/output checks and bare-problem seam.
- `src/apps/common/src/ProductRun.cpp`: thin crash-identity hook wrapper.
- `src/apps/brepstudio/cli/CliActions.cpp`, `src/apps/meshstudio/cli/CliActions.cpp`: declarations and typed handlers.
- `tests/test_cli/CliActionTest.cpp`, `CliFrontEndTest.cpp`, `CliOptionsTest.cpp`, and CTest convert smokes.

## Correction (appended 2026-12-27)

MeshStudio `convert` carries only format/encoding; its `simplify` and `generate-normals` actions are separate and use
the same shared mesh-file declaration (`ADR-2026-12-27-convert-is-format-conversion-not-processing.md`). The CLI no
longer has a one-shot `exec` action; session commands run only in `repl` or a GUI host
(`ADR-2026-12-27-cli-has-no-one-shot-exec-action.md`). The declared-action contract and framework runner stand.
