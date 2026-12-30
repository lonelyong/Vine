# vntest-cli

> **Status**: living
> **Last verified**: 2026-12-27
> **Scope**: `vntest-cli`, the console front end of the `vntest` test-harness product: console target, identity, invocation grammar, options, exit codes, command dispatch, REPL, configuration and output streams. The shared framework CLI infrastructure (declared standalone actions, parameter grammar, process runner/hooks, pre-host lifecycle) is `appfw-cli.md`; the host contract it consumes is `appfw-app-hosts.md`.
> **Sources**: `src/apps/vntest/cli/main.cpp`, `src/apps/vntest/cli/CMakeLists.txt`, `AppBuilder.hpp`, `GuiAppBuilder.hpp`, `CommandManager.hpp`, `CommandArguments.hpp`, `UserIO.hpp`, `ConsoleUserIO.cpp`, `ConfigManager.cpp`, `src/apps/common/src/ProductRun.cpp`, `src/fw/appfw/sdk/vine/appfw/cli/`, `tests/test_appfw`, `tests/test_cli`.
> **Backlog**: `../backlog/appfw-cli.md`

## 1. Overview

### 1.1 Problem and background

`vntest`, the framework's GUI test harness, is windowed: it needs a display to start, even when the work is "open this model and print what is inside it". `tools/urdf2vine` is a non-installed developer tool with its own hard-coded argument handling, not a product surface.

A console product has to answer questions a plugin cannot:

- What is the process identity, and which data directory does it read?
- How does a command line become `CommandArguments`?
- What does success, failure, a non-applicable request or a cancellation return to the shell?
- Where do results, logs and progress go?
- What happens on SIGINT, on a pipe, or with no command at all?

Answering them inside `vntest` would mean a GUI process pretending to be a console, and answering them inside a plugin would mean a plugin owning the process.

### 1.2 Goals

- An installed `vntest-cli` console executable that runs on a machine with no display.
- The same commands, arguments, history, cancellation and command requirements (target presence, document type, host capability) as the GUI.
- A command-availability answer with a reason, shared by the GUI binding and the `list-commands` action.
- A declared invocation grammar and a stable exit-code contract.
- A REPL for interactive session commands; standalone actions cover one-shot script jobs and queries.
- Read-only configuration by default, so a query never rewrites the GUI's settings.
- Clean stream separation: results on stdout, diagnostics on stderr.
- A thin `main.cpp`; process concerns live in one host leaf, not in the app.

### 1.3 Non-goals

- No rendering and no windows; the CLI declares neither `Widgets` nor `Render`.
- No free-form command payloads: a query's `--json` carries its own declared document, and a standalone action's `--result-format json` carries its declared outputs, never `CommandResult::data()`.
- No external subcommand executables (`vntest-cli-<name>`) in this revision.
- No shell completion scripts.
- No new command hierarchy or a second argument parser.
- No GUI fallback or a `--headless` mode on `vntest`.
- No separate user configuration directory by default.

### 1.4 One-paragraph conclusion

`vntest-cli` is a separate console product that declares `HostKind::Console`, loads every plugin, and serves queries or the `repl` host command from the boot's `started()` beat. A session command declares its requirements; GUI-only commands declare `host_capabilities = Widgets` and refuse with `NotApplicable` and a reason, while text and document commands run in the REPL on the current session. Its `main` calls `apps::runCliFrontEnd()`, which delegates to the framework runner `appfw::runCliFrontEnd()`: it parses one explicit process action - a built-in action or a declared product action (for example `meshstudio-cli convert ...`) - answers `version` / `help` without constructing an application, runs a declared product action through its declared grammar/result before the host exists, otherwise boots the headless host for a query or the REPL, maps the result to an explicit exit code, and exits (`appfw-cli.md`). A command registered in `CommandManager` is a session operation, not a top-level action: it runs only in the REPL (or a GUI host); the one-shot `exec` action was removed.

## 2. Design Points

### 2.1 A separate console front end (G1, G7)

- What: `vntest-cli` is a front end inside the harness product root (`src/apps/vntest/cli/`), installed next to `vntest`, not a plugin inside it. The root states the product id once (`vn_begin_product(vntest)`), so this front end passes only its own file name (`vn_add_product(... CONSOLE NAME vntest-cli)`); both front ends scan `plugins/vine/vntest` and one install of a content plugin serves both.
- Why: a plugin cannot own `argv`, the exit code, the process identity or the decision not to create a `QApplication`. A `--headless` mode on `vntest` would still carry the GUI's identity, arguments and startup frame into every console run.
- Boundary: the CLI shares libraries and plugins with the GUI; it does not share the GUI's process or its shell. The id is the product (one plugin domain), the name is the front end (one executable).

### 2.2 A thin main: declare and run (G3, G7)

- What: `main` builds the product identity with `apps::productConfig()`, passes any declared product action table and calls `apps::runCliFrontEnd()`. That wrapper delegates to `appfw::runCliFrontEnd()`, which owns parsing, pre-boot answers, product actions, the console host and exit codes; the product wrapper supplies only the crash-identity hook.
- Why: the boot sequence already exists; a second copy in an app is where the next product diverges (`appfw-cli.md` 2.6).
- Boundary: process identity and product policy are declarations in `main`; dispatch, boot and teardown belong to the framework runner and the host leaf.

### 2.3 One product identity, two display names (G1, G6)

- What: `AppConfig::name` stays `"Vine"` so the data directory and preferences are shared; `AppConfig::product_id` is `"vntest"` - the same id the GUI front end declares - so both scan the product plugin root `plugins/vine/vntest`; `AppInfo::name` is `"Vine Test CLI"` so the `version` action and the about text name the front end. The shared facts (process name, the build's version, copyright, licence, links, credits, the crash identity line) live in `src/apps/common` (`apps::productConfig()`); `main` supplies only the display name, the product id and the description.
- Why: a plugin installed once has to reach both front ends of the product, so the id cannot be per-executable; the display name is what distinguishes them to a user, and two mains setting the same version and links is two answers to one question (G1).
- Boundary: another product (for example `meshstudio`) is isolated by a different id; the framework does not special-case the CLI.

### 2.4 One command system, two front ends (G1, G5)

- What: the `repl` action runs a host command registered by `CliApplication` whose body reads a line, calls `CommandManager::executeCommandLineAsync()` with a target of `{current document, no view}` and a `CommandAvailabilityContext` whose host capabilities are `None` and whose interactive flag comes from `UserIO`. The manager evaluates the command's requirements before the body. A session command name is never an action: there is no one-shot `exec` action because most commands need the open document/view; a standalone file job is an explicitly declared product action (2.15) instead.
- Why: names, aliases, history, cancellation, events and command requirements already have one implementation. A second command type would fork the meaning of a command, and a one-shot command declaration would advertise operations that need context as process jobs (`G1`, `G4`, `G12`).
- Boundary: the CLI decides how the host's result becomes an exit code and a stream; the command decides what the result means and declares what context it needs. Only the REPL has command lines; `argv` addresses queries and product actions.

### 2.5 `argv` is already tokenised (G4)

- What: tokens from `argv` enter action/query parsing verbatim (a product action receives canonical `CommandArguments` from its declaration). The REPL's line is the only text that goes through `tokenizeCommandLine()`.
- Why: the shell has already split and unquoted `argv`; re-tokenising a joined line loses quoting and reinterprets literal `-` tokens.
- Boundary: `CommandArguments` carries tokens, not a line; `executeCommandLineAsync()` remains the text entry.

### 2.6 Exit codes are a process contract (G4)

- What: `Success` → 0, `Failed` → 1, usage error → 2, `NotApplicable` → 3, `Cancelled` → 130; SIGTERM termination reports 143 from the signal path, not a command status. A command line that does not match the command's (or declared action's) declaration answers `InvalidArguments`, which maps to 2 like the CLI's own grammar errors, so a malformed invocation never reads as an operation that ran. The mapping is explicit code (`detail::cliExitCodeFor()`), not the `CommandStatus` value.
- Why: scripts read the number; an enum value is not a process ABI, and `NotApplicable` must not look like a failure or like success.
- Boundary: the CLI maps a command result; a command does not know process exit codes. A TEST of the CLI asserts this number and, where a sentence would be the only evidence, the `--json` document's `status` - never the human sentence itself: the sentence follows the user's UI language, so a case that greps its English words passes only on an English machine.

