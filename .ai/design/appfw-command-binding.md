# The display state of a command item

> **Status**: current
> **Last verified**: 2026-12-05
> **Scope**: how a command item (a button, a drop-down or application-menu entry, a Backstage item, an action entry of a generic context menu, or a window keyboard shortcut) derives its enabled / tooltip / checked state from `CommandManager` and from this dispatch's target, including the busy fact that greys exactly what the gate would refuse; not the identity and placement of ribbon tabs and groups (see `appfw-ribbon.md`).
> **Sources**: `src/fw/appfw/sdk/vine/appfw/CommandManager.hpp`, `gui/RibbonButton.hpp`, `gui/RibbonAction.hpp`, `gui/Menu.hpp`, `src/fw/appfw/src/gui/CommandBinding.hpp`, `src/fw/appfw/src/gui/Menu.cpp`, `src/apps/meshstudio/plugins/meshstudio/src/MeshShortcuts.hpp`; the cases in `tests/test_gui`.
> **Backlog**: `../backlog/appfw-ribbon.md`

## 1. Overview

### 1.1 Problem and background

A command can be executed by name, but "can this button be clicked now, what does the tooltip say, is this the active mode" is a question about the command, not about the button — and when each host or plugin answers it for itself, the answers drift: a command the user disabled stays clickable, a `NeedsDocument` / `NeedsView` command is refused only after the click, a command whose own `availability()` refuses (nothing selected, the wrong edit mode) stays clickable until then too, a `CommandInfo::description` nobody shows as a tooltip, and display buttons with nothing to say which one is current.
Writing `NotApplicable` into the disable preference is worse still: it turns a temporary context into a permanent setting.

### 1.2 Goals

- One rule: the item that called `setCommand(name)` is a **view** of the command, and its display state is derived in one place.
- Every kind of command item is covered: ribbon buttons, drop-down items, application-menu items, Backstage items, quick-access items, generated context-menu entries and window keyboard shortcuts.
- A command's declared availability (`CommandRequirements`: target, document types, host capabilities, interactive) is judged against **this dispatch's context**, and a missing fact only greys the item out without touching the preference.
- A condition the declarations cannot express (a selection count, an edit mode) is asked of the command itself — `CommandManager::commandAvailability()` runs the declaration and then `Command::availability()` — and re-asked when the fact's owner announces it.
- The tooltip follows the command's description; the checked state comes from an optional provider, with no "radio group" model introduced.

### 1.3 Non-goals

- Not writing `CommandManager::setCommandEnabled()`: that is the user's persisted preference, not the current context.
- No global busy grey-out: a busy foreground task greys exactly the commands the gate would refuse - those that declare a document target - never a view-only command and never by hiding the item (`2.9`). The former "no busy grey-out at all" non-goal is superseded: the consumer exists now, and an honest item is this page's whole point.
- No collection of windows or widgets to disable: the unit is the item, and the subscriptions are the collection (`2.10`).
- No multi-window target yet: the binding resolves `MainWindow::current()`; a second main window resolves its own (backlog `T9`), while the busy fact is already process-global.
- No id for a control without a command, no contextual tabs and no user-defined layout (see `../backlog/appfw-ribbon.md`).

### 1.4 One-paragraph conclusion

**A command item only displays the command's state: registration, preference and target requirement are answered by `CommandManager`, the description is the tooltip, the checked state is answered by a provider; and the rule has exactly one implementation, `CommandBinding`. A generated context menu is another command catalogue over that binding - declarative entries, policy-filtered, dividers trimmed - never a hand-built menu with its own enable logic, and a shortcut is a command item that happens to live on the window rather than in a panel.**

## 2. Design Points

### 2.1 An item is a view, not a second owner of the state (G1, G5, G7)

- What: the item keeps the command name (its identity) and recomputes every other state from the command manager.
- Why: if "can it be clicked" also had a cached copy in the item, an unregistration, a disable or a target change would all be missed.
- Boundary: the command name is still the identity; the item's own `setEnabled` / `setTooltip` / `setChecked` only affect an item that has no command bound.

### 2.2 The rule has exactly one implementation (G2, G6)

- What: `RibbonButton` and `RibbonAction` each hold an internal `detail::CommandBinding` (`src/gui/CommandBinding.hpp`) that subscribes, computes and writes back. They only supply the callback that puts the state onto the native control.
- Why: if buttons and menu / Backstage items each wrote their own copy, a rule such as `NeedsDocument` would sooner or later be updated in one place only.
- Boundary: it is a GUI-layer internal type and adds no public API; the command layer (`CommandManager`) knows nothing about widgets. The evaluation itself is the command layer's: `CommandRequirements::evaluate()` (see `appfw-app-hosts.md` §2.13), so the binding, the manager and `list-commands` answer from one rule.

### 2.3 What is derived is the display state, not the persisted preference (G1, G4)

- What: `enabled = isCommandEnabled(name)`, minus the case where the command's effective `CommandRequirements` are not satisfied by the current context.
- Why: the disable preference belongs to the user (it is written into the configuration); a missing target / document type / host capability belongs to the context, and mixing the two turns "cannot be clicked for now" into "permanently disabled".
- Boundary: a refresh only calls `QWidget/QAction::setEnabled` and never writes back to the manager; `NotApplicable` is not a disable either.

### 2.4 Refreshes are driven by manager events, marshalled when they cross a thread (G11)

- What: subscribe to `commands_changed` (registration / preference / description), `executed` (the provider's answer may have changed), `availability_changed` (a fact the command's own availability reads moved) and `DocumentManager::current_changed` (the target changed).
- Why: the state has no polling point; missing one of those subscriptions is an "occasionally stale" bug, and polling every item would pay the cost on every tick for an answer that is still a tick old (`G10`).
- Boundary: `executed` may fire on a worker thread (a command resuming on a timer or an IO thread), so the refresh goes back to the application thread through `MainThreadDispatcher` before touching a control; `setCommand()` evaluates once immediately so the first paint is not wrong. `availabilityChanged` is priced once per bound item, so a producer announces once per change, not once per item.

### 2.5 The tooltip belongs to the binding until the caller takes over (G4)

- What: the binding writes the command description and remembers the text it wrote; if the control's current tooltip differs from that, the caller has taken over and the binding stops overwriting it.
- Why: the description is the command's documentation and should appear by default, but an item may need a more specific hint; the two must not silently overwrite each other.
- Boundary: when the description becomes empty and the current text is still the binding's, the tooltip is cleared.

### 2.6 The checked state comes from a provider; no "radio group" model (G8)

