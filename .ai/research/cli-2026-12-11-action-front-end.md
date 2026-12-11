# An action front end for the console hosts: `app.exe <action> [options]`

> **Status**: proposal, not implemented. This page is the argument and the work order for one batch; when the
> batch lands, its facts move into `../design/app-vntest-cli.md` and `../design/appfw-app-hosts.md`, and this
> page is deleted (git keeps it).
> **Last verified**: 2026-12-11; every code line and document section cited was read at this tree state.
> **Scope**: the invocation grammar of the two console hosts (`vntest-cli`, `meshstudio-cli`): `CliInvocation`,
> `parseCliInvocation()`, `CliApplication::started()`, `runCliFrontEnd()`, the help and version doors, and the
> option/action split. It does **not** change the command registry, the command names or their arguments, the
> REPL's line grammar, the result documents (`appfw-command-arguments.md` 3.1.18), or `CliExitCode`.
> **Sources**: `src/fw/appfw/sdk/vine/appfw/cli/CliOptions.hpp`, `src/fw/appfw/src/cli/CliOptions.cpp`,
> `src/fw/appfw/src/cli/CliApplication.cpp`, `src/apps/common/src/ProductRun.cpp`,
> `src/fw/appfw/sdk/vine/appfw/CommandOutputFormatter.hpp`, `tests/test_cli/CliOptionsTest.cpp`,
> `tests/test_cli/CliApplicationTest.cpp`, `../design/app-vntest-cli.md`, `../design/appfw-app-hosts.md`.
> **Backlog**: this page IS the work item; `../backlog/appfw-cli.md` gains one line pointing here until the batch
> closes.
> **Revision**: first draft. §7 lists the three decisions a session must settle first; the rest is implementation
> order.

---

## 1. Overview

### 1.1 Problem and background

`app.exe` today has **no name for what the process is doing**. Half of that fact is a positional token and half is
an option, and the two halves are parsed by the same loop:

| What the process does | How it is spelled today | Where it lives |
| --- | --- | --- |
| run a registered command | `app list_plugins`, or `app -- list_plugins` | `CliIntent::RunCommand`, from the first positional token (`CliOptions.cpp:288`) |
| list the command table | `app --list-commands` | `CliIntent::ListCommands`, from an option (`CliOptions.cpp:177`) |
| list the plugin table | `app --list-plugins` | `CliIntent::ListPlugins`, from an option (`CliOptions.cpp:183`) |
| print the version | `app --version` | `CliIntent::Version`, from an option (`CliOptions.cpp:171`), answered before an `Application` exists |
| show help | `app --help` | `CliIntent::Help`, from an option (`CliOptions.cpp:165`) |
| interactive shell | `app` (no positional) | `CliIntent::Repl` (`CliOptions.cpp:295`) |

Four contradictions follow from that, and each one has already produced a rule that exists only because the
grammar has no layer:

1. **`--json` means a different document depending on an earlier token.** `wantsJson()` (`CliOptions.hpp`) is read
   by the query doors to choose `cliCommandListJson` / `cliPluginListJson` / `cliVersionJson`, and by `exec` to
   choose the result document. N11 (`appfw-command-arguments.md` §5) states the consequence as a special case.
2. **`--format` is refused on a query** with the sentence *"'--format …' does not apply to a query"*
   (`CliOptions.cpp:310`), and `CliApplicationTest.AFormatDoesNotApplyToAQuery` pins it. That rule is not about
   formats; it is about `--format` living at a level at which it cannot know whether a result exists.
3. **`--` is global, optional, and written as if it were required.** The help text (`cliHelpText()`) does not
   document `--` at all, while 13 test call sites and the design's own examples spell `--json -- list_plugins`
   (e.g. `../design/app-vntest-cli.md` 8 T15). `--` only changes the parse when the next token starts with `-`,
   so in every one of those examples it is noise.
4. **A command may not be named after a door.** `help`, `version` and `repl` are command words a product may want
   (`help` is already a reserved name, `CliOptions.cpp`), and the option doors reserve more of the namespace
   without saying so.

### 1.2 Goals

