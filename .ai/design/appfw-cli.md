# appfw - CLI infrastructure and standalone actions

> **Status**: living
> **Last verified**: 2026-12-27
> **Scope**: the framework CLI infrastructure under `src/fw/appfw`: the action model and action table, the shared declared parameter grammar, process-level option definitions, action results and output routing, the process runner that answers pre-host actions and starts the host, and the pre-host action execution lifecycle. It excludes product identity and crash report naming (`apps-product-template.md`), host/profile selection and plugin policy (`appfw-app-hosts.md`), command management and command arguments (`appfw-command-manager.md`, `appfw-command-arguments.md`), and each product's console behaviour (for example `app-vntest-cli.md`).
> **Sources**: `src/fw/appfw/sdk/vine/appfw/cli/CliAction.hpp`, `src/fw/appfw/sdk/vine/appfw/cli/CliFrontEnd.hpp`, `src/fw/appfw/sdk/vine/appfw/cli/CliOptions.hpp`, `src/fw/appfw/sdk/vine/appfw/cli/CliApplication.hpp`, `src/fw/appfw/sdk/vine/appfw/cli/CliAppBuilder.hpp`, `src/fw/appfw/sdk/vine/appfw/CommandDeclaration.hpp`, `src/fw/appfw/sdk/vine/appfw/CommandArguments.hpp`, `src/fw/appfw/src/CommandGrammar.cpp`, `src/fw/appfw/src/cli/` (including `CliActionTable.*`, `CliProcessOptions.*`, `CliHelp.cpp`, `CliOptions.cpp`, `CliResult.*`), `src/fw/appfw/src/JsonCommandOutputSerializer.*`, `src/apps/common/src/ProductRun.cpp`, `src/apps/common/vine/apps/CliMeshFile.hpp`, `src/apps/brepstudio/cli/CliActions.cpp`, `src/apps/meshstudio/cli/CliActions.cpp`, `tests/test_cli`.
> **Backlog**: `../backlog/appfw-cli.md`

## 1. Overview

### 1.1 Problem and background

The first CLI revision separated two concepts correctly: a `CommandManager` `Command` is a session operation on the open document/view, while a standalone CLI action is a complete process job with explicit input, output and configuration (`ADR-2026-12-27-standalone-cli-actions-are-not-commands.md`). The built-in process actions (`list-commands`, `list-plugins`, `repl`, `version`, `help`) live in the CLI host; a product front end can declare standalone actions that run before the host.

The product-action half was only an escape hatch: a descriptor held a name, a hand-written usage line, a summary and a callback receiving raw tokens. Each product therefore wrote its own option parser, validation, usage text and result text. The two in-tree products carried near-identical `parseConvertArguments()` implementations while the framework already owned a declared parameter grammar for commands. The same split caused further defects: process-option definitions were written separately in the parser and in `cliHelpText()`, so help could advertise `--on-quit <when>` while the parser accepted only `--on-quit=...`; product-action results were raw stdout/stderr strings and product-chosen `CliExitCode` values; the CLI runner, pre-boot dispatch, action lookup, result writing and exception boundary lived in `src/apps/common/src/ProductRun.cpp` while the action types were in `appfw`; duplicate helpers existed in `ProductRun.cpp` and `CliApplication.cpp`; and a pre-host action had no stop token, progress host or log initialization.

The backlog's external-subcommand and shell-completion wording also predated the action/command split, and an earlier proposal to split the command listing schema was withdrawn during the design review: the command declaration listing and command results describe one command vocabulary and share `kCommandDocumentSchema`, while the plugin listing owns its own schema.

### 1.2 Goals

- One declared model for standalone CLI actions: name, summary, description, parameter declaration, output declaration and typed runner, validated at the process boundary.
- One parameter grammar shared with commands: the same declaration, token reading, type conversion, constraints, defaults, duplicate/unknown/missing handling and generated usage/help; a product action handler receives canonical typed values and never parses tokens.
- One process-option table driving parsing, validation, duplicate policy and help, including both `--name value` and `--name=value` spellings for every value option.
- One action result contract: `CommandResult` status/message/declared outputs, framework-owned usage on invalid arguments, declared-output validation, shared text renderer, one optional machine document selected by `--result-format <name>`, and one status-to-exit-code mapping.
- One process runner in `appfw::cli`: parse, validate the action table, answer pre-host actions (`version`, `help`, declared product actions), prepare product process services through a hook, then create and run the host for host actions. The framework owns console logging; product boot supplies only product crash identity.
- A complete pre-host action context: program name, process stop token, progress surface, exception boundary and consistent log/crash preparation, with cancellation working without a `QCoreApplication` event loop.
- Product front ends declare actions and call the product kit directly; no token parser, usage string, result text writer or exit-code mapping remains in a product CLI file.

### 1.3 Non-goals

- No return to command-as-action and no one-shot command entry: `CommandManager` commands need the open session and run only in `repl` (or a GUI host).
- No product action that needs an `Application`, plugins, configuration or an open document in this revision. Product actions are pre-host standalone jobs; a future host-stage action needs a declared stage and lifecycle, not a callback that hides a host dependency.
- No plugin-registered result document format on standalone actions. A pre-host action uses the built-in result document vocabulary (`json`); a second format waits for a consumer because the action has no host or plugin serializer registry.
- No new option kind (for example a boolean switch) without a real action declaring one; `CommandParameterKind` stays the shared parameter vocabulary until a consumer needs another kind.
- No shell completion, external subcommand executables, config locking or `--timeout` control; those stay in `../backlog/appfw-cli.md`.
- No product identity, crash report naming or file-log path policy in `appfw`; product boot supplies the crash-identity hook and the CLI runner installs the console log policy itself.

### 1.4 One-paragraph conclusion

A standalone CLI action is a **declared process job**: its front end states the name, text, parameter sets, outputs and a typed handler; `appfw` validates the declaration, parses the tokens through the same grammar as commands, generates usage and help, builds the context (stop token, progress, program name), invokes the handler and renders its `CommandResult` through the framework's one output and exit-code contract. Built-in actions keep their closed host vocabulary, while the process runner, option table and result pipeline are framework-owned; `apps/common::runCliFrontEnd()` becomes a thin product boot wrapper that supplies the crash identity and product actions, and every product action becomes a declaration over its kit instead of a private argument parser.

## 2. Design Points

### 2.1 Standalone actions are not session commands (G1, G4, G12)

- What: retain the two concepts from `ADR-2026-12-27-standalone-cli-actions-are-not-commands.md`. A `Command` is a `CommandManager` session operation on a target; a `CliProductAction` is an explicitly declared standalone process job that runs before any `Application`, `QCoreApplication`, plugin load, configuration read or document.
- Why: the two jobs have different inputs, lifetime, failure semantics and owners. Commands depend on the open session and carry requirements/history; actions own explicit file/config inputs and run in a process with no session.
- Boundary: sharing the parameter declaration grammar with commands does not register an action in `CommandManager` and does not make a command name a top-level action. The `repl` action (and a GUI host) is the only command entry; the CLI has no one-shot `exec` action (`ADR-2026-12-27-cli-has-no-one-shot-exec-action.md`).

### 2.2 A declared action descriptor is validated at the process boundary (G1, G4, G11)

