# ADR-2026-12-04: the product owns its command vocabulary and surface

- Status: accepted and implemented (2026-12-04).
- Date: 2026-12-04
- Related: `../design/appfw-command-manager.md` §2.7 / §3.1.9; `../design/appfw-command-binding.md` §2.8;
  `../design/appfw-app-hosts.md` §2.1; `AppConfig.hpp`, `CommandManager.hpp`, `gui/CommandItems.hpp`;
  `CommandPolicyTest`, `AppShellCatalogueTest`, `MeshStudioRibbonTest`.

## Background

`app_shell` is shared: every product that loads it gets the same nine display commands and the same Render / Plugins /
Help catalogue. A product that does not have a concept (a tool that ships no shading modes, a viewer with no deferred
path) can only work around it today: leave the buttons visible and greyed, or fork the shell. Neither is honest - the
console, `--list-commands` and `help` still advertise commands the product does not have, and a fork is a second
catalogue that drifts.

`AppConfig` already separates the product's decision from the user's preference for plugins (`PluginPolicy` vs
`plugins.disabled` vs `setSkipList()`). Commands had only the user's preference (`commands.disabled`), so a product had
no way to say "this build does not have this command" at all.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. `CommandPolicy { excluded, hidden }` in `AppConfig`, enforced at command and alias registration and read by the catalogue helpers (chosen) | One product fact with one owner; the console, listing, `help` and every generated catalogue agree; no plugin change | `AppConfig` and `Application` grow one field/getter; the catalogue helpers ask one question |
| B. Only hide buttons in `app_shell` (a shell-private list) | No framework change | The command still exists, is listed and runs from the console; every other catalogue needs its own spelling (`G1`, `G5`) |
| C. A third `denied` state: registered, listed, refuses | Keeps a visible "upgrade to use" item | A command that can never run is not part of the product's vocabulary; the "visible but refuses" pattern already exists as `Command::availability()` (the shell's planned features), so the state has no consumer (`G8`) |
| D. Reuse `setCommandEnabled()` (the persisted preference) | No new concept | The user's reversible preference and the product's compiled-in decision have different owners and lifetimes; writing one into the other loses both (`G1`, `G4`) |
| E. A string `when` expression or a per-command product flag on `Command` | One declaration per command | Product identity would live on the command type, so two products could not share a plugin; a string language is a parser no consumer asked for (`G8`) |

## Decision

`AppConfig::commands` is a `CommandPolicy` with two lists, fixed for the process lifetime:

- `excluded`: the product does not have the command. `CommandManager::registerCommand()` refuses the name before the
  factory runs, so the name never reaches the registry, `names()`, `commandInfos()`, a `help` answer or a child
  execution; the refusal is logged at info level because it is a product decision, not a defect. `registerAlias()`
  applies the same gate to an alias spelling and to an alias target, so no second spelling reintroduces the name.
- `hidden`: the product has the command but keeps it off generated command items. `CommandPolicy::isShown()` answers
  the surface question, and the catalogue helpers (`gui::buildCommandGroup()`, `gui::addBackstageCommand()`) ask it
  before they create anything; a group, tab or navigation page left with nothing is not added, and a divider survives
  only between two shown entries. A hidden command stays registered, listed and executable by name.

There is no `denied` state. Hiding is a surface decision and never enforcement; a command that must not run is
excluded, and a command that is visible but cannot run yet states that through its own `availability()`.

## Consequences

- Good: one product fact, one enforcement point per vocabulary funnel (command and alias), one predicate, one
  implementation of the surface rule for both catalogue shapes. The shell and the product's own ribbon read the same
  policy, so a product can ship fewer display choices without forking the shell, and a new product cannot get the
  empty-container or dangling-divider case wrong. The policy is data, so it validates itself: after the startup phase
  the boot reports every name that matched nothing (`Application::run()` logs
  `CommandManager::unmatchedCommandPolicyNames()`), turning a typo into a warning. The user's disable preference remains
  a separate, reversible fact.
- Bad / cost: `AppConfig` and `Application` gained a host-side field and getter. No plugin interface takes `AppConfig`
  and `registerCommand()` is a non-virtual member, so the plugin ABI is unchanged. A catalogue built before a late
  registration shows no item for that command (the catalogue is built once, at plugin load).
- Trigger (when to reopen): a product needs to keep a command visible but refused (the "upgrade" pattern), or a
  product needs to change its policy at run time. Either adds a third state or a setter, and both need a consumer
  before they exist (`G8`).

## Evidence

- `tests/test_appfw/CommandPolicyTest.cpp`: exclusion refuses before the factory, a hidden command still runs, an
  excluded spelling cannot become an alias or be reached through one, a command cannot take an alias spelling, a policy
  name that matched nothing is reported (and both lists naming one name count once), the policy lives on the application,
  disabling does not change the surface.
- `tests/test_gui/CommandItemsTest.cpp`: the helper contract on its own - a group with nothing shown is not built, a
  divider lives only between two shown entries, and a Backstage entry exists only when the command is shown.
- `tests/test_gui/AppShellCatalogueTest.cpp`: a hidden or excluded command gets no button; an empty group, tab or
  navigation page is not added; the meshstudio ribbon and Backstage tests cover the same rule through the product's
  own catalogue.
- `tests/test_gui/MeshStudioRibbonTest.cpp` and `tests/test_gui/MeshStudioBackstageTest.cpp`: the product's own
  ribbon and Backstage obey the same policy.