- What: `setCheckedProvider(std::function<bool()>)` answers "is this mode on right now"; with a provider the item becomes checkable and is re-evaluated on every refresh.
- Why: the mutual exclusion is a business fact (the current shading mode), not a general ribbon concept; the five buttons' providers read the same target, so exactly one of them is true.
- Boundary: a provider that throws is logged as a warning and the previous state is kept; with no provider the checked state belongs entirely to the caller.
- Boundary: **a click re-reads the provider.** The native `QToolButton` / `QAction` toggles itself when it is activated, before anything asks whether the command ran, so the item would otherwise keep a state no command ever produced - a click the gate or the interaction slot refuses (neither fires `executed`) left the switch visibly on. `RibbonButton` and `RibbonAction` call `CommandBinding::refresh()` right after `executeCommandFromUi()`, which re-applies the provider's answer: an accepted click shows what the command just applied, a refused one returns to where the command still is (`GuiTest.RibbonButtonRevertsItsToggleWhenTheCommandIsRefused`).

### 2.7 An item with no command subscribes to nothing and changes nothing (G8)

- What: after `setCommand("")`, or when no command was ever set, the binding holds no subscription and writes no enabled / tooltip / checked state.
- Why: a listener with no consumer is noise, and a button the caller manages itself must not be "helpfully" reset by the framework.
- Boundary: binding a command again restores the subscriptions.

### 2.8 A command the product hides has no item (G1, G8)

- What: whether an item EXISTS is the catalogue builder's decision, not the binding's: the builder asks `CommandPolicy::isShown()` before it creates a button, action or Backstage entry, and a group, tab or navigation page left with nothing is not added. The binding stays the one rule for the STATE of an item that exists (enabled, tooltip, checked).
- Why: hiding an item that was already created leaves an empty container to prune, and an invisible item is still an item that can be shown by accident. A command that is not on the product's surface should never have a view.
- Where: the rule has one implementation for both shapes a generated catalogue has - `gui::buildCommandGroup()` (a ribbon group, with dividers that survive only between shown entries), `gui::addBackstageCommand()` (one Backstage item) and `gui::buildBackstageCommandPage()` (a page assembled from entries, with the same filtering) in `gui/CommandItems.hpp`. The shell and the product's own ribbon call them (`AppShellUi`, `MeshStudioRibbon`, `MeshStudioBackstage`), and a hand-built catalogue asks `CommandPolicy::isShown()` itself. The policy is the product's (`AppConfig::commands`, `appfw-command-manager.md` §2.7); the binding never reads it.

### 2.9 The busy fact is the manager's, and the item and the gate read one answer (G1, G4)