- What: `CliProductAction` owns `name`, required `summary`, optional `description`, owning `parameters` (`std::vector<CommandParameterSet>`), `outputs` (`std::vector<CommandOutput>`) and a runner taking `(const CliActionContext&, const CommandArguments&)` and returning `CliActionResult` (the framework's `CommandResult`). No raw token list and no hand-written `usage` string remain. `cliActionTableProblem()` is the one validation entry: `name` must be a single declaration token, matched exactly at lookup and refused case-insensitively when it collides with a built-in action name or another product action; `summary`, `run`, the shared parameter declaration rules (`declarationProblem()`) and the shared output declaration rules (`detail::outputDeclarationProblem()`) must hold. Empty `description` falls back to `summary`; empty `parameters` means the action takes no arguments; multiple sets follow the shared set-selection rules.
- Why: the declaration is the only source for parsing, help, validation and completion; a product cannot silently accept an undeclared option or advertise an option it does not accept. A missing or wrong declaration is a setup error, not a run-time surprise.
- Boundary: `runCliFrontEnd()` validates the table before any pre-boot answer and reports a malformed table as process setup failure (`CliExitCode::Failed`, exit 1, one diagnostic: `program: invalid action table: ...`) with no hook/log/application. `parseCliInvocation()` applies the same `cliActionTableProblem()` so a direct caller sees the same answer as `ok == false` with `CliParseResult::error`; an invalid table stops even `version`/`help`.

### 2.3 One declared parameter grammar for commands and actions (G1, G5, G7, G12)

- What: action parameters use the existing `CommandParameterSet` / `CommandParameter` / `CommandValue` / `CommandArguments` / `CommandOutput` / `CommandShape` declarations and the same token-reading/validation rules as commands: positional parameters, named options (`--name value`, `--name=value`, declared short names), `--` terminator, duplicate/unknown/missing refusal, kinds (`String`, `Integer`, `Double`, `Point3d`, `File`, `Directory`, `Choice`, `Source`), defaults, choices and constraints. Parsing is performed by `appfw` before the handler runs; the handler reads canonical typed values through `CommandArguments::value<T>()`.
- Why: the repository already had a complete declaration engine for commands and document creation; copying a second token parser into each product action produced three grammars and already diverged. One parser, one set of error sentences and one usage/help generator keep declaration and behavior aligned (`G1`), keep the complexity in the framework (`G7`), and let product front ends stay declarations over their kit (`G5`).
- Boundary: the grammar is shared; command-only concepts (prompting, history, target requirements, `CommandManager` dispatch) do not enter standalone actions. The shared `detail::validateInvocation()` validation seam returns canonical `CommandArguments` and a **bare** problem sentence; each surface appends the usage it renders (`CommandManager` for commands, `parseCliInvocation()` + `runCliFrontEnd()` for declared actions). Action argument text is taken verbatim from `argv` (no re-tokenisation); only the REPL line is tokenised as text. The history-oriented `kMaxCommandLineLength` bound stays on command dispatch and is not applied to standalone action arguments.
- Boundary (`--help`): for a declared action, an option-word `--help`/`-h` anywhere before the `--` terminator prints generated action help and bypasses required-parameter validation; it does not run the handler. An option value that happens to spell `-h` is data, and a token after `--` (including `--help`) is positional data. Built-in command dispatch keeps its existing first-token `--help`/`-h` rule.

### 2.4 Process options have one definition, one scope and one help generator (G4, G6, G11)

- What: process-level options (`--quiet`, `--verbose`, `--debug`, `--result-format`, `--no-plugins`, `--plugins`, `--skip-plugin`, `--plugin-dir`, `--config`, `--no-config`, `--save-config`, `--non-interactive`, `--on-quit`) are described in one private implementation table (`ProcessOptionSpec` in `CliProcessOptions.cpp`): spelling, value requirement, repeatability, scope, value label and help text. The scope separates run-wide log options (`--quiet`, `--verbose`, `--debug`, `AnyAction`), the standalone-action result document (`--result-format`, `ProductAction`) and host-configuration options (`--no-plugins`, `--plugins`, `--skip-plugin`, `--plugin-dir`, `--config`, `--no-config`, `--save-config`, `--non-interactive`, `--on-quit`, `HostAction`). The parser (`CliOptions.cpp`) and `cliHelpText()` (`CliHelp.cpp`) read that table through `detail::processOptions()`. Value options accept both `--name value` and `--name=value`; non-repeatable value options refuse a second spelling (`'--config' was given twice`); `--skip-plugin` and boolean flags are repeatable; `--on-quit` accepts `cancel`/`wait` in either spelling; `--result-format` accepts a built-in result format name (`json`) validated at parse time; conflicts that combine options remain post-parse rules, while per-option value validation (plugin list, on-quit domain, result format, paths) is applied where the value is read.
- Why: a help line that advertises a spelling the parser refuses is a contract defect; keeping the option table and the help text in one structure removes the class rather than fixing one occurrence (`G1`). A repeatability policy stated once prevents silent last-writer wins. The scope states what an option configures (`G1`, `G4`): logging describes the process and therefore reaches every executing action; the result document describes a standalone action's answer, while plugin/configuration/interaction/quit options configure the `Application` host that a standalone action does not create; accepting them where they do not apply would silently ignore them.
- Boundary: process options describe the run and appear after the action, interleaved in its option area until `--`; a process option before the action is refused. `--` ends both process and action option parsing. With no action, `--help` alone prints the grammar. The parser matches a declared action option first, so its value token is never mistaken for a process option; process-option long names are reserved from action parameters (`cliActionTableProblem()`). Any-action log options apply to host actions and standalone product actions alike; a host-scoped process option given with a product action is refused with the host named (`<action> takes no process option for the host ('--name'); it is a standalone action`), `--result-format` given with a host action is refused as applying only to a standalone product action, and pre-boot answers (`version`, `help`, product-action help) still refuse every process option because they run no action and install no logging. Built-in action options (query/version `--json`) remain their built-in action grammar; a declared product action's options are its declared parameters. An option after a pre-boot action that matches a process-option spelling is refused with the pre-boot rule, while an unknown option is refused as not an option of that action. Help states the scope split in one note under the process-option table and that process options appear after the action.

### 2.5 One result and output contract for built-in actions and standalone actions (G4, G6)

- What: a standalone action returns `CliActionResult` (`CommandResult`): status (`Success`, `Failed`, `InvalidArguments`, `NotApplicable`, `Cancelled`), human message, and values for its declared outputs. The runner validates produced outputs against the action's declared shapes through the shared `detail::outputsProblem()`, appends the generated usage to an `InvalidArguments` result, fills an action-neutral status sentence when a non-success result has no message, and renders through the shared text renderer (`cliPrintResult` / `commandResultText`) with the process terminal width from `detail::terminalColumns()`. A parse-time declared-action argument error carries `CliParseResult::usage` and reaches the same result emission path (message + generated usage, stderr, exit 2). Success output goes to stdout, non-success diagnostics to stderr, and the exit-code mapping is one `detail::cliExitCodeFor()` function: `Success` 0, `Failed` 1, `InvalidArguments` 2, `NotApplicable` 3, `Cancelled` 130; 143 is signal-derived for SIGTERM, not a `CommandStatus`. With `--result-format <name>` selected, `cliSerializeResult()` renders the validated result through the built-in document vocabulary (`json`: `kCommandDocumentSchema`, `status`, `message`, declared outputs in declaration order) and the runner prints that one document on stdout for every status, starts no progress reporter, and leaves the process exit code to carry the outcome. The parser preserves the partial `CliInvocation` on every refusal, so any parse-time refusal after the option was parsed answers the same document; a prepare-hook or process failure while a standalone action is running with the option also answers one Failed document.
- Why: raw output strings and individually chosen exit codes drifted between products and bypassed the framework's result vocabulary. A structured result lets the same action be rendered by any host medium, makes output contracts checkable, and leaves stream routing, usage rendering and exit-code mapping in one place. The runner's action-neutral fallback avoids command wording in an action error (`G6`). The machine document reuses the same declared outputs and schema as the framework's JSON result serializer (`JsonCommandOutputSerializer`), so a product gains a script contract without a second renderer (`G1`, `G7`).
- Boundary: standalone actions still return no command history, event or `CommandResult::data()` contract; `data()` remains opaque and never serialized. The machine document is the built-in `json` format (the closed private table in `CliResult.*`); host actions keep their own query/version `--json` and cannot select `--result-format`, and pre-host actions cannot use plugin-registered serializers. A received SIGINT/SIGTERM overrides the exit code with 130/143 regardless of result status; without a stop request, the status mapping applies (including `NotApplicable` 3).

### 2.6 The process runner belongs to appfw; product boot supplies hooks (G2, G3, G7)

- What: `appfw` provides `runCliFrontEnd()`: it computes the program name (`detail::cliProgramName()`), validates the product action table, parses the invocation against built-in and product action tables, answers pre-host answers (`version`, `help`, product-action help) without constructing an application or calling hooks/logging, calls `CliProcessHooks::prepare` (product crash identity), installs the framework console log policy (`--quiet`/`--verbose`/`--debug` -> `LogLevel` with a stderr/console sink), executes a standalone product action with its own lifecycle, or constructs/runs the `CliApplication` for host actions. The runner owns the exception boundary and exit code; usage/error/text writers and the terminal-width query live once in private `CliProcess.*` / `TerminalColumns.*`. `apps::runCliFrontEnd` keeps its product-facing signature and passes a hook that installs the product crash identity only.
- Why: the action type is a framework contract, so its runner, pre-boot ordering, help dispatch, output streams, exception boundary and exit code belong to the framework. A second product front end (or a tool) should not copy `ProductRun.cpp` to get the same behavior. `G2` keeps product-specific crash identity in the app-support layer and framework CLI mechanics in `appfw`; `G3` gives one ordered boot path; `G7` absorbs the sequencing once and moves the console log policy out of every product hook.
- Boundary: the hook receives the process `AppConfig` as passed to the runner and the parsed `CliInvocation`; it runs before a product action or host action and after parsing/help, never for parse errors or pre-boot answers. It must not create an `Application`/`QCoreApplication`, read configuration or create a data directory; a throw from the hook is caught by the runner and reported as `Failed`. The host leaf keeps serving host actions (queries and `repl`) from `started()`; pre-host answers are not re-implemented in the host: a directly constructed `CliApplication` with `version`, `help` or a product action is refused as a usage error (exit 2).

### 2.7 Pre-host actions receive process services: stop token, progress and failure boundary (G3, G10, G11)

- What: a standalone action runs with a `CliActionContext` containing the program name, a `std::stop_token` and an `OperationProgress` surface. The runner creates one `std::stop_source`, passes its token to the context and a copy of the source to a foreground `ProgressHost`, and starts a `ConsoleProgressReporter` whose sink writes to stderr before the handler and stops it after; `--quiet` leaves the progress host observed but starts no reporter, so the action prints no progress lines. A shared platform `CliSignalSource` (POSIX self-pipe / Windows console event plus handler) feeds both the host's Qt-notifier `CliStopWatcher` and a pre-host `CliActionStopWatcher` thread that calls `takePending()` and requests the stop source; no `QCoreApplication` event loop is needed. On POSIX the handler writes one signal-record byte per delivery into the process-wide non-blocking self-pipe and the consumer counts the drained records and keeps the last signal, so no shared counter crosses the handler/consumer threads; Windows records the request with interlocked operations and a manual-reset event. The first SIGINT/SIGTERM requests cooperative stop and records the signal; a second coalesced/repeated request exits immediately with 130/143. The runner catches handler exceptions, validates outputs, renders the result and then lets a received signal override the exit code (130 for SIGINT/Cancelled, 143 for SIGTERM). `hooks.prepare` and logging are installed before the action; signals during `prepare` or result rendering are outside the action watcher's window.
- Why: an action that reads and converts large files must be interruptible and observable like a long-running session command; a pre-host action has no `Application`/Qt event loop, so the existing host watcher cannot serve it. A context with explicit stop/progress facts keeps the action body free of process-signal code, one shared signal source avoids duplicating platform handler code, and one exception boundary prevents product stack traces or partial output from becoming an uncontrolled process exit.
- Boundary: `CliActionContext` carries no `Application`, document or view. Cancellation is cooperative: an action that ignores the token cannot be forced safely except by a second signal's immediate exit; product handlers check `context.isCancelled()` / the stop token after kit calls instead of matching the kit's diagnostic prose. Progress presentation for pre-host actions is the framework's stderr reporter; product actions do not write progress lines themselves, and `--quiet` mutes the same lines it mutes in the host's console I/O.

### 2.8 Product front ends declare actions instead of parsing argv (G2, G4, G5, G12)

- What: BrepStudio's and MeshStudio's `CliActions.*` construct `CliProductAction` declarations with the shared `apps::meshFileParameters()` block (positional `input`/`output` paths, `--format` choices from the kit, `--encoding` binary/text default binary) and `apps::meshFileOutputs()` (`output`/`format` String leaves). BrepStudio declares `convert`; MeshStudio declares `convert` (format conversion only), `simplify` (shared block plus `--ratio`) and `generate-normals` (shared block plus `--mode`). Handlers map canonical values through `apps::meshFileValues()`, validate the kit's format facts through `apps::meshFileArgumentProblem()`, call the product kit with `context.progress.range()`, and build success through `apps::meshFileSuccess()`. No private argv parser, hand-written usage string, manual duplicate/option handling or raw result text remains. The output names stay `output` and `format`, preserving the `output: ...` / `format: ...` text and feeding `--result-format json`.
- Why: the product owns the format list, its operation options and kit composition while the shared app-support header owns the common file-job declaration and success shape (`G1`, `G5`, `G7`); the framework owns tokenization, validation, help, cancellation and result rendering. Every action's help, usage, invocation and errors derive from one declaration.
- Boundary: product semantic checks that depend on the kit (resolved output format, whether a format has a text variant) are asked through the one shared refusal helper and return `InvalidArguments`; a product does not reconstruct process exit codes or output formatting. `convert` is format/encoding conversion only: `simplify` and `generate-normals` are their own actions (and the session commands with underscore names remain in the REPL). The actual work remains the product kit's (`brepstudio::kit::convertBrepFile`, `meshstudio::kit::convert`, `simplifyFile`, `generateNormalsFile`); `apps::meshFile*` is app-support for CLI declarations, not a framework conversion engine.

### 2.9 Listing schema and documentation contracts stay owned by their subject (G1, G4, G12)

- What: the command declaration listing (`list-commands --json`) and command results share `kCommandDocumentSchema` because `CommandDocumentVocabulary.hpp` states they describe one command vocabulary; the plugin listing owns its separate schema number; the version document carries no schema. Documentation and backlog use the action vocabulary consistently: external subcommands and shell completion refer to built-in/declared actions and declared parameters, `app-vntest-cli.md` and `appfw-app-hosts.md` point to this page for the shared CLI infrastructure and state their product-specific behavior, and `.ai/memory/appfw.md` carries the current CLI facts.
- Why: a schema number versions the vocabulary a consumer reads; splitting the command declaration listing from command results would make one shared vocabulary bump two numbers. Old command-as-action wording misleads new products.
- Boundary: this page owns the shared CLI/action infrastructure; product front-end behavior stays in its product pages, host/profile selection stays in `appfw-app-hosts.md`, and the action decision is recorded in `ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md` plus the erratum on the action-vs-command ADR.

### 2.10 Public API change and migration are named with the behavior change (G4, G6, G12)

- What: `CliProductAction` changes from raw tokens/usage/outcome to declared parameters/outputs and a typed `CommandResult` runner; `CliProductActionOutcome` is removed; `CliInvocation::product_arguments` becomes canonical `CommandArguments` and gains `action_help` and `result_format`; `CliParseResult` gains `usage`; `CliApplication` refuses pre-boot actions instead of answering them; `appfw::runCliFrontEnd` and `CliProcessHooks` are added. These are public SDK changes for in-tree products, which are rebuilt in the same batch. No CLI type crosses the plugin boundary, so `VN_APPFW_PLUGIN_ABI_VERSION` is unchanged.
- Why: leaving a legacy raw-token action path beside the declared one would be a second action model and a second grammar (`G1`, `G8`); naming the migration boundary keeps old and new callers from mixing contracts.
- Boundary: `apps::runCliFrontEnd` keeps its signature and remains the product-facing call; external consumers of the changed cli SDK headers recompile against the new contract.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Action declaration and table validation | `CliProductAction` declares typed parameters/outputs and a typed runner; `cliActionTableProblem()` refuses duplicate/reserved names, missing fields and invalid declarations | landed |
| F2 | Declared parameter grammar for actions | Action tokens parse through the shared declared grammar into canonical `CommandArguments`; generated usage/help; `--help`/`-h` option and `--` semantics | landed |
| F3 | Process option table and help | One option definition drives process parsing, duplicate policy and help; `--on-quit` accepts both spellings | landed |
| F4 | Action result and output contract | `CliActionResult` (`CommandResult`) with declared output validation, shared renderer, usage on invalid arguments and one exit-code mapping | landed |
| F5 | Framework process runner and hooks | `appfw` owns parse/pre-boot/action/host sequence, logging and exception boundary; `CliProcessHooks` supplies product crash identity; `apps/common` wrapper is thin | landed |
| F6 | Pre-host action lifecycle | Action context carries program, stop token and `OperationProgress`; shared signal source feeds host/action watchers, progress on stderr, exception boundary and second-signal exit | landed |
| F7 | Product `convert` action migration | BrepStudio and MeshStudio declare parameters/outputs and typed handlers; no private argv parser or raw result writer | landed |
| F8 | Listing schema and documentation alignment | Shared command vocabulary schema stays single; product/host/backlog/memory/ADR docs match the shared action infrastructure | landed |

### 3.1.1 F1 Action declaration and table validation

- **Behaviour**: `CliProductAction` has `name`, `summary`, `description`, `parameters` (`std::vector<CommandParameterSet>`), `outputs` (`std::vector<CommandOutput>`) and `run`, a `std::function<CliActionResult(const CliActionContext&, const CommandArguments&)>`. `cliActionTableProblem()` validates the table: names are declaration tokens, exact looked up and refused case-insensitively when colliding with a built-in action or another product action, `summary` and `run` are present, parameter declarations pass `declarationProblem()` and output declarations pass `detail::outputDeclarationProblem()`. The runner reports a malformed table as Failed (1) before pre-boot answers; `parseCliInvocation()` refuses it with the same message.
- **Constraints** (`C1`, `C3`, `C4`): no raw token or raw output field; no registration in `CommandManager`.
- **Requirements** (`R1`, `R2`): declarations are accepted exactly when valid; invalid tables refuse the invocation/setup before any handler runs.
- **Acceptance** (`T1`): `CliActionTest.ValidateRejectsMissingAndDuplicateFields`, `CliFrontEndTest.InvalidActionTableIsASetupFailure`.
- **Caveats** (`N1`): a reserved or colliding name is refused rather than shadowed.

### 3.1.2 F2 Declared parameter grammar for actions

- **Behaviour**: product action arguments parse with the same declaration grammar as commands: positions, named long/short options, `--name=value`, `--` terminator, defaults, required parameters, choices, numeric/text constraints, duplicate/unknown/missing diagnostics. The handler receives canonical `CommandArguments` values via `value<T>()`. Empty `parameters` takes no arguments; multiple sets follow `selectParameterSet()`. An option-word `--help`/`-h` anywhere before `--` requests generated help (`Usage: <program> <action> ...`, description, arguments, options, outputs) and no handler run. `help <action>` and `<action> --help` render the same block; the action list in `help` shows generated usage for every declared parameter set and the summary on the first line. Tokens are never re-split. Validation returns a bare problem that the parser/runner pairs with generated usage (`CliParseResult::usage`).
- **Constraints** (`C3`, `C5`): one grammar implementation; action handlers never parse token text; `kMaxCommandLineLength` stays a command-dispatch rule; built-in action option duplicates (`--json`) follow the same non-repeatable policy as process options.
- **Requirements** (`R3`, `R4`): typed values and defaults match the declaration; invalid invocation is a usage error with generated usage; `--` makes a following `--help` a value/positional.
- **Acceptance** (`T2`): `CliActionTest.ParsesDeclaredArgumentsIntoCanonicalValues`, `CliActionTest.ParsesShortOptionsAndTerminator`, `CliActionTest.ActionHelpIsAnOptionAnywhereBeforeTheTerminator`, `CliActionTest.InvalidActionArgumentsCarryGeneratedUsage`, `CliActionTest.ActionListShowsEveryParameterSet`, `CliActionTest.EmptyParameterActionTakesNoArgumentsButStillHelps`, `CliActionTest.DeclaredActionHelpNamesItsArgumentsAndOutputs`
- **Caveats** (`N2`): `--help` after `--` is data, not help; a value token that happens to spell `-h` is consumed by its option; commands keep first-token `--help`.

### 3.1.3 F3 Process option table and help

- **Behaviour**: process options are declared once in `ProcessOptionSpec` rows with spelling, value requirement, repeatability, scope, value label and help text; the parser validates values (`--plugins` split/trim, `--on-quit` accepts `cancel`/`wait`, `--result-format` accepts a built-in result format name, paths), conflicts (`--no-plugins` vs plugin selection, `--no-config` vs config write/path, log levels exclusive, list query vs `--save-config`) and placement. Process options are common to the CLI run and accepted after the action, interleaved with the action's options, until `--`; a process option before the action is refused. Action option values are kept intact and reserved common long names cannot be declared by actions. With no action, `--help` alone answers the grammar. Both `--on-quit wait` and `--on-quit=wait` work; help shows `--on-quit <when>`, `--result-format <name>` and every option from the same table, plus one note that log options apply to every executing action, `--result-format` selects a standalone action's machine document, and host options are refused with a standalone product action. Log options (`--quiet`, `--verbose`, `--debug`) are accepted for a declared product action and reach its console logging/progress; `--result-format json` is accepted for a declared product action and refused with a host action and every pre-boot action; host-scoped options are refused with a product action naming the host and option. A non-repeatable option given twice is refused anywhere after the action; `--skip-plugin` and flags are repeatable. An option after a pre-boot action matching a process option reports the pre-boot rule; an unknown option reports it is not an option of that action.
- **Constraints** (`C6`, `C7`): one definition table with any-action/product-action/host-action scope; process options follow the action (interleaved with action options until `--`), top-level `--help` is accepted with no action; a product action accepts run-wide log options and `--result-format` but no host-scoped process option, while a host action refuses `--result-format`.
- **Requirements** (`R5`, `R6`): parser and help agree on every spelling and scope; removed spellings name the replacement action; unknown result format names the installed format list.
- **Acceptance** (`T3`): `CliOptionsTest.OnQuitAcceptsBothValueSpellingsAndHelpMatches`, `CliOptionsTest.ProcessOptionHelpComesFromTheOptionTable`, `CliOptionsTest.AProductActionTakesNoHostProcessOption`, `CliOptionsTest.AProductActionAcceptsProcessLogOptions`, `CliOptionsTest.ProcessOptionsComeAfterTheAction`, `CliOptionsTest.TopLevelHelpIsAcceptedWithoutAnAction`, `CliOptionsTest.ResultFormatSelectsAStandaloneActionDocument`, `CliFrontEndTest.ProductActionAcceptsProcessLogOptionAfterItsName`.
- **Caveats** (`N3`): a value-taking option consumes the next token even if it looks like another option; use `--name=value` or check the diagnostic.

### 3.1.4 F4 Action result and output contract

- **Behaviour**: a handler returns `CliActionResult` (`CommandResult`) with a `CommandStatus`, message and optional declared outputs; the runner checks produced outputs against the declared output shapes via `detail::outputsProblem()`, turns `InvalidArguments` into the message plus generated usage, fills an action-neutral sentence for a non-success result with no message, renders through `cliPrintResult(result, declared, detail::terminalColumns())` (success stdout, non-success stderr, shared `commandResultText`), and maps status through `detail::cliExitCodeFor()`: Success 0, Failed 1, InvalidArguments 2, NotApplicable 3, Cancelled 130. Parse-time declared-action argument errors use the same result channel with `CliParseResult::usage`; when `--result-format <name>` is selected (`json` built in), `cliSerializeResult()` writes one JSON document to stdout for every status through the shared `JsonCommandOutputSerializer` declaration order, suppresses progress lines and leaves the outcome to the exit code. The parser keeps every field parsed before a refusal, so any parse-time refusal after the option was parsed answers the same document; the runner's one result emission choice also covers a prepare-hook or process failure during a standalone action with a selected format. A received SIGINT/SIGTERM overrides the exit code with 130/143; an invalid result is reported as a failed action with the validation sentence.
- **Constraints** (`C8`, `C9`, `C17`): no product-built process exit numbers or raw stream text; declared outputs are checked before rendering; the machine document renders only declared outputs and never `CommandResult::data()`.
- **Requirements** (`R7`, `R8`, `R16`): statuses map 0/1/2/3/130 (143 signal-only); text output follows the declared shapes and stream policy; action errors do not say "command"; a selected machine document is one parseable document on stdout for every status and contains the declared outputs in declaration order.
- **Acceptance** (`T4`): `CliFrontEndTest.ActionResultRendersDeclaredOutputsAndMapsStatus`, `CliFrontEndTest.ActionInvalidArgumentsGetsGeneratedUsage`, `CliFrontEndTest.InvalidActionResultIsReportedAsFailed`, `CliFrontEndTest.ProductActionPrintsMachineResultDocument`, `CliFrontEndTest.ProductActionMachineRefusalCarriesUsageAndInvalidDocument`, `CliFrontEndTest.ProductActionMachineHookFailureIsAFailedDocument`; CTest `meshstudio_cli_convert`, `brepstudio_cli_convert`.
- **Caveats** (`N4`): an action result with an undeclared output is a framework-detected failure, not a silently ignored value.

### 3.1.5 F5 Framework process runner and hooks

- **Behaviour**: `vn::appfw::runCliFrontEnd(config, actions, argc, argv, hooks)` owns the complete sequence: program name, action-table validation (Failed 1 on malformed table), parse/action help classification, pre-boot `version`/`help`, product-action help or execution, `hooks.prepare(config, invocation)` before a product action or host action (never before pre-boot answers, product-action help or parse errors), framework console logging (`--quiet`/`--verbose`/`--debug`, console sink), `createCliApplication`/`run` for host actions, exception boundary and process exit code. `vn::apps::runCliFrontEnd` keeps its product-facing signature and delegates with a hook that installs the product crash identity only. `detail::cliProgramName`/`cliWrite*`/`cliExitCodeFor` live once in appfw's CLI implementation. `CliApplication::started()` only serves host actions (`list-commands`, `list-plugins`, `repl`); a directly constructed host with a pre-boot action gets a usage error naming the pre-host rule.
- **Constraints** (`C10`, `C11`): appfw owns CLI mechanics and console logging; product hook owns crash identity only and does not create Application/QCoreApplication, read config or create a data directory; one host construction path.
- **Requirements** (`R9`, `R10`): pre-boot answers construct no `Application`/`QCoreApplication`, install no logger/crash hook, read no config and create no data directory; product hooks run before product action/host work; host actions still reach the same `CliApplication`.
- **Acceptance** (`T5`): `CliFrontEndTest.PreBootAnswersDoNotPrepareTheProcess`, `CliFrontEndTest.ProductActionRunsBeforeHost`, `CliFrontEndTest.InvalidActionTableIsASetupFailure`; CTest `vntest_cli_preboot_creates_no_data`.
- **Caveats** (`N5`): a host constructed directly with a pre-boot action refuses it as a caller usage error; `runCliFrontEnd` is the owner of pre-boot dispatch; a throw from `hooks.prepare` becomes a Failed process diagnostic.

### 3.1.6 F6 Pre-host action lifecycle

- **Behaviour**: the runner creates one `std::stop_source`, passes its token to `CliActionContext` and a copy to a foreground `ProgressHost`, starts `ConsoleProgressReporter` writing to stderr unless `--quiet` is set, and installs `CliActionStopWatcher` on a watcher thread fed by the shared `CliSignalSource`. SIGINT/SIGTERM request stop on the context (first request) and a second request exits immediately with 130/143; the handler observes `stop_token`/`isCancelled()` and receives `OperationProgress` (for example passing `context.progress.range()` to kit work); progress lines go to stderr and the reporter stops before rendering/exit. Handler exceptions are caught and reported as `Failed`; a received signal overrides the exit code with 130/143 after the result is rendered; cancellation without a signal returns `Cancelled` and 130. The shared signal source lets host `CliStopWatcher` and pre-host `CliActionStopWatcher` use the same platform handler/pipe/event code; on POSIX each signal is one record byte in the self-pipe and the consumer drains and counts them.
- **Constraints** (`C12`, `C13`): no `Application`/`QCoreApplication` in a pre-host action; cancellation is cooperative; no framework call from a signal handler; the watcher restores previous dispositions and joins its thread before the action returns.
- **Requirements** (`R11`, `R12`): a long action observes `stop_token`/progress; progress goes to stderr and `--quiet` mutes it; the watcher restores signal dispositions when the action ends; a second signal exits promptly.
- **Acceptance** (`T6`): `CliFrontEndTest.ActionContextExposesStopTokenAndProgress`, `CliFrontEndTest.ActionProgressIsReportedOnStderr`, `CliFrontEndTest.ProductActionObservesSigint`, `CliFrontEndTest.SignalSourceCarriesEveryRequestThroughThePipe`.
- **Caveats** (`N6`): an action that never polls the token cannot be stopped cooperatively; a second process signal exits immediately with the shell status.

### 3.1.7 F7 Product `convert` action migration

- **Behaviour**: `brepstudio::cli::cliActions()` declares `convert`; `meshstudio::cli::cliActions()` declares `convert`, `simplify` and `generate-normals`. Every action uses one default parameter set over the shared positional `input`/`output` (`File`), optional `--format` (`Choice` from the kit's format names) and `--encoding` (`Choice` `binary`/`text`, default `binary`); `brepstudio convert` adds `--materials` (`Choice` `single`/`per_part`, default `single`), `simplify` adds `--ratio` (`Double` in `(0,1]`, default 0.5) and `generate-normals` adds `--mode` (`Choice` `smooth`/`flat`, default `smooth`). `convert` is format/encoding conversion only: `--simplify` and `--normals` are undeclared and refused. Declared outputs are `output` and `format` (String leaves), feeding `--result-format json` without product code. Handlers read required canonical values directly, keep genuinely optional values optional, keep the kit-specific semantic checks (resolved format, text variant support), call the product kit (`convertBrepFile`, `convert`, `simplifyFile`, `generateNormalsFile`) with `context.progress.range()`, map a stopped kit call to `Cancelled`, and return `CommandResult` (Success with outputs, InvalidArguments, Failed or Cancelled). Exit codes 0/1/2 and file semantics remain.
- **Constraints** (`C14`, `C15`): product CLI files hold declarations and kit composition only; format/encoding choices come from the kit/meshio vocabulary; no duplicated parser or usage string.
- **Requirements** (`R13`, `R14`): every product action accepts its declared options, rejects undeclared/duplicate/missing/out-of-domain arguments with exit 2 and no output file; `convert` rejects the processing switches; `--help` lists the declared options; successful output reports resolved path/format.
- **Acceptance** (`T7`): CTest `brepstudio_cli_convert`, `meshstudio_cli_convert`, `meshstudio_cli_process_actions`, `meshstudio_cli_simplify_usage`, `meshstudio_cli_generate_normals_usage`, `brepstudio_cli_convert_usage`, `meshstudio_cli_convert_usage`; `CliActionTest.ParsesDeclaredArgumentsIntoCanonicalValues`, `CliActionTest.DeclaredActionHelpNamesItsArgumentsAndOutputs`.
- **Caveats** (`N7`): `--format` is an action option, not a host result format; product action argument errors carry the action's generated usage.

### 3.1.8 F8 Listing schema and documentation alignment

- **Behaviour**: `kCommandDocumentSchema` stays the single number for the command declaration listing (`list-commands --json`) and command result documents because they describe one command vocabulary; the plugin listing keeps its own `schema` number and the version document carries none. `app-vntest-cli.md`, `appfw-app-hosts.md`, the action ADRs, `.ai/README.md`, `apps-product-template.md`, `brepstudio.md`, `meshstudio.md`, `.ai/memory/appfw.md` and `.ai/backlog/appfw-cli.md` describe declared product actions, the framework runner and the backlog items (external subcommands/completion) in the current action vocabulary. `app-vntest-cli.md` is living and points to this page instead of duplicating obsolete raw-token types.
- **Constraints** (`C16`): one schema number for the shared command vocabulary; the plugin listing owns a separate number.
- **Requirements** (`R15`): listing JSON schema remains `kCommandDocumentSchema` while the plugin listing schema evolves independently.
- **Acceptance** (`T8`): `CliListingTest.CommandJsonCarriesRequirementsAndAvailability`; documentation gates (`check_ai_docs`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`, `check_public_docs`).
- **Caveats** (`N8`): a renamed public CLI field must update product pages and migration notes in the same batch.

## 4. Public Interface

### 4.1 Action declarations and execution (`src/fw/appfw/sdk/vine/appfw/cli/`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `CliAction` | process-action discriminant: built-in actions plus `ProductAction` | `CliAction.hpp`; `CliInvocation`/options live in `CliOptions.hpp` |
| `CliProductAction` | declared standalone action: name, summary, description, owning parameter sets, owning output declarations, typed runner | replaces raw token/usage/outcome fields (`CliAction.hpp`) |
| `CliActionContext` | borrowed execution facts: program name, stop token, `OperationProgress`, `isCancelled()` | no `Application`/document/view |
| `CliActionResult` | alias of `CommandResult` returned by an action handler | status/message/declared outputs |
| `CliProductActionRunner` | `std::function<CliActionResult(const CliActionContext&, const CommandArguments&)>` | handler receives canonical values |
| `cliActionTableProblem` | validates the product action table before parse/dispatch; empty when valid | setup failure in the runner (`Failed` 1); shared by parser |
| `CliInvocation` | parsed invocation: action, `product_action` with canonical `product_arguments`, `action_help`, `result_format`, `json`, `help_action`, process options | `applyTo(AppConfig&)` remains the one run-option mapping |
| `CliParseResult` | `ok`, `error`, declared-action generated `usage` | parsed invocation partial on failure |
| `parseCliInvocation` | parses argv tokens against built-in and product action tables; validates table and declared-action arguments | pure; no application |
| `cliHelpText` | grammar/action help generated from built-in table and declared actions | `help <action>` and `<action> --help` share it |
| `cliVersionText` / `cliVersionJson` | pre-boot version documents from `AppInfo` | unchanged |

### 4.2 Process runner (`src/fw/appfw/sdk/vine/appfw/cli/` and `src/apps/common`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `CliProcessHooks` | product process-service hook: `prepare(const AppConfig&, const CliInvocation&)` | crash identity only; no Application/config/data directory |
| `runCliFrontEnd` | framework CLI process runner: table validation, parse, pre-boot answers, product action or host, logging, exception boundary, exit code | appfw entry; owns ordering, streams, exceptions |
| `createCliApplication` | constructs the console host for host actions | unchanged host leaf |
| `CliApplication` | host leaf serving queries and `repl` in `started()`; refuses pre-boot actions as usage errors | pre-boot answers are not duplicated here |
| `CliStopWatcher` | host Qt-notifier stop watcher over the shared signal source | used by `CliApplication` |
| `CliActionStopWatcher` | pre-host thread watcher over the shared signal source | private; no Qt event loop needed |
| `CliSignalSource` | shared platform signal handler + wait primitive for both watchers | private |

### 4.3 Shared declarations and results (`src/fw/appfw/sdk/vine/appfw/` and private CLI helpers)

| Interface | Contract | Notes |
| --- | --- | --- |
| `CommandParameterSet` / `CommandParameter` / `CommandOutput` / `CommandShape` | declared grammar and result shapes shared by commands, document creation and actions | existing SDK types; no action-only copy |
| `CommandArguments` / `CommandValue` | canonical typed arguments and values | session commands and action handlers read `value<T>()`; canonical tokens are generated from the declaration |
| `CommandResult` | status, message, declared outputs | `CliActionResult` alias for actions |
| `DeclarationValidation` / `validateInvocation` | shared token/typed validation returns canonical arguments and a bare problem | private `CommandGrammar.hpp`; callers append their usage |
| `outputDeclarationProblem` / `outputsProblem` | shared output-declaration and produced-result validation | private `CommandGrammar.hpp`; used by commands and actions |
| `cliPrintResult` / `cliResultText` / `cliResultFormatKnown` / `cliResultFormatNames` / `cliSerializeResult` | result text rendering, built-in machine format vocabulary and document serialization (`CliResult.hpp`, private) | shared command/action result channel; JSON delegates to `JsonCommandOutputSerializer` |
| `cliWriteStdout` / `cliWriteStderr` / `cliWriteUsageError` / `cliExitCodeFor` / `cliProgramName` / `terminalColumns` | process I/O, exit-code, program-name and terminal-width helpers (`CliProcess.hpp`, `TerminalColumns.hpp`, private) | one implementation for host and runner |

### 4.4 Product boot (`src/apps/common/vine/apps/ProductRun.hpp`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `apps::runCliFrontEnd` | product wrapper: passes product crash-identity hook and action table to `appfw::runCliFrontEnd` | signature unchanged for product `main`s |
| `apps::productConfig` | shared product manifest | unchanged |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- **C1** An action is a standalone process job, never a `CommandManager` entry; a command name is never a top-level action.
- **C2** A product action runs before any `Application`, `QCoreApplication`, plugin load, configuration read or document creation.
- **C3** Action parameters are declared with the shared `CommandParameterSet` grammar; handlers receive canonical `CommandArguments` and never parse raw tokens.
- **C4** The action table is validated at the process boundary before pre-boot answers/parse lookup; duplicate, reserved and incomplete declarations are refused.
- **C5** Action handlers return `CliActionResult` (`CommandResult`); they do not construct process exit codes or write result text directly.
- **C6** Process options are defined in one table read by parser and help, each row carrying its scope: run-wide log options (`--quiet`/`--verbose`/`--debug`) apply to every executing action including a standalone product action; `--result-format` selects a standalone action's machine document and is refused with a host action; host-scoped options configure the application host and are refused with a product action; process options appear after the action until `--` (never before it), `--help` alone with no action prints the grammar, their long names are reserved from action parameters, and non-repeatable value options refuse duplicates after the action.
- **C7** `argv` tokens enter action parsing verbatim; no re-tokenisation; the history-oriented `kMaxCommandLineLength` bound is not applied to standalone actions.
- **C8** Action outputs are validated against the action's declared `CommandOutput` shapes before rendering.
- **C9** Exit-code mapping, stdout/stderr routing, usage rendering, terminal width, stream writing and action-neutral status fallback are framework-owned and shared between commands and actions; the console host's result/prompt/progress writes (`ConsoleUserIO`) and its own diagnostics (REPL quit/EOF notices included) go through the same process-stream writer.
- **C10** `appfw` owns the CLI process runner, console log policy and pre-boot ordering; product boot supplies only product-specific crash identity through the hook.
- **C11** Pre-boot answers (`version`, `help`, product-action help), parse errors and malformed-table setup errors call no hook, install no logging/crash service, create no `Application`/`QCoreApplication`, read no config and create no data directory.
- **C12** Pre-host actions receive an `OperationProgress` and `std::stop_token` backed by one shared `std::stop_source` and a no-Qt stop watcher; cancellation is cooperative; `--quiet` mutes the framework's progress reporter without hiding the progress surface from the action.
- **C13** No framework call runs inside a signal handler; on POSIX the handler writes one signal-record byte to the process-wide self-pipe (saving/restoring `errno`) and the consumer counts the drained records, while Windows records the request with interlocked operations and a manual-reset event; the watcher restores previous dispositions after the action; a second stop request exits immediately with 130/143.
- **C14** Product CLI files declare actions and compose their kit; format/encoding choices come from the kit/meshio vocabulary and no private option parser remains.
- **C15** A product semantic refusal that is a caller error returns `InvalidArguments`; the runner appends the generated usage.
- **C16** The command declaration listing and the JSON result document share `kCommandDocumentSchema`; the plugin listing owns its separate schema; the version document carries no schema.
- **C17** A standalone action's machine result document is the built-in `json` vocabulary (`kCommandDocumentSchema`, `status`, `message`, declared outputs in declaration order); `CommandResult::data()` is never serialized; stdout carries one document for every status and for every refusal after the option was parsed, a process/hook failure with a selected format answers one Failed document, and machine mode starts no progress reporter.

### 5.2 Requirements (R#)

- **R1** Valid `CliProductAction` tables parse; invalid names, reserved/duplicate names (including action parameters naming a process option), missing summary/runner and invalid parameter/output declarations are refused; the runner reports an invalid table as Failed (1) before pre-boot answers.
- **R2** `help <action>` and `<action> --help` print the same generated action help; the action list shows each declared action with generated usage and summary.
- **R3** Declared parameters convert tokens/defaults to canonical typed values; missing required, unknown, duplicate and out-of-kind/constraint values are usage errors with generated usage; empty parameter declarations take no arguments.
- **R4** `--` ends action option parsing; `--help`/`-h` after `--` is a positional/value token, while an option-word `--help`/`-h` before `--` prints action help without running the handler; option values that spell `-h` stay values; built-in commands keep first-token help.
- **R5** Every process option advertised by help is accepted by the parser with its scope (log options with any executing action including a product action; host options only with host actions and refused with a product action naming the host and option); `--on-quit wait` and `--on-quit=wait` behave identically; non-repeatable options refuse duplicates and `--skip-plugin` repeats.
- **R6** A process option before the action or outside the action's scope, an action option before the action, or a removed spelling is refused naming the placement/scope/level/replacement; no silent rewrite; top-level `--help` with no action prints the grammar; an unknown option after a pre-boot action names that action; `exec` is refused as an unknown action and points at `repl`.
- **R17** Session commands are not top-level actions: the CLI host has no one-shot `exec` action, and a command name in the action slot is refused pointing at `repl`.
- **R7** Action statuses map to `CliExitCode` Success 0, Failed 1, InvalidArguments 2, NotApplicable 3, Cancelled 130; SIGTERM/termination maps to 143 from a signal, not a status; in text mode success output goes to stdout and non-success output to stderr through the shared renderer; in machine mode the one document goes to stdout for every status.
- **R8** An action result with an undeclared or wrongly shaped output is reported as `Failed` with a diagnostic; an `InvalidArguments` message is rendered with generated usage; parse-time action argument errors use the same usage/result path (a machine document when `--result-format` is selected); action failures use action-neutral fallback text.
- **R16** `--result-format <name>` accepts only a built-in format (`json`), refuses unknown names naming the installed list, refuses host and pre-boot actions, is non-repeatable, and with `json` selected prints one JSON document on stdout for every status (including any parse-time refusal after the option was parsed and a prepare-hook/process failure during a standalone action) with no progress line.
- **R9** `runCliFrontEnd` validates the table before pre-boot answers, calls `hooks.prepare` only before a product action or host action (never pre-boot/help/parse errors/table failure), installs console logging before the action/host, catches hook/action/host exceptions and maps them to Failed.
- **R10** Pre-boot answers construct no application, read no config, install no hook/log and leave no data directory; CTest proves `version`/`help`.
- **R11** A pre-host action receives a stop token that SIGINT/SIGTERM stops and an observed progress surface; progress lines go to stderr, `--quiet` mutes them, and the reporter is stopped before the process exits; the shared signal source leaves the host watcher working after the action.
- **R12** A product action that returns `Cancelled`, or a received stop request during it, exits 130 (SIGINT/Cancelled) or 143 (SIGTERM); a received signal overrides the status-derived exit code; a second request exits immediately.
- **R13** BrepStudio's `convert` and MeshStudio's `convert`, `simplify` and `generate-normals` declarations accept their documented positional/option inputs, enforce their kit constraints and produce the kit output; undeclared/duplicate/missing/out-of-domain arguments exit 2 and write nothing.
- **R14** A successful file action reports the resolved output path and format using the existing `output:`/`format:` labels; `--help` names its options/choices.
- **R15** `list-commands --json` stays on the shared command vocabulary schema `kCommandDocumentSchema`; the plugin listing uses its own schema.

### 5.3 Invariants (N#)

- **N1** One action name has one declaration; built-in names cannot be shadowed by a product action.
- **N2** An action implementation consumes only canonical `CommandArguments` values and `CliActionContext`; it never sees raw argv tokens.
- **N3** A pre-host product action never creates an `Application`, `QCoreApplication`, plugin manager or configuration manager, and the hook does not read config or create a data directory.
- **N4** Declared outputs are the only serialized/rendered outputs; `CommandResult::data()` stays opaque and unused by the CLI renderer.
- **N5** A CLI invocation carries either a built-in query/REPL selection or a canonical product-action payload, never raw unparsed product tokens; session commands enter only through the REPL.
- **N6** Product boot code contains no CLI grammar, help, result rendering, logging or exit-code mapping.

## 6. Caveats and Traps

### 6.1 N1 A product action table with a shadowed name

- How it fails: a product declares `help` or duplicates another action; one action silently hides the other and help shows conflicting rows.
- How to detect it: `cliActionTableProblem` / `parseCliInvocation` returns a setup diagnostic naming the offending name; `CliActionTest.ValidateRejectsMissingAndDuplicateFields` and `CliFrontEndTest.InvalidActionTableIsASetupFailure`.
- How to prevent it: validate the table once at the runner boundary and in the parser; refuse collisions case-insensitively while keeping exact lookup.

### 6.2 N2 `--help` as a value or after `--`

- How it fails: an option value that spells `-h`, or a positional path named `--help` after `--`, is mistaken for a help request.
- How to detect it: `CliActionTest.ActionHelpIsAnOptionAnywhereBeforeTheTerminator` parses `--format -h`, `--help` and `-- --help`; only an option word before `--` requests help.
- How to prevent it: use `CommandArgumentReading` word classification and stop help detection at the `--` terminator; action help is action-only, commands keep first-token help.

### 6.3 N3 A pre-host action that ignores its stop token

- How it fails: SIGINT sets the stop source but the action continues its long calculation and the process does not return promptly.
- How to detect it: `CliFrontEndTest.ProductActionObservesSigint` waits for a SIGINT and asserts exit 130; an action that never polls would time out.
- How to prevent it: pass `context.progress.range()` into kit operations or poll `context.stop_token`/`context.isCancelled()`; the contract states cancellation is cooperative and a second signal exits immediately.

### 6.4 N4 Duplicate stream writers

- How it fails: a product action writes its own output or error text around the runner's rendering, duplicating or corrupting stdout/stderr, especially under the machine result document.
- How to detect it: product CLI code containing `std::cout`, `std::cerr`, `"output:"`, a usage string or `usageFailure`; `CliFrontEndTest.ActionResultRendersDeclaredOutputsAndMapsStatus`.
- How to prevent it: return `CommandResult` with message/outputs and let `cliPrintResult`/the runner own streams; product action code contains only declarations and kit calls.

### 6.5 N5 Pre-boot action accidentally constructs a host

- How it fails: a `version`/`help`/product-action help path creates `QCoreApplication`, installs a hook/logger or reads config, creating a data directory or hanging under a test with no display.
- How to detect it: `vntest_cli_preboot_creates_no_data` with a temporary HOME; `CliFrontEndTest.PreBootAnswersDoNotPrepareTheProcess` asserts the hook is not called.
- How to prevent it: keep pre-boot dispatch in `runCliFrontEnd` before hook/logging/`createCliApplication`; action help prints from the descriptor without invoking the handler.

### 6.6 N6 Host enumerated before a pre-host action

- How it fails: `CliApplication::started()` answers a `version`/`help`/product action with a second implementation whose text/exit behavior drifts from `runCliFrontEnd`.
- How to detect it: duplicate help/version formatting or a direct host construction with a pre-boot action; `CliApplication` refuses it with the pre-host rule and exit 2.
- How to prevent it: the host only serves host actions (queries and `repl`); the runner is the one pre-boot dispatcher.

### 6.7 N7 A pre-host signal source outliving its watcher

- How it fails: the watcher thread is not joined before handlers are restored, or a stale pipe byte looks like a later signal; a host watcher or test sees a spurious stop request.
- How to detect it: repeated action runs in one process (`CliFrontEndTest` runs several sequentially) or a signal request followed by a later action/host run.
- How to prevent it: `CliSignalSource` drains stale records before installing handlers, POSIX carries one record byte per signal in the self-pipe (no shared counter to lose a concurrent request), `CliActionStopWatcher` joins its thread before source destruction, and each watcher restores the previous dispositions before the next one installs.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Keep `CliProductAction` as a raw-token callback and let each product parse its own argv | Already duplicated parsers and error text across two products; violates one grammar and puts framework complexity into every app (`G1`, `G5`, `G7`, `G11`) | `../decisions/ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md` |
| D2 | Register product actions as `CommandManager` commands so they reuse command arguments | Confuses session operations with standalone jobs, makes actions depend on a host/plugin registry and break pre-host execution (`G1`, `G12`) | `../decisions/ADR-2026-12-27-standalone-cli-actions-are-not-commands.md` |
| D3 | Build a separate action-only argument declaration/parser beside `CommandParameterSet` | Duplicates kinds, constraints, token reading and usage generation; the second grammar drifts at the first new kind (`G1`, `G6`) | `../decisions/ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md` |
| D4 | Parse action arguments by constructing `CommandManager`/an `Application` | Violates pre-host/no-application contract and pays host/plugin/config cost for a pure argument parse (`G2`, `G10`) | `../decisions/ADR-2026-12-27-standalone-cli-actions-are-not-commands.md` |
| D5 | Keep raw text results and product-chosen exit codes | Bypasses result status/stream/usage contract and cannot validate declared outputs; each product re-implements rendering (`G4`, `G6`) | `../decisions/ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md` |
| D6 | Keep the CLI runner in `src/apps/common` or copy it per product | A framework action contract whose runner is not reusable; duplicate boot/help/output logic drifts (`G2`, `G7`) | `../decisions/ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md` |
| D7 | Reuse `--format` or `--json` as the process-level machine-result option for standalone actions | `--format` belongs to a product action (`convert --format`) and `--json` already names per-action documents (`version --json`, query `--json`); a second spelling/meaning per position violates one token-one meaning (`G1`, `G4`). The chosen `--result-format <name>` is recorded separately | `../decisions/ADR-2026-12-27-standalone-action-results-have-a-machine-document.md` |
| D8 | Split the command declaration listing onto its own schema number beside command results | `CommandDocumentVocabulary.hpp` states both describe one command vocabulary; splitting would make a shared vocabulary change bump two numbers with no independent consumer (`G1`, `G8`) | none |
| D9 | Apply `kMaxCommandLineLength` to standalone action arguments | The bound exists for command-line/history safety; action argv has no history and is already OS-bounded, so the rule would reject long valid job inputs (`G8`) | none |
| D10 | Accept process options before or after the action | Two option regions hide the action slot behind a global option scan; common options belong in the action's option area (`G1`, `G4`) | `../decisions/ADR-2026-12-27-process-options-follow-the-action.md` |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | Action table validation accepts valid declarations and refuses missing/duplicate/reserved names, missing summary/run and invalid declarations; malformed table is a setup failure before pre-boot | `CliActionTest.ValidateRejectsMissingAndDuplicateFields`, `CliFrontEndTest.InvalidActionTableIsASetupFailure` |
| T2 | Declared action arguments parse to canonical typed values/defaults; short options and `--` work; empty parameters take no arguments; generated help/usage (every declared set shown); option-word `--help` semantics hold | `CliActionTest.ParsesDeclaredArgumentsIntoCanonicalValues`, `CliActionTest.ParsesShortOptionsAndTerminator`, `CliActionTest.ActionHelpIsAnOptionAnywhereBeforeTheTerminator`, `CliActionTest.InvalidActionArgumentsCarryGeneratedUsage`, `CliActionTest.ActionListShowsEveryParameterSet`, `CliActionTest.EmptyParameterActionTakesNoArgumentsButStillHelps`, `CliActionTest.DeclaredActionHelpNamesItsArgumentsAndOutputs` |
| T3 | Process option parser and help agree, including both `--on-quit` spellings, after-the-action placement until `--`, refusal before the action, top-level `--help` without an action, scope (log options with product actions, host options refused), duplicate/repeat policy, combination rules for every action and wrong-level diagnostics | `CliOptionsTest.OnQuitAcceptsBothValueSpellingsAndHelpMatches`, `CliOptionsTest.ProcessOptionHelpComesFromTheOptionTable`, `CliOptionsTest.AProductActionTakesNoHostProcessOption`, `CliOptionsTest.AProductActionAcceptsProcessLogOptions`, `CliOptionsTest.ProcessOptionsComeAfterTheAction`, `CliOptionsTest.TopLevelHelpIsAcceptedWithoutAnAction`, `CliOptionsTest.ProcessOptionsAfterTheActionKeepTheirRunScope`, `CliOptionsTest.AnActionOptionValueIsNotANeededProcessOption`, `CliOptionsTest.LogLevelsAreExclusive`, `CliOptionsTest.AnOptionAtTheWrongLevelIsRefusedByItsLevel`, `CliFrontEndTest.ProductActionAcceptsProcessLogOptionAfterItsName` |
| T4 | Action results render declared outputs/streams, append usage on invalid arguments, validate outputs, use neutral fallback and map statuses to exit codes; a selected machine document answers every status including a refusal after a trailing `--result-format` | `CliFrontEndTest.ActionResultRendersDeclaredOutputsAndMapsStatus`, `CliFrontEndTest.ActionInvalidArgumentsGetsGeneratedUsage`, `CliFrontEndTest.InvalidActionResultIsReportedAsFailed`, `CliFrontEndTest.ProductActionPrintsMachineResultDocument`, `CliFrontEndTest.ProductActionMachineRefusalCarriesUsageAndInvalidDocument` |
| T5 | The framework runner answers pre-boot answers without hook/host, runs product actions before host, and rejects invalid tables before pre-boot | `CliFrontEndTest.PreBootAnswersDoNotPrepareTheProcess`, `CliFrontEndTest.ProductActionRunsBeforeHost`, `CliFrontEndTest.InvalidActionTableIsASetupFailure`; CTest `vntest_cli_preboot_creates_no_data` |
| T6 | Pre-host action context exposes stop token/progress, progress goes to stderr and `--quiet` mutes it, SIGINT stops the action and exits 130 | `CliFrontEndTest.ActionContextExposesStopTokenAndProgress`, `CliFrontEndTest.ActionProgressIsReportedOnStderr`, `CliFrontEndTest.ProductActionObservesSigint` |
| T7 | Product file actions preserve end-to-end behavior, expose generated help/usage with declared parameters and answer `--result-format json` with the declared outputs; `convert` stays conversion-only while `simplify`/`generate-normals` apply one operation | CTest `brepstudio_cli_convert`, `meshstudio_cli_convert`, `meshstudio_cli_process_actions`, `meshstudio_cli_simplify_usage`, `meshstudio_cli_generate_normals_usage`, `brepstudio_cli_convert_usage`, `meshstudio_cli_convert_usage`; `CliActionTest.DeclaredActionHelpNamesItsArgumentsAndOutputs` |
| T8 | Command listing schema stays the shared command vocabulary number and documentation gates pass | `CliListingTest.CommandJsonCarriesRequirementsAndAvailability`; `check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`, `check_doc_symbols.py`, `check_public_docs.py` |
| T9 | POSIX signal source counts every signal record and ignores a wake-only byte; no shared counter crosses handler/consumer threads | `CliFrontEndTest.SignalSourceCarriesEveryRequestThroughThePipe` |

## 9. Status and Evolution

### 9.1 Current Status

Living design, implemented in this round: `CliProductAction` declared parameters/outputs and typed runner, `cliActionTableProblem()` setup validation, action parsing/help through the shared grammar, process-option table/help generation with any-action/product-action/host-action scope, framework process runner and hooks, typed result/output validation with shared text renderer and `--result-format` machine document (built-in `json`), pre-host stop token/progress lifecycle over a shared signal source (POSIX self-pipe signal records, no shared counters; `--quiet` and machine mode mute pre-host progress), and declared BrepStudio/MeshStudio file actions (`convert`, plus MeshStudio `simplify` and `generate-normals`). The action table and lookup live once in private `CliActionTable.*`; `CliProcessOptions.*` owns the process-option table/state and reserved-name check, `CliOptions.cpp` owns the action-first parser and keeps the partial invocation on every parse refusal, `CliHelp.cpp` owns the help and version renderers; `CliResult.*` owns the result format table/serializer over `JsonCommandOutputSerializer`; `CliFrontEnd.cpp` emits every pre-host result (action, parse refusal, hook failure) through one machine/text choice; `CliReplCommand` writes notices through the shared process-stream writer and the host does not print the REPL's returned result a second time. `test_cli` covers the parser, action table/grammar, front-end runner/pre-host lifecycle and host query/plugin suite; the CLI/convert/process-action/preboot CTests pass.

### 9.2 Known Gaps and Backlog

- Shell completion, external subcommand executables, `--timeout`/`--log-file`/`--no-color`, config lock and declared capability-id mirror remain in `../backlog/appfw-cli.md`.
- A host-stage product action and a boolean/switch parameter kind are not in this batch (1.3 non-goals); add them only with a consumer trigger. A second pre-host result format or a product-specific serializer stays out of this batch; pre-host actions use the built-in `json` document table.
- Session commands have no one-shot CLI entry: they run in `repl` (or a GUI host). A scripted batch composition is the product action surface or a future host-stage/batch action, not a top-level `exec`.
- Standalone action progress is printed to stderr by the framework's console reporter; a GUI host would supply its own presenter if an action ever runs with a host.
- The pre-host action watcher is exercised by an in-process SIGINT test; a process-level SIGTERM/desktop integration case remains a possible follow-up if a fixture action executable is added.

### 9.3 Compatibility and Migration

- `CliProductAction` changes shape: `usage` and `CliProductActionOutcome` are removed; `description`, owning `parameters` and `outputs` are added; `run` changes from raw `std::span<const String>` tokens to `(const CliActionContext&, const CommandArguments&)` returning `CliActionResult` (`CommandResult`).
- `CliInvocation::product_arguments` becomes canonical `CommandArguments`; `action_help` and `result_format` are added; `CliParseResult::usage` carries declared-action generated usage and every parse refusal keeps the partial invocation (fields parsed before the refusal, `result_format` included). Parsing product-action tokens validates against the declaration and reports usage errors there.
- `CliAction::Exec` and the one-shot command invocation (`CliInvocation::command`, `arguments`, `format`, `--format`/`--json` on an `exec` action) are removed; `repl` is the only CLI command entry. `MeshStudioCli` gains `simplify` and `generate-normals` actions; its `convert` action no longer takes `--simplify`/`--normals` and its kit moves to `MESHSTUDIO_KIT_ABI_VERSION` 7 (`MeshFileOptions`). Process options are accepted after the action until `--` (never before it); top-level `--help` with no action prints the grammar, and process-option long names are reserved from action parameters.
- `apps::runCliFrontEnd` keeps its signature and delegates to `appfw::runCliFrontEnd` with a crash-identity hook. `CliApplication` refuses pre-boot actions; direct host constructions with `version`/`help`/product action are usage errors.
- These are appfw public SDK changes for in-tree apps/front ends; no CLI type crosses the plugin boundary, so the plugin ABI is unchanged. `ADR-2026-12-27-standalone-cli-actions-are-not-commands.md` retains the action-vs-command decision with an erratum pointing to `ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md`.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/cli/CliAction.hpp`, `CliFrontEnd.hpp`, `CliOptions.hpp`, `CliApplication.hpp`, `CliAppBuilder.hpp`: CLI SDK surface; action/context/result/declaration, process invocation/help/version, host leaf and builder.
- `src/fw/appfw/src/cli/CliActionTable.hpp/.cpp`, `CliProcessOptions.hpp/.cpp`, `CliOptions.cpp`, `CliHelp.cpp`, `CliFrontEnd.cpp`: built-in action table/lookup/table validation, process-option table/state and reserved-name check, action-first parser, help/version renderers, and framework process runner.
- `src/fw/appfw/src/cli/CliProcess.hpp/.cpp`, `TerminalColumns.hpp/.cpp`, `CliResult.hpp/.cpp`, `JsonCommandOutputSerializer.hpp/.cpp`: shared process I/O, exit-code, program-name, terminal-width, result text/machine-format table and helpers, and the JSON result serializer.
- `src/fw/appfw/src/cli/CliSignalSource.hpp/.cpp`, `CliActionStopWatcher.hpp/.cpp`, `CliStopWatcher.hpp/.cpp`: shared platform signal source (POSIX self-pipe signal records, Windows console events) and host/pre-host watchers.
- `src/fw/appfw/src/cli/CliListing.hpp`, `CliListingText.cpp`, `CliListingJson.cpp`, `CliReplCommand.cpp`: listings, REPL and host wiring.
- `src/fw/appfw/sdk/vine/appfw/CommandDeclaration.hpp`, `CommandArguments.hpp`, `Command.hpp`, `src/fw/appfw/src/CommandGrammar.hpp/.cpp`, `CommandManager.cpp`: shared parameter/result grammar, validation and command dispatch.
- `src/apps/common/vine/apps/ProductRun.hpp`, `src/apps/common/src/ProductRun.cpp`: product boot wrapper around the framework CLI runner and GUI front end.
- `src/apps/common/vine/apps/CliMeshFile.hpp`: header-only app-support declaration/mapping helpers shared by BrepStudio's and MeshStudio's standalone file actions.
- `src/apps/brepstudio/cli/CliActions.*`, `src/apps/meshstudio/cli/CliActions.*`: declared product actions and typed handlers.
- `tests/test_cli`: parser, action, listing, result, front-end and host test suites plus CTest smokes under `tests/test_cli/*.cmake`.

### 10.2 Documents and ADRs

- `../decisions/ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md`: declared action contract, shared grammar, framework runner and pre-host lifecycle.
- `../decisions/ADR-2026-12-27-standalone-action-results-have-a-machine-document.md`: `--result-format <name>` scope, built-in `json` document, stdout/exit contract and refused spellings.
- `../decisions/ADR-2026-12-27-standalone-cli-actions-are-not-commands.md`: action/command separation, with erratum for the declared action contract.
- `../decisions/ADR-2026-12-27-cli-has-no-one-shot-exec-action.md`: removal of the one-shot `exec` action; session commands need a session.
- `../decisions/ADR-2026-12-27-process-options-follow-the-action.md`: process options follow the action, interleaved with its options until `--`, and top-level `--help` works without an action.
- `../decisions/ADR-2026-12-27-convert-is-format-conversion-not-processing.md`: `convert` is conversion-only; `simplify` and `generate-normals` are separate file actions.
- `appfw-command-arguments.md`: declared parameter grammar, result shapes and canonical values.
- `appfw-app-hosts.md`: host profile, plugin policy and console host leaf.
- `app-vntest-cli.md`: product console front end behavior and acceptance.
- `apps-product-template.md`: product boot, identity and front-end composition.
- `../backlog/appfw-cli.md`: trigger-gated CLI work after this batch.

### 10.3 External Sources

- `std::stop_token` / `std::stop_source` cancellation model (C++20) for cooperative action cancellation.
- CLI conventions for declared options (GNU-style `--name value`, `--name=value`, `--` terminator) shared with the framework's command grammar.