- One name for "what this process does", in one place: the **action**, the first positional token.
- Every option belongs to a level: **process** (logging, plugin selection, configuration) or **action** (`--json`
  on a query, `--format`/`--json` on `exec`). An option at the wrong level is refused with the level named.
- `--` becomes what POSIX says it is: the escape at the point where a command's text world begins, and nowhere
  else.
- Existing scripts keep running for one release through named aliases; the next release removes them.

### 1.3 Non-goals

- No new subcommand framework: the command registry, `Command`, `CommandArguments`, aliases and completion are
  untouched. The action front end chooses **which door**, nothing else.
- No change to the REPL's grammar: a REPL line is still `command [tokens]`, because inside the shell there is no
  process action to choose.
- No change to `CliExitCode` or the status mapping (`app-vntest-cli.md` 2.6).
- No second document schema: `list-commands --json` keeps the rich table it has today (T15); the action only
  changes how the door is spelled.

### 1.4 One-paragraph conclusion

Make `app.exe [process options] <action> [action options] [arguments]` the grammar, with a closed set of actions
(`exec`, `list-commands`, `list-plugins`, `list-formats`, `repl`, `version`, `help`). `exec` is explicit, because the
action vocabulary (`list-commands`) and the command vocabulary (`list_commands`) are different subjects with
different answers, and because an implicit "unknown token is a command" rule reserves every action name against the
command namespace forever. `--` keeps one meaning — "the next token is the command, even if it starts with `-`" —
and belongs to `exec` alone. For one release the old spellings (`--list-plugins`, `--version`, `-h`, and a bare
command name) map onto the same actions with a deprecation warning on stderr; the release after that refuses them.

---

## 2. The grammar

### 2.1 Shape

```
app [process options] <action> [action options] [action arguments]
```

- **Process options** precede the action. They describe the run, not the answer: logging level, plugin selection,
  configuration file/persistence, interactivity, quit policy.
- **The action** is the first token that does not start with `-` (or the first token after `--`). Its name is a
  closed vocabulary (§2.2).
- **Action options and arguments** follow the action. A token after the action that starts with `-` belongs to the
  action's own option table; anything else is one of its arguments.
- **No action and no tokens** enters `repl` when stdin is a terminal, and is a usage error otherwise (unchanged
  behaviour, now with a name).

### 2.2 Actions

| Action | What it does | Its options | Arguments | Exit code |
| --- | --- | --- | --- | --- |
| `exec <command> [tokens…]` | runs one registered command through `CommandManager` | `--format NAME`, `--json` (= `--format json`) | the command name and its tokens, verbatim | the result's status mapping (0/1/2/3/130) |
| `list-commands` | the command table plus each declaration (the rich schema of T15) | `--json` | none | 0 |
| `list-plugins` | the discovered plugin table plus domain/scope/product | `--json` | none | 0 |
| `list-formats` | the result formats `--format` can name, with owner and description | `--json` | none | 0 |
| `repl` | reads command lines until `quit` / `exit` / end of input | none | none | 0, 130 on interrupt, 143 when work is forced away |
| `version` | the product / framework / plugin-ABI line, **before any `Application`** | `--json` | none | 0 |
| `help [action]` | the grammar, or one action's usage, **before any `Application`** | none | zero or one action name | 0 |

Notes:

- `list-commands` and `list-plugins` are the **process** doors; `list_commands`, `list_plugins` and
  `list_cmd_formats` stay **commands** for the console, the REPL and the GUI. The hyphen/underscore difference is
  the visible marker of which vocabulary a token belongs to (§3.4).
- `list-formats` is new: it answers the same question as the `list_cmd_formats` command, from the process side and
  without loading the shell plugin. `json` is always listed (the manager registers it in its constructor).
- `help <action>` renders that action's block only; `help` alone renders the grammar and the action table.

### 2.3 Option matrix

A tick means the action accepts the option anywhere **after** the action keyword; a cell with `json only` means the
one value `json` is accepted (as the alias), any other name is a usage error.

