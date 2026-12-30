# App host profiles and command availability

> **Status**: living
> **Last verified**: 2026-12-27
> **Scope**: what an application declares about itself (host kind and capabilities), how plugins load and contribute without a whole-plugin gate, how a command declares and evaluates its availability (target presence, document type, host capability, interactive input; abilities are interfaces on the target), the product-level plugin policy, the CLI host leaf, and the contract every product under `src/apps/` follows. It does not cover the GUI shell, individual plugin behaviour or command bodies.
> **Sources**: `Application.hpp`, `GuiApplication.hpp`, `AppConfig.hpp`, `AppBuilder.hpp`, `GuiAppBuilder.hpp`, `Plugin.hpp`, `PluginManager.hpp`, `PluginManager.cpp`, `Command.hpp`, `CommandManager.hpp`, `CommandManager.cpp`, `UserIO.hpp`, `DocumentView.hpp`, `DocumentManager.hpp`, `tests/test_appfw`, `tests/test_gui`.
> **Backlog**: `../backlog/appfw-cli.md`

## 1. Overview

### 1.1 Problem and background

The tree started with one product, `vntest`, and two application leaves: the headless `Application` and the windowed `GuiApplication`. The plugin system already carries ABI, dependencies, scope, a skip list and a per-user disable preference, and the command system already carries arguments, history, cancellation and the distinction between `NeedsDocument` and `NeedsView`.

A second product exposes seven gaps:

- **No host profile.** A plugin cannot ask "does this process provide widgets?" through the host contract; GUI code checks `MainWindow::current()` or casts `GuiApplication` directly. That is a convention, not a declared fact.
- **Plugin-level capability gating is too coarse.** `app_shell` is a shell, not a GUI-only plugin: it owns text commands (`list_commands`, `show_help`, `show_render_backends`), document commands (`switch_document`, `close_document`) and GUI commands (`show_commands`, `show_config`, `show_plugins`, `about`, `show_document_types`). Excluding the whole plugin in a console host loses the useful half. Its `load()` already no-ops without a window; its commands are statically registered independently of `load()`.
- **Command availability is only a target bit.** `NeedsDocument` / `NeedsView` are the only context a command can declare. A command that needs a specific document type checks `typeId()` inside its body; a command that opens a dialog does not declare that it needs widgets; a command that needs a 2D view has no spelling at all. The UI greys out only the two target bits, the CLI cannot list why a command will refuse, and every new condition is one more hand-written check (`ShadingModeCommands` already has both `NeedsView` and a manual `typeId()` guard).
- **No product policy.** `AppConfig::load_plugins` is one boolean. A product cannot say "only these plugins", "never that one", or "these are the roots and their dependencies come with them".
- **No CLI front end.** There is no `argv` to command mapping, no exit-code contract, no listing actions, no REPL and no signal handling. `tools/urdf2vine` is a non-installed developer tool, not a product.
- **The plugin directory is anchored to one executable.** `VN_APP_TARGET` (named after the one product the tree started with) decides where `vn_add_plugin` writes and installs. Plugins are distribution artefacts that several products can use, not files owned by one GUI binary.
- **No plugin domain.** There is one built-in root and one registration set, so every plugin is visible to every app. There is no way to ship a product-private plugin, and no way to install a cross-app plugin once and have every app use it.

Configuration persistence is binary: `persist_config` means read and write, or neither. A query must be able to read the user's preferences without writing them.

