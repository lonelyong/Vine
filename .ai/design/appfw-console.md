# The console panel's context menu and log routing

> **Status**: living (the output context menu, its provider hook, the console log level and the router object are landed; see 9.1)
> **Last verified**: 2026-12-25
> **Scope**: the console panel's output-view context menu, the provider hook a host uses to extend it, and the app shell's console log routing (the default-logger destination, the `logging.console_level` configuration and the level submenu). It excludes the panel's input/output protocol and collaborators (`appfw-userio.md` §2.7), the logging destination model (`base-logging.md` §2.1–2.2) and the shell's other contributions (`appfw-app-hosts.md`).
> **Sources**: `src/fw/appfw/sdk/vine/appfw/gui/ConsolePanel.hpp`, `src/fw/appfw/src/gui/ConsolePanel.cpp`, `src/fw/appfw/src/gui/ConsoleOutputView.hpp`, `src/plugins/app_shell/src/ConsoleLogRouter.hpp`, `ConsoleLogRouter.cpp`, `src/plugins/app_shell/src/commands/ToggleConsoleLogCommand.hpp`, `ToggleConsoleLogCommand.cpp`, `src/plugins/app_shell/src/AppShellPlugin.cpp`, `src/base/logging/sdk/vine/logging/LogSink.hpp`, `tests/test_gui/ConsoleMenuTest.cpp`
> **Backlog**: none (the command-surface gap is stated in 9.2)

## 1. Overview

### 1.1 Problem and background

The console panel has no right-click menu today, and the console log routing has only an on/off switch (`logging.console_enabled`) that `ConsoleLogRouter` caches in an atomic and checks inside its sink callback. The default GUI logger runs at `Info`, so the callback never sees `Debug` or `Trace`: a menu that offered those levels while only filtering the callback would be lying.

Two owners are involved and must stay apart. `ConsolePanel` is pure UI — it knows nothing about logging, configuration or command names. The log destination (`ConsoleLogRouter`), the configuration key and its migration, the `log_to_console` command and the log level vocabulary all belong to `app_shell`. Giving the panel a level menu directly would make appfw GUI depend on logging and a shell-owned setting, and would create a second copy of the state.

`ConsolePanel::clear()` already exists and is the operation the `clear` command reaches through `VisualUserIO`; that part has one implementation and only needs a surface in the menu.

### 1.2 Goals

- The output view has a context menu with the standard read-only text actions, **Clear**, and caller-contributed entries.
- The context menu is extensible without making `ConsolePanel` depend on logging, ConfigManager or command vocabulary.
- One concept, **console log level** (`logging.console_level`, a `Choice` over `LogLevel`), is the single state; `Off` replaces the `console_enabled` boolean.
- The console destination carries its own threshold, so showing `Debug`/`Trace` in the panel does not change the file or stderr destinations (`base-logging.md` §2.1–2.2).
- The configuration window, the context menu and `log_to_console` read and write the same key; the menu is a live view of it.
- The level submenu is contributed by `app_shell`, which owns the routing.

### 1.3 Non-goals

- No per-message-type filtering in the panel (hide warnings, hide commands): the level applies to the logging destination before the panel receives a record.
- No change to the CLI log threshold or to the file/stderr destinations.
- No new command for picking an arbitrary level in this round: `log_to_console` keeps its toggle meaning (`Off` ↔ `Info`); a scripting consumer for arbitrary levels is backlog (`9.2`).
- No context menu on the input line: `QLineEdit` keeps its native edit menu (cut/copy/paste), which is a different kind of action set.
- No copy-all, save-log or open-log-folder entries; no multi-panel per-instance levels (one process-wide console level and one console destination).

### 1.4 One-paragraph conclusion

**The console panel owns its output-view context menu and renders caller-supplied entries as values; `app_shell`'s `ConsoleLogRouter` owns the console destination, the `logging.console_level` key and the level submenu that views it.** `ConsolePanel` adds a separator, Clear and the provider entries over the standard read-only menu, with no logging or configuration type in its header; the router changes only its own destination's threshold through `LogSink::setLevel()`, and every surface reads and writes the one configuration key.

## 2. Design Points