- What: while a top-level `LongRunning` command holds the foreground slot, `CommandManager::commandAvailability()` answers unavailable for a command that declares a document target (never for `Exclusive`), after the declared requirements so "no document open" keeps its reason. The manager fires `availabilityChanged` once when the slot is claimed and once when it is released, and once when a foreground host no command chain explains (the startup sink, an embedder's host) arrives or leaves - the shell's catalogue is built during the boot, so that last announcement is what lets an item made then recover; every bound item re-asks, so the grey and the dispatch refusal are the same answer at the same instant.
- Why: an item that stays enabled while the gate would refuse it is the lie this page exists to remove; a second busy flag in the item (or a second timer) would drift from the gate (`G1`).
- Boundary: the binding changes nothing - it already subscribes to `availabilityChanged` and calls `commandAvailability()`. A view-only command stays enabled and is admitted; a command created while the task already runs starts greyed from its first `setCommand()` evaluation.

### 2.10 There is no window or widget collection (G5, G7)

- What: the unit of disabling is the item, not the window. Every `RibbonButton` / `RibbonAction` (and the Backstage and quick-access items built on them) holds its own `CommandBinding` subscription; the "collection" is the signal's subscriber list. A floating palette, a child dialog or a plugin-created window participates exactly when its items bind a command, and none is enumerated by the framework.
- Why: a widget-tree walk would miss windows created later, cross into plugin code the framework does not own, run on the wrong thread, and couple appfw to the widget tree (`G5`, `G7`). The subscription is the same rule for any number of windows (`G9`).
- Boundary: an item destroyed while a refresh is queued is safe (the posted refresh holds the binding's lifetime weakly, and `Connection` RAII disconnects); an unbound item subscribes to nothing (`2.7`). A control that mutates the model without binding a command is outside this page's contract: a mutating surface must be a command (`appfw-command-manager.md` 2.3).

### 2.11 The target is per window; the busy fact is per process (G4, G14)

- What: the busy fact is process-global (one foreground slot), so every window's document items grey together with no collection. The target is not global: a bound item is judged against the target of the window it belongs to. `resolveCommandTarget(MainWindow* window)` already takes the window; the binding passes `MainWindow::current()` today because there is one main window.
- Why: a floating palette or a child dialog is a TOOL of the main window and acts on that window's current document, so the main window's target is correct for it. An independent document window (a second `MainWindow` with its own central host) must resolve its own target, or a button in window B would edit window A's document (`G4`).
- Boundary: the per-window resolution is backlog `T9` (`../backlog/appfw-ribbon.md`) - the function already accepts a window, so the change is confined to the item's window source and adds no public API; `CommandBinding` is an internal `src/` type.

### 2.12 A refusal about which document is open may be hidden; the surface says which (G1, G4, G12)

- **What**: an item states how a refusal is presented - `CommandRefusalPolicy::Disable` (grey, with the reason under
  the description; the default), `Hide` (off the surface), `Ignore` (the surface owns its state and nothing is written).
  The framework decides WHICH refusals may be hidden: only those about WHICH DOCUMENT is open - no document, or the
  wrong type - because the user's next New / Open / switch settles those, and the entry then appears as the ribbon
  follows the chosen document.
- **Why**: an entry refused for a document fact is noise in both directions - greyed for the life of a document that can
  never use it, or greyed on an empty window that has nothing to act on - while an entry that disappears and returns
  with the busy gate, a selection or a view is worse than a greyed one. The judgement is the command's own declaration
  (`CommandRequirements`), so a surface states a presentation, never a document-type table of its own
  (ADR-2026-12-08; `robotstudio.md` `D17` / `2.41`).
- **Boundary**: `Hide` still writes enabled and tooltip, so an entry that comes back is correct on arrival; a group
  whose every item is hidden hides itself (`RibbonGroup::hasShownItems()`), so a title band never outlives its entries.
  `Ignore` is the escape hatch for a surface that paints its own state - and it owns the divergence from what dispatch
  will answer. A reason joins the hidable pair only with a surface that asks for it, and only if a deliberate act of the
  user settles it (`MissingHostCapability` is the next candidate, not a selection or a busy task).

### 2.13 A context menu is a generic GUI surface, not a command catalogue (`G1` `G2` `G7`)

- **What**: `gui::Menu` (`gui/Menu.hpp`) owns the native `QMenu` and arranges actions, submenus and separators: it
  makes tooltips visible on every level, trims leading/trailing/duplicate separators and empty submenus, closes when
  its optional lifetime guard is destroyed, and runs modally at a point. It knows no `CommandManager`,
  `CommandPolicy` or application layer. Every menu action is one menu-owned `RibbonAction`: `addAction(text, icon)`
  returns it unbound for `setCommand()` or event wiring, and `addAction(text, on_trigger, icon, checked)` wires a
  plain callback and optional checked provider. A command item binds that same wrapper with
  `RibbonAction::setCommand()`, so enablement, tooltip (description plus live refusal reason), checked state, fixed
  arguments and dispatch remain the one command-item rule of §2.2. A product builds its entry list with its own
  helper, applies its policy before creating an item, and populates the `Menu`; the framework creates no
  command-specific menu type or menu entry vocabulary.
- **Why**: every hand-built `QMenu` repeated presentation work - action ownership, visible tooltips, divider trimming,
  host-teardown closure - and command surfaces also repeated policy and enablement. Splitting the two subjects keeps
  the menu reusable for any action, keeps command binding on `RibbonAction` where `CommandBinding` lives, and keeps
  product policy in the product catalogue (`G1`, `G2`). Inventing a command-specific menu type and entry
  vocabulary beside `CommandItem` and `RibbonAction` would be a second menu vocabulary with no second consumer
  (`G8`).
- **Boundary**: `Menu` owns presentation and native lifetimes only; it never filters commands or derives enablement.
  A command entry is a view through `CommandBinding`, and every document mutation stays a registered command. The
  native menu is not parented to the lifetime guard; the guard's destruction closes it. A surface extends its menu by
  adding actions to the `Menu` its provider receives (`RenderControl::setContextMenuProvider`, `appfw-render-view.md`
  §2.13).

### 2.14 A shortcut is a window-level action, installed by the product (`G1` `G4` `G8`)

- **What**: a keyboard shortcut is a native `QAction` with `Qt::WindowShortcut` added to the window widget's action
  list. A command shortcut is a product-owned `RibbonAction` bound through `setCommand()`: its enabled state, tooltip
  and dispatch come from `CommandBinding`, and the product installs it as MeshStudio's `MeshShortcuts.hpp` does.
  The framework adds no command-shortcut class; a plain shortcut is any `QAction` callback on the window.
- **Why**: a chord implemented only in a view's tool handler fires while that view holds the keyboard and disappears
  when the user works in another panel; a window-level action reuses the command item binding instead of inventing a
  second keymap (`G1`, `G7`). The only consumer today is MeshStudio's product shortcuts (`F`/`H`/`Shift+H`/`Alt+H` and
  `B` for box select), so a framework-wide shortcut wrapper has no second consumer (`G8`); its key parsing, owner and
  cleanup stay product rules.
- **Boundary**: one product owner removes its action from the scope widget; there is no global keymap, no rebinding
  UI, no persistence and no conflict resolution. The shortcut does not decide whether a run is allowed -
  `CommandBinding` does - and it never dispatches on its own. Text editors keep printable keys through Qt's
  shortcut-override event. A view's tool handler must not interpret the same key as a fallback: a direct handler
  bypasses availability, product policy and the user's disable preference.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Enabled state follows the command | registration, user preference and declared requirements decide together | landed |
| F2 | Declared requirements decide the item's state | a command whose `CommandRequirements` the current context does not satisfy is greyed - or, under the surface's `Hide` policy for a settled refusal, absent - never refused after the click | landed |
| F3 | The description as the tooltip | the caller may take over | landed |
| F4 | The checked-state provider | re-evaluated on every refresh | landed |
| F5 | Every item kind covered | buttons, drop-down items, application menus, Backstage | landed |
| F6 | A dynamic condition greys before the click | the command's own `availability()` is asked on every refresh, and one notification makes every item re-ask | landed |
| F7 | A hidden command has no item | the catalogue builder asks the policy before it creates an item; empty groups, tabs and pages are not added | landed |
| F8 | A busy operation greys exactly what it refuses | `commandAvailability()` includes the busy fact for document-target commands; one `availabilityChanged` at claim and release - and when the ambient host the gate reads comes or goes - flips every item in every window | landed |
| F9 | A surface states how a refusal is presented | `Disable` greys with the reason, `Hide` takes the entry off the surface for a refusal about which document is open, `Ignore` leaves the item to its owner | landed |
| F10 | A menu is a generic GUI surface; command entries stay RibbonAction views | `Menu` arranges actions, submenus and dividers with visible tooltips and host-teardown closure; command entries are `RibbonAction`s bound through the one command binding, and product policy filters before they are added | landed |
| F11 | A shortcut is a product-installed window action | MeshStudio's product helper installs command-bound `RibbonAction`s as window-level `QAction` shortcuts; availability/user enablement gate the key and the command manager dispatches it | landed |

### 3.1.1 F1 The enabled state follows the command

- **Behaviour**: `setCommand(name)` evaluates immediately and recomputes on `commands_changed` / `current_changed`.
- **Constraints** (C1): unregistered and user-disabled both show as not executable; the state is displayed only and no preference is written.
- **Requirements** (R1): after a command is registered again or enabled, the item recovers by itself.
- **Acceptance** (T1): `GuiTest.RibbonItemsFollowTheCommandState`.
- **Caveat** (N1): an item built while its command is not yet registered starts greyed out and recovers when the registration event arrives.

### 3.1.2 F2 Declared requirements decide the item's state

- **Behaviour**: the enabled state is the FULL answer `CommandManager::commandAvailability()`: the effective `CommandRequirements` evaluated against the target the window resolves (declared half), then the command's own `availability()` on a throwaway instance (dynamic half). The target comes from `resolveCommandTarget(MainWindow::current())`, and the host capabilities and interactive answer from the application. A greyed item visibly dims: the vector icon engine fades `QIcon::Disabled` artwork and the ribbon button restores the application palette's disabled text colour that the ribbon stylesheet otherwise flattens onto the active colour.
- **Constraints** (C2): only the item's clickability - and, under a `Hide` policy for a settled refusal, its presence - is lowered; the command's state is unchanged and nothing is written to the configuration. A refusal that carries a `detail` also puts it under the description in the tooltip, so a greyed item explains itself (`2.12`).
- **Requirements** (R2): the binding calls `commandAvailability()` (never the declared half alone), so a command that overrides `availability()` is greyed exactly when it would refuse; target presence is declared once by `CommandRequirements` (`needs_view` = presence; a non-empty `document_types` implies `needs_document`), and `CommandFlags` carries only scheduling traits; the refusal reason feeds the tooltip and decides whether a `Hide` policy applies.
- **Acceptance** (T2): `GuiTest.RibbonItemsFollowTheResolvedTarget`, `GuiTest.RibbonItemFollowsTheDynamicAvailability`, `IconTest.DisabledModeFadesTheSvgArtwork`; `test_cli.ListCommandsReportsRequirementsAndAvailability` answers from the same evaluator (declared half).
- **Caveat** (N2): the current document with no view resolves to an empty target (`resolveCommandTarget` takes the document from the view). The disabled text colour is read from the application palette each time the binding refreshes, so a theme switch settles on the next refresh.

### 3.1.3 F3 The description as the tooltip

- **Behaviour**: `commandDescription(name)` is written into the tooltip and follows a change of description.
- **Constraints** (C3): different text set by the caller wins, and from then on the binding does not overwrite it.
- **Requirements** (R3): an empty description clears the tooltip the binding wrote instead of leaving the old text.
- **Acceptance** (T3): the tooltip assertions of `GuiTest.RibbonItemsFollowTheCommandState`; `GuiTest.RibbonMenusShowCommandTooltips` pins down that a menu really shows it.
- **Caveat** (N3): a menu does not show a `QAction` tooltip by default, see P4.

### 3.1.4 F4 The checked-state provider

- **Behaviour**: `setCheckedProvider(fn)`; every refresh calls `fn()`, and when it has a value the item is made checkable and its checked state written.
- **Constraints** (C4): the provider belongs to the bound command and has no effect without one; an exception is a warning only.
- **Requirements** (R4): the state is re-evaluated after the command executes (`executed`), so "this mode was just clicked" shows as checked immediately.
- **Acceptance** (T4): `GuiTest.RibbonItemsFollowTheCommandState`; `MeshStudioTest.TheShadingModeCommandsDriveTheCurrentModelView` pins down that the provider reads the very 3D area the command acts on.
- **Caveat** (N4): the provider reads the live chain (`canExpress(mode)` plus `shadingMode()`) and falls back to the stored request (`viewerOptions().style.mode`) only before the first build, so there is an answer even before the surface is attached; a deferred / full-screen picture checks Lit while its non-Lit modes stay greyed.

### 3.1.5 F5 Every item kind covered

- **Behaviour**: ribbon buttons, button drop-down items, application-menu items, Backstage items and quick-access items are all `RibbonButton` / `RibbonAction`.
- **Constraints** (C5): no new item type is introduced; one command may appear in several items, each refreshing itself.
- **Requirements** (R5): a Backstage item keeps no state of its own (`QToolButton::setDefaultAction` follows the action).
- **Acceptance** (T5): `GuiTest.Backstage_PageItemsAreCommandBound` plus a review of `RibbonAction`'s binding.
- **Caveat** (N5): two items for one command hold two subscriptions; the count is small and the price buys independence.

### 3.1.6 F6 A dynamic condition greys before the click

- **Behaviour**: `CommandManager::commandAvailability(name, context)` answers what the dispatch would answer: the declared requirements, then the command's own `availability()`. The binding asks it on every refresh and re-asks it whenever `CommandManager::availabilityChanged` fires, which any owner of the fact raises through `notifyAvailabilityChanged()`.
- **Constraints** (C6): the answer is display state only; the query builds one instance and destroys it, and it answers `Unavailable` (with a `detail`) instead of throwing when the factory or `availability()` fails.
- **Requirements** (R6): a change nobody announces is not polled - the item keeps its last answer, which is the same state as before F6 existed; a framework-owned fact stays in `requirements()` and needs no notification.
- **Acceptance** (T8): `GuiTest.RibbonItemFollowsTheDynamicAvailability`, `GuiTest.CurrentDocumentChangeReasksTheDynamicAvailability`, `GuiTest.CommandAvailabilityAsksTheCommandItself`, `GuiTest.CommandAvailabilityTurnsAThrowingAnswerIntoUnavailable`.
- **Caveat** (N6): the query's price is one command construction per refresh; a producer that notifies per frame therefore prices every bound item per frame, which is why a notification is documented as one per change.

### 3.1.7 F7 A hidden command has no item

- **Behaviour**: `AppConfig::commands.hidden` names commands that stay registered and runnable but get no generated item. The shell's catalogue (`buildAppShellRibbon` / `buildAppShellBackstage`) and the product's own ribbon create their items through `gui::buildCommandGroup()` / `gui::addBackstageCommand()`, which ask `CommandPolicy::isShown()` before creating anything; a group, tab or navigation page left with nothing is not added.
- **Constraints** (C7): the binding is not involved - it derives only the state of items that exist; a hidden command is not disabled (it still runs by name).
- **Requirements** (R7): every generated catalogue asks the policy (through the helpers, or itself when hand-built); a container with no visible entry is not shown; a divider is emitted only between two shown entries.
- **Acceptance** (T7): `CommandItemsTest.*` (the helper's own contract: no item for a hidden command, no empty group, no dangling divider, no Backstage entry), `AppShellCatalogueTest.*` (the shell's catalogue), `MeshStudioRibbonTest.ACommandTheProductHidesGetsNoButtonAndAnEmptyGroupDropsTheTab`, `MeshStudioBackstageTest.ACommandTheProductHidesGetsNoPage`.
- **Caveat** (N7): the policy is read at build time; a command registered after the catalogue was built gets no item.

### 3.1.8 F8 A busy operation greys exactly what it refuses

- **Behaviour**: while a top-level `LongRunning` command holds the foreground slot, a document-target command's item is greyed with the busy reason and its dispatch answers `NotApplicable`; a view-only or file-only command stays enabled and is admitted. The transition is one `availabilityChanged` at slot claim and one at release - plus one when a foreground host no command chain explains arrives or leaves - marshalled to the application thread; items created during the busy period (the whole catalogue, during the boot) evaluate once in `setCommand()` and re-ask on that announcement.
- **Constraints** (`C7`, `C8`).
- **Requirements** (`R7`).
- **Acceptance** (`T10`, `T11`).
- **Caveats** (`P7`, `P8`).

### 3.1.9 F9 The surface states how a refusal is presented

- **Behaviour**: `CommandRefusalPolicy` on `RibbonButton::setRefusalPolicy()` and, as the group-level spelling,
  `RibbonGroup::setRefusalPolicy()` (a button added later inherits it). `Disable` greys with the reason, `Hide` takes
  the entry off the surface for a refusal about which document is open (`NeedsDocument`, `WrongDocumentType`), and
  `Ignore` leaves the item to its owner. Changing the policy re-applies the current answer at once.
- **Constraints** (C9): the choice is presentation only - dispatch answers what it always answered - and `Ignore`
  writes nothing at all.
- **Requirements** (R9): the reason comes from the command's own declaration through the binding's one answer; no
  surface declares a document-type table (`2.12`).
- **Acceptance** (T13): `GuiTest.ACommandItemStatesHowARefusalIsPresented` - the three policies against one command,
  with a document whose type it refuses, one whose type it accepts, and no document at all.
- **Caveat** (N9): a hidden entry explains nothing where it is missing; the palette (`show_commands`) still lists the
  command and states the refusal, which is where a user looks when no entry is there.

### 3.1.10 F10 A menu is a generic GUI surface; command entries stay RibbonAction views

- **Behaviour**: `gui::Menu` owns the native menu and every action is one menu-owned `RibbonAction`:
  `addAction(text, icon)` returns it unbound for `setCommand()` or event wiring (description tooltip, availability,
  checked provider, fixed arguments and dispatch through the GUI entry come from `CommandBinding`);
  `addAction(text, on_trigger, icon, checked)` wires a plain callback and re-reads its checked provider after a
  trigger; `addSeparator()` and `addSubmenu()` build the hierarchy. `isEmpty()` reports whether any action or non-empty submenu exists; `exec(Point)` prunes leading,
  trailing and duplicate separators and empty submenus, then runs the menu modally at a global desktop position.
  Tooltips are visible on the root and every submenu; a lifetime guard's destruction closes the open menu.
- **Constraints** (`C10`): `Menu` owns presentation and native lifetimes only - no command manager, policy, or
  application layer; tooltips are visible on every level; separators survive only between two shown entries; the
  optional lifetime guard neither owns nor is owned by the menu.
- **Requirements** (`R10`): a command entry remains a `RibbonAction` view and its state follows `CommandBinding`
  exactly as on the ribbon; a plain action runs its callback without a command; one menu is built per open and a
  changed availability is reflected on the next open.
- **Acceptance** (`T14`): `MenuTest.PlainActionsRunCallbacksAndReReadTheirCheckedProvider`,
  `MenuTest.EmptyMenuIgnoresSeparatorsAndEmptySubmenus`,
  `MenuTest.ExecPrunesDividersAndEmptySubmenusAndShowsTooltipsOnEveryLevel`,
  `MenuTest.CommandBoundRibbonActionKeepsItsCommandStateInsideTheMenu`,
  `MenuTest.ExecOpensAtTheAnchorAndCloses`, `MenuTest.DestroyingTheLifetimeGuardClosesTheOpenMenu`.
- **Caveat** (`N10`): a menu entry's command tooltip is the command description plus the refusal detail while greyed;
  the menu is built and run only on the application thread.

### 3.1.11 F11 A shortcut is a product-installed window action

- **Behaviour**: MeshStudio's `MeshShortcut` (`MeshShortcuts.hpp`) parses a portable `QKeySequence::fromString` key,
  creates a `RibbonAction` bound to the command through `setCommand()`, sets its `QAction` shortcut with
  `Qt::WindowShortcut`, adds it to the scope widget and removes it on destruction. Availability and the user enable
  preference gate the shortcut exactly as a ribbon item, and an active shortcut dispatches through the GUI command
  entry; text editors keep typed keys through Qt's shortcut-override handling. The product applies its command policy
  before creating a shortcut.
- **Constraints** (`C11`): no framework shortcut class or separate keymap; an empty or unparsable sequence installs
  nothing; one product owner removes its own action, and a scope widget destroyed first leaves the owner safe.
- **Requirements** (`R9`): a bound shortcut follows the command's availability and user enable preference; a
  disabled/unavailable command leaves the key to the focused control; installing and destroying the owner adds and
  removes the action on the scope widget.
- **Acceptance** (`T15`): `MeshShortcutTest.ShortcutFollowsCommandAvailabilityAndDispatches`,
  `MeshShortcutTest.InvalidKeyInstallsNothingAndDestructionRemovesTheAction`,
  `MeshShortcutTest.ScopeDestroyedFirstLeavesTheOwnerSafeToDestroy`,
  `MeshShortcutTest.MeshStudioInstallsTheProductShortcutsOnTheWindow`.
- **Caveat** (`N9`): Qt consumes a matching key before a focused `QWindow` key handler sees it while the shortcut is
  enabled; an unavailable command's shortcut is disabled and does not consume the key.

## 4. Public Interface

### 4.1 CommandManager

| Interface | Contract | Note |
|---|---|---|
| `commandFlags(name)` | the flags cached at registration; an alias resolves the same way | `nullopt` when unregistered |
| `commandDescription(name)` | the description cached at registration | `nullopt` when unregistered |
| `isCommandEnabled(name)` | whether it can be executed | false for both disabled and unregistered |
| `commandAvailability(name, context)` | the declared answer, then the busy fact for a document-target command (never `Exclusive`), then the command's own `availability()`, on a throwaway instance | the binding's only availability query; may build one instance |
| `declaredCommandAvailability(name, context)` | the declared half only | what `list-commands` uses; builds nothing |
| `notifyAvailabilityChanged()` / `availability_changed` | announces that a fact the dynamic half reads moved | the owner of the fact calls it once per change |

### 4.2 RibbonButton / RibbonAction

| Interface | Contract | Note |
|---|---|---|
| `setCommand(name)` / `command()` | the command name is the identity; once bound the state is derived | an empty name unbinds |
| `setCheckedProvider(fn)` | the optional checked-state answer | with no provider the checked state is the caller's |
| `setRefusalPolicy(policy)` | how this item presents a refusal (`CommandRefusalPolicy`) | `Disable` by default; a group applies its policy to its buttons and to the ones added later |
| `RibbonGroup::hasShownItems()` | whether at least one item of the group is on the page | the group hides itself when none is (`2.12`) |

### 4.3 The catalogue helpers

| Interface | Contract | Note |
|---|---|---|
| `gui::buildCommandGroup(id, title, entries, policy)` | builds the group from the entries the product shows | returns nullptr when nothing is shown, so the caller adds no empty group |
| `gui::addBackstageCommand(page, text, icon, command, policy)` | appends one command item | returns nullptr when the policy withholds it; the page does not own the item |
| `gui::divider()` | marks a divider entry | emitted only between two shown entries |
| `CommandItem` | one entry: text, icon, canonical command, optional checked provider | consumed while building; never retained |

### 4.4 Menus

| Interface | Contract | Note |
|---|---|---|
| `gui::Menu` (`gui/Menu.hpp`) | generic popup menu owning the native menu: `addAction(text, icon)` returns a menu-owned `RibbonAction` for optional `setCommand()`; `addAction(text, on_trigger, icon, checked)` adds a plain callback action; `addSeparator()` / `addSubmenu()` build the hierarchy; tooltips visible on every level; separators and empty submenus trimmed; optional lifetime guard closes it | `Menu.hpp`; no command/policy/application dependency |
| `Menu::isEmpty()` / `exec(Point)` | reports whether any action or non-empty submenu is present / runs the pruned menu modally at a global point | one per open |
| `RenderControl::setContextMenuProvider(provider)` | product populates a generic `Menu` for the 3D area's right-click menu; framework appends `Fit to window` | `appfw-render-view.md` §2.13 |

### 4.5 Shortcuts

| Interface | Contract | Note |
|---|---|---|
| `RibbonAction` (existing command item) | can be installed as a native `QAction` shortcut by a product; state/dispatch stay derived through `CommandBinding` | the product `MeshShortcut` is MeshStudio's helper (`MeshShortcuts.hpp`), not appfw public API |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- C1: only the item's display state is written, never `setCommandEnabled()`.
- C2: a target requirement is resolved on the application thread; `executed` from another thread is marshalled first.
- C3: the tooltip is only updated where the binding itself wrote the text.
- C4: a provider only takes effect with a named command; its exception is not propagated.
- C5: no new item type and no second identity.
- C6: whether an item exists is the catalogue builder's decision; the binding derives only the state of an existing item.
- C7: the busy fact is the manager's; the binding asks the same `commandAvailability()` and never caches or recomputes it.
- C8: no window or widget registry exists for disabling; the unit is the item and the subscriptions are the collection.
- C10: a generic menu owns presentation and native lifetimes only - never command policy, manager or application; tooltips are visible on every level, separators survive only between two shown entries, and its optional lifetime guard cancels the menu on destruction without owning each other.
- C11: a command shortcut is a product-owned window-level `QAction` over a `RibbonAction` command view, with no separate keymap or dispatch path; an empty or unparsable key sequence installs nothing, and one owner removes its own action.

### 5.2 Requirements (R#)

- R1: after a registration or enable change the item becomes clickable again by itself.
- R2: an unsatisfied declared requirement greys the item out without rewriting the command.
- R3: a change of description reaches the tooltip; once the caller takes over, its text is kept.
- R4: the checked state is re-evaluated after the command executes.
- R5: the rule for every command item has one implementation, `CommandBinding`.
- R6: a generated catalogue creates its items through `gui::buildCommandGroup()` / `gui::addBackstageCommand()` (or asks `CommandPolicy::isShown()` itself), and an empty container is not added.
- R7: an item created while a task runs is greyed on its first paint; a `view` command stays enabled during the task; an `Exclusive` command stays enabled (it is the takeover).
- R8: a menu is built through the generic `Menu` from actions the surface adds; a command entry is a `RibbonAction` bound through the one command binding with the product policy applied before creation, and one menu is built per open.
- R9: a shortcut's enabled state follows the command exactly as a ribbon item's; an inactive shortcut does not consume its key, and destroying its owner removes the action from the scope widget.

### 5.3 Invariants (N#)

- N1: an item stores the command name only and caches no enabled / description / checked state.
- N2: an unbound item holds no subscription.
- N3: one refresh resolves the name twice (availability, description) and builds at most one command instance - the dynamic half cannot be answered without it; a disabled or unknown name builds nothing.
- N4: the refresh happens on the application thread.
- N5: a hidden command is not disabled: it stays registered and executable by name.
- N6: the busy fact is process-global; the target is per window. A floating palette uses its owning main window's target; a second main window resolves its own (`T9`).
- N7: a refresh touches only its own item; no refresh walks a window or widget tree.
- N8: a generic menu carries no enablement state of its own; a plain callback action is a view action with no command and never a document mutation, while a command action is a `RibbonAction` view of its command.
- N9: an enabled shortcut is delivered by Qt before a focused window's key handler; a disabled one is left to the focused control (a text editor keeps typing it).

## 6. Caveats and Traps

### 6.1 P1 Calling setEnabled() on a bound item

- How it fails: the caller believes it disabled something, and the next refresh restores the derived value.
- How to detect it: in `RibbonItemsFollowTheCommandState`, enabled follows the command manager only.
- How to prevent it: for a lasting disable use `CommandManager::setCommandEnabled()`; the header says so.

### 6.2 P2 The command is not registered yet when the UI is built

- How it fails: the button starts greyed out and is mistaken for broken.
- How to detect it: `commands_changed` restores it once the registration arrives, and the registration is visible in the log.
- How to prevent it: the host registers commands before it builds the items (which is the order app_shell and meshstudio use).

### 6.3 P3 A view registered later than its document

- How it fails: the current document's view registers after `currentChanged`, so the target is never resolved again.
- How to detect it: it needs a change event from the view registry, which does not exist today.
- How to prevent it: a plugin registers its views in `load()`, before any document opens; that is the only order supported today.

### 6.4 P4 A menu does not show tooltips

- How it fails: the description exists, and hovering a drop-down or application-menu item shows nothing.
- How to detect it: the menu needs `setToolTipsVisible(true)` (the framework turns it on wherever it creates a menu).
- How to prevent it: `GuiTest.RibbonMenusShowCommandTooltips`; a new place that creates a menu must use the same setting.

### 6.5 P5 A provider throws

- How it fails: the refresh is interrupted and the button stops half-way.
- How to detect it: the log contains "checked-state provider threw".
- How to prevent it: a provider reads state and does no IO; after an exception the item keeps its previous checked state.

### 6.6 P6 A dynamic condition changed and nobody said so

- How it fails: a document's selection empties, its owner never announces it, and a "delete" item stays clickable until the click is refused.
- How to detect it: the item becomes correct again on the next `currentChanged` / `executed` (the other refresh triggers) but not on the change itself, and the log has nothing because nothing was announced.
- How to prevent it: the owner of the fact calls `CommandManager::notifyAvailabilityChanged()` once per change. If a framework-owned fact covers the condition, declare it in `requirements()` instead: it needs no notification and no instance.

### 6.7 P7 A view command greyed by a global busy rule

- How it fails: the busy check is global instead of "this command declares a document target", so `frame_selection` is greyed and refused while a simplify runs - the view freezes exactly when the user wants to look at it.
- How to detect it: run a view-only command during a `LongRunning` document command; it must stay enabled and be admitted.
- How to prevent it: one predicate decides both the gate and `commandAvailability()` (`appfw-command-manager.md` 2.3), and `T10` covers both halves.

### 6.8 P8 A hand-rolled control that disables itself

- How it fails: a floating panel calls `setEnabled(false)` on its own on task start; the next derived refresh overwrites it, or it never follows the task at all and stays wrong.
- How to detect it: the control's state disagrees with `commandAvailability()` before and after the task.
- How to prevent it: bind the command (`setCommand()`); a control that must be disabled without a command owns its own subscription to `availabilityChanged` - at that point it is outside the one rule and owns the drift.

### 6.9 P9 `QAction::toolTip()` falls back to the action text

- How it fails: a fresh `RibbonAction` bound to a command reads its native tooltip back as its own text, which the
  binding takes for a caller-set tooltip; the command description and the refusal reason never appear in a menu item
  or Backstage entry.
- How to detect it: `MenuTest.CommandBoundRibbonActionKeepsItsCommandStateInsideTheMenu` requires the item's
  tooltip to be the command description, not its label; the dynamic test requires the refusal detail while greyed.
- How to prevent it: `RibbonAction` tracks the tooltip text the wrapper or the binding wrote and gives it to
  `CommandBinding` as the current value; the binding stays the owner of description and refusal text.

### 6.10 P10 A QMenu does not delete an action created outside it

- How it fails: `QMenu::addAction(QAction*)` displays an action but does not take ownership of it (only the
  `addAction(text)` overload creates an action parented to the menu). A wrapper that hands its action to a menu and
  drops its own ownership leaks the action when the menu goes away; one that deletes its action while the menu still
  lists it dangles.
- How to detect it: instrument `QAction` destruction or run the menu cases under a leak checker; inspect
  `QObject::parent()` of the wrapped action (it is null for a `RibbonAction`).
- How to prevent it: `Menu` keeps every `RibbonAction` wrapper alive beside the native menu and lets the wrapper
  own its action; destruction order destroys the native menu first and the wrappers (and their actions) afterwards.
  Every menu action - callback or command-bound - goes through that one ownership path.

### 6.11 P11 A product menu builder creates an item before asking its policy

- How it fails: a product menu helper that allocates `RibbonAction`s and then asks `CommandPolicy::isShown()` leaves
  a withheld command in the native menu or changes a selection for a menu that ends up empty; the generic `Menu`
  does not filter commands itself.
- How to detect it: `MeshStudioStructureTest.RightClickSelectsAnUnselectedRowAndOpensTheSelectionMenu` hides every
  selection command, requires no popup and requires the prior selection to stay unchanged.
- How to prevent it: the product builder checks `CommandPolicy::isShown()` (or `hasMeshSelectionMenuCommands()`)
  before adding an action; `Menu` trims dividers and empty submenus as presentation only.

## 7. Rejected Options

| # | Option | Reason | ADR |
|---|---|---|---|
| D1 | Every host or plugin subscribing and refreshing its own items | N implementations of one rule inevitably drift (G5, G6, G7) | §2.2 of this page |
| D2 | `setCommandEnabled()` to express "not applicable right now" | It writes a temporary context into a persisted preference (G1, G4) | `appfw-command-manager.md` N3 |
| D3 | A global "currently checked item" table or a radio-group model | The exclusion is a business fact and a general mechanism has no consumer (G8) | §2.6 of this page |
| D4 | Polling the dynamic answer on a timer | The cost follows the clock for every bound item and the answer is still a tick old (G10); a notification is priced per change | `../decisions/ADR-2026-11-30-dynamic-command-availability-is-asked-of-the-instance.md` |
| D5 | A per-item availability provider next to the checked provider | A second implementation of the command's own answer: every consumer re-derives the condition and the copies drift (G1, G7) | `../decisions/ADR-2026-11-30-dynamic-command-availability-is-asked-of-the-instance.md` |
| D6 | Walking the window / widget tree to disable everything while busy | It misses windows created later, crosses into plugin code, runs on the wrong thread and couples appfw to the widget tree (G5, G7); the per-item subscription covers any number of windows | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` |
| D7 | A per-item busy flag written by the manager | A second copy of one fact: the item would cache "busy" while `commandAvailability()` already answers it (G1); the announcement, not a flag, is what changes | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` |
| D8 | A hand-built `QMenu` per surface with its own `QAction`s and enable checks | Each copy re-implements policy filtering, refusal text and dispatch beside the one binding (G1, G5); it drifts from the ribbon and cannot be shared by a panel and a viewport | §2.13 of this page |
| D9 | A separate menu-specific item type with its own availability predicate | A second implementation of the command item rule (G1, G7); a command menu action is a `RibbonAction` view of the command and has no private enablement state | §2.13 of this page |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
|---|---|---|
| T1 | enabled follows registration and preference | `GuiTest.RibbonItemsFollowTheCommandState` |
| T2 | a target requirement drives the grey-out | `GuiTest.RibbonItemsFollowTheResolvedTarget` |
| T3 | the description becomes the tooltip, the caller wins | `GuiTest.RibbonItemsFollowTheCommandState` |
| T4 | the provider and the command act on the same area | `GuiTest.RibbonItemsFollowTheCommandState`, `AppShellDisplayTest.AShadingCommandDrivesTheTargetViews3DArea` |
| T5 | a single read of requirements and description, through aliases | `GuiTest.CommandManager_RequirementsAndDescriptionResolveThroughAliases` |
| T6 | a menu shows its items' tooltips | `GuiTest.RibbonMenusShowCommandTooltips` |
| T7 | a command that finished on a worker thread is refreshed through the dispatcher | `GuiTest.RibbonItemStateFromAWorkerThreadIsMarshalled` |
| T8 | a dynamic refusal greys out before the click, and one notification re-asks it | `GuiTest.RibbonItemFollowsTheDynamicAvailability`, `GuiTest.CurrentDocumentChangeReasksTheDynamicAvailability`, `GuiTest.CommandAvailabilityAsksTheCommandItself`, `GuiTest.CommandAvailabilityTurnsAThrowingAnswerIntoUnavailable` |
| T13 | the surface chooses disable / hide / ignore; only a refusal about which document is open is hidden (none, or another type), a group goes with its last hidden item, and `Ignore` writes nothing | `GuiTest.ACommandItemStatesHowARefusalIsPresented` |
| T9 | a hidden command has no item, and an empty container is not added | `AppShellCatalogueTest.*`, `MeshStudioRibbonTest.ACommandTheProductHidesGetsNoButtonAndAnEmptyGroupDropsTheTab`, `MeshStudioBackstageTest.ACommandTheProductHidesGetsNoPage` |
| T10 | a document command greys at slot claim and recovers at release; a view command stays enabled; an item created during the task starts greyed; an item created while the boot host is current recovers when the boot ends | the query half of `GuiTest.CommandManager_DocumentCommandsWaitWhileTheSlotIsHeld` (a document command answers NotApplicable while a document task runs, a command with no document target answers available); `GuiTest.CommandManager_AvailabilityChangedBracketsTheBusyInterval` is the announcement the bound items listen to; `GuiTest.CommandItemsRecoverWhenTheBootHostLeavesTheForeground` is the boot half |
| T11 | an item in another window follows the same busy fact, and a refresh may arrive from another thread | the busy fact is process-global (`CommandManager`), so every binding asks the same manager; the cross-thread path is the existing `GuiTest.RibbonItemStateFromAWorkerThreadIsMarshalled` |
| T14 | a generic menu runs callback actions, trims dividers and empty submenus, shows tooltips on every level, closes on its lifetime guard, and hosts a command-bound `RibbonAction` that follows availability and dispatches through the GUI entry | `MenuTest.PlainActionsRunCallbacksAndReReadTheirCheckedProvider`, `MenuTest.EmptyMenuIgnoresSeparatorsAndEmptySubmenus`, `MenuTest.ExecPrunesDividersAndEmptySubmenusAndShowsTooltipsOnEveryLevel`, `MenuTest.CommandBoundRibbonActionKeepsItsCommandStateInsideTheMenu`, `MenuTest.ExecOpensAtTheAnchorAndCloses`, `MenuTest.DestroyingTheLifetimeGuardClosesTheOpenMenu` |
| T15 | a product command shortcut is installed on the scope widget, follows command availability and user enablement, dispatches on trigger, installs nothing for an invalid key and is removed on destruction | `MeshShortcutTest.ShortcutFollowsCommandAvailabilityAndDispatches`, `MeshShortcutTest.InvalidKeyInstallsNothingAndDestructionRemovesTheAction`, `MeshShortcutTest.ScopeDestroyedFirstLeavesTheOwnerSafeToDestroy`, `MeshShortcutTest.MeshStudioInstallsTheProductShortcutsOnTheWindow` |

## 9. Status and Evolution

### 9.1 Current status

F1–F8 are in place; `test_gui` is green; all nine of app_shell's display buttons carry a checked provider. F7 adds the surface rule: a command the product does not show gets no generated item. F8 landed 2026-12-05: `CommandManager::commandAvailability()` answers the busy fact for a document-target command (never for an `Exclusive` one), and the manager fires `availabilityChanged` at claim and at release, which is what makes every bound item re-ask in the same instant the gate closes or opens. The decision is `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md`. F10 adds the generic GUI menu `Menu`: actions/submenus/dividers with visible tooltips and host-teardown closure, with command entries still `RibbonAction`s bound through `CommandBinding` and policy applied by the product catalogue; `RenderControl::setContextMenuProvider` lets a product populate it (`appfw-render-view.md` §2.13). F11 records the shortcut rule: a product installs its command-bound `RibbonAction` as a window-level `QAction`; MeshStudio's `MeshShortcut` owns its five product shortcuts (including `B` for `box_select`), and appfw exposes no command-shortcut class.

### 9.2 Known gaps / backlog

- Multiple windows: refresh and dispatch both ask `MainWindow::current()`; with a second window the target resolves per window (see `../backlog/appfw-ribbon.md`, `T9`). The busy fact needs no change - it is process-global.
- Contextual tabs and an id for a control without a command have no consumer; they reopen on the triggers in `../backlog/`.
- A change in the view registry does not re-resolve the target (P3); the registry gains an event when that is needed.

### 9.3 Compatibility / migration

- `CommandManager::commandFlags/commandDescription` and `setCheckedProvider` are non-virtual additions, so the plugin ABI is unchanged.
- `CommandManager::commandAvailability()` now asks the command itself; `declaredCommandAvailability()` is the cheap half the listing uses. `CommandManager` gains one `Event` member (a layout change of a class plugins only reference by a pointer), while `Command`'s vtable, `CommandRequirements` and `CommandContext` are unchanged, so `VINE_PLUGIN_ABI_VERSION` stays 14u.
- The click semantics of `setCommand()` are unchanged; once bound, enabled / tooltip / checked become derived display state.
- `gui::Menu` is an additive public class and header; `RibbonAction` keeps its wrapper layout (its private `Impl` gains the tooltip text it owns), and `CommandBinding` is unchanged, so no plugin ABI revision is required. MeshStudio's `MeshShortcut` is product-local, not appfw API.

## 10. References

### 10.1 Code

- `src/fw/appfw/src/gui/CommandBinding.hpp` (the single implementation of the rule)
- `src/fw/appfw/src/gui/RibbonButton.cpp`, `RibbonAction.cpp` (writing back to the native control)
- `src/fw/appfw/sdk/vine/appfw/gui/CommandItems.hpp` (the catalogue helpers of §4.3)
- `src/fw/appfw/sdk/vine/appfw/gui/Menu.hpp`, `src/fw/appfw/src/gui/Menu.cpp` (the generic menu of §2.13)
- `src/apps/meshstudio/plugins/meshstudio/src/MeshShortcuts.hpp` (the product window shortcut helper of §2.14)
- `src/plugins/app_shell/src/commands/ShadingModeCommands.hpp` (the `isCurrentShadingMode` provider)

### 10.2 Documents and ADRs

- `appfw-command-manager.md` (the single-entry reads of §4.1, N3; the gate and the busy policy, 2.3)
- `appfw-progress.md` (the registry the presenters read)
- `appfw-ribbon.md` (item identity and placement; `T9` per-window state)
- `appfw-backstage.md` (an item is a command action)
- `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md`

### 10.3 External material

- Qt's `QAction` / `QToolButton::setDefaultAction`: an action carries enabled / checkable / checked / toolTip.
- The Office ribbon: enabling at command level and iconographic state.