### 2.7 Read-only configuration by default (G4, G10)

- What: the CLI uses `ConfigPersistence::ReadOnly`; `--save-config` selects `ReadWrite`; `--no-config` selects `None`.
- Why: `list-plugins` must see the user's disabled preferences, but a query must not rewrite the GUI's file.
- Boundary: the path can be overridden with `--config`; the persistence mode still decides whether a save happens.

### 2.8 stdout for results, stderr for diagnostics (G4, G11)

- What: command output, the `list-*` actions' tables and JSON go to stdout; logs, progress, usage and errors go to stderr.
- Why: a script can capture the result without filtering the log, and `--json` stays one parseable document.
- Boundary: the two channels are chosen by the RUN MODE.
  - Session text: the REPL renders each line's result through `cliResultText()` / `commandResultText()`, the same renderer the GUI console panel calls (`../design/appfw-command-arguments.md` 2.25), with the terminal's width from `ConsoleUserIO::terminalColumns()`. `cliPrintResult()` writes success to stdout and non-success to stderr; progress goes to stderr.
  - Query documents: a query (`list-commands`, `list-plugins`, `version`) writes its own one document under `--json`, the human result channel is off, and the process exit code carries the outcome. A query document is not a command result.
  - Standalone action documents: a product action selected with `--result-format <name>` writes one JSON document on stdout for every status and starts no progress reporter (`appfw-cli.md` 2.5).
  - `consoleProgressReporter` and the logging sink write to stderr; `--quiet` and a document run suppress progress lines. `--quiet` is a log level and does not touch the result channel either way.

### 2.9 One-shot actions and the interactive session (G1, G3, G6)

- What: a one-shot run answers a pre-boot action (`version`, `help`), a query action (`list-commands`, `list-plugins`), a declared standalone product action, or enters `repl` when stdin is a terminal. Session commands are not accepted as top-level actions; they run only in the REPL, where each line calls `executeCommandLineAsync()` on the current document. `quit` / `exit` end the shell only when every open document may close (`cliReplQuitRefusal()` asks `Document::canClose()`); a document that refuses keeps the shell alive and is named, and `quit!` / `exit!` discard. End of input ends the shell after warning when documents are being discarded.
- Why: most commands need a session target; offering them one-shot would advertise operations that can only refuse. The REPL is the session that supplies context, while a standalone job must name its files explicitly and is a product action.
- Boundary: the one-shot path never prompts; a product action's declaration validates its arguments before the handler. The REPL re-resolves the current document per line and holds the session state; a one-shot run has none, so "modify then save" is a session or a standalone action's job, never two invocations.

### 2.10 SIGINT cancels and exits 130 (G10, G11)

- What: the shared platform `CliSignalSource` installs the POSIX self-pipe handler or the Windows console control handler and owns the wait primitive; the host's `CliStopWatcher` uses a `QSocketNotifier` / `QWinEventNotifier` on the application thread to call `commandManager()->cancelAll()`, `userIO()->cancelPendingInput()` (a REPL parks in a read that holds no token) and `exit(130)`. `CliApplication` owns the watcher for its lifetime, and the watcher restores the previous signal dispositions when it is destroyed. A pre-host product action uses the same source through `CliActionStopWatcher` and its own stop token/progress context before any host exists (`appfw-cli.md` 2.7).
- Why: a console user expects Ctrl-C to stop the work, and a shell expects 130. Calling framework code from a signal handler is undefined, so the handler only wakes the application thread; the pending read is unblocked through the same call shutdown uses, because a read owns its wait and holds no cancellation token.
- Boundary: `exit()` stops the loop; `run()` still owns teardown. In the host the callback is replayed per request and the resolved `QuitPolicy` decides cancel/wait/escalation; in a pre-host action the first request stops the action token and a second exits immediately with 130/143. The pipe/event is process-wide and never closed, so a handler that was already running cannot write into a closed descriptor.

### 2.11 Prompts require a TTY (G4, G11)

- What: `ConsoleUserIO::isInteractive()` reports whether stdin is a terminal; a read returns `std::nullopt` when it is not, and `--non-interactive` forces that answer.
- Why: a command that asks for a missing argument must fail in CI, not wait forever on a pipe.
- Boundary: a command may check the same flag to produce a usage message; the console implementation owns the TTY check.

### 2.12 The CLI loads plugins for its session, not a pre-filtered subset (G5, G7)

- What: every plugin in the shared domain loads, plus every plugin in its product domain `plugins/vine/vntest`; the CLI declares `HostKind::Console` and no `Widgets` / `Render`. A command's requirements decide whether it runs. `app_shell` loads and its text/document commands run; `show_commands` declares `Widgets` and refuses with `NotApplicable`. A product action (2.15) answers before this host exists and loads no plugin.
- Why: filtering plugins by capability loses the headless half of `app_shell` and `demo_plugin`; the command is the unit of applicability, not the plugin. The product domain keeps the product's own content (`demo_plugin`, `test_plugin`) invisible to every other product.
- Boundary: the plugin manager still applies ABI, dependency and product policy; the CLI does not add a second capability filter.

### 2.13 Command names express operations, not UI (G1, G12)