### 2.1 The panel owns the menu surface, not the routing (`G2`, `G5`, `G7`)

- What: `ConsolePanel` turns the output view's right-click into a `QMenu` built per open: `QPlainTextEdit::createStandardContextMenu()` for Copy / Select All, then a separator, **Clear** (calling `clear()`), and — when the provider returns entries — another separator and the provider's entries. The panel includes no logging header, reads no configuration key and names no command.
- Why: the menu is a UI surface of the output view; Clear is a view-local action like Copy / Select All and has the same implementation as the `clear` command's GUI path (`VisualUserIO::clear()` posts `panel->clear()`). Logging and its level are shell business; an appfw GUI dependency on them would reverse the layer edge.
- Boundary: provider entries are a presentation value (`ConsoleMenuEntry`); the panel knows nothing about what an entry means, which key it writes or whether it is a log level.

### 2.2 A menu entry is a value the panel renders (`G1`, `G4`, `G12`)

- What: `ConsoleMenuEntry { text, checked (optional), on_trigger, submenu }`:
  - `checked` has a value when the entry is a checkable state (the menu shows a check mark);
  - a non-empty `submenu` makes the entry a submenu;
  - otherwise the entry is an action and `on_trigger` runs on the application thread.
  `ConsolePanel::setOutputContextMenuProvider(provider)` installs a callback called on the application thread **each time the output menu opens**, returning the entries to append after the built-ins. An empty provider or an empty result leaves only the built-ins.