| Option | `exec` | `list-*` | `repl` | `version` | `help` |
| --- | --- | --- | --- | --- | --- |
| `--json` | ✔ (spells `--format json`) | ✔ | ✘ | ✔ | ✘ |
| `--format NAME` | ✔ | json only | ✘ | ✘ | ✘ |
| `--quiet` / `--verbose` / `--debug` | ✔ | ✔ | ✔ | ✔ | ✔ |
| `--no-plugins` / `--plugins` / `--skip-plugin` / `--plugin-dir` | ✔ | ✔ | ✔ | ✘ | ✘ |
| `--config` / `--no-config` / `--save-config` | ✔ | ✔ | ✔ | ✘ | ✘ |
| `--non-interactive` | ✔ | ✔ | ✔ | ✘ | ✘ |
| `--on-quit=cancel\|wait` | ✔ | ✔ | ✔ | ✘ | ✘ |

The last four groups are refused on `version` and `help` because those actions answer **before** an `Application`
exists (`C2`): an option that cannot be acted on is a usage error, not silently ignored. `--json --version` stays
valid (it is `version --json` in the new spelling).

### 2.4 Parse algorithm

```
parse(tokens):
  1. process options: while the token starts with '-' and is not '--' and not a lone '-':
        set the process option; unknown -> usage error
        ('--' stops the loop; a positional token stops the loop)
  2. action:
        if the first positional token exists:
            look it up in the action table
              known    -> action = it, consume it
              unknown  -> if a legacy alias chose an action, that one wins (the token is an argument of it)
                          else usage error: "unknown action '<token>'; run a command with 'exec <token>'"
        else if a legacy alias chose an action: action = it
        else: action = Repl
  3. action options and arguments:
        read tokens under the action's own table (§2.3) until exhausted
        exec:      the next token (after an optional '--') is the command; the rest are CommandArguments
                   (no name check here: the dispatcher answers an unknown name with InvalidArguments)
        list-*:    no positional token allowed; '--' allowed and ends options (nothing follows it)
        repl:      no token, no '--json' / '--format'
        version:   no positional token; '--json' only
        help:      zero or one token: an action name; unknown topic -> "unknown action '<topic>'"
  4. validation:
        '--json' together with a different '--format' -> "…ask for two different documents"
        a leftover token where the action takes none -> "<action> takes no arguments (got '<token>')"
        exec with no command -> "exec needs a command name"
```

Every usage error exits 2 and prints the hint `run '<program> help' for the actions` instead of the full option
list, so the message stays two lines.

### 2.5 `--`

`--` has exactly one meaning in the new grammar: **the next token is the command**, even if it starts with `-`. It
is legal only inside `exec`, and only before the command name:

| Spelling | Result |
| --- | --- |
| `app exec list_plugins --filter mesh` | command `list_plugins`, tokens `--filter mesh` (its own option) |
| `app exec -- --weird-command` | command `--weird-command` |
| `app exec --json -- list_plugins` | format `json`; `--` is redundant here but harmless |
| `app list-plugins -- --json` | usage error: `list-plugins` takes no arguments |
| `app -- exec list_plugins` | the same as `app exec list_plugins`; the process `--` is accepted and documented as "stop reading process options" |