Industry practice converges on three layers: a host descriptor (VS Code `engines` / `extensionKind`, Blender's background mode), a plugin requirement (Qt Creator `PluginSpec` compatibility, OSGi `Require-Bundle`) and a product selection policy (VS Code `--disable-extensions` / `--extensions-dir`, OBS safe mode). Command availability is a fourth, orthogonal layer: VS Code `when` clauses, Qt Creator `Core::Context`, Eclipse `enabledWhen` and Blender's operator `poll(context)` all answer "can this run in this context?". This design adopts three host layers plus a **typed** command-availability model, not a string expression language: the declared facts are target presence, document type, host capability and interactive input, and one evaluator answers all consumers; what a target can DO is asked of the target itself through an interface it derives.

### 1.2 Goals

- One host profile: kind, capabilities and the resolved value every caller reads.
- Plugins load in every host; GUI and render contributions branch on `hasCapability()` instead of excluding the plugin.
- One command-availability model: target presence, document type, host capability and interactive input; a target's abilities are interfaces it derives.
- One evaluator shared by `CommandManager`, `CommandBinding` and the CLI; a command's declared requirements are visible before it runs.
- One plugin state and one decision order, shared by the manager, the dialog and every CLI query.
- A product-level plugin policy distinct from the user preference and the run override.
- A third host leaf, `CliApplication`, that is a front end to the existing command system.
- A configuration persistence contract that can express read-only.
- A build and install rule that serves every product from one plugin tree.
- A shared plugin domain and a product plugin domain: a cross-app plugin installs once and loads everywhere; a product plugin is visible only to its product.
- A deterministic precedence: install scope first (built-in > user > all-users), then the domain (product > shared) within that scope.
- A product contract that lets the next app be a declaration, not a copy of `main.cpp`.

### 1.3 Non-goals

- No plugin-level host-requirement gate and no `Incompatible` plugin state. A plugin's `load()` must be host-neutral; a plugin that truly cannot load without a capability is a packaging problem (per-host directory or sidecar manifest), not a reason to hide the plugin.
- No string `when` expression language; typed `CommandRequirements` first. A DSL reopens name resolution, evaluation order and diagnostics that the typed value already answers.
- No document-type category in this revision. A command lists the type ids it accepts; a category is added when a second consumer needs one.
- No dynamic polling in the UI binding. A bound item asks the command's `availability()` through `CommandManager::commandAvailability()` and refreshes on `notifyAvailabilityChanged()`; a bulk listing keeps using declared requirements and does not instantiate every command.
- No presentation taxonomy: a view or document declares an ability by deriving an interface, and the framework compares no labels. A static capability-ID mirror for target-aware bulk listing has no consumer yet (`G8`, backlog T12); per-item dynamic availability is already supported.
- No hot reload or `dlclose`; the plugin system's existing decision stands.
- No plugin sandbox. A native plugin is trusted code once it is loaded.
- No per-app copies of a plugin. A cross-app plugin is installed once in the shared domain; a product plugin lives in its product domain.
- No app list in plugin metadata. The discovery root is the domain; `PluginInfo` does not name apps.
- No product plugin in the shared root; the build helper and the install path keep the domains apart.
- No sidecar manifest and no discovery cache; discovery still answers metadata by loading the library.
- No minimum framework version comparison; the ABI handshake is the structural gate.
- No free-form command payload: a command's `--json` document carries its declared outputs only, and `CommandResult::data()` is never serialised (`app-vntest-cli.md` §1.3).
- No plugin marketplace, repository or signature verification.
- No second command system for the CLI.

### 1.4 One-paragraph conclusion

An application is a product declaration: identity, host profile, plugin policy, command policy and configuration persistence, plus one host leaf and one entry function. Plugins load in every host; their GUI and render contributions branch on `Application::hasCapability()`. The product also decides what its command vocabulary IS: `CommandPolicy::excluded` keeps a name out of the registry whether it arrives as a command or as an alias, and `hidden` keeps a registered command off generated items, while the user's `commands.disabled` preference stays a third, reversible fact (`appfw-command-manager.md` §2.7). A command declares `CommandRequirements` (target presence, document types, host capabilities, interactive input), and one evaluator answers the manager, the command binding and the CLI; a target's abilities are asked of the object itself (an interface it derives), and the command's `availability()` and `NotApplicable` remain the final authority for that dynamic half. The CLI is the third host leaf and a front end to `CommandManager`, not a second command system; a console front end may also declare explicit standalone product actions (`CliProductAction`, e.g. `convert`) that run before the host exists and are not commands.

## 2. Design Points

### 2.1 An app is a product declaration (G1, G6, G7)

- What: `AppConfig` is the single product manifest; `AppInfo` carries the identity, `AppHost` the host profile, `product_id` the plugin domain, `PluginPolicy` the plugin selection, `CommandPolicy` the command surface and `ConfigPersistence` the storage contract. A product's `main` builds that value, installs process-wide diagnostics, and calls `run()`.
- Why: boot order, plugin loading, command dispatch, configuration and teardown already belong to the framework. Copying them into every `main.cpp` means every future product re-implements the same six steps and one of them drifts.
- Boundary: an app declares; the framework runs; a feature is a plugin. If an app needs new behaviour, the answer is a host leaf, a plugin or a framework extension point, not a private copy of the boot sequence. The installed-product conventions sit one layer above the framework: `src/apps/common` builds the shared manifest and runs the standard boot (`apps-product-template.md`), so a front end states what it is and calls one function.

### 2.2 Host capabilities are a host fact, not a plugin gate (G1, G4)

- What: `HostCapability` is a bitmask (`Widgets`, `Render`); `Application::hasCapability()` answers whether this process provides one. A plugin uses it to decide which contributions to build; a command uses the same bits in `CommandRequirements::host_capabilities`.
- Why: `app_shell` is a shell, not a GUI-only plugin. Excluding the whole plugin from a console host would lose `list_commands`, `show_help`, `show_render_backends`, `switch_document` and `close_document`. A capability is a fact about the process, not a category of plugin.
- Boundary: `HostKind` (`Desktop`, `Console`, `Server`, `Test`, `Unspecified`) is identity and policy metadata. It is never read by a loadability or availability decision.
- What: `QuitPolicy` (`WaitForWork` / `CancelWork`) states what the process does with a quit request nobody can answer; it is set from the product's `AppConfig::quit_policy` and overridden per invocation (`--on-quit=cancel|wait`). It is a fact about how the process is RUN, next to the profile, not a loadability or availability criterion (`appfw-close-and-quit.md` 2.10, `F7`).

### 2.3 The host leaf provides the capabilities it structurally guarantees (G1, G10)

- What: `createGuiApplication()` adds `Widgets` to the declared set; `createCliApplication()` sets `Console` and adds no widget capability. The app declares `Render` because a render backend is a product decision, not a property of `QApplication`.
- Why: a GUI leaf without `Widgets` is a contradiction, and letting a config remove it produces a host that cannot build its own shell. The leaf is the one place that knows what it creates.
- Boundary: the builder resolves the floor; `Application::host()` returns the resolved value; no caller recomputes it.

The resolved profiles today and next:

| Product | HostKind | Capabilities |
| --- | --- | --- |
| `vntest` | `Desktop` | `Widgets \| Render` |
| `vntest-cli` | `Console` | `None` |
| `meshstudio` | `Desktop` | `Widgets \| Render` |
| `meshstudio-cli` | `Console` | `None` |
| `brepstudio` | `Desktop` | `Widgets \| Render` |
| `brepstudio-cli` | `Console` | `None` |
| a future server | `Server` | `None` (declares `Render` only if it owns a device) |
| tests | `Test` | `None` |

### 2.4 Plugins load everywhere; contributions branch on capability (G5, G7, G12)

- What: `app_shell` loads in every host. Its `load()` checks `hasCapability(Widgets)` before building the ribbon, the dock and the console-log routing; its commands are registered statically by the plugin manager and remain available. `postLoad()` opens a command-line document only when a window exists. `demo_plugin` registers its document type, openers and commands unconditionally and creates its view only when `Widgets` / `Render` is present; `meshstudio` and `brepstudio` do the same inside their own products. `gfx_backend_vk` registers its backend factory; it creates no device during `load()`.
- Why: one plugin can carry headless and GUI contributions. A whole-plugin gate loses the headless half and makes `test_plugin -> app_shell` unloadable in a console host, although neither plugin's `load()` needs a widget.
- Boundary: a plugin whose `load()` truly cannot run without a capability is a plugin bug or a packaging case (per-host directory / sidecar manifest). This design adds no `PluginInfo::host_requirements` field: there is no in-tree plugin whose `load()` needs one, and `G8` rejects a gate with no consumer.

### 2.5 One plugin state and one decision order (G1, G11)

- What: `PluginEntry` reports one `PluginState` (`Unavailable`, `Shadowed`, `Discovered`, `Loaded`, `SkippedByHost`, `DeniedByPolicy`, `DisabledByPolicy`, `DisabledByUser`, `BlockedByDependency`), the blocking dependency's name and a diagnostic string. The order is fixed: metadata/ABI, skip, product policy, BuiltIn, registration policy, user preference, dependency resolution, load; domain precedence is applied before the state is resolved (§2.15).
- Why: `enabled` / `loaded` / `skipped` are three booleans that can contradict each other, and every consumer that recombines them produces a fourth interpretation. A state says one thing.
- Boundary: the manager computes the state; the dialog and `list-plugins` render it; neither re-implements the order. There is no `Incompatible` state because no whole-plugin capability gate exists.

### 2.6 Product policy, user preference and run override are three layers (G4, G6)

- What: `PluginPolicy` (`load`, `allow`, `deny`) belongs to the product. `plugins.disabled` in the configuration is the user's preference, and it has two scopes: `plugins.disabled` (every product) and `plugins.disabled.<product_id>` (this one); both record disabled names and the layer answers their union. `setSkipList()` is the run override. `allow` selects roots; dependencies are pulled in transitively; `deny` always wins. `app_shell` is a normal plugin in all three layers.
- Why: "the product does not ship this", "the user does not want this" and "this run must not load this" are three different facts with three different lifetimes. Merging them makes a test fixture indistinguishable from a product decision. The scope is the fourth fact: the product data directory is shared by every front end, so an unscoped user preference answered one product's question for all of them (R25).
- Boundary: `allow` is a root set, not a closed set; a dependency of an allowed root loads even when it is not listed, unless it is denied or unavailable. The narrow scope only narrows: a plugin the every-product key names cannot be re-enabled for one product, because that needs an enabled-override record and a precedence rule no consumer has asked for.

### 2.7 Command availability is declared, and target abilities are asked of the target (G1, G4, G11)

- What: a command declares `CommandRequirements`: target presence (`needs_document`, `needs_view`), document types (a set of `Document::typeId()` values; empty = any; a non-empty set implies `needs_document`), host capabilities (`Widgets`, `Render`; empty = any) and interactive input. `CommandFlags` describes how a run is SCHEDULED (`Undoable`, `Exclusive`, `LongRunning`, `TopLevelOnly`) and never repeats target presence - one fact, one spelling. `Command::requirements()` returns the declaration; `Command::availability(context)` defaults to evaluating it, and a command may override that for dynamic state.
- What a target can DO is not declared: `CommandTarget` carries the document and the view as references only. A command that needs an ability asks the object that owns it - `obj_cast<T>(target.document)` for a document ability, an interface implemented by `gui::targetView(target)` for a view ability (the 3D area is `gui::View3D`, whose `renderControl()` names the area) - and refuses with `NotApplicable` when the cast fails. The framework keeps no capability taxonomy (see `../decisions/ADR-2026-11-29-view-abilities-are-interfaces.md`).
- Why: `show_commands` opens `CommandManagerDialog` and needs `Widgets`; `app_shell`'s shading commands need a presentation target and ask the view for a 3D area (ability), whatever document type it shows; `switch_document` needs `UserIO` but not widgets; `close_document` needs a document. Declared requirements let the UI and CLI evaluate facts the framework owns. A command-specific dynamic condition can also grey a bound item through `availability()`; a bulk listing deliberately does not instantiate every command. Without the interface rule, every new ability would become another enum value in the core SDK (G9) and still could not express per-instance state.
- Boundary: the declared requirements cover the facts the framework can evaluate before the body. A dynamic condition (selection count, edit mode, backend state, an ability the target does not implement) stays in `availability()` or `execute()` and returns a `NotApplicable` with a detail; the command body remains the final authority.
- Boundary (dynamic half): a condition the declarations cannot express stays in `availability()`, and the command UI asks it BEFORE the click: `CommandManager::commandAvailability()` evaluates the declaration and then the command's own `availability()` on a throwaway instance, and `CommandManager::availabilityChanged` - raised by `notifyAvailabilityChanged()` - makes every bound item re-ask (`../decisions/ADR-2026-11-30-dynamic-command-availability-is-asked-of-the-instance.md`). A listing keeps reading the declared answer only (`declaredCommandAvailability()`), because it walks every registered command and must not build them.
- Boundary (G8): an ability remains owned by its target interface. The binding asks the command's dynamic `availability()` before click; `list-commands` uses cached declared requirements because it must not instantiate every command. A declared capability-ID mirror remains backlog until a target-aware bulk listing must filter by structural ability without constructing each command; the current CLI listing has no view target, so it cannot evaluate a view ability. See `../backlog/appfw-cli.md` T12.
- The evaluator checks in a fixed order: document presence, document type, view presence, host capability, interactive. The first failure wins, so the refusal message is deterministic.

### 2.8 The CLI is a third host leaf with explicit product actions (G1, G3, G6)

- What: `CliApplication : Application` serves its host intent in `started()`, the boot's fourth beat: by then the framework's plugin load (`startup()`) has run and the startup progress sink is closed. It dispatches one host action: enter the REPL or list commands/plugins. `version` / `help` and standalone product actions (`CliProductAction`, such as `convert`, `simplify`, `generate-normals`) are answered by `appfw::runCliFrontEnd()` before an `Application` exists. A product action declares `CommandParameterSet` parameters, `CommandOutput` outputs and a typed handler over canonical `CommandArguments`; the framework validates the action table, parses the tokens, generates help/usage, validates outputs and renders/exit-maps the result, and gives a pre-host action a stop token/progress context (`appfw-cli.md` 2.2-2.7). `apps::runCliFrontEnd()` is the product wrapper that supplies the product crash identity hook. Session commands run only inside the `repl` host command on the open document/view; the CLI has no one-shot `exec` action, and a command name is never a top-level action.
- Why: session commands already have names, aliases, tokens, history, cancellation, events and `NeedsView` / `NeedsDocument`; a second hierarchy duplicates all of it and diverges at the first new flag. A product action is the opposite kind of job: a complete standalone operation with explicit file/config inputs that must work without an open document, a plugin host or a GUI. The serving beat is not optional for commands: `StartupProgress` owns a foreground `ProgressHost`, and the command serialization gate refuses ordinary top-level commands while it is current, so a dispatch from `startup()` is refused (`appfw-startup-phases.md` §6.4).
- Boundary: the CLI owns process concerns (argv, exit code, signals, streams, console logging); the command owns meaning for a session target. `NeedsView` declares presence; a view ability (a 3D area) is the command's own check, so a headless run is refused by the framework and a view without the ability refuses with a detail from the command. A product action owns a declared complete pre-host job; it does not enter the command registry, requirements, history or command result document. A directly constructed `CliApplication` refuses pre-boot invocations as usage errors; the runner is the one pre-boot dispatcher.

### 2.9 Config persistence is a three-state contract (G1, G4)

- What: `ConfigPersistence { None, ReadOnly, ReadWrite }`. `None` neither reads nor writes; `ReadOnly` reads and never saves; `ReadWrite` reads and saves (today's `persist_config = true`).
- Why: `list-plugins` must reflect the user's disabled plugins, so it has to read; it must not rewrite the GUI's configuration, so it must not save. A boolean cannot say that.
- Boundary: an explicit `config_file` selects the path; the enum selects read/write. `shutdown()` saves only under `ReadWrite`.

### 2.10 The plugin directory is a distribution fact (G1, G10)

- What: compute the build and install roots from the runtime/install layout, not from `$<TARGET_FILE_DIR:vntest>`. Shared root `plugins/vine`; product root `plugins/vine/<product_id>`; `VN_APP_TARGET` is removed. One build entry point writes that fact: `vn_add_plugin(<var> <short_name> [PRODUCT <product_id>] [NO_INSTALL])` installs into the shared root without the keyword and into the product root with it, and the same keyword selects the install destination and the RUNPATH depth (`<id>` adds one path segment, so the root gains one `../`; the build-tree root comes from `CMAKE_RUNTIME_OUTPUT_DIRECTORY` plus `$<CONFIG>` under a multi-config generator). `NO_INSTALL` writes no install rule for a test fixture; it changes nothing else.
- Why: a plugin is a distribution artefact; where it is installed decides who sees it. A target-relative directory ties the location to one executable and cannot express shared vs product. Only the root differs: compile options, source grouping, the RUNPATH repair and the install rules are one body, so a second function (`vn_add_app_plugin`) would copy it and the next fix would land in one copy only (G1, G5).
- Boundary: shared root plus product root; within each, the existing BuiltIn/User/AllUsers scopes. The product root exists only when `AppConfig::product_id` is set. The domain is *derived* from the root and is stored nowhere, for the same reason `PluginInfo` carries no domain (§2.14): a second copy can disagree with the root. What the helper does publish is the id it *declared* - as the `VN_PRODUCT_ID` definition the app reads and as the same-named target property - and both are written from one local variable in one function, so a consumer that has to model the product reads the build's answer instead of repeating the literal (the two test suites do exactly that). The helper checks that the id is path-safe and publishes it to the app's C++ as `VN_PRODUCT_ID`, which `apps/BuildProductId.hpp` turns into `apps::kProductId`: the host reads the id instead of writing it again (§2.11 / N12, gate `check_product_ids`). Inside a product's tree the id is stated once at the root and inherited, so neither a front end nor a product plugin repeats it (§2.16). `PRODUCT` therefore survives for the one caller that has no root to inherit from - a plugin configured outside the product's tree, such as a test fixture or a plugin built for a host that is not in this tree - where the build cannot compare the two and the manager listing is the report (T29/T32).

### 2.11 One product identity, a name per front end (G1, G6)

- What: `vntest` and `vntest-cli` are one product. Both use `AppConfig::name = "Vine"` (process identity and data directory) and both declare `AppConfig::product_id = "vntest"` (one product plugin root); they differ only in `AppInfo::name` - `"Vine Test"` and `"Vine Test CLI"` - which is the display name and the version line. `meshstudio` uses the same process identity and declares its own id. Every front end shares `installed.d`, plugin data and the user preference. The shared facts live in one unit under `src/apps/common`: `apps::productConfig()` fills the process name, the build's version, copyright, licence, links, credits, the shell's about logo and the standard build facts (`apps::buildFacts()`); `apps::buildKind()` and `apps::crashIdentityLine()` are the same facts for the crash report. The standard boot is there too: `apps::runGuiFrontEnd()` installs the GUI crash/log policy and runs the GUI host; `apps::runCliFrontEnd()` delegates to `appfw::runCliFrontEnd()` with a product crash-identity hook, so a front end is a declaration plus one call (`apps-product-template.md`, `appfw-cli.md` 2.6). The framework CLI runner installs the console log sink and level BEFORE a product action or constructing the host, because `Application::initialize()` already logs the language decision; the GUI front end installs its file sink after construction because the data directory is a boot product (`app-vntest-cli.md` F9). Pre-boot answers call no hook and install no logging or crash identity. Each front end supplies only its display name, its description and - read from the build, never written again - its product id (`apps::kProductId`, §2.10 / N12).
- Why: a plugin installed once should be visible to every front end of its product, so the id cannot be per-executable; a user who disables a plugin in the GUI should not have to disable it again in the CLI. The executable still has to say which front end it is, and that is a display name, not an id. Two mains setting the same version and links is two answers to one question (G1).
- Boundary: another product (an OEM build, `meshstudio`) declares a different id and changes `AppConfig::name` if it needs its own data; the framework does not special-case the CLI.

### 2.12 Conditional contributions first, split only when a contribution cannot be optional (G5, G8, G9)

- What: `app_shell`, `meshstudio` and `demo_plugin` stay one plugin each. `meshstudio` is a product plugin of `meshstudio` (§2.14): it registers `MeshDocument`, its openers and its commands there, and only `registerView` / the model info panel are guarded by `Widgets` / `Render`. `demo_plugin` registers its document type and commands in every host and builds its view only with `Widgets` / `Render`. A split into `model_core` / `demo_core` is not required.
- Why: inside its product, the content and its GUI half are one artefact; in the shared domain, `demo_plugin` still shows why conditional contributions beat a whole-plugin gate. A split adds plugin identities, dependencies and migration for no availability gain.
- Boundary: split when a GUI half has a hard load-time dependency, when deployment needs a separate artefact, or when the headless half has a different owner. The split then renames the plugins in the same batch (§9.3).

### 2.13 One evaluator, three consumers (G1, G6, G11)

- What: `CommandRequirements::evaluate(context)` is the single rule. `CommandManager` evaluates it before creating or running a command; `CommandBinding` evaluates it for enabled state and tooltip; `list-commands` prints the requirements and the declared answer. `CommandInfo` caches the effective requirements at registration (flags ORed), so listing does not instantiate a command.
- Why: if the binding and the manager each combine flags and target, a new requirement is implemented twice and one of them drifts. `CommandBinding` currently checks only `NeedsDocument` / `NeedsView`; that is the second implementation this design removes.
- Boundary: the binding evaluates declared requirements only. A dynamic `availability()` result is dispatch-time; the item may still be enabled and the command may return `NotApplicable` with a reason. A dynamic availability provider for the binding is backlog.

### 2.14 A plugin's domain is its root (G1, G4, G12)

- What: `PluginDomain { Shared, Product }`. The shared root is the framework's own subdirectory of the application's plugin container, `plugins/vine` (`<appdir>/plugins` also holds Qt's plugin categories after a Windows deployment, which is why the framework does not claim the container itself); a product root is `plugins/vine/<product_id>`. The shared root is scanned by every product, the product root only by that product. The two namespaces meet inside `plugins/vine`: a product id must not equal a plugin's short name, whose private directory is `<root>/<short_name>/` (§2.6) - `vn_add_product()` and `vn_add_plugin()` refuse the overlap at configure time, which is what keeps a product root from being someone's private directory. The data directory keeps a per-product folder (`<data>/products/<product_id>/` holding that product's own `plugins/` and `installed.d/`) because there the id would otherwise compete with `config/`, `logs/`, `plugins/` and `installed.d/`. `PluginEntry.domain` and `PluginEntry.product_id` report the root; `PluginRegistration` carries the same domain. `installPlugin(path, scope, domain)` writes into the corresponding registration root.
- Why: a cross-app plugin must be installed once and shared; a product plugin must be invisible to other apps. The root is the one fact that answers both without a plugin manifest.
- Boundary: the plugin does not declare apps; the location decides. "Shared" means one installed artefact and one discovery domain, not one process instance: each product loads its own module copy. Moving a file changes visibility, not compatibility: the ABI handshake, dependency domain, host-neutral static initialization/load and command requirements still apply. A shared plugin that needs product-specific behaviour becomes a product plugin, not a manifest list.

### 2.15 Domain precedence and cross-domain dependencies (G1, G10)

- What: compare the existing install order first (`BuiltIn` > `User` > `AllUsers`), then the domain (`Product` > `Shared`) within that scope. The first candidate for a plugin name wins; a lower-precedence copy is `Shadowed`, with `shadowed_by` naming the winner. A shared plugin resolves dependencies only among shared plugins; a product plugin resolves product first, then shared. When the winner for a shared plugin's dependency is a product-domain plugin, the shared dependent is `BlockedByDependency` with a cross-domain detail (this includes the product-only case).
- Why: a product-specific override wins for its product at the same install scope without changing other products, while an application-provided built-in still wins over every installed copy. A shared plugin must not break another product by depending on something only one product ships.
- Boundary: precedence is a discovery rule, not a policy; product policy can still deny any candidate. A product override must keep the dependency contract of the shared plugin it replaces.

### 2.16 A product's plugins live in the product's tree (G1, G5, G12)

- What: a product root is one source directory, `src/apps/<product_id>/`, holding that product's front ends and its own content plugins (`plugins/<short_name>/`). The root states the id once - `vn_begin_product(<product_id>)`, which also requires the directory's name to equal the id - and every subdirectory inherits it as `VN_PRODUCT_ID`: `vn_add_product(<target> GUI|CONSOLE [NAME <exe>])` reads the id from the root instead of an `ID`, and `vn_add_plugin(<var> <short_name>)` reads `PRODUCT` from it. Shared plugins keep `src/plugins/<short_name>`, so the source split is the installed split (`plugins/vine` versus `plugins/vine/<id>`), one directory level per domain.
- Why: the ownership of a plugin - "this belongs to the test harness" - used to be a string in the plugin's build file and a second string in the product's, configured in unrelated scopes; no call could compare them, so a typo left either a plugin installing into a root nothing scans or a product root that silently became a plugin's private directory. The tree states the ownership instead of restating it, which removes the second string rather than checking it (G1), keeps a change next to the product it belongs to (G5), and makes the directory name the domain (G12).
- Boundary: the directory decides ownership, not a keyword - `vn_add_plugin` refuses a `PRODUCT` that disagrees with an enclosing root, and gate `check_product_ids` refuses an in-tree `PRODUCT` naming a product this tree declares (T34). A *layer* (`base`, `fw`, `viz`, ...) is a library grouping and stays at `src/<layer>`; a product is the only `src/` entry that composes executables with plugins. Products do not nest, and a plugin that every product loads is not a product's content (it lives in `src/plugins`).

### 2.17 The shell owns the base vocabulary; the framework owns the mechanism (G1, G5, G12)

- What: `app_shell` is the product's base application. It owns the standard command catalogue (document, display,
  console and information commands), the standard UI and the bindings from commands to Ribbon/Backstage entries, and
  the startup beats (which backend the process names, which document `--open` shows). The standard Ribbon catalogue is
  `Render` / `Plugins` / `Help`; the Render page (`vine.tab.render`, role `View`) holds the display groups (`Pipeline`,
  `Features`), because "how the picture is drawn" is the shell's base vocabulary for any presentation with a 3D area.
  A product's WINDOW arrangement (which of its docks are open) is that product's own page, not this one: one name, one
  subject (`robotstudio.md` 2.39).
  The camera's metaphor is NOT one of its groups: it is the APPLICATION's preference
  (`CameraManipulator::preferredMode()`), stated as `general.behavior.navigation_mode` in the configuration window,
  so no page and no product states it (`graphics-navigation.md` 2.13, D8). The framework owns the
  mechanism those commands run on (`CommandManager`, `DocumentManager`, `ViewerOptions` / `Viewer`) and never the
  vocabulary: no command is registered on the shell's behalf by `appfw`.
- Why: a command is product vocabulary - its name, group, text and availability policy are the product's UX.
  Registering the catalogue from the framework would make every host, fixture and future product inherit this tree's
  words (G7) and move the shell's job into the framework (G8). Keeping it in the shell loses no availability: the
  plugin loads in every host (§2.4), so a console host gets the same commands, and the GUI half stays behind
  `hasCapability(Widgets)`.
- Boundary: a display command depends on a host-neutral VIEW ABILITY - the request (`ViewerOptions`, `setRecipe` /
  `setStyle`) and "draw one frame" - never on a widget. `gui::View3D` answers the borrowed `Viewer` and a
  `requestFrame()`, so the commands name no control; the Qt-free placement of that seam (the three types live under
  `appfw/gui` but carry no Qt type) is trigger-gated in `../backlog/appfw-cli.md` (T17), and moving the commands into
  the framework is rejected (D27). The shell owns no content, document or render surface: a command whose subject is a
  content plugin's document stays with that plugin. The camera is the one view ability `View3D` does not answer - it
  exposes the borrowed `Viewer` and `requestFrame()`, not the `SceneView`'s manipulator - so a navigation metaphor is
  not a command here: it is a PREFERENCE on the manipulator class itself
  (`CameraManipulator::preferredMode()`, `graphics-navigation.md` 2.13), which every manipulator reads and follows, and
  the shell states it as a configuration item rather than as a control.

### 2.18 The GUI invocation is a grammar too (G1, G4, G6, G12)

- What: `appfw::gui::parseGuiInvocation()` is the GUI front end's one parser, the counterpart of `appfw::cli::parseCliInvocation()`:
  `GuiInvocation{ open_type_id, files }` read from `QCoreApplication::arguments()`. `--open` consumes the next token as a type
  id, `--` ends option parsing, any other token starting with `-` is an option this grammar does not know, and every remaining
  token is a file, in order. `app_shell` reads `open_type_id` (it no longer scans `argv` itself) and a product reads `files`.
- Why: the shell already hand-scanned `argv` for `--open`; the moment a product also wants "the files I was launched with",
  the same line would be parsed in two places and the two answers would disagree at the first option value. One grammar (`G1`),
  sourced from the arguments Qt has already consumed (`G4`), shaped like the console front end's (`G6`).
- Boundary: it says what the process was ASKED to show, never whether it can be shown - no existence check, no command name,
  no document type. `--open`'s value is a type id for `DocumentManager::create`; a file is opened by the product's own command
  after the boot (`meshstudio.md` 2.19, `appfw-startup-phases.md` F8). A console host's command line is NOT read with this
  grammar - its form is the command line - which is why a product guards its use on `HostCapability::Widgets`.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Host profile | `AppConfig::host` carries kind and capabilities; `Application::host()` and `hasCapability()` return the resolved value | implemented |
| F2 | Command requirements | `CommandRequirements` (target presence, document types, host capabilities, interactive) + `CommandAvailability` evaluator; abilities are interfaces on the target | implemented |
| F3 | Plugin state and order | One `PluginState`, one decision order, dependency reason; no `Incompatible` | implemented |
| F4 | Product plugin policy | `PluginPolicy { load, allow, deny }` in `AppConfig`; the CLI maps `--no-plugins`, `--plugins` and `--skip-plugin` | implemented |
| F5 | CLI host | `CliApplication` (host actions), `CliInvocation`, `CliExitCode`, `createCliApplication`; shared declared actions/runner in `appfw-cli.md` | implemented |
| F6 | Config persistence | `None` / `ReadOnly` / `ReadWrite` | implemented |
| F7 | CLI queries | `version`, `help`, `list-commands`, `list-plugins` with requirements, availability and the generated usage | implemented |
| F8 | Product/build contract | `vn_add_product`; layout-based plugin directory; shared product identity | implemented |
| F9 | Conditional contributions | `app_shell` / `demo_plugin` load everywhere; `meshstudio` loads in its product; GUI parts guarded by capability | implemented |
| F10 | Plugin domains | Shared root for cross-app plugins; product root for one product; deterministic precedence and shadowing | implemented |
| F11 | GUI invocation grammar | `parseGuiInvocation()` parses `--open <type-id>` and the positional files once, from `QCoreApplication::arguments()` | implemented |
| F12 | Product CLI actions | `CliProductAction` declares a standalone job with `CommandParameterSet` inputs, `CommandOutput` outputs and a typed handler; `appfw::runCliFrontEnd()` validates/parses/helps/runs/renders it before the host; `apps::runCliFrontEnd()` supplies the crash hook | implemented |

### 3.1.1 F1 Host profile

- **Behaviour**: `AppHost` is a value on `AppConfig`; the GUI builder adds `Widgets`; the CLI builder sets `Console`; `Application::host()` and `hasCapability()` expose the resolved value.
- **Constraints** (C1, C2): no Qt type and no I/O in `AppHost`; capabilities are a fixed bitmask, not strings.
- **Requirements** (R1, R2, R11): a GUI host always provides `Widgets`; the CLI provides neither `Widgets` nor `Render` unless the product declares it; callers read `host()` instead of recomputing.
- **Acceptance** (T1, T14): a GUI app builds the shell; a CLI app has the shell's commands registered and lists its GUI-only commands as `NotApplicable`.
- **Caveats** (N1): `HostKind` is not the loadability answer.

### 3.1.2 F2 Command requirements

- **Behaviour**: a command declares `CommandRequirements`; `Command::requirements()` declares nothing by default, and a command that acts on a document or a view sets `needs_document` / `needs_view` there (not in `CommandFlags`); `Command::availability(context)` defaults to evaluating the requirements; `CommandManager` pre-checks before the body; `CommandBinding` and `list-commands` use the same answer. The answer is ONE fact: its reason (`None` = available), with `isAvailable()` derived from it.
- **Constraints** (C2, C3, C11, C12): requirements are typed data; a static failure returns `NotApplicable` before `execute()`; a dynamic condition is command-owned and returns a reason.
- **Requirements** (R12, R15, R16, R17, R18): document type must be in the declared set (and implies a document); the target must carry a view when `needs_view` is set; host capabilities must be a subset; a target ability is the command's own interface check.
- **Acceptance** (T2, T7, T17, T18, T19): GUI-only commands refuse in the CLI with the Widgets reason; `app_shell` shading declares `needs_view` only and refuses on a view without a 3D area (the command's own `NotApplicable`); the binding and the CLI agree.
- **Caveats** (N9, N10): `needs_view` is presence only; a dynamic condition - an ability included - is refused at dispatch.

### 3.1.3 F3 Plugin state and order

- **Behaviour**: `PluginEntry` carries `state`, `blocked_by` and `detail`; the manager logs and reports one state; the dialog and the CLI render it.
- **Constraints** (C4): one order, no consumer recombines booleans.
- **Requirements** (R3, R4, R5): every plugin is listed; a blocked dependent names the dependency and its state; all surfaces agree.
- **Acceptance** (T3, T4, T6, T15): fixture states; a blocked dependency; list/dialog equality.
- **Caveats** (N2): BuiltIn cannot be user-disabled; product policy can deny it.

### 3.1.4 F4 Product plugin policy

- **Behaviour**: `PluginPolicy` is part of `AppConfig`; `allow` selects roots, `deny` excludes, `load=false` selects none; the CLI maps `--no-plugins`, `--plugins` and `--skip-plugin`.
- **Constraints** (C4): policy is applied after skip, before BuiltIn and user preference.
- **Requirements** (R5, R13): `--no-plugins` with `--plugin-dir` is a usage error; `allow` pulls dependencies.
- **Acceptance** (T5, T16): an allow-listed root loads its dependency; a denied root is `DeniedByPolicy`.
- **Caveats** (N6): `app_shell` is a normal plugin in the policy; a product may deny it, and then its commands are gone.

### 3.1.5 F5 CLI host

- **Behaviour**: `CliApplication` serves host actions in `started()` (after the plugin load and after the startup progress sink is closed), dispatches one query or the REPL, maps the result to an exit code, and exits. `appfw::runCliFrontEnd()` validates the action table, parses the invocation, answers `version` / `help` / product-action help and runs explicit declared product actions before constructing an application; `apps::runCliFrontEnd()` supplies the product crash hook. The `repl` host command is the only CLI entry to `CommandManager` commands; there is no one-shot `exec` action.
- **Constraints** (C5, C6, C8, C9): console subsystem; `argv` not re-tokenised; `--json` for a query/`version`; no separate command hierarchy; process options/options help generated from their tables (`appfw-cli.md` 2.4).
- **Requirements** (R6, R8, R9): pre-boot version/help/product actions; explicit exit codes; `--` ends options; a malformed action table is a setup failure before pre-boot.
- **Acceptance** (T7, T8, T10, T13, T37): command dispatch, exit codes, argv separation, SIGINT, declared actions.
- **Caveats** (N4, N5): one app per process; default ReadOnly config. SIGINT cancellation uses the shared `CliSignalSource` (`CliStopWatcher` host / `CliActionStopWatcher` pre-host, `appfw-cli.md` 2.7).

### 3.1.6 F6 Config persistence

- **Behaviour**: `ConfigPersistence` replaces `persist_config`; `Application` reads under `ReadOnly` / `ReadWrite` and saves only under `ReadWrite`; the CLI defaults to `ReadOnly`, `--save-config` selects `ReadWrite`, `--no-config` selects `None`.
- **Constraints** (C5): `None` / `ReadOnly` never write.
- **Requirements** (R7): `list-commands` and `list-plugins` use `ReadOnly`.
- **Acceptance** (T9): a ReadOnly run leaves the file unchanged; ReadWrite writes.
- **Caveats** (N4): concurrent CLI/GUI writers are last-writer-wins.

### 3.1.7 F7 CLI queries

- **Behaviour**: `version` and `help` print and return before an application exists; `list-plugins` and `list-commands` boot, read ReadOnly config, and print one table or one JSON document. `list-commands` prints each command's generated usage and its requirements, and the current availability with a reason; its JSON document additionally carries the declared `parameter_sets` (kind, position, required, typed default, choices, constraint) and `outputs`, versioned by `schema`.
- **Constraints** (C9): `--json` is one document; logs and progress on stderr.
- **Requirements** (R6, R14, R19): no data directory for version/help; valid JSON for list queries; requirements and availability are in the listing.
- **Acceptance** (T8, T15, T19).
- **Caveats** (N3): listing plugins still loads libraries to read metadata.

### 3.1.8 F8 Product/build contract

- **Behaviour**: `vn_begin_product(<product_id>)` states a product's id once, at its source root (`src/apps/<id>/`), and hands it down to every subdirectory; `vn_add_product(<target> GUI|CONSOLE [NAME <executable>])` under that root sets the subsystem, solution folder, executable name and install destination and publishes the inherited id to the target's C++ as `VN_PRODUCT_ID` (`apps/BuildProductId.hpp` turns it into `apps::kProductId`, the value the host hands to `AppConfig::product_id`); `vn_add_plugin(<target> <short_name> [NO_INSTALL])` under `plugins/` derives the plugin root, install destination and RUNPATH depth from the same inherited domain. Both helpers still take `ID` / `PRODUCT` for a caller outside a root (§2.16); the product-identity unit under `src/apps/common` (`apps::productConfig()`, `buildKind()`, `crashIdentityLine()`) carries the process name, the build's version, links and credits for both products.
- **Constraints** (C6, C7): console subsystem for the CLI; no target-relative plugin directory.
- **Requirements** (R10): one plugin root for every product.
- **Acceptance** (T11, T12, T14, T32).
- **Caveats** (§6.7): a stale `VN_APP_TARGET` cache entry is ignored because nothing reads it any more.

### 3.1.9 F9 Conditional contributions

Current matrix (what loads and what each plugin contributes; not a whole-plugin requirement):

| Plugin | Loads | GUI contributions | CLI contributions | Command requirements |
| --- | --- | --- | --- | --- |
| `app_shell` | every host | ribbon (including the View tab and its shading buttons), dock, console routing when `Widgets` | commands (statically registered) | `show_commands`, `show_config`, `show_plugins`, `about`, `show_document_types` need `Widgets`; text/document commands need none; the nine display commands (five `set_shading_*`, `set_pipeline_forward`/`set_pipeline_deferred`, and the two planned `toggle_*` placeholders) declare `needs_view` only (any document type; the picture is their own `gui::View3D` cast, which answers the `Viewer` + a frame request) |
| `demo_plugin` | every host | view, panel when `Widgets` / `Render` | document type, openers, commands | commands acting on a demo document declare `document_types = {"demo"}`; `open_demo` creates one and declares none |
| `meshstudio` | its product (`meshstudio`) | view, panel when `Widgets` / `Render` | document type, openers, panel | opening commands declare none; the display commands it used to own now live in `app_shell` |
| `gfx_backend_vk` | every host | backend factory registered | backend registered (unused without `Render`) | none |
| `test_plugin` | every host | test commands | test commands | none; `needs_view` where declared |

- **Behaviour**: `app_shell` loads in every host; `load()` builds its GUI only with `Widgets`; `postLoad()` opens a command-line document only with a window; commands stay registered. `demo_plugin` registers its document type, openers and commands in every host and creates its view only with `Widgets` / `Render`. `meshstudio` registers the same facts inside the `meshstudio` product only (its root decides visibility, §2.14). No split into `model_core` / `demo_core` is required for this design.
- **Boundary**: the shell is the product's base application (§2.17): it owns the standard catalogue (View / Plugins / Help), the docks, the console routing, the standard command catalogue and the startup beats; it owns no content view or render surface. A document's view belongs to the content plugin that registered it (one document, one view, its own resources), and a display command owns no area either - it asks the dispatch target for the view ability and refuses when the cast fails.
- **Constraints** (C2, C12): the guard is `Application::hasCapability()`; a contribution that cannot be optional is a separate plugin (or a packaging case), not a whole-plugin capability field.
- **Requirements** (R12, R15): the CLI can load the shell and content plugins; the GUI still builds the shell and views.
- **Acceptance** (T2, T6, T14, T20, T21, T22).
- **Caveats** (N6, N11): a plugin whose `load()` cannot run headless is a bug or a packaging problem; a product policy may deny `app_shell`, removing its commands.

### 3.1.10 F10 Plugin domains

| Domain | Root | Visible to | Installed | Dependencies |
| --- | --- | --- | --- | --- |
| Shared | `plugins/vine` | every product | once, by any product | shared only |
| Product | `plugins/vine/<product_id>` | one product | per product | product first, then shared |

- **Behaviour**: `AppConfig::product_id` names the product root; the manager scans the shared root and, when the id is non-empty, the product root. `PluginEntry.domain` / `product_id` report where a plugin came from. A same-name candidate in a lower-precedence root is `Shadowed`, with `shadowed_by` naming the winner. `installPlugin()` takes the domain, so a shared install is visible to every product and a product install only to its own.
- **Constraints** (C13, C14): the domain is the discovery root, not metadata in `PluginInfo`; a shared plugin's dependency must resolve in the shared domain.
- **Requirements** (R20, R21, R22, R23): a shared plugin loads in every product; a product plugin loads only in its product; BuiltIn > User > AllUsers, then product over shared within the same scope; the listing reports domain, scope and product.
- **Acceptance** (T23, T24, T25, T26, T27, T28).
- **Caveats** (N12, N13, N14): a product id is path-safe and must match the build id; a shared plugin cannot depend on a product plugin; a shadowed copy is listed, not loaded.

### 3.1.11 F11 GUI invocation grammar

- **Behaviour**: `parseGuiInvocation()` yields `GuiInvocation{ open_type_id, files }`; the pure overload takes the tokens after the program name, the argv overload reads `QCoreApplication::arguments()` and drops `[0]`. `app_shell` creates the `--open` type in `postLoad()`; a product opens its files from `bootFinished()` (F8 of `appfw-startup-phases.md`).
- **Constraints** (C15): the arguments come from Qt, never from the raw `argv()` (whose consumed options would return as paths); the parser states syntax only - no filesystem probe, no command resolution.
- **Requirements** (R26): a GUI product acts on `files` only under `hasCapability(Widgets)`; a console host's command line is never read with this grammar.
- **Acceptance** (T36): `test_appfw` `GuiOptionsTest`; `test_gui` `MeshStudioLaunchedFilesTest`.
- **Caveats** (N16): `--open`'s value and Qt's own options are not files; a path that starts with `-` is passed after `--`.

## 4. Public Interface

### 4.1 Existing types this design extends

| Interface | Contract | Notes |
| --- | --- | --- |
| `AppConfig` | Product manifest | adds `host`, `plugins`, `commands`, `config_persistence`, `product_id`; removes `load_plugins` and `persist_config` |
| `Application` | Host and managers | adds `host()`, `hasCapability()`, `pluginPolicy()`, `commandPolicy()`, `configPersistence()`, `productId()` (the process-wide id `PluginManager` owns; the accessor delegates rather than keeping a second copy), and `started()` (the serving beat after the boot's progress sink is closed) |
| `GuiInvocation` / `parseGuiInvocation()` | GUI front end's parsed command line and its one parser | `vine/appfw/gui/GuiOptions.hpp`; the pure overload is the tested grammar, the argv overload reads `QCoreApplication::arguments()` |
| `GuiApplication` | Windowed leaf | the builder ensures `Widgets` |
| `PluginEntry` | Listing row | replaces `enabled` / `loaded` / `skipped` with `state`; adds `blocked_by`, `detail`, `domain`, `product_id`, `shadowed_by` |
| `PluginRegistration` | installed.d row | adds `domain` and `product_id` |
| `PluginManager` | Discovery and loading | applies domain then scope; reports state; product directory; domain-aware install |
| `Command` | User operation | adds `requirements()` and `availability()` |
| `CommandTarget` | What a dispatch acts on | carries the resolved document and view references only; no summary of what they can do |
| `CommandInfo` | Listing row | adds cached `requirements` |
| `CommandManager` | Command registry | adds `commandRequirements()`, `commandAvailability()` (declared + dynamic), `declaredCommandAvailability()` (declared only), the `availabilityChanged` notification, and the product-policy refusal in `registerCommand()` |
| `DocumentView` | Document presentation | a subclass declares an ability by deriving the interface that names it; no kind label |
| `vn_add_product` | CMake product target | `GUI` / `CONSOLE` selects the subsystem, `ID <id>` names the executable and the product plugin domain, the folder is `vine/apps`, and the install rule targets `CMAKE_INSTALL_BINDIR` |
| `vn_add_plugin` | CMake plugin target | one entry point; optional `PRODUCT <id>` selects the product root, the install destination and the RUNPATH depth; `NO_INSTALL` writes no install rule for a fixture; output/install dir from the layout, not a target |

### 4.2 Host and CLI surface

```cpp
enum class HostKind : std::uint8_t { Unspecified, Desktop, Console, Server, Test };

enum class HostCapability : std::uint32_t {
    None    = 0,
    Widgets = 1u << 0,
    Render  = 1u << 1,
};
VN_ENABLE_ENUM_FLAGS(HostCapability);

struct AppHost {
    HostKind       kind = HostKind::Unspecified;
    HostCapability capabilities = HostCapability::None;
};

enum class ConfigPersistence : std::uint8_t { None, ReadOnly, ReadWrite };

struct PluginPolicy {
    bool                load = true;
    std::vector<String> allow;
    std::vector<String> deny;
};

enum class PluginDomain : std::uint8_t { Shared, Product };

enum class PluginState : std::uint8_t {
    Unavailable,
    Shadowed,
    Discovered,
    Loaded,
    SkippedByHost,
    DeniedByPolicy,
    DisabledByPolicy,
    DisabledByUser,
    BlockedByDependency,
};

struct PluginEntry {
    ...
    PluginDomain domain = PluginDomain::Shared;
    String       product_id;  // empty for Shared
    String       shadowed_by; // winning path when state == Shadowed
};

struct PluginRegistration {
    ...
    PluginDomain domain = PluginDomain::Shared;
    String       product_id;  // empty for Shared
};

// AppConfig gains:
String product_id; // "vine" / "vntest-cli"; stable, path-safe; empty = shared only

enum class CommandAvailabilityReason : std::uint8_t {
    None,
    NotRegistered,
    Disabled,
    NeedsDocument,
    WrongDocumentType,
    NeedsView,
    MissingHostCapability,
    NotInteractive,
};

struct CommandAvailability {
    CommandAvailabilityReason reason = CommandAvailabilityReason::None; // None = available
    String                    detail; // human-readable; empty when available
    bool isAvailable() const noexcept; // true exactly when reason == None
};

struct CommandTarget {
    Document* document = nullptr;
    vn::Object* view = nullptr; // references only; abilities are asked of the objects
};

struct CommandAvailabilityContext {
    Application*     application = nullptr;
    CommandTarget    target;
    HostCapability   host_capabilities = HostCapability::None;
    bool             interactive = false;

    String documentTypeId() const; // target.document->typeId(), computed; never stored twice
};

struct CommandRequirements {
    bool                 needs_document = false;      // implied by a non-empty document_types
    bool                 needs_view = false;          // presence only; abilities are the command's check
    std::vector<String>  document_types;              // empty: any type (IDENTITY, not ability)
    HostCapability       host_capabilities = HostCapability::None; // empty: any host
    bool                 interactive = false;        // true: prompts the user

    CommandAvailability evaluate(const CommandAvailabilityContext& context) const;
};

class Command {
  public:
    virtual CommandRequirements requirements() const;                       // non-target facts; the manager ORs the target flags
    virtual CommandAvailability availability(const CommandAvailabilityContext&) const;  // defaults to the effective requirements
};

class CommandExecutionContext {
  public:
    virtual CommandAvailabilityContext admission() const = 0; // the value the gate evaluated
    virtual const CommandTarget&         target() const    = 0; // that value's target layer
};

struct CommandInfo {
    ...
    CommandRequirements requirements; // cached at registration
};

class CommandManager {
  public:
    std::optional<CommandRequirements> commandRequirements(const String& name) const; // effective, cached
    CommandAvailability commandAvailability(const String& name, const CommandAvailabilityContext& context) const;         // declared + dynamic
    CommandAvailability declaredCommandAvailability(const String& name, const CommandAvailabilityContext& context) const; // declared only
    void notifyAvailabilityChanged(); // announces that a fact the dynamic half reads moved
};

class PluginManager {
  public:
    static void setProductId(const String& product_id);
    static String productId();
    static std::filesystem::path productPluginDirectory();
    String installPlugin(const String& path, PluginScope scope = PluginScope::User,
                         PluginDomain domain = PluginDomain::Shared);
    bool uninstallPlugin(const String& id, PluginScope scope,
                         PluginDomain domain = PluginDomain::Shared);
};
```

The CLI additions live in a `cli/` subtree of appfw; the action model, grammar, runner, result and pre-host lifecycle are specified in `appfw-cli.md` §2/§4. The host-facing excerpt is:

```cpp
enum class CliAction : std::uint8_t {
    Exec, ListCommands, ListPlugins, Repl, Version, Help, ProductAction,
};

using CliActionResult = CommandResult;

struct CliActionContext {
    String              program;
    std::stop_token     stop_token;
    OperationProgress   progress;
    bool isCancelled() const noexcept;
};

struct CliProductAction {
    String                             name;
    String                             summary;
    String                             description;
    std::vector<CommandParameterSet>   parameters;
    std::vector<CommandOutput>         outputs;
    std::function<CliActionResult(const CliActionContext&, const CommandArguments&)> run;
};

struct CliInvocation {
    CliAction              action = CliAction::Repl;
    String                 command;          ///< `Exec` only: the registered session command name.
    CommandArguments       arguments;        ///< `Exec` only: every token after it, verbatim.
    String                 product_action;   ///< `ProductAction` only: the declared product action name.
    CommandArguments       product_arguments;///< `ProductAction` only: canonical declared arguments.
    bool                   action_help = false; ///< `ProductAction` only: generated action help requested.
    String                 format;           ///< `Exec` only: the result document; empty = human text.
    bool                   json = false;     ///< `version` / `list-*`: that action's one document.
    String                 help_action;      ///< `help` only: an action name; empty = the grammar.
    bool                   quiet = false;
    bool                   verbose = false;
    bool                   debug = false;
    bool                   non_interactive = false;
    std::optional<QuitPolicy> quit_policy;   ///< empty keeps the product default.
    bool                   no_plugins = false;
    std::vector<String>    allow_plugins;
    std::vector<String>    skip_plugins;
    std::filesystem::path  plugin_dir;
    std::filesystem::path  config_file;
    bool                   save_config = false;
    bool                   no_config = false;
};

struct CliProcessHooks {
    std::function<void(const AppConfig&, const CliInvocation&)> prepare;
};

int runCliFrontEnd(const AppConfig& config, std::span<const CliProductAction> product_actions,
                   int argc, char** argv, const CliProcessHooks& hooks = {});

String cliActionTableProblem(std::span<const CliProductAction> actions);
CliParseResult parseCliInvocation(std::span<const String> tokens,
                                  std::span<const CliProductAction> product_actions = {});
String cliHelpText(const String& program, const String& action = {},
                   std::span<const CliProductAction> product_actions = {});
```

The built-in process-action vocabulary is one table in `CliActionTable.cpp` indexed by the enumerator; the parser, refusals and `cliHelpText()` read it through the same lookup helpers. A console front end additionally passes its explicit `CliProductAction` declarations: `cliActionTableProblem()` validates names/summary/runner/parameters/outputs, the shared `CommandParameterSet` grammar parses tokens into canonical `CommandArguments`, and the framework runner renders the typed `CommandResult` and maps its status to the process exit code (`appfw-cli.md` 2.2-2.7). A product action is a complete standalone job (`brepstudio-cli convert <input> <output> [--format] [--encoding] [--materials]`), runs before the host exists — no Application, QCoreApplication, plugin load, document or configuration read — and is not a `CommandManager` command. A command name is never an implicit action: session commands stay in the command registry and run only in the `repl` host command (or a GUI host). Product actions join the action list and answer `help <name>` / `<action> --help`; an option-word `--help`/`-h` before `--` requests generated action help without running the handler, and `--result-format json` after a product action selects the framework's one machine result document (`appfw-cli.md` 2.5).

`CliInvocation::applyTo(AppConfig&)` is the single mapping from the run flags to `PluginPolicy`, `ConfigPersistence`, `built_in_plugin_dir` and the configuration path; no other layer re-reads the flags.

Placement: `HostKind` / `HostCapability` / `AppHost` in the new host-profile header; `ConfigPersistence` / `PluginPolicy` / `product_id` in `AppConfig.hpp`; `PluginDomain` / `PluginState` / `PluginEntry` / `PluginRegistration` in `PluginManager.hpp`; `CommandRequirements` / `CommandAvailability` / `CommandAvailabilityContext` in `CommandAvailability.hpp`; the CLI types in headers under `cli/`.

CMake: `vn_add_product(TARGET GUI|CONSOLE ID <product_id>)` sets `VN_PRODUCT_ID`; `vn_add_plugin(<target> <short_name> [PRODUCT <product_id>])` installs into the shared root without the keyword and under `plugins/vine/<product_id>` with it, deriving the RUNPATH depth from the same choice. `VN_APP_TARGET` is removed. There is one plugin entry point; D22 records the rejected split.

`CommandManager::commandAvailability()` asks the WHOLE question: the cached declared requirements, then the command's own `availability()` on a throwaway instance destroyed before the call returns. The answer a command item shows is therefore the answer the dispatch computes. `declaredCommandAvailability()` is the cheap half a listing uses, because a listing walks every registered command and must not build them (§6.12).

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- **C1** `AppHost` is a plain value: no Qt type, no I/O, no allocation beyond `String` / vector fields.
- **C2** `HostCapability` is a fixed bitmask; a plugin's contributions and a command's `host_capabilities` use the same bits, with no free-form tags.
- **C3** A command's declared requirements are evaluated before `execute()`; a static failure returns `NotApplicable` with the reason and runs no body.
- **C4** The decision order in §2.5 is the only one; `PluginManagerDialog`, `list-plugins` and logs render its result; there is no `Incompatible` state.
- **C5** `ConfigPersistence::None` and `ReadOnly` never write the configuration file.
- **C6** The CLI target is a console executable on Windows (`WIN32_EXECUTABLE FALSE`).
- **C7** The plugin output/install directory is computed from the build/install layout, not from an app target.
- **C8** `argv` tokens are not re-tokenised: a declared product action receives canonical `CommandArguments` parsed from its declared `CommandParameterSet` grammar, and only a REPL line is tokenised as command text.
- **C9** `--json` writes one document to stdout for a query and switches the human result channel off (`app-vntest-cli.md` C4, C9).
- **C10** CLI and GUI share the product data directory by default.
- **C11** `CommandRequirements` is typed data; no string `when` expression is evaluated.
- **C12** A dynamic condition - including a target ability the declared facts cannot name - lives in `Command::availability()` or the command body and refuses with `NotApplicable` and a `detail`; an `availability()` override may also name a `CommandAvailabilityReason`.
- **C13** A plugin's domain is its discovery root; `PluginInfo` carries no app list and no product id.
- **C14** A shared plugin resolves dependencies only in the shared domain; a product plugin resolves product first, then shared.
- **C15** The GUI invocation is parsed from `QCoreApplication::arguments()` (never the raw `argv()`); the parser states syntax only, with no filesystem probe and no command resolution.
- **C16** A CLI action is a built-in process action or an explicitly declared `CliProductAction`; a `CommandManager` command name is never an action. A product action runs before the host exists (no Application, QCoreApplication, plugin load, document or configuration), declares its parameters/outputs and returns a typed result; the framework runner validates the table and parses its tokens (`appfw-cli.md` 2.2-2.7).

### 5.2 Requirements (R#)

- **R1** `createGuiApplication()` guarantees `HostCapability::Widgets`; `Render` remains a product declaration because the builder cannot know whether a render backend is selected.
- **R2** `createCliApplication()` sets `HostKind::Console` and adds neither `Widgets` nor `Render` by default.
- **R3** Every discovered plugin appears in `pluginEntries()` with a state, including `Unavailable`, denied, skipped and disabled ones.
- **R4** A dependent whose dependency is unavailable is `BlockedByDependency`, naming the dependency and its state.
- **R5** `list-plugins` and the manager dialog report the same state and reason for every plugin; `list-commands`, the manager dialog and `CommandBinding` report the same declared command availability for the same context.
- **R6** `version`, global `help` and product actions return before an `Application` is constructed; they read no configuration, install no hook/log and create no data directory. Product actions also load no plugin and build no QCoreApplication; product-action help calls no handler/hook.
- **R7** `list-commands` and `list-plugins` use `ConfigPersistence::ReadOnly` so user preferences are visible but not rewritten.
- **R8** A command/declared-action result maps explicitly: `Success` → 0, `Failed` → 1, `InvalidArguments`/usage error → 2, `NotApplicable` → 3, `Cancelled` → 130; SIGTERM termination reports 143 from the signal path.
- **R9** The action comes first; process options may appear after the action until `--` and are refused before it, and `--` after the action ends option parsing. Top-level `--help` with no action prints the grammar. A product action accepts the process-wide log options and `--result-format <name>` after the action and takes no host-scoped process option; a host action refuses `--result-format`; the action's remaining tokens parse through its declared `CommandParameterSet` grammar. Process-option long names are reserved from action parameters.
- **R10** Every product in one prefix reads the same built-in plugin root.
- **R11** `Application::host()` returns the resolved value; no caller derives capabilities from the leaf type.
- **R12** A plugin's `load()` is host-neutral: it may branch on `hasCapability()`, but it must not assume a capability it did not check.
- **R13** `--no-plugins` with `--plugin-dir` or `--plugins` is a usage error.
- **R14** `list-plugins --json` prints one JSON document on stdout; logs and progress stay on stderr.
- **R15** `app_shell` loads in every host; it registers its commands in every host; it builds the ribbon, dock and console only when `Widgets` is present.
- **R16** A command with a non-empty `document_types` needs an open document and runs only when the current document's `typeId()` is in the set.
- **R17** A command with `CommandRequirements::needs_view` runs only when the target has a view. A specific view ability is the command's own interface check, not a declared fact.
- **R18** The manager, `CommandBinding` and the CLI use `CommandRequirements::evaluate`; `CommandFlags` declares only how a run is scheduled, never what it needs.
- **R19** `list-commands` prints each command's declared requirements and its declared availability with a reason.
- **R20** A shared plugin is discovered by every product; a product plugin is discovered only by its own product.
- **R21** Precedence for a plugin name is BuiltIn over User over AllUsers, then Product over Shared within the same install scope; a lower-precedence copy is `Shadowed` and is not loaded.
- **R22** `installPlugin()` with `PluginDomain::Shared` writes a registration visible to every product; with `PluginDomain::Product` only to the product named by `product_id`, and a product install with an empty id is refused. The call answers `PluginInstallResult`, so a host reads `isInstalled()` and the refusal kind (`RootNotWritable`, `BundleBusy`, `NotOnePlugin`, `UnusablePlugin`, ...) instead of parsing a sentence.
- **R23** `list-plugins` reports each candidate's domain, install scope, product and `shadowed_by` (when shadowed).
- **R24** A command's dynamic availability is asked before the click: `CommandManager::commandAvailability()` evaluates the declaration and then the command's own `availability()`, and `CommandManager::availabilityChanged` (raised by `notifyAvailabilityChanged()`) makes every bound item re-ask it. A listing keeps using `declaredCommandAvailability()`.
- **R25** The user's plugin preference has two scopes that both record DISABLED names: `plugins.disabled` and `plugins.disabled.<product_id>`, answered as a union. `setPluginEnabledForProduct()` writes the narrow one and is refused without a product id, for a BuiltIn plugin, and for an enable the wide key overrides.
- **R26** A GUI product acts on `GuiInvocation::files` only under `hasCapability(Widgets)`, so a console host's own command line is never read with the GUI grammar.

### 5.3 Invariants (N#)

- **N1** `HostKind` is never read by a loadability or availability decision.
- **N2** A BuiltIn plugin cannot be disabled by a user preference; product policy may still deny it.
- **N3** Discovery `dlopen`s each plugin library to read its metadata; static initializers run.
- **N4** The CLI defaults to `ConfigPersistence::ReadOnly`.
- **N5** One `Application` per process; a process does not switch hosts.
- **N6** `app_shell` commands are registered independently of its GUI construction; a console host gets the text commands.
- **N7** The plugin ABI becomes 14u because 13u changed `CommandRequirements` / `CommandTarget` layouts and `DocumentView`'s virtual set (`viewKind()` removed), and 14u removed `DocumentView::renderControl()` in favour of `gui::View3D`; every plugin is rebuilt.
- **N8** A library that cannot be opened or whose `vinePluginQuery` fails is `Unavailable` with the diagnostic, not omitted.
- **N9** `CommandRequirements::needs_view` is a presentation-presence requirement; a view ability (a 3D area, a render mode) is checked by the command against the view.
- **N10** A dynamic condition not declared in `requirements()` must be answered by `availability()` or the command body with a reason; it is not silently ignored.
- **N11** No plugin-level `host_requirements` field exists in this revision; a plugin that cannot load headless is a packaging case (per-host directory or sidecar manifest).
- **N12** `AppConfig::product_id` is stable, lower-case and path-safe; an empty id scans only the shared domain, and the host reads it from the build (`apps::kProductId`) instead of writing it again.
- **N13** `PluginEntry.domain` is derived from the root, never declared by the plugin.
- **N14** A `Shadowed` copy is listed but never loaded; a shared plugin blocked by a product-only dependency reports `BlockedByDependency` with a cross-domain detail.
- **N15** Moving a plugin between domains does not delete the old artefact; an existing build or install tree keeps discovering the old copy until it is removed (see §6.20).
- **N16** `--open`'s value and every option Qt already consumed are not files; a path that starts with `-` is passed after `--`.

## 6. Caveats and Traps

### 6.1 A static initializer runs during discovery

- How it fails: a plugin whose static initializer creates a `QWidget` or assumes `QApplication` aborts while the console host is only reading metadata. A plugin-level host requirement would not help: discovery has already `dlopen`ed the library.
- How to detect it: the process dies before the plugin appears in `pluginEntries()`; the stack shows the plugin's static initialization.
- How to prevent it: keep static initialization pure; a plugin that wants to be listed safely writes its metadata into the module's metadata blob (`VN_DECLARE_PLUGIN`, `appfw-plugin-system.md` 2.8), so discovery reads the file instead of running the module. A plugin whose static initialization cannot be host-neutral *and* whose metadata is computed at run time is a packaging case (per-host plugin directory), not a reason to add a whole-plugin gate.

### 6.2 Host kind and capabilities can disagree

- How it fails: a `Desktop` app declares no `Widgets`, so `show_commands` is `NotApplicable` with a missing-Widgets reason in a windowed product.
- How to detect it: `list-commands` or the binding reports the Widgets reason while the process has a window.
- How to prevent it: the builder adds the leaf's structural capability; `Application::host()` is the single resolved answer.

### 6.3 A blocked dependency is not an unavailable plugin

- How it fails: `test_plugin` depends on `app_shell`; when `app_shell` is denied, unavailable or skipped, the dependent is reported as "missing dependency", and the operator looks for an installation problem that does not exist.
- How to detect it: the dependent's state is `BlockedByDependency` while the dependency's own state is `DeniedByPolicy` / `Unavailable` / `DisabledByUser`.
- How to prevent it: `BlockedByDependency` carries the dependency's state; the manager never folds the two.

### 6.4 The CLI writes the GUI's configuration

- How it fails: `vntest-cli list-plugins` rewrites `plugins.disabled` or another key because shutdown always saves.
- How to detect it: the config file's modification time changes after a read-only query.
- How to prevent it: `ConfigPersistence::ReadOnly`; `--save-config` is the only opt-in.

### 6.5 A prompt on a pipe

- How it fails: a command asks for a missing argument on stdin that is a CI pipe; the process waits forever.
- How to detect it: the process is idle with no output; a blocked read is visible in a debugger or `strace`.
- How to prevent it: `ConsoleUserIO::isInteractive()`; return `std::nullopt` when not interactive; `--non-interactive` forces it. A command that always prompts declares `interactive = true`; a command that can take an argument does not.

### 6.6 `argv` is already tokenised

- How it fails: the CLI joins `argv` into a line and re-tokenises it, so a quoted path loses its quotes and a literal `-` is reinterpreted.
- How to detect it: an argument containing a space or a quote arrives split or merged.
- How to prevent it: construct `CommandArguments` from the tokens directly; only the REPL calls the tokenizer.

### 6.7 The plugin directory anchored on an app target

- How it fails: a plugin target names `$<TARGET_FILE_DIR:<product>>` (the old `VN_APP_TARGET` form), so configuring/building plugins alone fails on a target that was not requested, or places every plugin beside one product.
- How to detect it: a configure or build error mentioning a product target from a plugin directory, or a plugin root that moves when only one product is renamed.
- How to prevent it: `vn_add_plugin` derives the directory from `CMAKE_RUNTIME_OUTPUT_DIRECTORY` (plus `$<CONFIG>`) and `CMAKE_INSTALL_BINDIR`; do not reintroduce a cache variable naming an application target (D9).

### 6.8 Shared data directories and concurrent writers

- How it fails: the GUI and a `--save-config` CLI write the same JSON at the same time; the later writer wins.
- How to detect it: a setting changed in one process disappears after the other exits.
- How to prevent it: the CLI defaults to ReadOnly; a file lock or atomic merge is backlog.

### 6.9 `app_shell` GUI code without a capability

- How it fails: `show_commands` opens `CommandManagerDialog` in a console host, or `load()` builds the ribbon with no `MainWindow`.
- How to detect it: the CLI command crashes or does nothing; `list-commands` should have marked it `Widgets`-only, and `load()` should not have built a widget.
- How to prevent it: `load()` checks `hasCapability(Widgets)` (and a window) before building; every GUI command declares `host_capabilities = Widgets`; `postLoad()` opens a command-line document only with a window.

### 6.10 A document-type command on the wrong document

- How it fails: a command declared for one type runs on another (a `demo` command on a model document), changes nothing, or reaches a `dynamic_cast` it did not expect.
- How to detect it: the command returns `NotApplicable` with a type reason; `list-commands` shows the required type ids while the current document is another type.
- How to prevent it: declare `document_types = {"demo"}`; the manager and binding refuse before the body. A document type is identity, not an ability: a command that needs something the view can DO declares `CommandRequirements::needs_view` and asks the object (see §6.11, and the shell's shading commands for the 3D area).

### 6.11 `needs_view` is presence, not an ability

- How it fails: a command reads `CommandRequirements::needs_view` as "there is a 3D area" and dereferences a null render control, or silently does nothing, on a view that presents but cannot do the operation.
- How to detect it: the command crashes on the null control, or returns `Success` without changing anything; the log shows the cast or the null check skipped.
- How to prevent it: `needs_view` declares presence only. The command checks the ability it needs at the start of its body - a capability interface it casts (`dynamic_cast<gui::View3D*>(gui::targetView(target))` for a 3D area) - and returns `NotApplicable` with a detail when the target does not implement it. The framework keeps no view taxonomy; the cast IS the answer.
- A command that SWITCHES the presentation is the inverse case: it can run while the current view cannot present the target yet, and it declares the document type (or a future capability id) it can switch, not `needs_view` alone.

### 6.12 A dynamic refusal is only as fresh as its notification

- How it fails: a command's `availability()` checks a selection count or an edit mode; the fact changes, nobody says so, and the item keeps the answer it got when it was bound.
- How to detect it: the item shows a stale enabled state while `list-commands` prints the declared answer (it never knew the dynamic half) and a click answers `NotApplicable` with the current reason.
- How to prevent it: the owner of the fact calls `CommandManager::notifyAvailabilityChanged()` once per change - not once per item, because every bound item re-asks - and `CommandBinding` re-evaluates through `CommandManager::commandAvailability()`, which asks the command itself. A framework-owned fact (presence, document type, host capability, interactive input) belongs in `requirements()` instead and needs no notification.

### 6.13 JSON mixed with command output

- How it fails: `--json` parses a stream where a command printed human text or progress.
- How to detect it: the output is not one JSON document.
- How to prevent it: `--json` switches the human text channel off and writes one document for every status; a command's machine payload is its declared `outputs`, never its text.

### 6.14 A shared plugin depends on a product plugin

- How it fails: the shared plugin loads in the product that ships the dependency and is `BlockedByDependency` in every other product; or it loads with a missing symbol.
- How to detect it: `list-plugins` shows the shared candidate blocked with a cross-domain detail, while the product candidate resolves.
- How to prevent it: a shared plugin's dependencies resolve only in the shared domain; move the dependency to shared or move the dependent plugin to the product domain.

### 6.15 A product plugin installed in the shared root

- How it fails: every product discovers a plugin meant for one; another product may load it and call a product-specific service it does not have.
- How to detect it: `list-plugins` reports `domain = Shared` for a plugin expected to be product-only.
- How to prevent it: `vn_add_plugin(... PRODUCT <id>)` in the build and `PluginDomain::Product` in the install; review the domain shown for the plugin in the manager list.

### 6.16 A product override changes the shared contract

- How it fails: a product plugin shadows a shared plugin with the same name but a different dependency contract; shared dependents inside that product resolve the override and behave differently from the same plugins in other products.
- How to detect it: the product's `list-plugins` shows the shared copy `Shadowed`; a dependent's behavior differs only in that product.
- How to prevent it: keep the dependency contract of the shadowed plugin; use a new name for an incompatible replacement; test both domains. A product override is only considered at the same install scope, so an installed copy still never overrides a built-in.

### 6.17 The product id does not match the build id

- How it fails: `AppConfig::product_id` is empty or misspelled, so the manager scans no product root and the product's own plugins are invisible.
- How to detect it: `list-plugins` shows the shared root but not `plugins/vine/<expected-id>`; the product plugin is absent.
- How to prevent it: the host takes the id from the build (`apps/BuildProductId.hpp`, `apps::kProductId`), so there is no second statement to misspell; `vn_add_product(... ID <id>)` stays the one place the id is written, and `check_product_ids` refuses a literal that repeats it.

### 6.18 A shared plugin carries product-specific behaviour

- How it fails: the shared plugin branches on `productId()` or includes a product-specific header; the shared domain now depends on one product's internals.
- How to detect it: the shared plugin's source names a product id or a product-only type.
- How to prevent it: use host capabilities and command requirements; move the product-specific part to a product plugin.

### 6.19 A plugin preference is written for the product you are in

- How it fails: a product-scoped question is answered with the every-product key (`plugins.disabled`), so a shared plugin the user disables in the CLI disappears from the GUI too.
- How to detect it: the same entry is visible from both products, and the listing's `detail` does not say which scope decided.
- How to prevent it: the manager dialog calls `setPluginEnabledForProduct()` - `plugins.disabled.<product_id>` - and the decision step unions the two scopes, so disabling here narrows this product only. Read `entry.detail` before assuming why a plugin is off: "for this product" and "for every product" are different switches, and only the first one can be undone from here.

### 6.20 Moving a plugin changes visibility, not compatibility

| Move | Visibility | Still required |
| --- | --- | --- |
| Shared root -> product root | only that product | ABI, dependencies, host-neutral `load()`, command requirements, policy |
| Product root -> shared root | every product | no product-only dependency or service, host-neutral static initialization/load, guarded GUI, command requirements |
| Same domain, another prefix | unchanged | target ABI, dependencies, policy |

- How it fails: an operator copies a product plugin from `plugins/vine/vntest/` to `plugins/vine/`, expecting every product to load it. The file is discovered, but the binary still links its own product's libraries, assumes its services, or declares a dependency that exists only in that product; discovery reports `BlockedByDependency` / `Unavailable`, or `load()` fails.
- How to detect it: `list-plugins` shows the new domain but the dependency/ABI state unchanged; the log names the missing dependency or the ABI handshake.
- How to prevent it: treat relocation as a visibility change only. A shared plugin is built for sharing: same ABI, host-neutral `load()`, shared dependencies, guarded contributions and declared requirements. A product plugin is not portable by moving the file; rebuild/adapt it as shared or keep it product-scoped.
- **A move leaves the old copy behind**: `vn_add_plugin(... PRODUCT ...)` writes the new module but deletes nothing, and CMake's install rule removes nothing either. In an existing build tree the previous shared copy stays visible to every product (the CLI keeps loading the old `meshstudio` until it is deleted), and an installed tree behaves the same until the package manager removes the file. The root is still the domain - discovery cannot tell a stale copy from a deliberate one. Detect it by comparing `list-plugins` with the source tree's declared domain, and remove the stale artefact when moving one.
### 6.21 A command dispatched from `startup()` is refused

- How it fails: a host runs `executeCommandAsync()` from its `startup()` override. The startup progress sink is a foreground `ProgressHost`, so the command serialization gate refuses the command ("another operation is in progress"); in a host that maps a refusal to a usage error the process exits 2 with no output, while the log shows a healthy plugin load and no failed command.
- How to detect it: `list-commands` works (it does not dispatch) while every command execution in the same host is refused by the gate; `Application::isBusy()` is true during the startup phases.
- How to prevent it: serve in `started()` (the fourth beat), which runs after `endStartupProgress()`. `CliApplication` does exactly this; `appfw-startup-phases.md` §6.4 owns the rule. Do not paper over it with an extra posted call.

##
## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Make `vntest-cli` a plugin inside `vntest` | A plugin cannot own process identity, argv, exit code or avoid the GUI; the complexity moves into the plugin (G1, G7) | none |
| D2 | Add a `CliCommand` hierarchy | Duplicates names, tokens, history, cancellation and events; diverges at the first new flag (G1, G6) | none |
| D3 | Use `HostKind` as the loadability or availability criterion | Forces a new branch per product kind; capabilities are the fact (G1) | none |
| D4 | Give every app its own plugin directory as the contract | Splits one distribution artefact; capability metadata is the truth, directories are packaging (G8) | none |
| D5 | Keep the GUI guards as the only contract | A guard is a convention; it cannot be listed, enforced or diagnosed (G4, G11) | none |
| D6 | Serialise `CommandResult::data()` for `--json` | `std::any` has no serialization contract; the result would be a half-protocol (G8, G4) | none |
| D7 | Build the CLI as a `WIN32_EXECUTABLE` | No stdout/stderr on Windows (G10) | none |
| D8 | Use a separate config directory by default | Loses shared plugin preferences and registrations (G6) | none |
| D9 | Keep `VN_APP_TARGET` and special-case the CLI | Leaves the rule tied to one executable; the next product repeats the workaround (G1, G10) | none |
| D10 | Add a runtime `app.json` manifest | `AppConfig` is already the product manifest; a file adds a second truth (G1, G8) | none |
| D11 | A `PluginInfo::host_requirements` field that excludes `app_shell` from a console host | Loses the shell's text and document commands; no in-tree `load()` needs a widget; the field has no consumer (G8, G5) | `../decisions/ADR-2026-11-29-command-availability-is-declared.md` |
| D12 | Split `meshstudio` / `demo_plugin` into core + presentation before adding availability | Adds plugin identities and dependencies for no CLI gain; conditional contributions already expose the headless half (G8) | `../decisions/ADR-2026-11-29-command-availability-is-declared.md` |
| D13 | Keep `NotApplicable` as the only availability mechanism | The UI cannot grey the item, the CLI cannot list the reason, and every command repeats the document-type/view check (G4, G11) | `../decisions/ADR-2026-11-29-command-availability-is-declared.md` |
| D14 | A string `when` expression language | Reopens name resolution, evaluation order and diagnostics; typed requirements answer the known facts first (G8, G4) | `../decisions/ADR-2026-11-29-command-availability-is-declared.md` |
| D15 | Context-id sets as the general availability model | Extensible, but a set of untyped ids loses the document-type distinction the UI must explain and every producer must maintain the set; it remains the candidate for a *declared capability* channel when a pre-dispatch consumer exists (backlog T12) (G8, G4) | `../decisions/ADR-2026-11-29-command-availability-is-declared.md` |
| D16 | Registration-time external requirements | A second source of truth that can disagree with the command body; the command owns its requirements (G1) | `../decisions/ADR-2026-11-29-command-availability-is-declared.md` |
| D17 | Copy every plugin into each app | Duplicated installs and drift; a cross-app plugin must be installed once (G1, G10) | `../decisions/ADR-2026-11-29-plugin-domain-is-its-root.md` |
| D18 | List the apps a plugin supports in `PluginInfo` | A manifest list that must change with every product; the root already answers visibility (G1, G8) | `../decisions/ADR-2026-11-29-plugin-domain-is-its-root.md` |
| D19 | Put the product id in plugin metadata | A shared plugin would name a product, coupling it to one app; the root is the domain (G1, G12) | `../decisions/ADR-2026-11-29-plugin-domain-is-its-root.md` |
| D20 | Put product plugins in the flat shared root | Leaks a product plugin to every app and makes "invisible" depend on policy, not location (G1, G10) | `../decisions/ADR-2026-11-29-plugin-domain-is-its-root.md` |
| D21 | Let a shared plugin depend on a product plugin | Breaks every other product; the shared domain must be closed under its dependencies (G10) | `../decisions/ADR-2026-11-29-plugin-domain-is-its-root.md` |
| D22 | Two CMake entry points (`vn_add_plugin` for shared, `vn_add_app_plugin` for a product) or a separate `DOMAIN` flag | Only the root differs; two entry points copy the build body and a separate flag can contradict `PRODUCT`; the optional keyword already carries the one fact (G1, G4, G8) | `../decisions/ADR-2026-11-29-plugin-domain-is-its-root.md` |
| D23 | Derive the product id from the executable's file name | `CMAKE_DEBUG_POSTFIX` already makes the Debug binary `vntest-clid`, and a renamed or copied executable would silently change the domain; the build states the id and publishes it, so nothing depends on what the file is called (G1, G10) | — |
| D24 | Keep `src/apps` and `src/plugins` as separate layers and have each product plugin state `PRODUCT <id>` | The ownership is then a string in a directory that does not own it, and no call can compare the two strings; the tree can state the ownership instead of restating it (§2.16) (G1, G5, G12) | `../decisions/ADR-2026-11-30-a-products-plugins-live-in-its-directory.md` |
| D25 | Reference the owning product by target (`PRODUCT_OF VnTest`) instead of by directory | Fixes the literal but leaves a product's content in a layer directory, so the composition is still invisible to a reader; a renamed or removed target breaks the reference at a distance (G5, G12) | `../decisions/ADR-2026-11-30-a-products-plugins-live-in-its-directory.md` |
| D26 | Rename the `apps` directory to `products` | `src/apps` already *is* the product axis (the helper, the gate, three design pages); a rename is churn that adds no fact (G6, G8) | `../decisions/ADR-2026-11-30-a-products-plugins-live-in-its-directory.md` |
| D27 | Register the shell's commands from the framework (`appfw`) so every host gets them without the plugin | Commands are product vocabulary: the framework would own the names, groups, texts and UX, every fixture and future product would inherit them, and the shell's job would move into the framework (G1, G7, G8, G12) | none |
| D28 | Let each product (and the shell) scan `argv` for its own option/paths | The same line is parsed twice and the two answers disagree at the first option value; the raw `argv()` also returns Qt's consumed options as paths (G1, G4) | `../decisions/ADR-2026-12-10-a-launched-file-is-opened-by-the-command.md` |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | A GUI host provides `Widgets`; a CLI host does not | `test_appfw` host-profile case |
| T2 | `app_shell` loads in the CLI and `show_commands` is declared `NotApplicable` with the Widgets reason | `CliApplicationTest.ListCommandsReportsRequirementsAndAvailability`, `vntest-cli list-commands` |
| T3 | Every state in §2.5 is reported; no `Incompatible` state exists | `test_appfw` fixture matrix |
| T4 | A blocked dependency names the dependency and its state | fixture `A` → `B` with `B` denied |
| T5 | Product allow/deny selects roots and pulls dependencies | `test_appfw` policy case |
| T6 | `app_shell` is loaded in the CLI, not incompatible | `vntest-cli list-plugins` |
| T7 | `needs_view` returns 3 and GUI-only commands declare the Widgets refusal; text/document commands run in the session REPL | `CliApplicationTest.ListCommandsReportsRequirementsAndAvailability`; command suites in `test_appfw`/`test_gui` |
| T8 | `version` constructs no application and creates no data directory | `test_cli` with a temporary `HOME` |
| T9 | `ReadOnly` leaves the file unchanged; `ReadWrite` writes | `test_appfw` config case |
| T10 | `argv` is not re-tokenised; `--` ends global options | `test_cli` parser case |
| T11 | The CLI is a console executable on Windows | CTest smoke `vntest-cli version` with `PASS_REGULAR_EXPRESSION` |
| T12 | Plugins deploy without an app target | a scratch project with no product target configures and builds a `PRODUCT` plugin (`vn_add_plugin` probe) |
| T13 | A pre-host action observes SIGINT through the shared signal source and exits 130 | `CliFrontEndTest.ProductActionObservesSigint` |
| T14 | The GUI still loads the shell and content plugins and builds views | `test_gui` regression |
| T15 | `list-plugins --json` is one valid JSON document | `test_cli` JSON case |
| T16 | All in-tree plugins load after the ABI bump | `test_appfw` + `test_vsg` |
| T17 | `app_shell` shading is available on any document whose view has a 3D area and `NotApplicable` on a view without one (the command's own check, a failed `gui::View3D` cast) | `AppShellDisplayTest` + `DocumentViewTest` |
| T18 | A `needs_view` command is refused with `NeedsView` when no view is shown | `GuiTest.RibbonItemsFollowTheResolvedTarget` |
| T19 | The binding and `list-commands` agree on the same command and context | `GuiTest` + `test_cli` |
| T20 | `app_shell` builds no GUI in the CLI but its commands are registered | `test_cli` command-list case |
| T21 | Text/document shell commands run in the session REPL; one-shot session commands are no longer a CLI action | `CommandManager` and product-command suites; `CliApplicationTest.ReplWithoutATerminalIsAUsageError` |
| T22 | GUI-only shell commands are `NotApplicable` with the Widgets reason | `show_commands`, `show_config`, `show_plugins`, `about`, `show_document_types` |
| T23 | A shared plugin is visible in both products | fixture shared plugin; `list-plugins` in `vntest` and `vntest-cli` |
| T24 | A product plugin is visible only in its product | fixture product plugin under `plugins/vine/vntest`; absent from `meshstudio` |
| T25 | BuiltIn > User > AllUsers first, then Product over Shared at the same scope; the loser is `Shadowed` | fixture copies in shared/product and built-in/user roots |
| T26 | A shared plugin depending on a product-only plugin is blocked with a cross-domain detail | fixture shared `A` -> product `B` |
| T27 | A product plugin may depend on a shared plugin | fixture product `A` -> shared `B` |
| T28 | `list-plugins` reports domain, scope, product and `shadowed_by`; install honors the domain | `test_cli` + `test_appfw` |
| T29 | An empty `product_id` scans only the shared domain; a mismatched id leaves the product plugin absent | `test_appfw` product-id case |
| T30 | A shared plugin copied to a product root is visible only there and still loads | fixture shared `A` in `plugins/vine/vntest` |
| T31 | A product plugin with a product-only dependency copied to the shared root is `BlockedByDependency` | fixture product `A` -> product-only `B`, both moved shared |
| T32 | A `PRODUCT` plugin target deploys under `plugins/vine/<id>` in the build tree and still resolves `lib/`; a shared target keeps its root | CTest `vntest_cli_product_plugin`: builds `tests/test_cli/product_plugin`, then asserts `list-plugins --json` reports the fixture as `product` / `vntest` / `loaded` |
| T33 | `meshstudio` deploys under `plugins/vine/meshstudio`, the product executable is named `meshstudio`, and `app_shell` stays in the shared root | CTest `meshstudio_product_layout`: asserts the build-tree paths of `meshstudio`, `MeshStudio` and `app_shell` |
| T34 | A product's id is stated by the build only | CTest `check_product_ids`, three rules: an id the build declares must not appear as a literal in a front end's own sources and every `.product_id` assignment there must name `apps::kProductId`; and no CMakeLists under `src/` may hand `PRODUCT <id>` to `vn_add_plugin` for an id a product root in this tree declares (the ownership is the directory) |
| T35 | The navigation preference is stored under `general.behavior.navigation_mode` and the stored and live values follow each other; an unknown stored value falls back to the default, and the link lets go with its owner | `AppShellCatalogueTest.TheStoredPreferenceAndTheLiveOneFollowEachOther` |
| T36 | `--open`'s value, Qt's consumed options and unknown options are not files; `--` makes everything after it a file; order is kept; a non-ASCII path survives | `GuiOptionsTest.*`; `MeshStudioLaunchedFilesTest.*` for the product side |
| T37 | A product action is explicit, declares parameters/outputs and a typed result, accepts log options and `--result-format` but no host process option and answers generated help; malformed tables are setup failures; a command name is not an action | `CliOptionsTest.AProductActionIsExplicitAndCarriesItsOwnTokens`, `CliOptionsTest.ACommandNameIsNotAnAction`, `CliOptionsTest.AProductActionTakesNoHostProcessOption`, `CliOptionsTest.AProductActionAcceptsProcessLogOptions`, `CliOptionsTest.ResultFormatSelectsAStandaloneActionDocument`, `CliOptionsTest.AProcessSeparatorReachesAProductAction`, `CliOptionsTest.HelpTextIsGeneratedFromTheActionTable`, `CliActionTest.*`, `CliFrontEndTest.*`, `CliApplicationTest.ACommandNameIsNotATopLevelAction`; `brepstudio_cli_convert_usage`, `brepstudio_cli_convert` |

## 9. Status and Evolution

### 9.1 Current Status

Living. Host profile (F1), command requirements and the one evaluator (F2), the plugin state (F3), the product plugin policy (F4), the CLI host and its queries (F5–F7), the product/build contract (F8), conditional contributions (F9), the shared/product domains (F10), the GUI invocation grammar (F11) and explicit product CLI actions (F12) are implemented, with the current plugin ABI (56u); `test_appfw`, `test_cli` and `test_gui` pass. A target's abilities are asked of the object through a capability interface (see the ADR): the framework carries no presentation taxonomy, `NeedsView` is presence, `gui::View3D` names the 3D area, and the shell's shading commands (moved out of `meshstudio`) declare `NeedsView` only and check the area by casting the target view. The plugin manager resolves one state in the documented order (including `Unavailable`, `Shadowed` and `BlockedByDependency`), scans the product root when `AppConfig::product_id` is set, and applies `PluginPolicy`'s deny list and allow roots. `PluginPolicy::load` gates the boot's own `loadAllAsync()`, while an explicit `loadAll()` a tool or a test performs still runs.

The prefix installs three front ends - `vntest`, `vntest-cli` and `meshstudio` - sharing `AppConfig::name = "Vine"` (data directory, registrations, user preference). The two `vntest` front ends declare `product_id = "vntest"` and scan the shared domain plus `plugins/vine/vntest`, which is where the product's own content (`demo_plugin`, `test_plugin`) lives; `meshstudio` declares `meshstudio` and scans the shared domain plus `plugins/vine/meshstudio`, which is where its `meshstudio` plugin lives. `vn_add_product` writes each executable's subsystem, name, folder and install rule; `vn_add_plugin` derives the plugin roots from the runtime/install layout, and the shared identity unit under `src/apps/common` carries the facts every front end shares. The source tree states the same split as the installed one: each product is one root (`src/apps/<id>/`) holding its front ends and its own plugins, with the id written once by `vn_begin_product` (§2.16), so a product plugin no longer names its product. The CLI's signal handling (`app-vntest-cli.md` F8, `appfw-cli.md` 2.7) uses the framework `appfw` shared `CliSignalSource` and watchers: the host watcher wakes the application thread to cancel chains/unblock a read/exit, and the pre-host action watcher feeds the action stop token/progress context without a Qt event loop.

### 9.2 Known Gaps and Backlog

- External subcommand executables, a config file lock and an `AppfwCore` / `AppfwGui` split: see `../backlog/appfw-cli.md`.
- The declared framework floor is no longer a gap: every plugin states `PluginInfo::min_framework_version` and the manager refuses a library this host cannot serve before it runs (`appfw-plugin-system.md` §2.9 / F11).
- A plugin whose static initialization cannot be host-neutral *and* whose metadata has to be computed at run time still needs a per-host deployment (§6.1); that is a packaging choice, not framework work.
- A hard load-time host gate (for a plugin whose `load()` cannot be made host-neutral) is deferred until a consumer exists.
- A declared capability-ID mirror remains deferred until a target-aware bulk listing needs structural ability filtering without per-command construction; document categories remain separately trigger-gated. See `T12` / `T13` in `../backlog/appfw-cli.md`.
- The Qt-free placement of the render seam (`Viewer` / `ViewerOptions` / `View3D` carry no Qt type but live under `appfw/gui`) is trigger-gated: a headless host that must state the same display request without linking the GUI layer is the trigger. See `T17` in `../backlog/appfw-cli.md` and §2.17.

### 9.3 Compatibility and Migration

- `VN_APPFW_PLUGIN_ABI_VERSION` 10u → 15u. 11u: `Command` gains `requirements()` / `availability()`, `CommandExecutionContext` gains `context()`, `CommandTarget` gains `view_kind`, `CommandInfo` gains `requirements`, and `DocumentView` gains `viewKind()`. 12u: the boot gains `Application::started()`, the serving beat a command-driven host uses because the startup progress sink is a foreground ProgressHost. 13u: `CommandRequirements` loses `view_kinds` and gains `needs_view`; `CommandTarget` loses `view_kind`; `DocumentView` loses `viewKind()`; `CommandAvailabilityReason` loses `WrongViewKind`. A target's abilities are interfaces it derives, checked by the command at the start of its body. 14u: `DocumentView` loses `renderControl()`; the 3D-area ability is `gui::View3D`, derived by a view that has a render area, and a command casts the target view to it. Every plugin and GUI consumer is rebuilt; an old binary is refused by the handshake.
- There is **no** `PluginInfo::host_requirements` field and **no** `VN_DECLARE_PLUGIN` argument change; 15u does: `PluginInfo::min_framework_version` is one declared floor per plugin and every declaration passes it (the `PluginInfo` layout is part of the plugin ABI, so all plugins are rebuilt; see `appfw-plugin-system.md` §2.9 / §9.3).
- `AppConfig` gains `product_id`; `Application` gains `productId()`. `vn_add_product(<target> GUI|CONSOLE [ID <id>])` sets `VN_PRODUCT_ID` (the caller's scope), the executable name (the id), the subsystem, the folder and the install rule; `vn_add_plugin(<target> <short_name> [PRODUCT <id>] [NO_INSTALL])` derives the plugin root and RUNPATH depth; `VN_APP_TARGET` is removed.
- `PluginEntry` gains `domain`, `product_id`, `shadowed_by`, `blocked_by` and `detail`; `enabled` / `loaded` / `skipped` are replaced by one `state`; `PluginRegistration` gains the same domain/product fields; `PluginManager` gains a domain parameter on install/uninstall. `setProductId()` / `productId()` / `productPluginDirectory()` already exist and now drive discovery.
- `PluginPolicy` is applied by the manager: `deny` refuses a name at every load, `allow` selects roots for a load set and pulls their dependencies, and `load = false` tells the boot not to run `loadAllAsync()` at all (an explicit `loadAll()` by a tool or a test is still allowed).
- The shared roots are `<prefix>/plugins/vine` and the existing `installed.d`; the product roots are `<prefix>/plugins/vine/<product_id>` and `products/<product_id>/installed.d`. In-tree plugins are shared except `meshstudio`, which ships under `plugins/vine/meshstudio` for the meshstudio product; `tests/test_cli/product_plugin` covers the product domain in the CLI suite.
- `app_shell` `load()` replaces `MainWindow::current()` as the primary guard with `hasCapability(Widgets)` (keeping the window check); `postLoad()` opens a command-line document only with a window. Its GUI commands add `host_capabilities = Widgets`.
- `app_shell` gains the display commands (five `set_shading_*`, `set_pipeline_forward`/`set_pipeline_deferred`, and the two recipe switches `toggle_shadows` / `toggle_anti_aliasing`, moved from `meshstudio`): they declare `NeedsView` (presence) only and ask for the picture by casting the target view to `gui::View3D` (a failed cast refuses with `NotApplicable`); no `typeId()` guard remains. The shell's View tab hosts their buttons (Pipeline and Features groups), each with its checked provider, and the icons moved with the commands.
- `gui::View3D` answers `viewer()` (a borrowed `Viewer`) + `requestFrame()` instead of `renderControl()`; the display commands use the ability and no longer name a `RenderControl`. Plugin ABI 20u; every view that derives `View3D` is rebuilt.
- `CommandBinding` replaces its `NeedsDocument` / `NeedsView` pair with `CommandRequirements::evaluate` and uses the reason for the tooltip. `appfw-command-binding.md` F1/F2, R2 and §10.1, and `appfw-command-manager.md` §2.0/§4.1/§8, were updated in this batch.
- `PluginEntry`'s `enabled` / `loaded` / `skipped` are replaced by `state`; `Incompatible` is removed. `PluginManagerDialog` renders the state (label, explanation, badge, toggle visibility) and shows the domain in the row tooltip; every test reads `state` and `blocked_by`.
- `AppConfig::load_plugins` is replaced by `plugins.load`; `persist_config` is replaced by `config_persistence` (`false` → `None`, `true` → `ReadWrite`).
- `VN_APP_TARGET` is removed from `cmake/VinePluginHelper.cmake`; a build cache that still defines it is ignored (nothing reads it), and no plugin target depends on a product target.
- No plugin split happens in this batch. If `meshstudio` / `demo_plugin` are split later, their names, dependencies, registrations and `plugins.disabled` keys change in that batch.
- Plugin ABI is **28u**; `Plugin.hpp` carries the full revision list. 28u: `CommandAvailability` stores the reason only, with `isAvailable()` derived - the value is returned across the plugin boundary by `Command::availability()`, so the layout change rebuilds every plugin. 27u marked the close vocabulary (`DocumentId` / `close(DocumentId)` / `presentCloseRefusal()`, `CloseRefusal::NotOpen`); the outcome value itself arrived with 25u.

## 10. References

### 10.1 Code

- `Application.hpp`, `GuiApplication.hpp`, `AppConfig.hpp`, `AppBuilder.hpp`, `GuiAppBuilder.hpp`: the host leaves and the product manifest.
- `Plugin.hpp`, `PluginManager.hpp`, `PluginManager.cpp`: discovery, ABI, dependencies, scope and state.
- `CommandManager.hpp`, `Command.hpp`, `CommandArguments.hpp`: command dispatch, flags, tokens, requirements and availability.
- `CommandManager.cpp`: the pre-dispatch target check and the registration metadata probe.
- `CommandTarget.hpp`: the GUI target resolver; `DocumentView.hpp`: the presentation and the interface rule; `View3D.hpp` / `View3D.cpp`: the 3D-area ability and its cross-plugin type anchor.
- `UserIO.hpp`, `ConsoleUserIO.cpp`: console output and input.
- `ConfigManager.cpp`, `Application.cpp`: persistence and shutdown.
- `AppShellPlugin.cpp` and its commands: `show_commands`, `show_config`, `show_plugins`, `about`, `show_document_types` are GUI; `list_commands`, `show_help`, `show_render_backends`, `clear`, `switch_document`, `close_document` are headless.
- `app_shell/src/commands/ShadingModeCommands.cpp`: the display commands (two pipeline switches, five forward shading modes, two recipe switches); `NeedsView` only, with a `gui::View3D` cast as the ability check and a dynamic availability guard for "this shading mode needs the forward pipeline".
- `VineProductHelper.cmake`: `vn_begin_product` (the product root's id, inherited by its subtree) and `vn_add_product` (subsystem, name, folder, install rule). `VinePluginHelper.cmake`: `vn_add_plugin` and the root/RUNPATH rule.
- `src/apps/common/vine/apps/ProductIdentity.hpp`, `src/apps/common/src/ProductIdentity.cpp`: the facts every front end shares.
- `src/apps/common/vine/apps/ProductRun.hpp`, `src/apps/common/src/ProductRun.cpp`: the standard GUI and console boot the front ends call.
- `src/apps/vntest/`: the harness product root - `cli/` (console front end), `gui/` (GUI front end) and `plugins/` (`demo_plugin`, `test_plugin`); `src/apps/meshstudio/`: the meshstudio product root - `gui/` (`meshstudio` executable) and `plugins/meshstudio`; `src/plugins/`: the plugins every product loads (`app_shell`, the render backends).
- `sdk/vine/appfw/cli/CliAction.hpp`, `CliFrontEnd.hpp`, `CliOptions.hpp`, `CliApplication.hpp`, `CliAppBuilder.hpp`: the CLI surface; `src/cli/CliProcessOptions.hpp/.cpp`, `CliOptions.cpp`, `CliHelp.cpp`, `CliFrontEnd.cpp`, `CliProcess.cpp`, `CliSignalSource.cpp`, `CliActionStopWatcher.cpp`, `CliStopWatcher.cpp`, `CliApplication.cpp`, `CliAppBuilder.cpp`, `CliListing.hpp` (`CliListingText.cpp` / `CliListingJson.cpp`), `CliResult.cpp`, `CliReplCommand.cpp`, `TerminalColumns.cpp`: its implementation. The action/grammar/runner/lifecycle design is `appfw-cli.md`.
- `command_export.hpp`: the module command queue behind `VN_DECLARE_COMMAND`, copied into each `CommandManager`.
- Tests: `tests/test_appfw`, `tests/test_cli`, `tests/test_gui`.

The product-identity unit is `src/apps/common` (`apps::productConfig()`, `apps::buildKind()`, `apps::crashIdentityLine()`), linked by every product; the CMake helper pair is `cmake/VineProductHelper.cmake` (`vn_add_product`) and `cmake/VinePluginHelper.cmake` (`vn_add_plugin`, including `PRODUCT` and `NO_INSTALL`). T32's fixture is `tests/test_cli/product_plugin`.

### 10.2 Documents and ADRs

- `../decisions/ADR-2026-11-29-command-availability-is-declared.md`: why requirements are metadata and why the command keeps the final check.
- `../decisions/ADR-2026-11-29-plugin-domain-is-its-root.md`: why a shared plugin is installed once and a product plugin lives in its own root.
- `apps-product-template.md`: the installed product's composition (manifest, boot, library, content plugin, shell contributions, test seams) and MeshStudio as the reference.
- `appfw-plugin-system.md` §2.1, §5.1, §7, §9.3: the current discovery and loading contract; its roots and registration sections change with the domains.
- `appfw-command-binding.md`: the current display rule the binding replaces.
- `appfw-command-manager.md` §2.1, §4.1: the current pre-dispatch target check.
- `appfw-app-info.md` §2.2: the display-name fallback.
- `appfw-command-arguments.md` §2.1, §2.3, §2.5: tokenising, dispatch and the interactive fallback.
- `appfw-startup-phases.md` §2.1, §3.1.3: the beats and plugin loading.
- `app-vntest-cli.md`: the product design.
- `../backlog/appfw-cli.md`: open items.
- `.github/copilot-instructions.md`: G1–G13.

### 10.3 External Sources

- Qt Creator: `PluginSpec` dependencies, `isCompatibleWithHost`, and `Core::Context` for action visibility.
- VS Code: extension `engines`, `extensionKind`, `when` clauses, `--disable-extensions`, `--extensions-dir`, `--list-extensions`.
- Eclipse/OSGi: `Require-Bundle`, the extension registry and `enabledWhen` expressions.
- Blender: `--background`, add-on compatibility and operator `poll(context)`.
- OBS Studio: plugin directories, disable lists and safe mode; one plugin tree shared by the app, with third-party installs in user/system locations.
- VS Code: built-in, user and workspace extension locations, with a deterministic override order and a shadowed lower-precedence copy.
- Docker/kubectl/cargo: subcommand plugins, `--help`, `--version` and `--`.
- git: one product with several front ends sharing configuration.