- Why: a pull provider makes the state of every entry (especially the checked level) a snapshot of the moment the menu opens; the panel keeps no cached menu state and the shell needs no "refresh the menu" bookkeeping. `std::optional<bool>` states the three cases (plain action / unchecked checkable / checked checkable) without an invalid `checkable = false, checked = true` combination; no separator field is needed inside the provider because the panel owns the separators around the groups it builds.
- Boundary: the entries are transient — the panel creates temporary `QAction`s and nested `QMenu`s for one exec and discards them. A provider callback captures what its registrant guarantees to outlive it (the shell's router/application), never the other way round.

### 2.3 One state is the console log level (`G1`, `G4`, `G6`)

- What: configuration key `logging.console_level`, a `ConfigItemType::Choice` registered under `Logging / Console`:
  - values are `logging::levelName(level)` for the seven `LogLevel` enumerators in enum order (`trace`, `debug`, `info`, `warn`, `error`, `critical`, `off`);
  - the default is `info`; display labels are translated (`Trace` … `Off`) through one `consoleLogLevelLabel()`, and one ordered level list plus the same label/value helpers drive the configuration choices and the menu entries;
  - reading uses `logging::parseLevel()` (unknown or empty falls back to `Info`), writing uses `ConfigManager::setString(key, levelName(level))`;
  - `off` means "do not forward default-logger records to the console"; it is a value of the same concept, not a second switch.
- Why: the current `logging.console_enabled` boolean and a level would be two answers to "what reaches the console" and could contradict each other (`G1`). A string vocabulary is stable across builds (a number would change meaning if `LogLevel` grew) and matches the existing `navigation_mode` preference.
- Boundary: one **live** truth is the console destination's atomic threshold (`base-logging.md` §2.3); the configuration key is the stored truth; both are kept in step by the router on every read and every change.

### 2.4 The console destination owns its threshold, not the logger (`G2`, `G10`, `G14`)

- What: `ConsoleLogRouter` attaches one `LogSink` to `defaultLogger()` and changes only that sink's threshold with `LogSink::setLevel(consoleLevel)` (`base-logging.md` §2.1–2.2). It never calls `defaultLogger().setLevel()` for this: that method resets every destination and is not atomic across destinations (`base-logging.md` §6.2–6.3).
- Why: the file and stderr destinations keep their own thresholds; choosing `Debug` or `Trace` in the console menu makes the logger produce those records for the console destination only, and choosing `Off` silences the console destination while the others continue. The logger's effective gate is the most verbose destination, so the default cost stays at `Info` until the console asks for more.
- Boundary: the threshold describes the console destination; why it is set (a configuration value, a menu choice) is the shell's business. The logging module stores one `LogLevel` and knows no console.

### 2.5 `ConsoleLogRouter` is an object owned by the shell (`G1`, `G10`, `G11`)

- What: `src/plugins/app_shell/src/ConsoleLogRouter.hpp` defines a `ConsoleLogRouter` class (matching the unit's name) owned by `AppShellPlugin` as a `std::unique_ptr`; it replaces the file-scope statics and the `installConsoleLogSink()` / `uninstallConsoleLogSink()` free functions:
  - construction (when a visual console panel exists): takes the host application's `ConfigManager` once and borrows it for the router's lifetime (null when the host has none), registers the configuration item when a load context is present, migrates the legacy key, creates the forwarding `LogSink` with a `QPointer<QWidget>` panel guard, attaches it to `defaultLogger()`, subscribes to `ConfigManager::changed` for the key **and for an empty key (whole-configuration replacement)**, applies the configured level, and installs the menu provider on the panel;
  - destruction / `unload()`, in order: clears the panel's context-menu provider (through the guard), sets the sink threshold to `Off`, disconnects the configuration subscription, and drops its `LogSink` handle. The sink's destination with its callback stays on the default logger (there is no synchronized sink removal), but at `Off` spdlog's `should_log()` drops every record before the callback runs, so no code in the unloaded plugin is entered;
  - the panel guard makes a panel that died before the router a no-op instead of a dangling access in the callback, the provider teardown and the destruction alike.
- Why: the static globals of the old implementation mixed config sync, sink lifetime and toggle state in three translation units; an object gives install/uninstall one order and makes the lifetime of the subscriptions and the panel explicit (`G10`, `G11`). The sink-level `Off` moves the last filter into the logging module, where it can still run after the plugin is unloaded; the old atomic boolean was read inside the plugin's own callback.
- Boundary: the class is plugin-private (its header is under `src/plugins/app_shell/src/`), not a framework or SDK type; `AppShellPlugin` owns it for the life of the loaded shell.

### 2.6 The level submenu and both other surfaces share one key (`G1`, `G9`, `G11`)

- What: the provider installed by `ConsoleLogRouter` reads the borrowed `ConfigManager` at menu-open time through `consoleLogLevelFromConfig()` and returns one submenu labelled `Console log level`; its children are one `ConsoleMenuEntry` per `LogLevel` in the canonical order, with `checked = (level == current)` and `on_trigger` calling `setConsoleLogLevel(config, level)`. The original configuration window's Choice item and `ToggleConsoleLogCommand` (`log_to_console`) use the same helpers; the command keeps its name and toggles `Off` ↔ `Info`.
- Why: the three surfaces are views of one setting, not three implementations: a pick in the menu is visible in the configuration window at once, and a change in the configuration window is the check mark the next time the menu opens. No surface holds a copy of the level.
- Boundary: the framework's generated forms, completion and CLI help need no change; `log_to_console` remains the only command over this key. A command that takes an arbitrary level has no consumer today (`G8`, `9.2`), so the menu and the configuration item are the level-setting surfaces.

### 2.7 The input line keeps its own menu and Clear stays view-local (`G4`, `G5`)

- What: only `ConsoleOutputView`'s context menu is replaced; `ConsoleInputLine` keeps Qt's native edit menu. Clear clears the output view only (not the input line, not the command history), which is exactly what `ConsolePanel::clear()` and the `clear` command's GUI path already do.
- Why: the input line's menu edits text (cut/copy/paste) and is a different action family; mixing Clear and log levels into it would be surprising. Clear is a view action like Copy / Select All; making the panel dispatch the `clear` command would put a command name in the pure-UI class.
- Boundary: a product that hides the `clear` command still has the panel's own Clear item; if a product ever needs policy over that item, it belongs in the provider, not in a panel-side command name.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Output context menu with built-ins | Standard read-only actions, a separator, Clear; input line untouched | landed |
| F2 | Provider-contributed entries | Per-open provider returning `ConsoleMenuEntry` values; submenus, checkable entries, transient actions | landed |
| F3 | `logging.console_level` configuration | Choice item, default `info`, legacy bool migration, canonical level order | landed |
| F4 | Console log destination | Per-destination level on the console sink; `Off`; whole-config reload; teardown order | landed |
| F5 | Level submenu | `Console log level` submenu contributed by the shell; live checked state; config/menu sync | landed |
| F6 | `log_to_console` compatibility | Existing toggle command writes `Off` ↔ `Info` to the new key | landed |

### 3.1.1 F1 Output context menu with built-ins

- **Behaviour**: right-clicking the output view opens the standard read-only context menu followed by a separator, **Clear**, and (when the provider returns entries) another separator and those entries. Clear calls `ConsolePanel::clear()` and clears only output text. Right-clicks on the input line still open `QLineEdit`'s edit menu.
- **Constraints** (C1, C5): no provider result → built-ins only; Clear never touches the input line or history.
- **Requirements** (R5): the standard menu comes from `QPlainTextEdit::createStandardContextMenu()` so Copy / Select All keep their enabled state; the custom menu and its temporary actions are deleted after `exec`.
- **Acceptance** (T1): `ConsolePanelMenuTest.OutputMenuOffersClearAndClearsOutputOnly`.
- **Caveats** (N1): a menu built per open creates fresh actions; nothing keeps the previous menu alive.

### 3.1.2 F2 Provider-contributed entries

- **Behaviour**: `ConsolePanel::setOutputContextMenuProvider(provider)` stores a callback called on the application thread on every open; it returns `std::vector<ConsoleMenuEntry>`. An entry with a non-empty `submenu` becomes a submenu (`text` as its title); a checkable entry (`checked` has a value) gets a check mark reflecting that value; otherwise `on_trigger` runs when chosen. `setOutputContextMenuProvider({})` restores built-ins only.
- **Constraints** (C2): the provider is a snapshot per open; the panel holds no menu state and calls the provider only while the menu opens; an entry's `on_trigger` runs on the application thread after the menu accepted it.
- **Requirements** (R5, R6): the built-ins precede a separator and provider entries; a submenu does not call the parent's `on_trigger`; the provider not installed leaves the built-ins unchanged.
- **Acceptance** (T2): `ConsolePanelMenuTest.ProviderEntriesRenderSubmenuAndCheckState`.
- **Caveats** (N1): callbacks captured by entries follow the callback-lifetime rule — the registrant clears the provider before its own state goes away.

### 3.1.3 F3 `logging.console_level` configuration

- **Behaviour**: the router registers `logging.console_level` as a `Choice` item in `Logging / Console`, with values `trace`, `debug`, `info`, `warn`, `error`, `critical`, `off` in `LogLevel` order, display labels from `consoleLogLevelLabel()`, default `info`. On construction, if only the legacy `logging.console_enabled` exists, `true` migrates to `info` and `false` to `off`; the legacy key is then removed; if both exist, the new key wins and the old one is removed.
- **Constraints** (C3): one stored truth; `off` is a level, not a separate flag; no second key survives migration.
- **Requirements** (R1, R2, R6): a stored unknown value reads as `Info`; the configuration window, the menu and the command use the same value spelling (`levelName`).
- **Acceptance** (T3): `ConsoleLogRouterTest.RegistersTheConsoleLevelChoiceItem`, `ConsoleLogRouterTest.LegacyBooleanConfigMigratesToOffAndInfo`.
- **Caveats** (N2): the migration runs at router construction; a legacy key loaded at runtime after construction is not migrated until the next construction.

### 3.1.4 F4 Console log destination

- **Behaviour**: the router installs one forwarding `LogSink` on `defaultLogger()`; its threshold comes from `consoleLogLevelFromConfig()` at construction and is updated on every `ConfigManager::changed` for the key or an empty key (`setConsoleLogLevel` / `LogSink::setLevel`). Records at or above the threshold are marshalled to the panel on the application thread (synchronously on the application thread or when there is no event loop, posted otherwise). `Off` stops forwarding while the default logger's other destinations keep logging.
- **Constraints** (C4): only the console destination's threshold changes; `defaultLogger().setLevel()` is never used for live console routing; the sink threshold is changed while other threads log (atomic, `base-logging.md` §2.3).
- **Requirements** (R2, R4): `off` yields no panel appends; `debug` yields Debug records in the panel without changing the file or stderr destinations; a whole-configuration replacement (empty changed key) re-reads the level.
- **Acceptance** (T4): `ConsoleLogRouterTest.ConsoleLevelRoutesOnlyToThePanelAndTeardownSilencesTheSink`.
- **Caveats** (N3): the sink callback receives the already-formatted line; formatting happened because a destination accepted the level (`base-logging.md` §2.2).

### 3.1.5 F5 Level submenu

- **Behaviour**: the router's provider returns a `Console log level` submenu when the router has a borrowed `ConfigManager`; its children are one checkable entry per `LogLevel` in canonical order, checked when equal to `consoleLogLevelFromConfig()`. Choosing one calls `setConsoleLogLevel(config, level)`; the next open shows the new check mark, and a change made in the configuration window or by the command is seen on the next open.
- **Constraints** (C2, C3): the levels, their order and their labels match the configuration item; the provider reads the key at open time and caches nothing; no config manager → no submenu.
- **Requirements** (R3, R6): exactly one child is checked; selecting a level writes `levelName(level)` to `logging.console_level`; `Off` is one of the children.
- **Acceptance** (T5): `ConsoleLogRouterTest.LevelSubmenuFollowsConfigAndWritesTheKey`.
- **Caveats** (N3): opening the menu reads the current value; the check mark is a snapshot of that open.

### 3.1.6 F6 `log_to_console` compatibility

- **Behaviour**: `ToggleConsoleLogCommand` keeps its name and group; it reads the level with `consoleLogLevelFromConfig()` and writes `Off` when the current level is not `Off`, otherwise `Info`, through `setConsoleLogLevel()`; its success message keeps the existing "on"/"off" wording.
- **Constraints** (C3): the command shares the one key and the same helpers as the menu and the configuration item.
- **Requirements** (R1, R6): toggling a non-`Off` level turns forwarding off; toggling an `Off` level turns it on at `Info`; no second boolean key is read or written.
- **Acceptance** (T6): `ConsoleLogRouterTest.ToggleCommandWritesOffAndInfoToTheLevelKey`.
- **Caveats** (N2): the toggle restores `Info`, not a previously picked `Debug` or `Warn` level; the level menu is the surface that picks a level.

## 4. Public Interface

### 4.1 `ConsolePanel` (`ConsolePanel.hpp`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `ConsoleMenuEntry` | `{ text, checked, on_trigger, submenu }`: one entry of the output context menu | `checked` is `std::optional<bool>`, non-empty `submenu` makes a submenu |
| `ConsolePanel::setOutputContextMenuProvider` | installs a `std::function<std::vector<ConsoleMenuEntry>()>` called on the application thread each time the output menu opens; an empty function restores built-ins only | no logging or configuration type appears |
| `ConsolePanel::clear` | clears the output view only | existing; the Clear menu item uses it |
| `ConsolePanel::append` / `beginInput` / `endInput` / `clearInput` / `setInputAction` / `setCommandEntries` / `setTheme` / `theme` / `columns` | unchanged (`appfw-userio.md` §2.7) | input line keeps its own menu |
| `line_entered` / `escape_pressed` | unchanged signals | — |

### 4.2 `ConsoleLogRouter` and the console log level (`ConsoleLogRouter.hpp`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `ConsoleLogRouter` | one shell-owned object; attaches the forwarding sink, syncs `logging.console_level`, contributes the level submenu; non-copyable | replaces the free install/uninstall functions and static globals |
| `consoleLogLevelConfigKey` | returns `logging.console_level` | — |
| `consoleLogLevelLabel` | translated display label for one `LogLevel` | — |
| `consoleLogLevelFromConfig` | reads `logging.console_level` with `parseLevel`, default `Info` | — |
| `setConsoleLogLevel` | writes `levelName(level)` to `logging.console_level` | — |
| `ToggleConsoleLogCommand` | command `log_to_console`; toggles `Off` ↔ `Info` on the same key | existing command, new key mapping |

### 4.3 Logging and configuration surfaces used

| Interface | Contract | Notes |
| --- | --- | --- |
| `LogSink::level` / `LogSink::setLevel` | destination threshold; atomic; `Off` silences one destination | see `base-logging.md` §4.2 |
| `ConfigItem` / `ConfigManager` | Choice item descriptor and stored value; `changed` reports the key or an empty key for a whole replacement | existing (`appfw-config.md` §2.1–2.3) |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | The output context menu applies to the output view only; the input line keeps its native edit menu. |
| C2 | The context-menu provider is called on the application thread per open; entries are a snapshot and a cleared provider leaves built-ins only. |
| C3 | `logging.console_level` is the only stored console-log-level state; `Off` is a `LogLevel` value; no legacy key survives migration. |
| C4 | Live console routing changes only the console destination's threshold through `LogSink::setLevel()`; never `Logger::setLevel()`. |
| C5 | Clear clears output text only and calls `ConsolePanel::clear()`; the panel names no command. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | Default console level is `info`; an unknown stored value reads as `info`; `off` yields no panel appends. |
| R2 | Selecting `debug` or `trace` makes those records reach the console panel without changing the file or stderr destinations. |
| R3 | The level submenu's checked entry matches the current configuration on every open; configuration-window and command writes are reflected on the next open. |
| R4 | A whole-configuration change (`ConfigManager::changed` with an empty key) re-reads the level and updates the destination. |
| R5 | Built-ins precede a separator and provider entries; an empty provider or empty result leaves only the built-ins. |
| R6 | The configuration item, the menu submenu and `log_to_console` use one ordered `LogLevel` list and one value spelling (`levelName`). |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | `ConsolePanel` includes no logging, configuration or app_shell header and names no command or configuration key. |
| N2 | One `ConsoleLogRouter`, one console destination and one console level exist per shell process; the menu holds no cached level. |
| N3 | The console destination receives a record iff its level is at or above its threshold; with the threshold at `Off`, no record reaches the panel while the other destinations keep logging. |
| N4 | The provider is cleared and the sink threshold is `Off` before the shell plugin unloads; the panel guard makes a dead panel a no-op. |

## 6. Caveats and Traps

### 6.1 The provider outlives the panel or the shell

- How it fails: the panel is destroyed before the router (shutdown order) and the router's destructor calls `setOutputContextMenuProvider(nullptr)` through a dangling pointer; or the router is destroyed while the panel still holds a callback into unloaded plugin code and the user right-clicks.
- How to detect it: a right-click after shell unload calls an unmapped address; a destructor crashes when the panel was already gone.
- How to prevent it: the router keeps the panel's `QPointer<QWidget>` guard; the destructor clears the provider only when the guard is live, and the provider is cleared on unload before the plugin's code goes away. The panel never invokes a provider after it is cleared.

### 6.2 The sink callback must not run after plugin unload

- How it fails: the forwarding destination stays attached to the default logger (sink addition/removal is not synchronized with logging); after the plugin unloads, a background thread logs and invokes the destination callback compiled into the unloaded module. The old implementation checked an atomic boolean inside that callback, which could not protect a call into the module itself.
- How to detect it: a log record from a worker after plugin unload crashes rather than being dropped.
- How to prevent it: the router destructor sets the destination threshold to `Off`; spdlog's `should_log()` check runs in the logging module before the callback and rejects every record, so the unloaded callback is never entered. The configuration subscription is disconnected in the same teardown; the callback also checks the panel guard.

### 6.3 The logger-level call resets the console destination

- How it fails: a later `defaultLogger().setLevel(...)` (a test, another plugin) sets every destination to one level, silently changing the console destination the menu displays.
- How to detect it: the console filter diverges from `logging.console_level`; `isEnabled()` changes while the configuration key is untouched.
- How to prevent it: the router uses `LogSink::setLevel()` only; `Logger::setLevel()`'s contract is documented as the whole-logger operation (`base-logging.md` §6.2).

### 6.4 A whole-configuration replacement does not name the key

- How it fails: `ConfigManager::changed` fires with an empty key for `clear()` / `loadJson()`; a handler that only checks `args.key() == key` keeps the old destination threshold after the configuration was replaced.
- How to detect it: load a configuration file that changes the level; the menu shows the new value while the destination still filters at the old one.
- How to prevent it: the router's handler re-reads on `args.key().empty()` as well as on the key itself (`R4`).

### 6.5 Legacy key loaded after construction

- How it fails: `logging.console_enabled` arrives in a whole-configuration load after the router was built; only the new key is re-read, so the loaded legacy value is ignored until the next construction.
- How to detect it: a configuration file from an older build toggles the console on/off but the new key is absent.
- How to prevent it: migrate once at construction (`F3`); a runtime load from an old build is a compatibility edge and is documented in 9.3, not a second handler (`G1`).

### 6.6 Building the menu with temporary Qt actions

- How it fails: a menu rebuilt per open stores `QAction` pointers or an entry callback beyond the `exec()` call; the menu or an action is then deleted while still referenced.
- How to detect it: a dangling `QAction` or a callback firing after the menu closed.
- How to prevent it: the menu and its actions are local to the context-menu handler and the entry callbacks are copied into the action's connection; nothing outlives the open. `QPlainTextEdit::createStandardContextMenu()` owns the standard actions; the handler deletes the `QMenu` after `exec()`.

## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | Let `ConsolePanel` call `logging` / `ConfigManager` directly | appfw GUI would depend on logging and a shell-owned configuration key, and would hold a second copy of the console level. `G1`, `G2`, `G5`. | — |
| D2 | Have the level submenu set `defaultLogger().setLevel()` | Changes the file and stderr destinations too; choosing `Off` would silence all logging. The menu controls one destination, not the process logger. `G4`, `G5`, `G14`. | — |
| D3 | Filter the console level inside the existing sink callback while the logger stays at `Info` | Debug and Trace are dropped by the logger gate before the callback; those menu entries would be dead. `G4`. | — |
| D4 | Keep the `logging.console_enabled` boolean beside `logging.console_level` | Two truths for one question can disagree; `Off` is already a `LogLevel` value. `G1`. | — |
| D5 | Put a log-level menu API on `ConsolePanel` (`setLogLevel`, `setLogLevelChoices`) | Leaks logging vocabulary into the GUI framework's public header; the generic provider keeps the layering and lets any shell contribute entries. `G2`, `G5`, `G7`. | — |
| D6 | Have `ConsolePanel` dispatch the `clear` command through `CommandManager` | The panel would know a command name and the command layer, breaking its pure-UI contract; Clear is view-local like Copy / Select All and uses the existing `clear()` operation. `G2`, `G5`. | — |
| D7 | Add a `set_console_log_level` command or a level parameter to `log_to_console` now | No scripting consumer needs arbitrary levels today; the menu and configuration item are the requested surfaces. The toggle command stays compatible. `G8`. | — |
| D8 | Persist the last non-`Off` level to restore on a toggle | A second stored value outside the level itself; `log_to_console` is a two-state shortcut and restores `Info`. `G1`, `G8`. | — |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | output menu builds the standard read-only actions and Clear; Clear clears output only; the input line keeps its native menu | `ConsolePanelMenuTest.OutputMenuOffersClearAndClearsOutputOnly` |
| T2 | provider entries render a submenu and a check mark; provider called on each open; clearing the provider restores built-ins | `ConsolePanelMenuTest.ProviderEntriesRenderSubmenuAndCheckState` |
| T3 | configuration item has the seven choices in level order; the legacy boolean migrates to `off`/`info` and is removed | `ConsoleLogRouterTest.RegistersTheConsoleLevelChoiceItem`, `ConsoleLogRouterTest.LegacyBooleanConfigMigratesToOffAndInfo` |
| T4 | per-destination console level: Debug reaches the panel, Off silences the console destination | `ConsoleLogRouterTest.ConsoleLevelRoutesOnlyToThePanelAndTeardownSilencesTheSink` |
| T5 | level submenu checks the current value, writes the configuration key, and shows the new value on the next open | `ConsoleLogRouterTest.LevelSubmenuFollowsConfigAndWritesTheKey` |
| T6 | `log_to_console` toggles `Off` ↔ `Info` on the new key | `ConsoleLogRouterTest.ToggleCommandWritesOffAndInfoToTheLevelKey` |
| T7 | router teardown clears the provider and silences the destination | `ConsoleLogRouterTest.ConsoleLevelRoutesOnlyToThePanelAndTeardownSilencesTheSink`, `ConsoleLogRouterTest.LevelSubmenuFollowsConfigAndWritesTheKey` |

## 9. Status and Evolution

### 9.1 Current Status

Landed: the output context menu with `ConsoleMenuEntry` and `ConsolePanel::setOutputContextMenuProvider()` (`F1`, `F2`); `logging.console_level` as the Choice config item with legacy migration (`F3`); the per-destination console routing and the `ConsoleLogRouter` object owned by `AppShellPlugin` (`F4`); the level submenu (`F5`); and `log_to_console` toggling `Off` ↔ `Info` on the level key (`F6`). The logging side is `base-logging.md` §2.1–2.3.

### 9.2 Known Gaps and Backlog

- No command to set an arbitrary console log level: `log_to_console` toggles `Off` ↔ `Info`. Trigger for adding `set_console_log_level --level <choice>`: a script or CLI consumer needs a level other than `Info`, or a host without a visual console panel gains a routed destination.
- No copy-all / save-log / open-log-folder menu entries; no per-panel level (one process-wide console level and one destination).
- No separate ADR: the per-destination level decision is recorded in `base-logging.md` D1–D5 and this page D1–D8; an ADR is added only if the decision is re-litigated.

### 9.3 Compatibility and Migration

- Configuration: `logging.console_enabled` is migrated at router construction (`true` → `info`, `false` → `off`) and removed; if both keys exist the new key wins and the legacy one is removed. An old configuration file loaded after construction is documented as an edge (`6.5`).
- Command: `log_to_console` keeps its name, group and "on"/"off" messages; it now toggles `Off` ↔ `Info` on `logging.console_level`.
- API: `ConsolePanel` keeps all existing methods and signals; `ConsoleMenuEntry` and `setOutputContextMenuProvider()` are additions (plugin ABI is unaffected by additions to a Qt-free appfw header with no layout/vtable change; `ConsolePanel` already has PImpl). `ConsoleLogRouter` and its helpers are plugin-private to `app_shell`, not SDK. The logging additions are `LogSink::level()`/`setLevel()` (`base-logging.md` §9.3).
- Landed changes: `ConsolePanel` builds the output menu and stores the provider; the static functions in `ConsoleLogRouter.cpp` are the `ConsoleLogRouter` class; `AppShellPlugin` constructs/resets it; `ToggleConsoleLogCommand` reads/writes the level key; the `Clear` text is in the `appfw` catalogue and the `Console log level` / level labels are in the `app_shell` catalogue.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/gui/ConsolePanel.hpp`, `src/fw/appfw/src/gui/ConsolePanel.cpp`
- `src/fw/appfw/src/gui/ConsoleOutputView.hpp`, `ConsoleOutputView.cpp`
- `src/plugins/app_shell/src/ConsoleLogRouter.hpp`, `ConsoleLogRouter.cpp`
- `src/plugins/app_shell/src/commands/ToggleConsoleLogCommand.hpp`, `ToggleConsoleLogCommand.cpp`
- `src/plugins/app_shell/src/AppShellPlugin.cpp`
- `src/plugins/app_shell/src/NavigationPreference.cpp` (the configuration/item helper pattern)
- `src/base/logging/sdk/vine/logging/LogSink.hpp`, `LogLevel.hpp`, `Logger.hpp`
- `tests/test_gui/ConsoleMenuTest.cpp`, `tests/test_logging/LoggingTest.cpp`

### 10.2 Documents and ADRs

- `base-logging.md` §2.1–2.3 (per-destination level, logger union, atomic threshold)
- `appfw-userio.md` §2.7 (the console panel's collaborators and input/output protocol)
- `appfw-config.md` §2.1–2.3 (value layer, description layer, configuration window)
- `appfw-command-manager.md` (the command entry that `log_to_console` uses)
- `appfw-app-hosts.md` (the shell plugin's place in the host)

### 10.3 External Sources

- Qt: `QPlainTextEdit::createStandardContextMenu()`, `QMenu`, `QAction`, `QPointer`.
- spdlog: sink-level filtering (`sink::should_log`) before the sink callback (`base-logging.md` §10.3).