Nothing else changes meaning: a token after the command is always the command's, so `app exec list_plugins --json`
passes `--json` to the command (which will refuse it as an unknown parameter — exactly today's behaviour).

### 2.6 Names, aliases and the deprecation release

Action names are lowercase, hyphenated (`list-commands`); command names stay lowercase with underscores
(`list_commands`). They are different vocabularies, and the separator makes the difference visible.

For **one release** the old spellings keep working and warn once on stderr (a `VN_LOGW`, so `--quiet` hides it):

| Old spelling | New spelling | Note |
| --- | --- | --- |
| `--list-commands` | `list-commands` | option door, unchanged output |
| `--list-plugins` | `list-plugins` | option door, unchanged output |
| `--version`, `-v` | `version` | answered before boot, unchanged text |
| `--help`, `-h` | `help` | answered before boot, unchanged text |
| `--json` before the action | `--json` after the action | bridged: attached to whichever action is chosen |
| `app list_plugins` (bare command) | `app exec list_plugins` | implicit `exec`, deprecated |
| `app -- list_plugins` | `app exec list_plugins` | the `--` was a workaround for the missing action |

The next release (a separate batch, after the aliases have been unused for one cycle) refuses all of them with the
message naming the new spelling. `CliInvocation` carries `bool deprecated_spelling` so the host logs the warning in
one place and a test can assert the bridge.

### 2.7 Types

```cpp
// CliOptions.hpp — replaces CliIntent / CliInvocation::intent
enum class CliAction : std::uint8_t
{
    Exec,          ///< Run one registered command: `exec <command> [tokens...]`.
    ListCommands,  ///< The command table and its declarations.
    ListPlugins,   ///< The discovered plugin table.
    ListFormats,   ///< The result formats `--format` can name.
    Repl,          ///< Read command lines from the terminal.
    Version,       ///< The product line; answered before an Application exists.
    Help,          ///< The grammar, or one action's usage.
};

struct CliInvocation
{
    CliAction action{ CliAction::Repl };

    // exec only
    String                    command;  ///< Registered command name; empty for every other action.
    CommandArguments          arguments;///< The command's tokens, verbatim.
    String                    format;   ///< `--format` / `--json`; empty = the host's human rendering.

    // help only
    String help_topic;                  ///< An action name for `help <action>`; empty for the grammar.

    // process
    bool quiet{false}, verbose{false}, debug{false}, non_interactive{false};
    bool no_plugins{false}, save_config{false}, no_config{false};
    std::vector<String> allow_plugins, skip_plugins;
    std::filesystem::path plugin_dir, config_file;
    std::optional<QuitPolicy> quit_policy;

    /// true when one of the deprecated spellings was used; the host logs one warning per run.
    bool deprecated_spelling{false};

    [[nodiscard]] bool wantsJson() const { return format == String(u8"json"); }
    void applyTo(AppConfig& config) const; // unchanged
};
```

`CliIntent` is renamed to `CliAction` and its enumerator `RunCommand` to `Exec`: no out-of-tree consumer exists,
the two in-tree ones are `CliApplication.cpp` and `ProductRun.cpp`, and the design pages are updated in the same
batch (`appfw-app-hosts.md` 4.2, `app-vntest-cli.md` 4.2).

### 2.8 Help text (shape)

```
Usage: app [options] <action> [action options] [arguments]

Actions:
  exec <command> [tokens...]   Run one registered command
  list-commands                List every registered command and its declaration
  list-plugins                 List every discovered plugin with its state and origin
  list-formats                 List the result formats --format can name
  repl                         Read command lines from the terminal
  version                      Print the product and framework version
  help [action]                Show this help, or one action's usage

Process options: --quiet / --verbose / --debug, --no-plugins, --plugins <names>,
  --skip-plugin <name>, --plugin-dir <dir>, --config <file>, --no-config,
  --save-config, --non-interactive, --on-quit <when>

Run 'app help <action>' for an action's options and arguments.
```

`exec --help` is **not** the action's help — it is the command's own `--help` token, which the dispatcher already
answers (R8, and `CliApplicationTest` case `test_createbox --help`). `help exec` is the action's usage.

---

## 3. Argument

### 3.1 Why the action must be first, and must be one name

- A process has exactly one of these modes, so it is a **discriminant**, not an option (`G1`: one concept, one
  owner). Today the discriminant is split across a positional token and five boolean doors, and every rule that
  needs "which door" reads two places (see the `intent_set` / `setIntent` machinery at `CliOptions.cpp:136`).
- Options describe **one run of one mode**; a mode is not an option of another mode. `--list-plugins` being a
  process option is what makes `--format`'s validity depend on the mode instead of on the action's own table.
- The action table is also where help, usage errors and completion will read the grammar from — one place to add
  an action, one place to document it (`G9`).

### 3.2 Why `exec` is explicit (`G4`, `G8`, `G12`)

1. **Two vocabularies, two answers.** `list-commands` (process) prints each command's declarations, requirements
   and availability; `list_commands` (command) prints three columns for the console. They are different subjects,
   and both must exist. A bare token cannot say which one the user means, so the action says it.
2. **No name reservation.** Implicit `exec` means every action name is forbidden as a command name for good
   (`version`, `help`, and `repl` are words a product will want). With explicit `exec`, the two namespaces are
   independent: `exec version` is a command named `version`, `version` is the action.
3. **A precise refusal.** `app list_plugnis` can answer *unknown action 'list_plugnis'; run a command with
   'exec list_plugnis'*, which is actionable. Today the same typo is "unknown option" or a command lookup that
   fails inside the manager, depending on where it lands.
4. **The cost is five characters**, typed by a human or a script, never by the framework.
5. **`--` gets a home.** It is only meaningful where a command's tokens begin; with an explicit action there is
   exactly one such place.

### 3.3 Why `--` is per-action (`G4`)

`--` marks "the option world ends here". That boundary exists only where the next token names a command, i.e. in
`exec`. On a query action there is nothing after the boundary, so `--` there is either noise or a mistake; the
grammar refuses it and says which action takes arguments. The help documents it in the `exec` block, where a
reader meets it.

### 3.4 The two vocabularies, stated once

| Word | Owner | Lives in | Answers |
| --- | --- | --- | --- |
| `list-plugins` | the process | this front end | what is installed and why each plugin is (not) loaded |
| `list_plugins` | the command system | `app_shell` | the same question for a console/REPL/GUI user, as declared rows |
| `list-formats` | the process | this front end | which documents `--format` can name |
| `list_cmd_formats` | the command system | `app_shell` | the same question inside a session |

The hyphen names a process action; the underscore names a command. That is the whole rule, and it is visible in
the spelling.

### 3.5 What the change fixes, in the design's own words

- `appfw-command-arguments.md` 3.1.18 caveat and §5 **N11** stop being a special case: `--format` is an option of
  `exec`, and the query actions never see it.
- `app-vntest-cli.md` 3.1.2's table of options splits into a process table and per-action tables; **C7** ("`--`
  ends global option parsing; the next token is the command") becomes "`exec` accepts `--` before the command".
- The **13** test call sites and the design examples that spell a redundant `--` (e.g. 8 T15) become `--json
  list_plugins` → `list-plugins --json` / `exec …`, and one case keeps `--` to prove the escape.

---

## 4. Compatibility

### 4.1 Two candidate migrations

- **A (recommended): aliases for one release.** Every old spelling maps onto the same action, logs one warning
  (`deprecated_spelling`), and produces the same bytes. The next release refuses them with a message naming the
  new spelling. Scripts keep working; the new grammar is testable immediately.
- **B: hard switch.** Old spellings are refused at once with migration text. Smaller code (no bridge), but every
  script breaks the day it lands, and the two in-tree products are the only consumers today — the cost is
  documentation churn, not breakage.

A costs roughly 40 lines (an alias table and one log call) and buys a release of overlap; B is acceptable if the
products are the only consumers. §7 asks for the decision.

### 4.2 API surface

`CliInvocation` and `parseCliInvocation()` are SDK (`sdk/vine/appfw/cli/CliOptions.hpp`) with two in-tree
consumers (`CliApplication`, `ProductRun`) and the tests. Renaming `CliIntent`→`CliAction`, `RunCommand`→`Exec`,
`intent`→`action`, adding `help_topic`/`deprecated_spelling`, and moving `--json`/`--format` out of the process
option set is a **source-level** change: no plugin ABI, no installed binary layout decision beyond the struct's
own fields (a product that constructs a `CliInvocation` recompiles). No `VN_APPFW_PLUGIN_ABI_VERSION` bump: the
struct is not part of `PluginAbi`/`PluginInfo`.

### 4.3 What does not migrate

- Command names, their parameters, `CommandArguments`, the REPL line grammar, the exit-code table, the documents
  (`--json` schemas) — unchanged. A script that ran `app list_plugins` becomes `app exec list_plugins` (or keeps
  working during the deprecation release).

---

## 5. Impact

### 5.1 Code

| File | Change |
| --- | --- |
| `sdk/vine/appfw/cli/CliOptions.hpp` | `CliAction`, `CliInvocation::action` / `help_topic` / `deprecated_spelling`; docs for the grammar and the matrix |
| `src/cli/CliOptions.cpp` | the action table, the per-action option tables, the parse algorithm of 2.4, the alias bridge, the new help text and error messages |
| `src/cli/CliApplication.cpp` | `started()` switches on `action`; `repl`/`exec`/queries; the deprecation warning is logged once in `createUserIO()` or `started()` |
| `src/apps/common/src/ProductRun.cpp` | `runCliFrontEnd()` answers `version` / `help` before the app, from `action` |
| `src/cli/CliOutput.cpp` / `.hpp` | `cliHelpText()` rewritten (§2.8); `cliVersionText/Json` unchanged |
| `src/plugins/app_shell/.../ListCommandFormatsCommand.*` | unchanged (the command stays) |

### 5.2 Tests

- `CliOptionsTest`: action parsing, unknown action message, `exec` command/args, arguments that look like options,
  `--` scope (three cases), query actions take no arguments, per-action option refusals (`--format` on a query,
  config options on `version`/`help`), alias bridge incl. `deprecated_spelling`, `help <action>`.
- `CliApplicationTest`: the same runs as today, spelled with actions (`exec`, `list-plugins --json`,
  `list-commands --json`, `version --json`), plus `list-formats`; the `--`-redundant call sites drop it.
- Keep `CliOptionsTest.DoubleDashEndsGlobalOptions` as the one test of the escape (renamed to the new meaning).

### 5.3 Documents

- `../design/app-vntest-cli.md`: 2.1/2.2 (environment), 2.4, 2.8, 3.1.2 (F2 rewritten around actions), 3.1.3 (F3),
  3.1.4 (F4), 4.2 (host types), 5.1 C2/C4/C7, 8 T7/T15/T20 examples, 9.3 migration note.
- `../design/appfw-app-hosts.md` 4.2 (the `CliIntent` snippet becomes `CliAction` + `CliInvocation`).
- `../design/appfw-command-arguments.md` 3.1.18 caveat and §5 N11: the special case becomes the grammar.
- This page: delete once the batch lands.

---

## 6. Acceptance

### 6.1 Parser

| # | Case | Expectation |
| --- | --- | --- |
| P1 | `app exec list_plugins --filter mesh` | `action=Exec`, `command=list_plugins`, two tokens |
| P2 | `app exec -- --weird-command` | command `--weird-command` |
| P3 | `app exec list_plugins --json` | `--json` is the command's argument; `format` empty |
| P4 | `app list_plugins` (bridge) | `action=Exec`, `deprecated_spelling=true` |
| P5 | `app list_plugnis` | usage error naming `exec list_plugnis`, exit 2 |
| P6 | `app list-plugins --json` | `action=ListPlugins`, `wantsJson()` |
| P7 | `app list-plugins --format yaml` | usage error: `--format` is not valid with `list-plugins` |
| P8 | `app list-plugins extra` | usage error: `list-plugins` takes no arguments |
| P9 | `app exec` | usage error: `exec` needs a command name |
| P10 | `app version --no-config` | usage error (pre-boot action refuses process options) |
| P11 | `app version --json` | `action=Version`, `wantsJson()`; no Application (C2) |
| P12 | `app help exec` | `action=Help`, `help_topic=exec` |
| P13 | `app --list-plugins` (bridge) | `action=ListPlugins`, `deprecated_spelling=true` |
| P14 | `app` with a TTY | `action=Repl`; without a TTY, usage error (unchanged R9) |

### 6.2 Host

| # | Case | Expectation |
| --- | --- | --- |
| H1 | `exec list_plugins` | the table starts at `NAME` (today's text) |
| H2 | `list-plugins --json` | the rich plugin document (T15 fields present) |
| H3 | `list-commands --json` | `parameter_sets`, `outputs`, `availability` present |
| H4 | `list-formats` / `--json` | `json` listed with its description; document rows keyed by name |
| H5 | `exec test_createbox --help` | the command's generated help (not the action's) |
| H6 | `version --json` | one document, no data directory (C2/R2) |
| H7 | a deprecated spelling | same bytes on stdout; one warning line on stderr |

### 6.3 Gates

`check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`, `check_api_style.py`,
`check_comment_blocks.py`, `check_include_hygiene.py`, `check_header_symbols.py`, `check_public_docs.py`,
`check_translations.py`, `check_diagnostic_formats.py`. Tests: `test_cli` (+ `test_appfw` if a shared helper
moves). Build: `vntest-cli`, `meshstudio-cli`.

---

## 7. Decisions the batch needs

1. **Explicit `exec`** (recommended) or implicit "the first unknown token is a command"? Implicit keeps typing
   short and reserves the action names forever; the proposal recommends explicit and keeps implicit only as the
   deprecation bridge.
2. **Migration A (aliases for one release, recommended) or B (hard switch)?**
3. **Action spellings**: `list-commands` / `list-plugins` / `list-formats` with hyphens, `exec`, `repl`, `version`,
   `help` — agreed? (`exec` rather than `run`, so a command named `run` stays free.)

Once 1–3 are fixed, §8 is the order; nothing else needs deciding.

---

## 8. Implementation order

1. **Parser only** (`CliOptions.hpp/.cpp`): `CliAction`, the tables, the algorithm, the alias bridge, the new help
   text; no host change. Build `test_cli`; run `CliOptionsTest` (updated in the same commit).
2. **Host** (`CliApplication.cpp`, `ProductRun.cpp`): switch on `action`; `version`/`help` before boot; the
   deprecation warning. Run `CliOptionsTest` + `CliApplicationTest`.
3. **Actions' documents**: `list-formats` reuses `CommandManager::commandOutputFormatters()`; nothing new in the
   manager.
4. **Design docs**: fold the facts into `app-vntest-cli.md` (F2/F3/F4, C4/C7, T7/T15/T20) and
   `appfw-app-hosts.md` 4.2; update the `appfw-command-arguments.md` N11 sentence; delete this page.
5. **Remove the bridge** in the following release: delete the alias table and the tests that pin it, and add the
   refusal cases.

---

## 9. Rejected options

| Option | Why not |
| --- | --- |
| Keep option doors, add `--format` only to `exec` (today's shape) | The mode is still half an option; `--json` keeps changing meaning by door; the `--` question is unanswered |
| Implicit `exec` as the permanent rule | Reserves every action name against the command namespace, and a typo cannot be told from a command |
| A `run` action | A command named `run` is a natural name; `exec` avoids the collision |
| Subcommands as a framework (`Command` grows a parent/child tree) | The command system already has child execution and aliases (`appfw-command-arguments.md` F13); the process needs one discriminant, not a tree (`G8`) |
| Refusing `--json` on `exec` and keeping it a query-only option | `--format json` already exists; keeping the alias costs nothing and lets scripts migrate |
| One flat action list that also contains every command | Would need a process to boot to know the list, so `help`/`version` could no longer answer before the application (`C2`) |

---

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/cli/CliOptions.hpp` (the grammar's types and `applyTo`)
- `src/fw/appfw/src/cli/CliOptions.cpp` (`parseCliInvocation`, `cliHelpText`, `cliVersionText/Json`)
- `src/fw/appfw/src/cli/CliApplication.cpp` (`started()`, `createUserIO()`, the query doors)
- `src/apps/common/src/ProductRun.cpp` (`runCliFrontEnd`, the pre-boot answers)
- `src/fw/appfw/sdk/vine/appfw/CommandManager.hpp` (`commandOutputFormatters`, the `list-formats` source)
- `tests/test_cli/CliOptionsTest.cpp`, `tests/test_cli/CliApplicationTest.cpp`

### 10.2 Documents

- `../design/app-vntest-cli.md` (2.6 exit codes, 2.8 streams, 3.1.2 F2, 3.1.3 F3, 3.1.4 F4, 4.2, 5.1, 8)
- `../design/appfw-app-hosts.md` 4.2 (`CliIntent`, `CliInvocation`)
- `../design/appfw-command-arguments.md` 3.1.18 and §5 N11 (the format/query boundary this grammar replaces)

### 10.3 External sources

- POSIX Utility Syntax Guidelines, guideline 10 (`--`): the escape this proposal keeps.
- `git`, `cargo`, `docker`, `kubectl`: action-first front ends where a subcommand owns its options, and where the
  process-level options come first.
- `app.exe --help` of the two products at this tree state (the text §2.8 replaces).