- What: a command that only makes sense with a presentation target declares `NeedsView` (presence) and checks the ability it needs itself (a render control, a capability interface) - a console host never has one, so the declaration is enough there; a command for one document type declares `document_types`; a command that opens a dialog declares `host_capabilities = Widgets`; a session command intended for both front ends is named for the operation (`simplify`, `inspect`) rather than the widget that usually triggers it.
- What: a text listing reads the same declared answer. `list_commands` omits a command whose requirements this host cannot satisfy (`MissingHostCapability`, `NotInteractive`) and keeps a momentary refusal (no document, no view, busy) listed; the `list-commands` action still reports every registered command with its reason, because it is the diagnostic surface. The `list_*` commands are the text counterparts of the shell's windows: `list_plugins`, `list_documents`, `list_document_types`, `list_tasks` and `list_config` each take an optional `filter` and run headless, and each declares one `rows` output - a list of records, one per row it listed after the filter (`../design/appfw-command-arguments.md` F15, `CommandShape`). The row is gathered once: the records are the data answer a caller without argv reads, and the painted text stays the human one. A flag (`current`, `enabled`, `can_create`, `foreground`) is an `Integer` 1/0 - the kind vocabulary has no boolean, and the field's NAME carries the meaning - and a stable machine spelling is a text field (`state` carries `loaded`, never the translated word).
- What: `list_documents` numbers each row (1-based, DocumentManager's open order), and `switch_document` accepts that number, a title or a type id as its optional `document` argument; with no argument it still prompts. `current_document` answers the same numbered row for the current document; both share one declared row shape (`number`, `title`, `type_id`, `current`, `modified`, `source`, `path`), where `source` is the canonical `scheme:address` text and `path` is the file path for a `file` source (empty otherwise). Code: `src/plugins/app_shell/src/commands/ListSupport.hpp`, `ListDocumentsCommand.cpp`, `CurrentDocumentCommand.cpp`.
- Why: a UI-shaped name in a script is misleading, and the requirements are the framework's applicability contract.
- Boundary: the naming rule is a convention; the enforcement is the command's `CommandRequirements` plus its own dynamic `availability()`.

### 2.14 The SDK names every fact; the console owns the medium (G1, G6, G12, G14)

- What: the two listing actions print the same facts in two media, and every word they print is an SDK name: a command document's fields are named by `CommandDocumentVocabulary.hpp` (`hostKindName()`, `hostCapabilityNames()`, `commandFlagNames()`, `commandAvailabilityReasonName()`), a plugin's own facts by `PluginManager.hpp` (`pluginStateName()`, `pluginDomainName()`, `pluginScopeName()`). The console keeps media only: `../TextTable.cpp` owns the column layout (budget, padding and the facts stacked under a row), `CliListingText.cpp` the listing's own words and rows; `CliListingJson.cpp` owns nodes, keys and key order; `CliResult.cpp` owns one run's result. `CliListing.hpp` states the four listing functions and `CliResult.hpp` the two result ones.
- Why: G1 and G6 - a word copied into a renderer drifts (the private copy this batch deleted made it possible for one medium to answer `builtin` while another answered `built-in`), and a second host would have to copy it a third time. G14 - a word describes the FACT (a command's availability, a plugin's origin), not the renderer that prints it, so its home is the fact's owner. G12 - the file names state the split.
- Boundary: a target requirement is printed once per row, from `CommandRequirements`; the legacy `CommandFlags::NeedsDocument` / `NeedsView` do not reappear in the flags list, because `Command::effectiveRequirements()` already merged them and `commandFlagNames()` names the execution characteristics only. A released name keeps its shipped spelling even where its siblings are hyphenated (`builtin` beside `all-users`): renaming one is a schema change with a version number, not a typo fix, so it waits for a document that needs a new number.

### 2.15 Product actions are standalone jobs; commands are session operations (G1, G4, G12)

- What: a top-level CLI action is either a built-in process action or a `CliProductAction` the product front end declares explicitly in its boot file (the shared declaration, grammar, runner and lifecycle are `appfw-cli.md`, not this product page). A product action is a complete standalone job with declared `CommandParameterSet` inputs, declared outputs and a typed handler receiving canonical `CommandArguments`; examples are `brepstudio-cli convert <input> <output> [--format <name>] [--encoding binary|text] [--materials single|per_part]` and `meshstudio-cli convert|simplify|generate-normals ...` orchestrating the product library directly. It runs before `Application` construction, with no QCoreApplication, plugin load, document, view or configuration read; the framework parses its arguments, answers help, validates its result and maps its status to an exit code. A `CommandManager::Command` is a session operation, generally based on the currently open document/view, and is reached only inside the REPL (or a GUI host); no command name ever selects a top-level action implicitly.
- Why: `G4`, `G12` - "convert a file" and "delete the selected face of the open document" have different subjects and inputs. A standalone job must name its input/output/configuration explicitly and work headless; a session command reads the open document's state. Mapping command names to actions advertises document/GUI commands as CLI jobs and forces a document-less action to masquerade as a command. Explicit action declarations keep each front end's standalone surface visible in one place while the command registry owns only session operations.
- Boundary: product actions do not enter the command registry, requirements, history or command result document; the framework CLI runner owns their grammar/help/result/exit contract and pre-host stop/progress lifecycle, while the product supplies the declaration and kit handler. Session commands do not become product actions; a product with a standalone operation declares it in its own CLI action table (`ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md`). `convert` is conversion-only; processing operations are separate actions.


## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Console target | `VnTestCli` target, `vntest-cli` output name, console subsystem, install to `bin` | implemented |
| F2 | Invocation parsing | One explicit action per process (`list-commands`, `list-plugins`, `repl`, `version`, `help`, or a declared product action such as `convert`/`simplify`/`generate-normals`), process options after it until `--` and top-level `--help` without an action, usage errors | implemented |
| F3 | Pre-boot version/help | Print and return without constructing an application | implemented |
| F4 | Plugin and command listing | The `list-plugins` / `list-commands` actions with requirements, availability and the generated usage, table and JSON | implemented |
| F5 | Command dispatch | Session commands run per REPL line on the current document with requirements pre-check and result rendering; no one-shot command action | implemented |
| F6 | REPL | Host command, line tokenising, `quit` / EOF | implemented |
| F7 | Configuration persistence | ReadOnly default, `--save-config`, `--no-config` | implemented |
| F8 | Signals and prompts | `QuitPolicy` on a host stop request (`cancel` 130/143, `wait` its own code, second request escalates); pre-host product actions observe the same signal source through a stop token/progress context; non-interactive reads fail | implemented |
| F9 | Logging and crash identity | stderr logging, `vntest-cli` crash name, shared product data | implemented |
| F10 | Shell and content plugins | Load `app_shell` / `demo_plugin`; text commands run, GUI commands refuse by requirement; `meshstudio` belongs to the meshstudio product | implemented |

### 3.1.1 F1 Console target

- **Behaviour**: `vn_add_product(VnTestCli CONSOLE NAME vntest-cli)` configures `OUTPUT_NAME vntest-cli`, `WIN32_EXECUTABLE FALSE`, `FOLDER vine/apps`, and installs to `${CMAKE_INSTALL_BINDIR}`. The product id comes from the root one directory up (`vn_begin_product(vntest)`, inherited), and it selects the product plugin root `plugins/vine/vntest`, shared with the GUI front end. The version the `version` action prints is the project's (`PROJECT_VERSION`), applied once by the shared identity unit.
- **Constraints** (C1, C2): console subsystem; no `QApplication` in the process; `AppConfig::product_id = "vntest"`.
- **Requirements** (R1): `vntest-cli version` writes to stdout on Windows and Linux.
- **Acceptance** (T1, T14): CTest smoke sees the version line.
- **Caveats** (N7): the id is the product's, so it is not this front end's name.

### 3.1.2 F2 Invocation parsing

- **Behaviour**: the grammar is `app <action> [options] [arguments]`. The first token in the action slot must name either a row of the closed built-in process-action table or a product action the front end declared explicitly in its `CliProductAction` table; a token naming neither is refused, and a command name or the removed `exec` is never accepted as an action. With no action, `--help` alone prints the grammar:

| Action | Arguments | Action options |
| --- | --- | --- |
| product action `<name> [tokens...]` (e.g. `convert ...`) | the action's declared `CommandParameterSet` arguments/options; parsed into canonical typed values, generated help/usage, output/configuration declared by the action | process-wide log options and `--result-format <name>` may appear after the action until `--`; host process options are refused |
| `list-commands` | none | `--json` |
| `list-plugins` | none | `--json` |
| `repl` | none | none |
| `version` | none | `--json` |
| `help [action]` | zero or one action name (built-in or declared product action) | none |

- **Behaviour**: process options are common to the run and appear **after** the action, interleaved with the action's own options until `--`; a process option before the action is refused. They are the process-wide log options `--quiet` / `--verbose` / `--debug` (exclusive), the standalone-action result document option `--result-format <name>` (`json` built in), and the host-scoped options `--no-plugins`, `--plugins a,b`, `--skip-plugin <name>`, `--plugin-dir <dir>`, `--config <file>`, `--no-config`, `--save-config`, `--non-interactive`, `--on-quit cancel|wait` or `--on-quit=cancel|wait`. With no action, `--help` alone prints the grammar. A declared action option keeps its value token (`--format --quiet` is an invalid format value, not a log option), and process-option long names are reserved from action parameters. The help text, the refusals and the parser read one private process-option table plus the built-in action table and the front end's explicit product-action declarations (`appfw-cli.md` 2.3/2.4), so an option/action spelling cannot disagree with help, and a product action appears only where its front end declared it. A product action accepts the log options (they reach its pre-host logging/progress) and `--result-format` (one machine document on stdout for every status), and refuses a host-scoped process option naming the host and option; its remaining tokens parse through its declared grammar. `CommandManager` remains the one resolver of session command names inside `repl`.
- **Constraints** (C3, C7, C11): no re-tokenisation; `--` ends process options and action options (a product action's own `--` leaves the rest as positional data); a declared product action owns its tokens through its declared `CommandParameterSet` grammar after process options are taken out; a token at the wrong scope, a process option before the action or an action option before the action is refused with that level named; top-level `--help` with no action prints the grammar; `version` and `help` take no PROCESS option (`version --json` picks which of its two documents to print and is an action option); `help <name>` names built-in or declared product actions only (session command help is available inside `repl`).
- **Requirements** (R8, R9, R21, R22): exit 2 for every usage error or unknown action; a non-TTY with no action prints the hint and exits 2; `exec` and removed flag spellings are refused with the action spelling that works; a command name is not an action and resolves only through `CommandManager` inside `repl`.
- **Acceptance** (T5, T7, T35): `CliOptionsTest` parser cases; `CliApplicationTest.ACommandNameIsNotATopLevelAction`.
- **Caveats**: built-in and multi-word product actions are hyphenated (`list-commands`, `generate-normals`) and session commands are underscored (`list_commands`, `generate_normals`); a product action such as `convert` is a standalone declared job, never a command. `help` answers about actions; session command help is available in `repl`; the tokenisation rule is §6.3.

### 3.1.3 F3 Pre-boot version/help

- **Behaviour**: the `version` action prints `Vine Test CLI <product version> (framework <framework version>, plugin ABI <n>)`, or one JSON object under `--json`; the `help` action prints the grammar and `help <action>` one action's block (including generated declared-action help from `CommandParameterSet` parameters/outputs); `--help` with no action answers the same grammar without the `help` word. Both are answered by `appfw::runCliFrontEnd()` before `Application`/hook/logging exists and take no process option: one given with either is a usage error, because an option that cannot be acted on is not silently ignored. `version --json` is the one option either takes, and it is the action's own (which of its two documents to print), not a statement about the run.
- **Constraints** (C2, C4): no Qt application, no config read, no plugin load.
- **Requirements** (R1, R2): no data directory is created.
- **Acceptance** (T1, T2, T8).
- **Caveats** (§6.1).

### 3.1.4 F4 Plugin and command listing

- **Behaviour**: the `list-plugins` action boots the host, reads ReadOnly config, and prints name, version, domain (shared/product), scope (built-in/user/all-users), state, blocked-by and path; `list-commands` prints name, group, description, flags, owner, aliases, requirements, the declared availability with its reason, and the usage generated from the command's declaration. Its JSON document is the machine schema: versioned by `schema`, it carries each command's `parameter_sets` (kind, position, required, typed default, choices, constraint) and `outputs` beside the human `usage` line; an output states its shape - a leaf `kind`, or `record` with its `fields`, or `list` with its `element`.
- **Constraints** (C4, C9): one JSON document under `--json`; no progress lines on stdout.
- **Requirements** (R3, R4, R10, R13, R20): every plugin has a state; every command exposes its requirements and declared availability; no plugin is hidden as "incompatible"; the listing reports domain/scope/product.
- **Acceptance** (T3, T4, T13, T15, T19, T22).
- **Caveats** (§6.1, §6.9, §6.12).

### 3.1.5 F5 Command dispatch in the REPL

- **Behaviour**: session commands run only inside the `repl` host command: a line is tokenised once, dispatched through `CommandManager::executeCommandLineAsync()` with a target of `{current document, no view}` and a `CommandAvailabilityContext` whose capabilities are `None` and whose interactive flag comes from `UserIO`. The manager evaluates requirements before the body; each line's result is rendered by `cliPrintResult()` (success stdout, non-success stderr) using the declared outputs read before the run, and the overall REPL status maps to the process exit code. A first argument token `--help` / `-h` of a command line prints the command's generated help without running the body. The CLI has no one-shot `exec` action; one-shot jobs are product actions or query actions.
- **Constraints** (C3, C5): no second command type; `NotApplicable` is not a failure; a static requirement failure runs no body.
- **Requirements** (R6, R11, R16, R17): a command line with missing required parameters in a non-interactive host is refused; a document-type command checks the current `typeId()`; a view ability is the command's own check and never reaches a console host; the manager and binding use the same evaluator.
- **Acceptance** (T5, T6, T17, T18, T19, T27): command lines, help, REPL modes and requirement refusals.
- **Caveats**: a session has no document until one opens; product actions act on explicit files; REPL state persists per line.

### 3.1.6 F6 REPL

- **Behaviour**: no command with a TTY enters the `repl` host command; each line is tokenised and dispatched; `quit` / `exit` end it with 0 only when every open document may close - otherwise the refusal is printed and the shell continues - `quit!` / `exit!` discard and end, and EOF ends it with 0 after warning when documents are being discarded; SIGINT cancels the live chain and exits 130.
- **Constraints** (C8): the REPL is a host command, not a second dispatch path.
- **Requirements** (R9): non-TTY with no command is a usage error, not a REPL.
- **Acceptance** (T10, T12, T28).
- **Caveats** (N6): cancellation must unblock the pending read.

### 3.1.7 F7 Configuration persistence

- **Behaviour**: ReadOnly default; `--save-config` selects ReadWrite; `--no-config` selects None; `--config <file>` selects the path.
- **Constraints** (C5): ReadOnly never writes.
- **Requirements** (R5): `list-commands` and `list-plugins` leave the file byte-identical.
- **Acceptance** (T8).
- **Caveats** (N4).

### 3.1.8 F8 Signals and prompts

- **Behaviour**: a stop request is answered by the resolved `QuitPolicy` (see `appfw-close-and-quit.md` `F7`). The
default `cancel` cancels the live chain, unblocks a read parked on stdin, and exits with the signal's status (130 for
`SIGINT`, 143 for `SIGTERM`); `--on-quit=wait` lets the work finish and exits with the work's own outcome, and a
second request escalates. A non-interactive read returns `nullopt`; `--non-interactive` forces it. `CliApplication`
installs a `CliStopWatcher` over the shared `CliSignalSource` (`QSocketNotifier` on POSIX, `QWinEventNotifier` on
Windows), which delivers one callback per request; `test_plugin`'s `test_wait` is the cancellation-aware fixture. A
pre-host product action uses the same source via `CliActionStopWatcher`, a `stop_token` and `OperationProgress` in
`CliActionContext`; its first signal requests cooperative stop and a second exits immediately with 130/143
(`appfw-cli.md` 2.7).
- **Constraints** (C6): no complex work in the signal handler.
- **Requirements** (R7): a missing argument fails instead of hanging.
- **Acceptance** (T9, T11).
- **Caveats** (C6, N6).

### 3.1.9 F9 Logging and crash identity

- **Behaviour**: console logging to stderr. The framework `runCliFrontEnd()` installs the sink and level BEFORE a product action or `createCliApplication()`: `Application::initialize()` already logs the language decision, and a sink installed after the constructor cannot filter a line already written. A one-shot run is a filter, so it is quiet on success - the default level is `Warn`; `--verbose` raises it to `Info`, `--debug` to `Debug`, `--quiet` lowers it to `Error`. The product hook installs only the crash identity; the crash handler uses `vntest-cli` as the file stem and the display identity in the context line. Pre-boot answers (`version`/`help`/product-action help) install neither logging nor crash identity.
- **Constraints** (C2): the `version` / `help` actions install no logging and create no directory.
- **Requirements** (R2): stdout stays clean for `--json`.
- **Acceptance** (T8, T15, T32).
- **Caveats** (§6.1).

### 3.1.10 F10 Shell and content plugins

- **Behaviour**: the CLI loads the shared plugins (`app_shell`, `gfx_backend_vk`) plus the product's plugins (`demo_plugin`, `test_plugin`, installed under `plugins/vine/vntest`). `app_shell`'s text/document commands run; its dialog commands refuse with the Widgets reason. `demo_plugin` registers its document type, openers and commands but builds no view or panel. `meshstudio` lives in the `meshstudio` product root and is not loaded by the CLI (`appfw-app-hosts.md` §2.14); no `model_core` / `demo_core` split is required. The current matrix is `appfw-app-hosts.md` §3.1.9.
- **Constraints** (C10): the CLI declares no widget or render capability; its product id is `vntest`.
- **Requirements** (R3, R12, R15, R19, R20): the shell and content plugins are listed as loaded; text commands run; GUI-only commands are `NotApplicable` with a reason; a product plugin is visible only in this product; the listing reports the domain.
- **Acceptance** (T2, T6, T17, T20, T21, T22, T23, T24, T29).
- **Caveats** (N6, N8, N11).

## 4. Public Interface

### 4.1 Existing types the product uses

| Interface | Contract | Notes |
| --- | --- | --- |
| `Application` | Headless host leaf | boot, managers, `run()`, `exit()` |
| `CommandManager` | Command execution | names, aliases, arguments, history, cancellation |
| `CommandArguments` | Token carrier | value semantics; tokens, not a line |
| `ConsoleUserIO` | Console output and input | thread-safe output; the prompt path needs the TTY rule |
| `UserIO` | Command interaction | `putString`, reads, `cancelPendingInput` |

### 4.2 Shared CLI interface

The shared CLI action/invocation/types are specified in `appfw-cli.md` §4 (`CliProductAction`, `CliActionContext`, `CliActionResult`, `CliProcessHooks`, `runCliFrontEnd`, `CliInvocation`, `CliParseResult`, `cliActionTableProblem`, `cliHelpText`, `createCliApplication`, `CliApplication`) and the host leaf in `appfw-app-hosts.md`. This product fixes the values:

- `HostKind::Console`, `HostCapability::None`.
- `AppConfig::product_id = "vntest"`; plugins this product owns live in `plugins/vine/vntest`, next to the GUI front end's.
- `ConfigPersistence::ReadOnly` by default; `--save-config` selects `ReadWrite`.
- the action vocabulary and option names in §3.1.2 and the result mapping in §2.6.

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- **C1** The executable uses the console subsystem on Windows; it is not a `WIN32_EXECUTABLE`.
- **C2** The `version`, `help` and product actions construct no `Application`, no `QCoreApplication`, no logger file and no data directory; product actions also load no plugin and read no configuration. Pre-boot answers and product-action help call no process hook or logging installation.
- **C3** `argv` tokens are not re-tokenised; a product action receives canonical `CommandArguments` parsed from its declared `CommandParameterSet` grammar, and only a REPL line is tokenised as command text.
- **C4** `--json` is valid for `list-commands`, `list-plugins` and `version`; `repl` and `help` reject it, and `--result-format <name>` is a process option accepted only with a standalone product action. The CLI has no `exec` action and no one-shot command result format.
- **C5** The default persistence is `ReadOnly`; `--save-config` is the only opt-in to writing.
- **C6** The SIGINT path does no allocation, logging or framework call inside the signal handler.
- **C7** `--` ends process and action options; a query refuses anything after it as an argument. A product action's own `--` leaves the remaining tokens as positional data; process options may appear after the action until it and are refused before the action.
- **C8** The REPL is a host command registered by the CLI host; it is not a second command type.
- **C9** `list-plugins --json` emits one JSON document on stdout; logs and progress stay on stderr.
- **C10** The CLI declares neither `Widgets` nor `Render` in this revision; `AppConfig::product_id` is `vntest`, and the product plugin root is `plugins/vine/vntest`.
- **C11** A token at the wrong level is a usage error: an action option before its action or a process option before the action is refused, while a process option may appear after the action until `--` and top-level `--help` with no action prints the grammar; a pre-boot `version` / `help` takes no process option (`version --json` is its own action option). A removed action spelling (including `exec` and old flag spellings) is refused with the spelling that works, never rewritten; a command name is not an action and runs only in `repl`. A malformed product action table is a setup error (`Failed` 1) checked before pre-boot answers; a declared action's argument error carries generated action usage and exits 2.

### 5.2 Requirements (R#)

- **R1** `vntest-cli version` prints the display name and product version and exits 0.
- **R2** The `version` and `help` actions create no user data directory and touch no configuration file.
- **R3** `list-plugins` includes every discovered plugin with its state, blocked-by and diagnostic; no plugin is labelled "incompatible".
- **R4** `list-commands` includes every registered command with its flags, owner, effective requirements and declared availability.
- **R5** A ReadOnly run leaves the configuration file byte-identical.
- **R6** `NeedsView` commands return `NotApplicable` and exit 3; `NeedsDocument` commands run when a document is current.
- **R7** A non-interactive read returns `std::nullopt` and the command fails with a usage or cancellation message instead of blocking.
- **R8** An unknown option, an unknown action name (built-in or declared product action), or an action line that does not match the declared declaration (missing required, unknown or duplicated, wrong kind) exits 2; an option-word `--help` / `-h` before `--` of a declared product action prints generated action help and exits 0 without running the handler; after `--` it is positional data. Session command lines run only in `repl`.
- **R9** An invocation with no action enters the REPL on a TTY and prints the hint and exits 2 without one.
- **R10** `--plugins` selects roots; their compatible dependencies load unless denied.
- **R11** A command result maps to the explicit exit code in §2.6.
- **R12** The CLI loads `app_shell` and a content plugin and can execute their text/document commands.
- **R13** A `--json` query run is a single parseable document with no log or progress prefix; a product action's `--result-format json` run is one document on stdout for every status.
- **R14** `--no-plugins` with `--plugin-dir` or `--plugins` exits 2.
- **R15** `app_shell` loads in the CLI; its GUI-only commands are `NotApplicable` with the Widgets reason, and its text commands run.
- **R16** A command with `document_types` runs only when the current document's `typeId()` is in the set.
- **R17** A command with `needs_view` runs only when the target has a view (`CommandFlags::NeedsView` declares that presence); an ability of the view is the command's own interface check.
- **R18** The CLI uses the same `CommandRequirements::evaluate` as the manager and the GUI binding.
- **R19** Shared-domain plugins are discovered by the CLI; product-domain plugins under `plugins/vine/vntest` are discovered only by the CLI.
- **R20** `list-plugins` prints the domain, install scope, product and `shadowed_by` for every candidate.
- **R21** A removed option spelling (`--list-plugins`, `--list-commands`, `--version`, `-h`, `-v`, and `--help` before an action) is refused with the spelling that works (`the action is 'list-plugins'`); top-level `--help` with no action prints the grammar; an unknown first token in the action slot, including `exec` or a command name, is refused as an unknown action pointing at `repl` (exit 2).
- **R22** `--format` is a product action option or a query refusal; the CLI has no one-shot command result format.

### 5.3 Invariants (N#)

- **N1** One `Application` per process; the CLI does not switch hosts.
- **N2** Plugins are native code; capability filtering is not a sandbox.
- **N3** A command's `--json` document carries only its DECLARED outputs (`CommandInfo::outputs`), rendered in declaration order with the declared kinds; `CommandResult::data()` stays opaque and is never serialised (`appfw-command-arguments.md` F15).
- **N4** CLI and GUI may write the same configuration file; ReadOnly is the default to avoid it.
- **N5** The CLI loads every plugin but builds no GUI contribution and runs no command whose requirements include `Widgets` or `Render`.
- **N6** A cancelled REPL line unblocks its pending read before the process exits.
- **N7** `vntest-cli` is not named `vine`; the names differ beyond case on every filesystem.
- **N8** No `model_core` / `demo_core` split is required; the content plugins load and register their document types and commands.
- **N9** A static requirement failure returns `NotApplicable` before the command body, with the reason in the message.
- **N10** The product id is `vntest`; a plugin in `plugins/vine/vntest` is visible to both `vntest` front ends and to no other product.
- **N11** A shared plugin is visible to the CLI and the GUI; disabling it through the shared preference affects both.

## 6. Caveats and Traps

### 6.1 The `version` action creates a data directory

- How it fails: a pre-boot answer constructs an `Application` to read `AppInfo`; the constructor computes and logging creates the user data directory, so a read-only query leaves a trace.
- How to detect it: `~/.local/share/Vine` appears after `vntest-cli version`.
- How to prevent it: parse first; keep a product identity constant usable without an application; test with a temporary `HOME`.

### 6.2 A prompt on a pipe

- How it fails: a command with a missing argument reads stdin, which is a CI pipe; the process waits forever.
- How to detect it: the process is idle with no output and a blocked read.
- How to prevent it: `isInteractive()`, `std::nullopt` on a non-TTY read, `--non-interactive`.

### 6.3 `argv` re-tokenised

- How it fails: a path with a space or a quote is split or merged, and a literal `--` is consumed twice.
- How to detect it: compare the tokens the command receives with the shell's argv.
- How to prevent it: fill `CommandArguments` from argv; reserve `tokenizeCommandLine()` for the REPL.

### 6.4 A listing's rows live in its declared result, not in the `--json` text

- How it fails: a consumer (a parent command through `executeChild`, a GUI surface, a host embedding the manager) has no argv and cannot run `list-plugins`, so it reads the command result; a result that carried only a `count` (or nothing) forced it to parse the human rows, which are text a translation may change.
- How to detect it: the framework serializer's document answers only a count while the human rows are the only place the records exist.
- How to prevent it: a listing declares its rows as one shaped output (`rows`: a list of records, one per listed row, each record's fields named and typed by the declaration), the command gathers each row once and both paints it and sets it, and `--json` renders the records by the declaration - a list becomes an array, a record an object keyed by its field names - while the painted table is not printed at all. A record or a list is a declared SHAPE, never a kind (`../design/appfw-command-arguments.md` D21); the front end's `list-plugins --json` document stays the richer diagnostic surface.

### 6.5 The CLI writes the GUI's configuration

- How it fails: a query saves the configuration on shutdown, so the GUI's file changes.
- How to detect it: the file's mtime changes after `list-plugins`.
- How to prevent it: ReadOnly by default; `--save-config` explicit.

### 6.6 The CLI has no stdout on Windows

- How it fails: the target is linked as a GUI executable, so `stdout` is detached.
- How to detect it: `vntest-cli version | more` prints nothing; the process exits 0.
- How to prevent it: `WIN32_EXECUTABLE FALSE` in `vn_add_product(VnTestCli CONSOLE)`; a CTest smoke test.

### 6.7 REPL cancellation leaves a pending read

- How it fails: SIGINT cancels the chain but the console reader still owns the prompt; teardown waits or the read resumes into a destroyed event.
- How to detect it: the process does not exit after Ctrl-C; the shutdown warning names a pending read.
- How to prevent it: the SIGINT watcher calls `commandManager()->cancelAll()` **and** `userIO()->cancelPendingInput()` before `exit(130)`, exactly like `Application::shutdown()`; the REPL checks `isCancelled()` when a read ends without a line and returns `Cancelled` instead of mistaking a cancellation for EOF.

### 6.8 A GUI command in a console host

- How it fails: `show_commands` constructs `CommandManagerDialog`, `app_shell`'s shading command needs a 3D view, or a document-type command runs on another type; the body crashes, changes nothing, or reports a misleading failure.
- How to detect it: `list-commands` shows the command's requirements and current availability; running it returns `NotApplicable` with a reason.
- How to prevent it: declare `host_capabilities = Widgets` or `document_types`; declare `NeedsView` when a presentation is required, and check the ability the command needs (a render control, a capability interface) at the start of its body. The manager pre-checks the declared facts before the body.

### 6.9 Listing with no plugins

- How it fails: `list-plugins` prints only host plugins, and the operator cannot tell whether discovery failed or the product disabled plugins.
- How to detect it: the list omits a plugin that exists on disk.
- How to prevent it: show the policy state (`DeniedByPolicy`), the scanned root, and the `--no-plugins` / `--plugins` values.

### 6.10 Query output under `--json`

- How it fails: a query writes through `UserIO`, so the human answer shares a stream with the document or the reader has to filter it out.
- How to detect it: the first byte is not `{`, or more than one document appears, or the run prints a table beside the document.
- How to prevent it: query JSON is written directly to stdout by the query action, and `--json` switches the human result channel OFF (`ConsoleUserIO::setResultEnabled(false)`); in the REPL text mode `cliPrintResult()` owns the result stream. A standalone action's `--result-format json` writes one document on stdout for every status with progress muted (`appfw-cli.md` 2.5).

### 6.11 A CLI plugin installed in the shared root

- How it fails: a plugin meant only for the `vntest` product is installed in `plugins/vine`; `meshstudio` discovers it too and may load it.
- How to detect it: `list-plugins` reports `domain = Shared` for a plugin expected to be product-only.
- How to prevent it: `vn_add_plugin(... PRODUCT vntest)` and `PluginDomain::Product`; the product id selects `plugins/vine/vntest`.
- Moving a product plugin into the shared root does not make it portable: it may depend on product-only libraries or services, and the dependency check refuses it.

### 6.12 Quitting with unsaved documents

- How it fails: a REPL session opens a document, edits it and quits; the process ends and the edits are gone, because a document with no source cannot be written back and a document type may refuse a close.
- How to detect it: `quit` prints every document that cannot close and keeps the shell alive; end of input prints the same warning before exiting.
- How to prevent it: `save_document` (or the document type's own save command) before `quit`; `quit!` only when the changes are meant to be discarded. The rule is `Document::canClose()`, so a type that auto-saves and therefore allows a close while dirty never blocks the shell.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Give the console front end its own product id (`vntest-cli`) | Every product plugin would need a second install for the console half, and the content plugins (`demo_plugin`, `test_plugin`) would be absent from it; the id means the product and `NAME` means the front end (G1, G5) | none |
| D2 | Add `--headless` to `vntest` | Keeps the GUI process identity, startup frame and window dependencies; a console run still pays for them (G1, G7) | none |
| D3 | Write the CLI in Python or a shell script | A second runtime and a second command implementation; the C++ modules and plugins are already the product (G1, G5) | none |
| D4 | Use a separate configuration directory by default | Loses shared plugin preferences and registrations (G6) | none |
| D6 | Add a second command system | Duplicates names, tokens, history, cancellation and events (G1, G6) | none |
| D7 | Make the CLI a plugin in `vntest` | A plugin cannot own argv, exit code or the process identity (G1, G7) | none |
| D8 | Link the CLI as a `WIN32_EXECUTABLE` | No stdout/stderr on Windows (G10) | none |
| D9 | Treat `argv` as one command line string | Re-tokenisation loses quoting and reinterprets literals (G4) | none |
| D10 | Load every plugin and build every contribution, then disable the incompatible ones | Builds GUI/view objects in a host without the capability and still risks a static initializer; requirements refuse the command, not the contribution (G10) | none |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | `version` prints the display name and exits 0 | `vntest-cli version` |
| T2 | `help` prints the grammar and exits 0 | `vntest-cli help` |
| T3 | `list-plugins` shows `app_shell` as loaded | `vntest-cli list-plugins` |
| T4 | `list-commands` shows requirements, declared availability and the generated usage | `vntest-cli list-commands` |
| T5 | An unknown option or action exits 2; a command name and the removed `exec` are not top-level actions | `vntest-cli --nope`, `vntest-cli nosuchaction`, `vntest-cli list_plugins`, `CliApplicationTest.ACommandNameIsNotATopLevelAction`, `CliApplicationTest.ExecIsNoLongerATopLevelAction`, `CliOptionsTest.ACommandNameIsNotAnAction` |
| T6 | Command statuses carry their own exit mapping (0/1/2/3/130) and REPL lines render their results | `CliResultTest.*`; command suites in `test_appfw`; `CliApplicationTest.ReplQuitRefusalNamesTheDocumentsThatCannotClose` |
| T7 | `argv` is not re-tokenised; a product action parses its declared parameters into canonical typed values/help, process options appear after the action (refused before it), top-level `--help` works without an action, and `--` ends option parsing | `CliOptionsTest.AProductActionIsExplicitAndCarriesItsOwnTokens`, `CliOptionsTest.AProcessSeparatorReachesAProductAction`, `CliOptionsTest.AProductActionAcceptsProcessLogOptions`, `CliOptionsTest.ProcessOptionsComeAfterTheAction`, `CliOptionsTest.TopLevelHelpIsAcceptedWithoutAnAction`, `CliOptionsTest.ProcessOptionsAfterTheActionKeepTheirRunScope`, `CliOptionsTest.AnActionOptionValueIsNotANeededProcessOption`, `CliActionTest.ParsesDeclaredArgumentsIntoCanonicalValues`, `CliActionTest.ActionHelpIsAnOptionAnywhereBeforeTheTerminator` |
| T8 | ReadOnly leaves the config unchanged; `version` creates no data directory | temporary `HOME` |
| T9 | A non-interactive read does not block | command suite fixture with a missing argument |
| T10 | The REPL dispatches a line and exits on EOF | REPL command suite / TTY acceptance |
| T11 | SIGINT requests a cooperative stop and cancels a pre-host action | `CliFrontEndTest.ProductActionObservesSigint` |
| T11b | The host quit policy still resolves `--on-quit cancel\|wait` through signal requests | `CliOptionsTest.OnQuitAcceptsBothValueSpellingsAndHelpMatches` (policy selection); `appfw-close-and-quit.md` `T7`-`T9` |
| T12 | `quit` / `exit` / EOF end the REPL with 0; a document that cannot close refuses the exit instead (T28) | `CliApplicationTest.ReplQuitRefusalNamesTheDocumentsThatCannotClose` |
| T13 | `list-plugins --json` is one valid document with requirements | `test_cli` JSON case |
| T14 | Windows smoke test sees the version on stdout | CTest with `PASS_REGULAR_EXPRESSION` |
| T15 | Command result documents render declared output shapes in declaration order; query documents render their own rows | `CliResultTest.*`, `CliListingTest.*`, `CliApplicationTest.ListCommandsReportsRequirementsAndAvailability` |
| T16 | `--no-plugins` lists only host commands | `vntest-cli list-commands --no-plugins` |
| T17 | `app_shell` shading is available on any document whose view has a 3D area and `NotApplicable` on a view without one (the command's own check, a failed `gui::View3D` cast) | `AppShellDisplayTest` + `DocumentViewTest` |
| T18 | A `NeedsView` command is refused with `NeedsView` when no view is shown | `GuiTest.RibbonItemsFollowTheResolvedTarget` |
| T19 | The binding and `list-commands` agree on the same command and context | `GuiTest` + `test_cli` |
| T20 | `app_shell` builds no GUI in the CLI but its commands are registered | `vntest-cli list-commands` |
| T21 | Text/document shell commands remain available in the headless session REPL; one-shot commands are removed | command suites in `test_appfw`/`test_gui`; `CliApplicationTest.ExecIsNoLongerATopLevelAction` |
| T22 | GUI-only shell commands are `NotApplicable` with the Widgets reason | `show_commands`, `show_config`, `show_plugins`, `about`, `show_document_types` |
| T23 | A shared plugin is visible in the CLI and the GUI | fixture shared plugin; `list-plugins` in both |
| T24 | A product plugin is invisible to another product | fixture plugin under `plugins/vine/vntest`; `meshstudio` absent from `vntest-cli list-plugins` |
| T25 | `list-plugins` shows domain/scope/product and shadowed_by | `vntest-cli list-plugins --json` |
| T26 | A command's `--help` in a REPL line prints its generated usage and does not run it | `CommandArgumentsManagerTest.*`, `CommandManager` help tests |
| T27 | A result prints its message and its declared outputs on the stream the status selects through the shared renderer | `CliResultTest.*` |
| T28 | The REPL refuses to end while a document cannot close; an end of input warns before discarding | `CliApplicationTest.ReplQuitRefusalNamesTheDocumentsThatCannotClose` (the rule; the loop's own reads need a TTY) |
| T29 | The session document commands create/save/switch documents against the current session in the command/UI suites | `test_appfw` / `test_gui` command suites |
| T30 | `help <command>`, `<command> --help` and `<command> -h` answer the same generated help from the registration cache | `CommandArgumentsManagerTest.HelpLineAnswersTheUsageOrTheIndex`, `CommandManager` help tests |
| T31 | `list-commands --json` is versioned (`schema`, `kCommandDocumentSchema`) and carries each command's `parameter_sets` (kind, position, required, typed default, choices, constraint) and `outputs` | `CliListingTest.CommandJsonCarriesRequirementsAndAvailability`, `test_cli` schema case |
| T32 | A JSON result document renders declared outputs/kinds in order and never serializes `CommandResult::data()` | `CliResultTest.ResultJsonUsesTheDeclaredKindsAndOrder`, `CliResultTest.ResultJsonRendersAListOfRecordsByTheirDeclaration`, `ProductActionPrintsMachineResultDocument` |
| T33 | An unknown command name is `InvalidArguments` at every command entry, never `Failed` | `CommandPolicyTest.*`, `CommandArgumentsManagerTest.HelpLineAnswersTheUsageOrTheIndex` |
| T34 | A process-level CLI case asserts the exit code and (where a sentence would be the only evidence) the `--result-format json` status, so it passes whatever UI language the machine runs in | `MeshstudioConvert.cmake` refusal cases (exit 2, writes nothing), `MeshstudioActions.cmake` (exit 2, writes nothing) |
| T35 | The grammar's explicit product actions and refusals: a product action parses its declared parameters/outputs through the shared grammar (or reports generated usage), a command name and `exec` are not actions, a product action takes no host process option but accepts the process log options and `--result-format`, a removed spelling is refused, a query takes only `--json`, an option at the wrong level is refused, and a pre-boot action takes no process option | `CliOptionsTest.AProductActionIsExplicitAndCarriesItsOwnTokens`, `CliOptionsTest.ACommandNameIsNotAnAction`, `CliOptionsTest.AProductActionTakesNoHostProcessOption`, `CliOptionsTest.AProductActionAcceptsProcessLogOptions`, `CliOptionsTest.ResultFormatSelectsAStandaloneActionDocument`, `CliOptionsTest.ProcessOptionsComeAfterTheAction`, `CliOptionsTest.TopLevelHelpIsAcceptedWithoutAnAction`, `CliOptionsTest.AProcessSeparatorReachesAProductAction`, `CliOptionsTest.RemovedOptionSpellingsNameTheGrammarThatReplacesThem`, `CliOptionsTest.AQueryTakesJsonOnly`, `CliOptionsTest.AQueryTakesNoArguments`, `CliOptionsTest.AnOptionAtTheWrongLevelIsRefusedByItsLevel`, `CliOptionsTest.APreBootActionTakesNoProcessOption`, `CliOptionsTest.HelpTakesOneActionName`, `CliApplicationTest.ListCommandsReportsRequirementsAndAvailability` |

## 9. Status and Evolution

### 9.1 Current Status

Living. The shared framework CLI infrastructure is described and implemented in `appfw-cli.md`: declared product actions over the shared parameter grammar, table validation, framework process runner/hooks, structured results/exit mapping and the pre-host stop/progress lifecycle. The `vntest-cli` target, the action grammar (`list-commands`, `list-plugins`, `repl`, `version`, `help`) plus explicit product actions declared by a front end, the pre-boot answers, the two query actions, REPL session commands, ReadOnly configuration, the host's prompts and signal handling are implemented. A result now prints its message and every declared output through the shared `commandResultText()` renderer with the terminal's width (the console panel calls the same one and states its own), the REPL refuses a quit that would discard documents (`quit!` forces), and `app_shell`'s `create_document` / `save_document` give the session its open/save loop; `test_cli` and the `vntest_cli_version` / `vntest_cli_list_commands` / `vntest_cli_product_plugin` / `vntest_cli_preboot_creates_no_data` CTest smokes pass. The product id is `vntest` and both front ends declare it, so the console half loads the GUI's product tree plus the shared root. The build contract (F8 in `appfw-app-hosts.md`) is implemented: `vn_add_product(VnTestCli CONSOLE NAME vntest-cli)` under the root's `vn_begin_product(vntest)` writes the executable contract, `vn_add_plugin(... PRODUCT vntest)` writes the product domain for `demo_plugin` and `test_plugin`, and the shared identity unit under `src/apps/common` carries the version, links and credits.

### 9.2 Known Gaps and Backlog

- External subcommands, shell completion, `--log-file` / `--no-color` / `--timeout`, and a config file lock: see `../backlog/appfw-cli.md`. The declared parameter model, generated usage, generated help and JSON result serializer stay in the tree; a standalone action's machine document carries the declared outputs only, and `data()` stays opaque.
- The REPL command dispatches each line as a top-level command, as designed. A plugin command marked `CommandFlags::Exclusive` typed there takes the foreground by cancelling every live chain, the REPL's own chain included, so that line ends the shell. No in-tree command is Exclusive; a nested `executeChild(name, args)` entry is the fix when a consumer needs a shell to survive an exclusive line.
- The content plugins load and register their document types and commands; a view is not built in the CLI. No `model_core` / `demo_core` split is required for content (`appfw-app-hosts.md` §3.1.9).
- A product plugin installs under `plugins/vine/vntest`; a plugin every product loads stays in the shared root `plugins/vine`.

### 9.3 Compatibility and Migration

- The console front end is `VnTestCli` / `vntest-cli` and the GUI is `VnTest` / `vntest`; both declare `ID vntest` and share `plugins/vine/vntest`, so a product plugin installed once serves both.
- The CLI is built with the framework, so it rides the current plugin ABI revision (`VN_APPFW_PLUGIN_ABI_VERSION` = 56u, `Plugin.hpp`), and a plugin it loads must be built for that revision. The declared-action/runner changes (`appfw-cli.md` 9.3) are public CLI SDK changes for front ends but none crosses the plugin boundary, so the plugin ABI is unchanged. The `AppConfig` contract it consumes is `appfw-app-hosts.md` §9.3.
- `AppInfo::name = "Vine Test CLI"` while `AppConfig::name = "Vine"` keeps the data directory shared; `AppConfig::product_id = "vntest"` selects the product plugin root, and a product that needs isolation declares a different id. The shared identity unit links both front ends; the version is `PROJECT_VERSION`, so a release bump does not edit a source file.
- If `tools/urdf2vine` is later promoted, its argument handling becomes a command, not a second CLI.

## 10. References

### 10.1 Code

- `src/apps/vntest/cli/main.cpp`, `src/apps/vntest/cli/CMakeLists.txt`: the console front end's entry and target; `src/apps/vntest/CMakeLists.txt`: the product root that states the shared product id (both front ends inherit it).
- `src/apps/common/vine/apps/ProductIdentity.hpp`, `src/apps/common/src/ProductIdentity.cpp`: the identity both front ends share; `src/apps/common/CMakeLists.txt`: its target.
- `src/fw/appfw/src/cli/CliStopWatcher.hpp`, `CliStopWatcher.cpp`: the signal watcher (self-pipe + `QSocketNotifier`,
  console control handler + `QWinEventNotifier`), owned by `CliApplication`; one delivery per request, both signals.
- `tests/test_appfw/CloseAndQuitTest.cpp`: the close/quit policy witnesses; `src/apps/vntest/plugins/test_plugin/src/commands/WaitCommand.hpp`
  (`test_wait`) remains a cancellation-aware session command fixture for the REPL/plugin suites.
- `tests/test_cli/product_plugin`: the T32 product-domain fixture (plugin plus the lib/ dependency that proves the RUNPATH depth).
- `Application.hpp`, `Application.cpp`: boot, `run()`, `exit()`, `started()`, `productId()` and shutdown.
- `PluginManager.hpp`, `PluginManager.cpp`: shared/product discovery and domain-aware install.
- `CommandManager.hpp`, `CommandManager.cpp`, `Command.hpp`, `CommandArguments.hpp`: dispatch, flags, requirements, results and tokens.
- `CommandTarget.hpp`, `DocumentView.hpp`: the resolved target, the view's `renderControl()` and the interface rule.
- `UserIO.hpp`, `ConsoleUserIO.cpp`: output, prompts, `cancelPendingInput`.
- `ConfigManager.cpp`: load/save.
- `AppShellPlugin.cpp` and `src/plugins/app_shell/src/commands`: the shell commands the CLI can run or must refuse.
- `ShadingModeCommands.cpp`: the model-type requirement example.
- `tests/test_appfw`: the headless fixture suite.
- `tests/test_cli`: the parser, listing-format and in-process host suite; the CTest smokes are in `tests/test_cli/CMakeLists.txt`.

The CLI's files (all landed):

```text
src/fw/appfw/sdk/vine/appfw/cli/CliOptions.hpp
src/fw/appfw/sdk/vine/appfw/cli/CliApplication.hpp
src/fw/appfw/sdk/vine/appfw/cli/CliAppBuilder.hpp
src/fw/appfw/src/cli/CliOptions.cpp
src/fw/appfw/src/cli/CliProcessOptions.hpp
src/fw/appfw/src/cli/CliProcessOptions.cpp
src/fw/appfw/src/cli/CliHelp.cpp
src/fw/appfw/src/cli/CliApplication.cpp
src/fw/appfw/src/cli/CliAppBuilder.cpp
src/fw/appfw/src/cli/CliListing.hpp
src/fw/appfw/src/cli/CliListingText.cpp
src/fw/appfw/src/cli/CliListingJson.cpp
src/fw/appfw/src/cli/CliResult.hpp
src/fw/appfw/src/cli/CliResult.cpp
src/fw/appfw/src/cli/CliReplCommand.hpp
src/fw/appfw/src/cli/CliReplCommand.cpp
src/apps/vntest/cli/main.cpp
src/apps/vntest/cli/CMakeLists.txt
tests/test_cli/
```

A shared product-identity unit under `src/apps/common` carries the facts both front ends share (`apps::productConfig()`, `apps::buildKind()`, `apps::crashIdentityLine()`); `src/apps/vntest/cli/main.cpp` supplies only the display name, product id and description. The T32 fixture for the product domain is `tests/test_cli/product_plugin` (built with `vn_add_plugin(... PRODUCT vntest NO_INSTALL)`, which names the domain explicitly because it is configured outside the product's tree).

### 10.2 Documents and ADRs

- `appfw-app-hosts.md` §2.2, §2.3, §2.8, §2.9, §2.11, §2.14, §2.15, §2.16, §5.1, §6.5, §6.7, §9.3: the host contract, persistence, plugin domains, the product root and migration.
- `../decisions/ADR-2026-11-29-command-availability-is-declared.md`: why a command declares requirements and the body keeps the final check.
- `../decisions/ADR-2026-11-29-plugin-domain-is-its-root.md`: why a shared plugin is installed once and a product plugin lives under `plugins/vine/<product_id>`.
- `../decisions/ADR-2026-11-30-the-host-is-a-test-harness.md`: why the front ends are `vntest` / `vntest-cli`, why they share one product id, and why `demo_plugin` / `test_plugin` are that product's content.
- `appfw-command-binding.md`: the current display rule the binding replaces.
- `appfw-command-manager.md` §2.0, §4.1: the declared availability and the pre-dispatch check.
- `appfw-command-arguments.md` §2.1, §2.3, §2.5: tokenising, dispatch and the interactive fallback.
- `appfw-app-info.md` §2.2: the display-name fallback.
- `appfw-startup-phases.md` §2.1: the four beats the CLI's `started()` participates in.
- `../backlog/appfw-cli.md`: open items.

### 10.3 External Sources

- Docker/kubectl/cargo: a subcommand front end over one command registry; `--help`, `--version` and `--`.
- git: companion front ends sharing product configuration.
- VS Code: `--disable-extensions`, `--extensions-dir` and `--list-extensions` as the shape of plugin-selection flags.
- POSIX shells: exit code 130 for a process terminated by SIGINT; exit code 2 for usage errors.
- `appfw-cli.md`: shared CLI action/grammar/runner/result/pre-host lifecycle infrastructure.
