# appfw's plugin system

> **Status**: current
> **Last verified**: 2026-12-01
> **Scope**: plugin discovery / loading / unloading, dependencies, configuration persistence, metadata and the ABI handshake.
> **Sources**: `Plugin.hpp`, `PluginManager.hpp`, `tests/test_appfw`, `tests/test_gui` (`PluginLifecycleTest`).
> **Backlog**: none (open items are in `../backlog/`)

## 1. Overview

### 1.1 Problem and background

A plugin system has to answer four separate questions — which libraries exist, which of them become live instances, which are switched off by a user preference, and which are switched off by the host for this one process — and every answer has to be readable without instantiating code.
Shutdown is the other half: the windows, views and subscriptions a plugin owns must be torn down before the bus and the command manager it registered into stop, and in dependency order.
The metadata also has to be enough for a manager dialog: a contact address, a repository and an icon.

### 1.2 Goals

- Discovery separate from loading: scanning and reading metadata instantiates nothing.
- Three axes with clear semantics — disable, skip, unload — and unloading in reverse dependency order.
- Configuration persistence, a per-plugin data directory, an installation registration file and one bundle directory per install.
- `PluginInfo` carries email / repo / icon; an ABI handshake.
- A plugin states the framework release it needs; the host answers it before the module runs.

### 1.3 Non-goals

- No run-time hot unload; disabling takes effect on the next start.
- No `dlclose` of a plugin library; unloading is de-initialisation.
- No host-side registration rollback (the manager is destroyed right after shutdown).
- No upper bound and no per-host floor: `min_framework_version` states a minimum only.

### 1.4 One-paragraph conclusion

Discovery only reads metadata, loading is what instantiates; the decision order is skip > product policy > BuiltIn > registration policy > user preference, applied after domain precedence; unloading walks the dependency graph in reverse and never calls `dlclose`; disabling only writes a preference and takes effect on the next start; and a plugin declares the framework release it needs, so a host that cannot provide it refuses the library before the module runs.

## 2. Design Points

### 2.1 Four axes

| Concept | Behaviour |
| --- | --- |
| Discovery | Scan the directories, read each module's metadata blob from the file (§2.8); only a module without a readable one is loaded and asked `vinePluginQuery()`. **No instance is created.** |
| Loading | `vinePluginCreate()`, run `preLoad` / `load` / `postLoad`, register commands. |
| Disabling | Persist a user preference; the plugin is still discovered and listed, but is never instantiated, never run through its lifecycle and never registers commands. |
| Skipping | A hard switch inside the host process (`setSkipList()`, not persisted); it wins over everything and the plugin is still listed. |
| Unloading | Call `unload()` in reverse dependency order at shutdown; the DLL mapping is left alone. |
| Domain | Shared root (`plugins/vine`, `installed.d`) or this product's root (`plugins/vine/<product_id>`, `products/<product_id>/installed.d`); the root decides visibility. |
| Compatibility | The ABI revision decides whether the metadata may be read at all; `PluginInfo::min_framework_version` decides whether the release this host provides may run the plugin. Both refusals are `Unavailable` with the reason in `detail` (§2.8, §2.9). |

Decision order: **skip ⇒ product policy ⇒ BuiltIn ⇒ registration policy ⇒ user preference**, with domain precedence applied first.
One `PluginState` reports the result (`PluginEntry::state`); `blocked_by` and `detail` explain it.
"Where did this library come from" has one answer (`PolicySnapshot::locationOf()`): a library inside the application's own roots is `BuiltIn` whatever registration also indexes it - the own roots are scanned before any registration - and only a library found elsewhere takes its scope and domain from the registration that points at it.
An explicit `load()`, a load pass and `isPluginEnabled(name, library)` all ask that one function, so none of them can classify one file differently from another; the snapshot also canonicalizes each registration path once, so a list question does not walk the filesystem per entry and per registration.
"Which file does this NAME select" has one answer too: a bare name is resolved by discovery - the locations are walked into a local list (the cached listing a UI shows is untouched) and the first entry for the name, the winner, is the copy a load pass would run. A path argument is taken as given. Probing one directory from the name made an explicit load disagree with the batch door whenever the name lived in the product root or came from a registration (`F2`, T16).
"Disabled for me" and "disabled for everyone" are one preference with two scopes: `plugins.disabled` (every product) and `plugins.disabled.<product_id>` (this one). Both are string arrays of DISABLED names - absence means "no opinion", which resolves to enabled - and the user-preference step takes their union, so a product can narrow what it loads while a plugin disabled everywhere cannot be re-enabled for one product (that would need an enabled-override record; no consumer asks for it). `detail` says which scope decided, because the switch a user has to undo lives in another product in the narrow case (`F3`, T17).
A lower-precedence copy of a name is `Shadowed`; a shared plugin resolves dependencies only among shared plugins (cross-domain ⇒ `BlockedByDependency`).
The roots and the precedence rule are owned by `appfw-app-hosts.md` §2.14/§2.15; this page uses them.
Neither a skipped nor a disabled plugin is a satisfiable dependency, and the log distinguishes `skipped by the host` / `disabled dependency` / `missing dependency`.

### 2.2 Dependencies and unload order

- `unloadOrder(entries)` is a pure function: only `PluginState::Loaded` entries take part, the transitive closure of `PluginInfo::dependencies` is honoured, and each round picks the plugin that no remaining plugin depends on.
- The load list cannot be walked backwards: after an explicit `load("child")` followed by `loadAll()` picking up `parent`, the list is `[child, parent]`, and reverse order would unload `parent` first.
- A declared cycle (only an explicit `load()` can build one) falls back to the caller's order, so the walk terminates and every plugin is still unloaded.
- The list is taken before `unload()` is called; one plugin throwing is logged only, and a `false` return means "some plugin threw".
- `DynamicLibraryLoader::instance()` uses `Retention::KeepMapped`, so the plugin code stays mapped ⇒ unloading is de-initialisation, not code removal. `base-runtime.md` §2.2 owns the policy; this page only depends on it.

### 2.3 Shutdown order

`Application::shutdown()` (protected, reached only from the tail of `run()`; a host, command or plugin that wants to stop the process calls `exit()`):

1. `PluginManager::unloadAll()`: reverse dependency order; the bus, the `CommandManager`, the `ConfigManager` and the windows are all still alive at this point.
2. `EventBus::shutdownGracefully(...)`: bounded delivery, then the bus stops.
3. The configuration is written to disk (when `setConfigFile()` has been given a path).

Called while the loop is still running, or from a non-application thread: each leaves one warning-only log line and refuses nothing.

**The only door through which a plugin can reach the application is `Application::current()`** (process-wide, atomic read, set by the constructor and cleared by the destructor): a plugin entry point and a static registrar hold no reference, so this is the only way to reach `commandManager()` / `configRegistry()` / `eventBus()`.
It is **not** a service locator — code that is **handed** to the application (a command's `CommandExecutionContext::application()`, a plugin hook's parameter, a Qt parent chain) must use the reference it was handed; otherwise the dependency is hidden, and a test that runs two applications in one process cannot work.
Every call site checks for null ("there is no application yet" and "the application is being destroyed" are both legal), see the header comment on `Application::current()`.

The boot adds one more process-wide read: `StartupProgress::current()`. It is how the manager reports stages and how `PluginLoadContext::stopToken()` answers with the running boot's token, so a boot-scoped token does not have to be threaded through every constructor. It is the same kind of door (one process, one boot at a time), and a plugin still receives the token through the context rather than reaching for the sink.

### 2.4 One manager per process

- What: `PluginManager` is a process singleton. The plugin locations (`setBuiltInPluginDirectory()`) and the host's skip list (`setSkipList()`) are process-wide statics; the loaded list, the discovery list and the process-local preference fallback live in the instance.
- Why: a plugin library can be instantiated only once per process, and the commands it registers go into one process-global registry. A second manager could neither own those instances independently nor unload them; it would only be a second view of the same state (G1: the concept has one owner; G10: the lifetime cannot be made per-instance because the code is not).
- Boundary: what the manager OWNS is per instance; what it OBSERVES about the machine (which directories this process scans, what this process refuses) is per process. A test that needs another answer swaps the global inside a scope (`BuiltInPluginDirectoryScope` in `tests/test_gui`) — the fact that this is needed is the property, not a defect.

### 2.5 Command attribution is per registration, not per hook

- What: `CommandManager` stamps a registration with the owner tag it reads at that moment (`Application::registrationOwner()`). The manager sets that tag only around the work it performs itself — flushing a plugin's module command table — and a lifecycle hook that registers a command does it through `PluginLoadContext::registerCommand()`, which sets the tag around that one call and restores the previous value.
- Why: a hook is a coroutine. While it is suspended the main thread may deliver other work (the synchronous door `load()` actively pumps), and every registration made there would inherit the paused plugin's name. Keeping no tag across a hook makes the attribution independent of suspension points (G4: the rule does not depend on an unwritten timing convention; G10: no lifetime is held longer than the work it describes).
- Boundary: statically declared commands (`VN_DECLARE_COMMAND`) are unaffected — the manager flushes their module queue inside its own scope. The flush COPIES the queue instead of consuming it, so a second `CommandManager` in the same process (a test that runs several `Application`s one after another, an embedding tool) still receives the plugin's commands; a duplicate registration into the SAME manager is refused by name and ignored. A plugin that registers "by hand" from a hook and bypasses the context gets an unattributed command (owner empty), never another plugin's name. See `../decisions/ADR-2026-11-18-plugin-command-attribution.md`.

### 2.6 A plugin's private files live in a directory of its own

- What: a plugin module keeps its file at the root (`plugins/vine/<name>.so`, `plugins/vine/<id>/<name>.so`); the files that belong to that plugin alone - a vendored shared library, its data - sit in `<root>/<short_name>/`, and the module reaches them through `$ORIGIN/<short_name>` (ELF, written by `vn_add_plugin`) or through `AddDllDirectory` (Windows, called by `PluginManager` while it loads that module). The module's file and private directory keep the plugin's name; the build target does not - `vn_add_plugin()` returns `vn_plugin_<short_name>`, so a target name never equals an executable's output basename and ninja's file alias cannot shadow it (`apps-product-template.md` 2.10).
- Why: "beside the plugin roots" means one directory shared by every plugin, where two plugins' `libfoo.so` overwrite each other; a directory named after the plugin gives each one its own, while the module file stays exactly where discovery, path-keyed policy, shadowing and uninstall already look (G1: one fact, one place; G5: no code outside the layout rule changes).
- Boundary: the directory is a **deployment** spelling, not an identity - neither `PluginInfo` nor the registration file names it, and it is derived from the module path. Which files go in it is the **build's** answer, never a runtime guess: `vn_add_plugin` copies the SHARED/MODULE targets the plugin links that are built in the same tree and are neither in the framework export set nor marked `VN_HOST_SHIPPED`, plus whatever `PRIVATE_TARGETS` / `PRIVATE_FILES` name. A framework library is refused at configure time: a second `vn::Appfw` beside a plugin would satisfy the plugin's imports from a second copy and fork the process's command registry and plugin manager (G10).

### 2.7 An install is one bundle under the application's plugin root

- What: `installPlugin()` copies one plugin - the module and the private directory beside it (§2.6) - into `<install root>/<id>/`, then writes `installed.d/<id>.plugin` with `path` pointing at that directory. The install root is `<data>/plugins`, and `<data>/products/<product_id>/plugins` for a product install; `<id>` is the plugin name, or the module's stem when the name cannot be a file *and directory* name on every platform (a path separator, `:`, a trailing `.` or space, a Windows device name like `CON`, or the two names an install derives from a bundle: `<id>.installing` while the copy is staged, `<id>.previous` while the swap runs - both are reserved, so a derived name can never collide with another plugin's bundle). `uninstallPlugin()` removes the registration and, only while the registration points at a directory inside the same install root, that bundle.
- Why: a plugin the user installs must not live in the application's own directory (which the application, or a package manager, owns and replaces), and "which files belong to this plugin" has to be answerable without a rule - a directory is the answer, so an uninstall cannot delete a neighbour's library or a file the user keeps elsewhere (G1: one fact, one place; G10: the deletion boundary and the lifetime are the same fact). The bundle is staged beside its destination and swapped in - a bundle already installed under the same id is moved aside, the staged one takes its place, and only then is the previous one deleted - so a failed copy or a failed swap leaves the previous install untouched (6.5).
- Boundary: installing is a **deployment** action and stays separate from discovery - nothing below the install root is scanned directly, and a bundle is found through its registration exactly like a plugin anywhere else (C12). One install carries exactly one plugin, so the id, the bundle and the registration are one-to-one; a registration written by hand may still point at a library file or at a directory of libraries. Plugin data (`Application::pluginDataDirectory()`, one directory per plugin name) is never part of the bundle and is never deleted by an uninstall (N9). A product root and a plugin's private directory share one slot - `<root>/<id>` versus `<root>/<short_name>/` - so the build refuses a product id that equals a plugin short name (`vn_begin_product` / `vn_add_plugin`; `appfw-app-hosts.md` §2.14).
- Rejected: a manifest file inside the bundle that repeats name / uuid / capabilities - the library's `PluginInfo` is the identity (C6) and the registration is the index, so a third statement would only add a precedence rule (D10).

### 2.8 Metadata has a reading that does not map the module

- What: `VN_DECLARE_PLUGIN` writes the metadata a second time, as a pointer-free blob into the module's read-only data (`kPluginInfoBlobMagic` in `Plugin.hpp`): the UUID text, the framework version, `PluginInfo`'s strings in its own order, the dependencies, and a header carrying the plugin ABI revision, a blob-format version and a payload CRC-32. Discovery reads that blob out of the file (`findPluginInfoBlob()` scans for the magic, `parsePluginInfoBlob()` decodes it) and never maps the module; the module is loaded only when it is going to run. A module with no readable blob - an older build, a third-party build, a stripped or packed file - is discovered the way it always was, by loading it. Keeping the definition is the one job of the emission spelling, because nothing in the module references it: ELF marks it `__attribute__((used))`, Windows exports it (`__declspec(dllexport)` on an external-linkage definition), since MSVC emits no unreferenced definition at all and `/GL` removes an unreferenced external one - `__declspec(allocate(...))` only selects the section for a definition the compiler already decided to emit, so it is not what puts the blob in the file.
- Why: discovering a plugin meant `dlopen`, so a plugin whose static initializer assumes another host aborted the whole process while a console host was merely listing it (§6.1), and an ABI-incompatible module ran its initializers before the handshake refused it. Reading facts from the file makes discovery safe *by construction* instead of by a discipline every plugin author has to keep, and it is one artefact: no second file to copy, to install or to go stale (G1, G10). The container format is deliberately not parsed - one bounded scan of the magic works on ELF, PE and Mach-O alike, and the format version plus the checksum turn a false hit into a rejection instead of a misread.
- Boundary: the blob is an **index, never the authority**. `vinePluginAbi()` and `vinePluginQuery()` stay the entry points, no plugin is rebuilt for the blob to appear, and the ABI revision is unchanged. At load the manager asks the library again and reports a disagreement with the library winning, the rule an `installed.d` registration already follows (§2.7). Metadata that is computed rather than declared (a fixture proving its private dependency) uses `VN_DECLARE_PLUGIN_DYNAMIC` and keeps the old discovery path. The blob says nothing about hosts: it lists a plugin, it does not decide that a host may run it - a whole-plugin host gate stays rejected (2.4 / D11).

### 2.9 A plugin states the framework release it needs

- What: `PluginInfo::min_framework_version` is a release version (`MAJOR.MINOR.PATCH[-PRERELEASE]`, the `VN_APPFW_VERSION` axis), written by the plugin and carried by the metadata blob. Before a library is loaded the manager compares it with the host's own `VN_APPFW_VERSION`; a host that is older, a floor that is empty, and a floor that is not a version are all refused as `Unavailable` with the reason in `PluginEntry::detail`. `VN_DECLARE_PLUGIN` validates the literal at compile time, so an in-tree plugin cannot ship an unreadable floor.
- Why: the ABI revision only moves on an incompatible change, so an additive API or a fixed behaviour leaves it unchanged. A plugin that needs either then fails at `dlopen` with an unresolved symbol - late, and only after discovery called it fine - or, for a behaviour fix with no new symbol, misbehaves silently. `PluginAbi::framework_version` is the release the plugin was *built against* (a fact, not a requirement) and `PluginInfo::version` is the plugin's own version; neither answers "may this host run it" (G1: one concept, one home; G4: the answer does not depend on an unwritten convention; G11: the failure is reported before the plugin runs).
- Boundary: the floor is a **release** gate, not an ABI gate - an ABI bump does not satisfy it and a new floor does not move the ABI; both are asked, in that order. It is decided from the blob whenever one is readable (no mapping, §2.8) and from the mapped library otherwise, and the library wins when the two disagree. The refusal is the same `Unavailable` row the ABI check produces: the file is listed under its stem, claims no plugin name, and therefore cannot shadow a working copy in a lower-precedence root. A host whose own version is not a version (`VN_APPFW_VERSION` undefined, the value "unknown") cannot judge: it warns once and admits the plugin, because refusing every plugin would be the worse failure. The floor is declared, not derived (`D16` / `ADR-2026-11-30-a-plugin-states-the-framework-release-it-needs.md`).

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Discovery | scan + read metadata, no instantiation | landed |
| F2 | Loading | create the instance, run the three stages, register commands | landed |
| F3 | Disable / skip | persisted preference / in-process hard switch; still listed | landed |
| F4 | Unloading | `unload()` in reverse dependency order; no `dlclose` | landed |
| F5 | Config / data directory | `<data>/<org>/<app>/...`; one directory per plugin | landed |
| F6 | Install / registration | `installed.d/<id>.plugin`; BuiltIn / User / AllUsers | landed |
| F7 | Metadata / icon | email / repo / icon (inline SVG) | landed |
| F8 | Manager dialog | list / details / disable / install | landed |
| F9 | Rescan | walk the locations again without creating an instance | landed |
| F10 | Private dependency directory | a plugin's own files live in `<root>/<short_name>/`, reached without the process search path | landed |
| F11 | Framework floor | the plugin states the framework release it needs; the host refuses it before loading | landed |

### 3.1.1 F1 Discovery

- **Behaviour**: scan the BuiltIn / User / AllUsers directories. For each library, read its metadata blob from the file (2.8): that answers `PluginInfo` and the ABI revision without mapping the module. A library with no readable blob is discovered the older way, by loading it and taking `PluginInfo` from `vinePluginQuery()`.
- **Constraints** (C1): discovery instantiates nothing; a library whose ABI does not match never has its metadata read, and is listed as `Unavailable` with the diagnostic (it claims no plugin name).
- **Requirements** (R1): a name is discovered once, BuiltIn > User > AllUsers.
- **Acceptance** (T1, T13): `PluginLifecycleTest`'s discovery / dedup cases; `PluginMetadataBlobTest` for the blob path.
- **Caveat** (N1, N15): a library rejected by the ABI check is locatable only through the log; the blob only *lists* a plugin, it never authorizes loading one.

### 3.1.2 F2 Loading

- **Behaviour**: `loadAll()` resolves dependencies; `load(name)` loads explicitly, does not hold a dependency back and logs a warning. A bare name is answered by discovery - the locations are walked into a local list (so the cached listing is untouched) and the name's winner is loaded, so an explicit load runs the copy `loadAll()` would run; a path argument is taken as given. An unknown name is logged and answers `nullptr`. The planned set runs as two batches: the required batch is every `PluginScope::BuiltIn` plugin together with its dependency closure, the optional batch the installed (registered) plugins. A required-batch failure (instantiate/lifecycle failure, a missing/unusable/cross-domain dependency of a built-in plugin, or an `Unavailable` library in the application's roots) is recorded in `requiredLoadFailure()`; a failure already known from the scan or the plan stops the pass before any plugin is instantiated and the optional batch is not attempted. An optional-batch failure is logged and rolled back while the required batch stays loaded. Both batches report into one progress stage of the planned set (the bar does not reset between them). Calling it fatal is the boot's job (`Application::loadPluginsAtBoot()` throws; `failStartup()` runs), not the manager's.
- **Constraints** (C2): the hooks are `Task<void>` and every exit says `co_return;`; `load()` creates widgets, views and native windows and must run on the application thread.
- **Requirements** (R2): a disabled or skipped plugin is never instantiated; a load failure is classified as `disabled dependency` / `skipped by the host` / `missing dependency`; a dependency withdrawn by policy (disabled, skipped, denied) is not a required failure, a missing/unusable/cross-domain one is; `requiredLoadFailure()` is cleared at the start of every load pass
- **Acceptance** (T2): `PluginLifecycleTest.DisabledDependencyBlocksDependents` and friends; `HeadlessBootTest.ABuiltInPluginFailureFailsTheBoot`, `ARequiredPluginLeftOutByThePlanFailsTheBootBeforeAnythingLoads`, `AFailedRequiredLoadIsClearedByTheNextPass`, `AnInstalledPluginFailureKeepsTheBootRunning`
- **Caveat** (N2): `loadAll()` refuses a cycle; an explicit `load()` can build one, and unloading then falls back to the caller's order.

### 3.1.3 F3 Disable / skip

- **Behaviour**: `setPluginEnabled()` writes the every-product `plugins.disabled` preference and `setPluginEnabledForProduct()` the `plugins.disabled.<product_id>` one; `setSkipList()` is the in-process hard switch. Both preferences record DISABLED names and the decision step takes their union, so a shared plugin can be left out of one product while the others keep loading it.
- **Constraints** (C3): disabling takes effect on the next start; skipping is not persisted and disappears with the process; the product-scoped door is refused without a product id, for a BuiltIn plugin, and for an enable the every-product key overrides.
- **Requirements** (R3): a skipped or disabled plugin still appears in `pluginEntries()`, carrying `state` (`SkippedByHost` / `DisabledByUser` / `DisabledByPolicy`) and its reason in `detail`, naming the scope for `DisabledByUser`.
- **Acceptance** (T3): `DisableIsPersistedInConfig`, `SkippedPluginStaysVisibleAndIsNeverInstantiated`, `ProductDisableIsPersistedApartFromTheSharedPreference`, `ProductDisableNamesItsScopeInTheListing`.
- **Caveat** (N3): a BuiltIn plugin cannot be disabled or uninstalled; the dialog does not show a button it cannot honour, and the button it does show writes this product's preference.

### 3.1.4 F4 Unloading

- **Behaviour**: `unloadAll()` calls `unload()` in reverse dependency order; idempotent.
- **Constraints** (C4): the list is taken before `unload()` is called; one exception does not affect the rest.
- **Requirements** (R4): `unload()` releases the plugin's own resources only and never undoes host registrations.
- **Acceptance** (T4): `UnloadOrderIsReverseDependencyOrder`, `UnloadOrderTerminatesOnACycle`.
- **Caveat** (N4): no `dlclose`; the plugin code stays mapped.

### 3.1.5 F5 Config / data directory

- **Behaviour**: `Application` derives `<user data>/<org>/<app>/{config,logs,plugin-data,plugins,installed.d}`: `plugin-data` holds the files a plugin owns, `plugins` the bundles installed for this user, `installed.d` the registrations that index them.
- **Constraints** (C5): platform differences are all handled by Qt; there is no intermediate `appdata` level.
- **Requirements** (R5): persistence is on by default; `persist_config = false` reads and writes nothing; an explicit `config_file` wins.
- **Acceptance** (T5): `DefaultDataDirectoryLayout`, `ConfigFileRoundTripPersistsDisabledPlugins`.
- **Caveat** (N5): `ensureDataDirectory()` creates `<data>/plugin-data/<name>` lazily; unloading, disabling or uninstalling never deletes it.

### 3.1.6 F6 Install / registration

- **Behaviour**: install copies one plugin (the module and the private directory beside it) into the bundle `<install root>/<id>/` and writes `installed.d/<id>.plugin` pointing at that directory; uninstall removes the registration and, while it points at a directory inside the same install root, the bundle. Both answer an outcome: `PluginInstallResult` (`isInstalled()`, `id()`, `refusal()`, `reason()`) and `PluginUninstallResult` (`isRemoved()`, `refusal()`, `reason()`), so a caller distinguishes a non-writable root (`RootNotWritable`), a mapped bundle (`BundleBusy`), a location that is not one plugin (`NotOnePlugin`) and a write failure instead of guessing. `installPlugin()` takes the domain: `Shared` uses `<data>/plugins`, `Product` uses `<data>/products/<product_id>/plugins` and is refused without a product id. A registration read from disk still accepts a library file or a directory of libraries, so an installer may hand-write one.
- **Constraints** (C6, C12): identity is whatever the library's `PluginInfo` says and the id is only a file name; the registration is written after the bundle is in place, both written to a temporary name and renamed; the domain is the root, not a key in the file.
- **Requirements** (R6, R11): one install carries one plugin - a location with no plugin library, or with more than one, is refused; reinstalling replaces the bundle under the same id; same name with a different uuid, different names with the same uuid, and a registration file that disagrees with the library are warnings only (the library wins); the plugin's data directory is never deleted.
- **Acceptance** (T6): `InstallWritesRegistrationFile`, `InstallIdFollowsTheNameOrTheStem`, `HandWrittenRegistrationCanDisableForAllUsers`.
- **Caveat** (N6): AllUsers needs a writable system directory; for an ordinary user the failure is reported with "current user only" as the suggested alternative.

### 3.1.7 F7 Metadata / icon

- **Behaviour**: `PluginInfo` carries `email` / `repo` / `icon`; the icon is inline SVG source.
- **Constraints** (C7): `PluginInfo` must stay Qt-free; an SVG cannot be inlined into a macro argument (its commas would split the arguments).
- **Requirements** (R7): an invalid SVG falls back to the default icon, decided by `QSvgRenderer::isValid()`.
- **Acceptance** (T7): `ManagerDialogShowsMetadataAndIcons`.
- **Caveat** (N7): the argument count of `VN_DECLARE_PLUGIN` changed, so every plugin must be recompiled.

### 3.1.8 F8 Manager dialog

- **Behaviour**: the left column filters / lists / loads / installs; the right column shows the details (a `QScrollArea`). Refresh walks the locations again (`rescan()`) before rebuilding the list, so a registration file that appeared or disappeared is visible without a restart; installing offers a library picker and a directory picker, because one native dialog cannot return both.
- **Constraints** (C8): no disable button for a BuiltIn or skipped plugin; an unavailable row is greyed out.
- **Requirements** (R8): the details show icon / email / repo / dependencies / state.
- **Acceptance** (T8): `ManagerDialogListsDisabledPlugins`, `ManagerDialogHidesToggleWhenItCannotTakeEffect`.
- **Caveat** (N8): the dialog reads and manipulates metadata only; it never loads plugin code itself, and Refresh never loads anything either.

### 3.1.9 F9 Rescan

- **Behaviour**: `rescan()` runs the discovery half of a load - walk the application directory and every registration, read each plugin's metadata - and creates no instance, runs no lifecycle and touches no registration. `pluginEntries()` reports a loaded plugin even when no location provides it any more (an explicit `load()` by path), because the instance is still running.
- **Constraints** (C9): a scan clears and refills the discovery list; the loaded list is untouched, so a scan never unloads anything.
- **Requirements** (R9): a plugin installed or removed while the process runs is visible after one rescan, still unloaded (`state` is not `Loaded`) until the next `loadAll()`.
- **Acceptance** (T9): `RescanFindsANewRegistrationWithoutALoad`, `PluginEntriesKeepAnExplicitlyLoadedPluginAfterARescan`.
- **Caveat** (N16): a rescan reads every module file in the plugin locations to find its metadata blob (bounded at 64 MiB per file, §2.8) and maps only the modules that carry none, so it is not free; it must not run while a load pass owns the batch (it refuses and logs, like a nested `loadAll()`).

### 3.1.10 F10 Private dependency directory

- **Behaviour**: `vn_add_plugin` owns the rule. It derives the plugin's private libraries from the link closure (SHARED/MODULE targets built in this tree, not in the framework export set, not marked `VN_HOST_SHIPPED`), adds the ones named by `PRIVATE_TARGETS` and the data files named by `PRIVATE_FILES`, copies them into `<plugin root>/<short_name>/` in the build tree (`POST_BUILD`) and installs them into the same relative path. The explicit list answers the same question the closure does, so it is checked the same way: a target in the framework export set or marked `VN_HOST_SHIPPED`, an imported target, and one that is not SHARED/MODULE are refused instead of copied. The module's RPATH gains `$ORIGIN/<short_name>`.
- **Constraints** (C12): a plugin root is scanned one level deep and only regular files with the plugin extension are plugins; `<root>/<short_name>/` is that plugin's private area and is never a discovery input. The module never moves into it.
- **Requirements** (R10): a private file resolves without the process's library search path - ELF through the module's own RPATH, Windows through `AddDllDirectory` on `<module dir>/<stem>` - so an installed plugin works from a directory no other library knows about.
- **Acceptance** (T11): `vntest_cli_product_plugin` (the fixture loads only when `libcli_private_dep` resolves from `plugins/vine/vntest/cli_product_fixture/`, and that library exists nowhere else in the tree).
- **Caveat** (N5): a shared private library is duplicated per plugin on purpose (two plugins may need different versions); the cost is its size per plugin, paid for isolation.

### 3.1.11 F11 Framework floor

- **Behaviour**: `PluginInfo::min_framework_version` is a release version; before a library is loaded the manager compares it with the host's `VN_APPFW_VERSION` and reports `Unavailable` with the reason when the host is older.
- **Constraints** (C13): every plugin declares it; the literal is validated at compile time; an empty or unreadable value is refused.
- **Requirements** (R12): the blob path and the mapped path give the same answer, and the decision happens before the instance exists.
- **Acceptance** (T15): `PluginMetadataBlobTest.AFutureFrameworkBlobIsRefusedWithoutLoadingTheModule` (the fixture aborts when mapped), `AModuleWithoutABlobIsRefusedByItsFrameworkFloor`, and `PluginFrameworkVersionTest` for the grammar and SemVer precedence.
- **Caveats** (N17, 6.7): a release gate, not an ABI gate.

## 4. Public Interface

### 4.1 `Plugin` / `PluginInfo`

| Interface | Contract | Note |
| --- | --- | --- |
| `preLoad()` / `load()` / `postLoad()` / `unload()` | `Task<void>` lifecycle hooks | every exit says `co_return;` |
| `PluginInfo` | uuid / name / display_name / version / min_framework_version / description / vendor / email / repo / icon / dependencies | Qt-free |
| `VN_DECLARE_PLUGIN` | declares the metadata and the framework floor | an argument-count change needs a recompile (15u added the floor) |
| `PluginLoadContext::registerConfigItem()` | a config item owned by the plugin | the owner is an argument, not a tag |
| `PluginLoadContext::registerCommand()` | a command owned by the plugin | sets the owner tag around that one call (§2.5) |

### 4.2 `PluginManager`

| Interface | Contract | Note |
| --- | --- | --- |
| `rescan()` / `pluginEntries()` | scan / list | instantiates nothing; the list also reports a loaded plugin no location provides; each row carries one `PluginState` |
| `load(name)` / `loadAll()` / `loadAllAsync()` | loading | dependency resolution / classification; `load()` returns a borrowed `rptr<Plugin>`; `loadAll*` runs the required (BuiltIn + closure) and optional (installed) batches and answers whether everything loaded |
| `requiredLoadFailure()` | why the last load pass could not load a required plugin | empty when none failed; cleared per pass, fails fast when known from the scan or plan; the boot refuses to start on it (`Application::loadPluginsAtBoot()` throws to `failStartup()`) |
| `unloadAll()` | unload in reverse dependency order | idempotent |
| `setPluginEnabled()` / `isPluginEnabled(name, library)` | user preference for every product | takes effect on the next start; the library argument lets a location-keyed policy apply, and the location is decided by that file (2.1), so the answer is the one `load()` takes for it |
| `setPluginEnabledForProduct()` / `productDisabledConfigKey(product_id)` | the same preference narrowed to this process's product | writes `plugins.disabled.<product_id>`; refused without a product id, for a BuiltIn plugin, and for an enable the every-product key overrides |
| `setSkipList()` / `isSkipped()` | in-process hard switch | wins over everything |
| `setProductId()` / `productId()` / `productPluginDirectory()` | product domain | the id names the product root; empty scans only the shared domain |
| `pluginStateName()` / `pluginDomainName()` / `pluginScopeName()` | the stable machine names of a plugin's state, domain and scope | one spelling per fact, never translated; a listing or a command row reads them instead of copying the words |
| `installPlugin(path, scope, domain)` / `uninstallPlugin(id, scope, domain)` | one plugin per install: copies the module and its private directory into `<install root>/<id>/` and writes the registration; uninstall removes the registration and that bundle | BuiltIn is refused; a product install needs a product id; the plugin's data directory is never touched |

### 4.3 `Application` (the plugin directories)

| Interface | Contract | Note |
| --- | --- | --- |
| `pluginInstallDirectory()` | `<data>/plugins`, the bundle root of the shared domain | a bundle is reached through its registration, never by scanning here (C12) |
| `pluginRegistrationDirectory()` / `allUsersPluginRegistrationDirectories()` | the roots that hold `<id>.plugin` | per-user first, then the system roots |
| `pluginDataDirectory()` | `<data>/plugin-data`, one directory per plugin name | created lazily; survives uninstall (N9) |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | Discovery instantiates nothing; a library with a mismatched ABI never has its metadata read (listed as `Unavailable`). |
| C2 | The hooks are `Task<void>`; every exit says `co_return;`; loading happens on the application thread. |
| C3 | Disabling takes effect on the next start; skipping is not persisted. |
| C4 | The list is taken before `unload()`; one exception does not affect the rest. |
| C5 | Platform paths are settled by Qt; no `appdata` level in between. |
| C6 | Identity is whatever the library's `PluginInfo` says; the registration file is written to a temporary name and renamed. |
| C7 | `PluginInfo` is Qt-free; an SVG goes into a constant before it is passed to the macro. |
| C8 | No disable button for a BuiltIn, skipped, shadowed or unavailable plugin. |
| C9 | A scan clears and refills the discovery list; the loaded list is untouched, so a scan never unloads. |
| C10 | A command registered inside a lifecycle hook goes through `PluginLoadContext::registerCommand()`; the manager holds no owner tag across a suspension. |
| C11 | One manager per process: the locations and the skip list are process-wide, the owned state is per instance. |
| C12 | A plugin root is scanned one level deep, regular files with the plugin extension only; `<root>/<short_name>/` is that plugin's private area, never a discovery input; an installed bundle is reached through its `installed.d` registration, never by scanning the install root. |
| C13 | Every plugin declares `PluginInfo::min_framework_version`; `VN_DECLARE_PLUGIN` checks the literal at compile time, and an empty or unreadable value is refused at load. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | A name is discovered once: BuiltIn > User > AllUsers, then Product > Shared within that scope; the loser is `Shadowed`. |
| R2 | A disabled or skipped plugin is never instantiated; a dependency failure is classified. |
| R3 | A skipped, disabled, shadowed or unavailable plugin still appears in `pluginEntries()`. |
| R4 | `unload()` releases the plugin's own resources only. |
| R5 | Persistence is on by default; `persist_config=false` reads and writes nothing. |
| R6 | An identity conflict is a warning only; the library wins. |
| R7 | An invalid SVG falls back to the default icon. |
| R8 | The details show icon / email / repo / dependencies / state. |
| R9 | A plugin installed or removed while the process runs is visible after one `rescan()`, still unloaded until the next `loadAll()`. |
| R10 | A plugin's private files resolve through the module's own RPATH (ELF) or `AddDllDirectory` (Windows), never through the process's library search path. |
| R11 | One install carries one plugin: the id, the bundle and the registration are one-to-one, and reinstalling replaces the bundle instead of adding a second copy. |
| R12 | The blob path and the mapped path give one answer: a plugin whose declared floor this host does not meet is `Unavailable` with a detail naming both versions, whether or not the module carries a blob. |
| R13 | The user's preference has two scopes and both record disabled names: the effective answer is `plugins.disabled` ∪ `plugins.disabled.<product_id>`, so a product narrows what it loads and never widens it. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | Unloading is de-initialisation; no `dlclose`. |
| N2 | A disabled plugin is not a satisfiable dependency; neither is a skipped one, and a shared plugin cannot depend on a product-domain provider. |
| N3 | `loadAll()` refuses a cycle; an explicit `load()` can build one, and unloading then falls back to the caller's order. |
| N4 | A plugin's data directory is keyed by plugin name, not by library path. |
| N5 | A private shared library is duplicated per plugin: isolation wins over deduplication until a plugin's size proves otherwise. |
| N8 | Uninstall deletes the registration and the bundle only; a registration that points outside the install root is removed on its own and its files are left where they are. |
| N9 | A plugin's data directory outlives its bundle: user data is not removed when the plugin is uninstalled, disabled or rebuilt. |
| N15 | The metadata blob never authorizes anything: it lists a plugin without loading it, and the library's own answer wins whenever the two disagree. |
| N16 | A rescan reads each module file to find its metadata blob and maps only the modules without one: discovery is not free, and it never runs during a load pass. |
| N17 | The floor is a release gate, not an ABI gate: the ABI revision is still the only thing that decides whether `PluginInfo` may be read. |

## 6. Caveats and Traps

### 6.1 A comma inside an SVG icon

- How it fails: the commas inside the SVG split the arguments of `VN_DECLARE_PLUGIN`.
- How to detect it: a compile error, or a garbled icon.
- How to prevent it: put the SVG in a `constexpr const char8_t*` constant first, then pass the constant.

### 6.2 Unload order

- How it fails: walking the load list backwards unloads the depended-on `parent` first.
- How to detect it: the synthetic set in `UnloadOrderIsReverseDependencyOrder`.
- How to prevent it: use the pure `unloadOrder()` function and never look at a position in the list.

### 6.3 A command registered from a hook

- How it fails: the command ends up with an empty owner (attributed to no plugin), or - with an owner tag held across the hook - with the paused plugin's name while another part of the boot registered it.
- How to detect it: `PluginManager::commandInfosForPlugin()` does not list it, or lists it under the wrong plugin; the plugin manager dialog's Commands tab shows the same answer.
- How to prevent it: register through `PluginLoadContext::registerCommand()`; never call `CommandManager::registerCommand()` directly from a lifecycle hook.

### 6.4 A private dependency that is only present on the build machine

- How it fails: the plugin works from the build tree, where the library still sits in `lib/`, and stops loading once it is packaged or installed elsewhere; its metadata cannot even be read, so the listing shows it unavailable.
- How to detect it: `vntest-cli --list-plugins` shows the fixture not `loaded`; `ldd <module>` on ELF reports "not found"; the plugin's own `PluginInfo` never reaches the host.
- How to prevent it: link a private library from the plugin's own build and let `vn_add_plugin` deploy it (`PRIVATE_TARGETS` / `PRIVATE_FILES` for what the link closure cannot name), and mark a product-shipped library `VN_HOST_SHIPPED` so it is not copied. Never deploy a framework library or a host-shipped product library: the helper refuses a framework-exported target and a `VN_HOST_SHIPPED` one in the automatic closure and in `PRIVATE_TARGETS` alike.

### 6.5 Reinstalling a plugin whose module is still mapped

- How it fails: the swap moves the existing bundle aside before the staged one takes its place, and Windows refuses to rename a directory that holds a mapped DLL. The install fails with "the existing bundle cannot be moved aside ... is the plugin still loaded?", which is the whole point - deleting the old bundle first would have destroyed a working install and then failed to put the new one in place.
- How to detect it: the log line names the bundle and the reason; the previous install is still there and still registered, so the plugin keeps working with its old files.
- How to prevent it: install from the restart path - an install takes effect at the next start anyway - or unload the plugin before installing over it. Do not retry in a loop: the mapping does not go away on its own.

### 6.6 The metadata blob is stale, absent or damaged

- How it fails: a module whose metadata blob disagrees with the library is listed with the blob's facts until it is loaded; a module with no readable blob (an older or third-party build, `strip`, a packer) runs its static initializers during discovery, which is the case 2.8 exists for; a damaged blob (a truncated copy, a foreign file claiming the magic) is ignored rather than decoded.
- How to detect it: the listing shows the blob's values and the load log warns `its metadata blob disagrees with the library; the library wins`; a plugin that only appears after being loaded (or that aborts a console host during listing) carries no blob; `grep -c VINEPLUGINFO <module>` answers whether one was emitted at all.
- How to prevent it: declare the metadata as literals and use `VN_DECLARE_PLUGIN` (which emits the blob); a plugin whose metadata must be computed uses `VN_DECLARE_PLUGIN_DYNAMIC` and is discovered the old way; do not strip or pack a module that is meant to be discoverable without loading it.

### 6.7 A plugin that reads a newer header but declares an old floor

- How it fails: the plugin links a symbol the host does not export, so discovery (from the blob) says it is fine and the failure surfaces at `dlopen` as an unresolved symbol; a plugin that relies only on newer *behaviour*, with no new symbol, runs and misbehaves.
- How to detect it: the load log reports the unresolved symbol and the plugin stays `Discovered` instead of becoming `Loaded`; the manager lists the floor that was declared.
- How to prevent it: declare the release that introduced what the plugin uses - not the plugin's own version, and not the release it was built with when that is newer than what it needs. Bumping `VN_APPFW_PLUGIN_ABI_VERSION` is not a substitute; it only moves on an incompatible change.

## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | Run-time hot unload | Disable / skip / dependency / command-registration complexity far outweighs the benefit. | — |
| D2 | `dlclose` the plugin library | Static factories, meta-objects and vtables are referenced by the host for the rest of the process. | — |
| D3 | Host-side registration rollback | The manager is destroyed right after shutdown, so a rollback protects nothing. | — |
| D4 | `QIcon` or a file path as the plugin icon | It would couple a Qt version into the ABI. | — |
| D5 | Register the path and leave the files where the user put them | The source is the user's copy, so a moved, deleted or unplugged source breaks the install on the next start, and uninstall cannot delete what it does not own without a second rule about which files are the plugin's. The application's own directory is not where a third-party plugin belongs, either (2.7). | — |
| D6 | Keep the command-registration owner set for the whole hook | A suspended hook is not a boundary the main thread respects: the synchronous door pumps, so a delivered callable's registration would inherit the paused plugin's name (G4 - the rule would depend on a timing convention nobody can see). | `ADR-2026-11-18-plugin-command-attribution.md` |
| D7 | Pass the owner with every registration call | It changes the command-registration ABI and every call site to model a fact the context already knows; the context-level call stamps the same tag around one call (G8). | `ADR-2026-11-18-plugin-command-attribution.md` |
| D8 | Let a plugin carry its own copy of the framework | A second `vn::Appfw` / `vn::Graphics` beside a plugin wins over the host's copy (Windows searches the module's directory first; ELF resolves against the loaded SONAME only while that one is loaded) and the process ends up with two command registries and two plugin managers. `vn_add_plugin` refuses framework-exported targets for that reason. | — |
| D9 | Discover recursively so a plugin can live in its own directory | Identity, shadowing, path-keyed policy and uninstall are all keyed on the library file; recursion would also turn a plugin's private `.so` into a plugin. The directory solves the collision without moving the identity. | — |
| D10 | Put a manifest file inside the bundle that repeats name / uuid / flags | The identity is the library's `PluginInfo` (C6) and the registration is the index, so a third statement of the same facts adds a precedence rule between three copies and buys nothing - discovery reads the library anyway. Should a self-describing bundle be needed, it must reuse the registration's keys and parser, so the two cannot disagree. | — |
| D11 | Keep a product's content plugins in `src/plugins/` and let each state `PRODUCT <id>` | The domain is then a string in a directory that does not own the plugin, and no build call can compare it with the product's own id; the source tree can say the ownership instead (`src/apps/<id>/plugins/`, `appfw-app-hosts.md` §2.16) (G1, G12). | `ADR-2026-11-30-a-products-plugins-live-in-its-directory.md` |
| D12 | A sidecar metadata file (`<module>.json`) generated at build time | A second statement of the same identity beside the module: it has to be generated, copied by install, and it goes stale when the module is replaced - the rule "one fact, one home" (G1) that the product id was just made to obey. Generating it by `dlopen`ing the fresh module also breaks cross-compilation. | `ADR-2026-11-30-metadata-is-read-from-the-module-file.md` |
| D13 | Parse the container (ELF / PE / Mach-O) to find a named metadata section | Same result as the bounded magic scan, at the price of three container parsers and a section-name rule per format; `strip`/packers remain the same risk. | `ADR-2026-11-30-metadata-is-read-from-the-module-file.md` |
| D14 | Declare the metadata in CMake and generate both the header and the sidecar from it | One source, but it moves a plugin's identity out of its own code into a build script, adds build-order coupling for every plugin (including out-of-tree ones) and buys nothing the macro cannot do. | `ADR-2026-11-30-metadata-is-read-from-the-module-file.md` |
| D15 | Let a registration decide a library's location, so `load()` would obey an `enabled = false` file that indexes a shipped plugin | It contradicts the documented order (BuiltIn before registration policy) and makes one file's treatment depend on the call that reaches it: a registration would silently remove a shipped plugin's protection while `loadAll()` still loads it (2.1). | `ADR-2026-11-30-a-plugins-location-is-decided-by-the-file.md` |
| D16 | Derive the floor from `PluginAbi::framework_version` (require host >= the release the plugin was built with) | It forbids a 1.2-built plugin that uses only 1.0 APIs from running on 1.0, and it states the build fact instead of the need - two different questions; a declared floor can be lower and is the author's answer (G1, G4). | `ADR-2026-11-30-a-plugin-states-the-framework-release-it-needs.md` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | discovery / dedup / source priority | `PluginLifecycleTest` |
| T2 | dependency / disabled / skipped load classification | `DisabledDependencyBlocksDependents` and friends |
| T3 | disable persistence / skip visibility | `DisableIsPersistedInConfig`, `SkippedPluginStaysVisibleAndIsNeverInstantiated` |
| T4 | unload order / cycle | `UnloadOrderIsReverseDependencyOrder`, `UnloadOrderTerminatesOnACycle` |
| T5 | directory layout / config round trip | `DefaultDataDirectoryLayout`, `ConfigFileRoundTripPersistsDisabledPlugins` |
| T6 | install / registration | `InstallWritesRegistrationFile`, `InstallIdFollowsTheNameOrTheStem`, `HandWrittenRegistrationCanDisableForAllUsers` |
| T7 | metadata / icon / dialog | `ManagerDialogShowsMetadataAndIcons` |
| T8 | command attribution from a hook | `DisabledPluginIsListedWithMetadataButNotLoaded` (the `test_runtime_hello` case) |
| T9 | rescan / location-keyed policy | `RescanFindsANewRegistrationWithoutALoad`, `PluginEntriesKeepAnExplicitlyLoadedPluginAfterARescan`, `PathKeyedRegistrationBlocksAnExplicitLoad` |
| T10 | product root / precedence / cross-domain dependencies | `ProductRootIsScannedOnlyByItsOwnProduct`, `ProductRegistrationLivesInItsOwnRootAndShadowsTheSharedCopy`, `SharedPluginIsBlockedByAProductOnlyDependency`, `ProductPluginMayDependOnASharedPlugin` |
| T11 | private dependency directory | `vntest_cli_product_plugin` (`ProductPluginDeploys.cmake`): the fixture stays unloadable without `vntest/cli_product_fixture/libcli_private_dep`, and that file exists nowhere else in the tree |
| T12 | install bundle / uninstall boundary | `InstallWritesRegistrationFile` (the bundle is a copy, the source stays, a reinstall replaces the bundle whole and leaves no `.installing` / `.previous` directory behind, uninstall removes both, a location with no plugin or with two is refused), `ProductRegistrationLivesInItsOwnRootAndShadowsTheSharedCopy` (one bundle per domain), `InstalledLocationIsDiscoveredAndDeduplicated` (a hand-written registration supplies the second copy) |
| T13 | metadata is read from the module file, never by running it | `PluginMetadataBlobTest`: a fixture whose static initializer aborts is listed and the process stays alive (`DiscoveryNeverRunsAPluginsStaticInitializer`); a blob declaring ABI 999 is refused as `Unavailable` without mapping the module (`AnIncompatibleBlobIsRefusedWithoutLoadingTheModule`); the blob decodes the declared fields (`TheBlobDecodesTheDeclaredFields`); a module whose blob was damaged still gets discovered (`AModuleWithoutAReadableBlobIsDiscoveredByLoadingIt`) |
| T14 | a library's location is decided by the file, and every question about it agrees | `ABuiltInCopyCannotBeDisabledByARegistration`: a registration naming a library inside the built-in root reports `enabled = false`, `isPluginEnabled(name, library)` still answers true and `load()` still returns the instance, as `loadAll()` would; `PathKeyedRegistrationBlocksAnExplicitLoad` keeps a location-keyed registration outside the own roots blocking an explicit `load()` |
| T15 | the declared floor is refused from the blob without mapping, and from the mapped library before instantiation | `PluginMetadataBlobTest.AFutureFrameworkBlobIsRefusedWithoutLoadingTheModule` (its fixture aborts when mapped, so mapping would fail the suite), `AModuleWithoutABlobIsRefusedByItsFrameworkFloor`; `PluginFrameworkVersionTest` pins the grammar and the SemVer precedence chain |
| T16 | a bare name loads the copy discovery picked | `PluginLifecycleTest.ExplicitLoadByNameUsesTheDiscoveryWinner`: `test_plugin` lives only in the product root, so `load("test_plugin")` returns the instance and the listing still reports the winner's path; an unknown name answers `nullptr` |
| T17 | the per-product preference is a second scope of one record, and only narrows | `PluginLifecycleTest.ProductDisableIsPersistedApartFromTheSharedPreference`: the product key changes and `plugins.disabled` does not, another product's key is ignored here, enabling returns false once the every-product key names it; `ProductDisableNamesItsScopeInTheListing` pins the `detail` wording for each scope |

## 9. Status and Evolution

### 9.1 Current status

Discovery, loading, disabling, skipping and unloading, the configuration and data directories, installation registration, metadata and icons, and the manager dialog are all in place.

Compatibility is answered in two steps: the ABI handshake decides whether this host may read the plugin's metadata, and the plugin's declared framework release (`PluginInfo::min_framework_version`) decides whether this host may run it. Both refusals are `Unavailable` with the reason, and both are decided from the metadata blob without mapping the module (§2.8, §2.9).

A plugin's own vocabulary lives in its owner's namespace, never in the framework SDK's: the plugins the framework
ships declare `vn::app_shell` and `vn::test_plugin`, a product's plugin lives under the product's root
(`meshstudio::ModelDocument`), and the test harness's sample plugins keep `vn::demo`. `vn::appfw` holds only the SDK
vocabulary a plugin derives from (`Plugin`, `Command`, `PluginLoadContext`, `gui::*`), so a reader can tell the
plugin's classes from the framework's by the namespace alone (`G1`; a package names its own targets,
`ADR-2026-12-04-a-package-names-its-own-targets`). The entry points `VN_DECLARE_PLUGIN` defines stay at **global
scope** with the class named in full, because the macro also defines the module's command queue inside
`vn::appfw::detail` and a namespace can only be reopened from an enclosing one.

### 9.2 Known gaps / backlog

- Open items with their triggers: `../backlog/appfw-plugins.md` (none today).

### 9.3 Compatibility / migration

Installation is a bundle now: `<data>/plugins/<id>/` holds the module and the private directory beside it, `installed.d/<id>.plugin` names that directory, and the per-plugin data directory moved from `<data>/plugins/<name>` to `<data>/plugin-data/<name>`. The registration format did not change, so a registration written by an earlier version (pointing at a library file or at a directory of libraries) keeps working; the files a plugin had written under the old data path are not migrated, and the plugin's data directory is recreated lazily.

`VN_APPFW_PLUGIN_ABI_VERSION` is **39u**. 39u gives every public enum an explicit underlying type: the GUI vocabulary (`DockAreas` / `DockFeatures` / `RibbonTabPolicy` / `BackstagePagePolicy` are `uint32` flag masks; `StartupPosition` / `WindowState` / `PlacementWhere` / the ribbon style enums are `uint8`), `Theme`, `SurfaceState`, `ConsoleMessageType`, `ConsoleInputKind`, `InputBox::Kind`, `ConfigItemType`, `StandardCategory` / `StandardGroup` and `PluginScope`. `PluginEntry::scope` and every public value that stores one shrink, so every plugin is rebuilt. 38u makes two names state their subject: `ConfigRegistry::getOrAddCategory()` / `ConfigCategory::getOrAddGroup()` became `ensureCategory()` / `ensureGroup()` (an ensure-exists command is not an accessor), and `PluginManager::count()` / `names()` / `plugins()` became `loadedCount()` / `loadedNames()` / `loadedPlugins()` - the loaded set beside `pluginEntries()`'s discovered set. The symbols change, so every plugin is rebuilt. 37u gives installing and removing a plugin an outcome instead of an empty string / a bool: `installPlugin()` returns `PluginInstallResult` (`id()`, `refusal()`, `reason()`, `isInstalled()`) and `uninstallPlugin()` returns `PluginUninstallResult` (`refusal()`, `reason()`, `isRemoved()`), so a dialog tells "the root is not writable" from "the location holds no plugin" instead of guessing. The return types cross by value, so every plugin is rebuilt. 36u names the user prompts for what they do: `UserIO`'s `getStringAsync` / `getIntAsync` / `getDoubleAsync` / `getPoint3dAsync` / `getFileAsync` / `getFilesAsync` / `getDirAsync` / `getDirsAsync` became `askStringAsync` / `askIntAsync` / `askDoubleAsync` / `askPoint3dAsync` / `askFileAsync` / `askFilesAsync` / `askDirectoryAsync` / `askDirectoriesAsync`, and `DirReadOptions` became `DirectoryReadOptions`; a member that asks the user is a command and takes a verb, while `get*` stays for a cheap accessor. The virtual names change, so every plugin is rebuilt. 35u makes a command declaration one spelling: `CommandFlags` lost `NeedsDocument` / `NeedsView` and gained `TopLevelOnly` (`1 << 5`, the retired bits stay unused), `CommandRequirements` lost `top_level_only`, and `Command::effectiveRequirements()` is gone - the manager, listing cache and default `availability()` read `requirements()` directly. The flag values and the requirements layout cross the boundary, so every plugin is rebuilt. 34u names the object that writes a machine document for what it does: `ICommandOutputFormatter` became `ICommandOutputSerializer` (`format()` → `serialize()`), with `CommandOutputSerializerInfo` and the manager's `registerCommandOutputSerializer()` / `unregisterCommandOutputSerializer()` / `commandOutputSerializer()` / `commandOutputSerializers()` beside it; the format's name (`json`) and its document are unchanged. 33u gives a declared output a shape: `CommandOutput` states a `CommandShape` (a leaf kind, a record of named shapes, or a list of one shape) instead of a bare kind, `CommandValue` gains one sequence alternative that carries a record's fields or a list's items, `CommandResult::outputItems()` is the read of one, and `PluginState` gained one stable spelling (`pluginStateName()`); every declared table and every result crosses the boundary by value, so every plugin is rebuilt (`appfw-command-arguments.md` F15 / §9.3). 32u declares a parameter's value domain (`CommandParameter::constraint`, `appfw-command-constraints.md`). 31u makes `CentralDocumentHost` answer the window it owns and returns a created view as `std::unique_ptr`. 30u adds `CommandParameter::label` / `names_object` and the `CommandParameterDialog::objectNames()` hook. 29u appends `UserIO::readInputAsync(const CommandInputRequest&)` and rebases the dialog onto `gui::CommandInputForm`. 28u stores an availability's reason only, with `isAvailable()` derived. 27u names a close by `DocumentId` (`close(DocumentId)`, `CloseRefusal::NotOpen`). 26u adds `CommandRequirements::top_level_only`. 25u appends `CommandExecutionContext::afterExecution(continuation)`. 24u appends `UserIO::hasPendingInput()` (pure): an entry point that is about
to start a command asks the interaction slot itself rather than "is something running", because a command that merely
runs touches no interaction and the serialization gate decides what may run beside what (`appfw-command-arguments.md`
C9). 23u appends `CommandExecutionContext::executeChild(name, args, portion)`: a
nested child is either a separate TASK (`executeChild(name, args)`, its own host and scale) or a STAGE of the caller
(the new overload, reporting inside a `ProgressRange` carved from the caller's scale - no host of its own, a continuous
bar, no row in the task list), and "one child at a time" is enforced by the context (`appfw-progress.md` 2.8 / 4.1).
22u renames the admission value `CommandContext` to
`CommandAvailabilityContext` (with its export annotation), `CommandContext::documentType()` to `documentTypeId()`,
`makeCommandContext()` to `makeCommandAvailabilityContext()`, and `CommandExecutionContext::context()` to
`admission()`; the manager now returns the exact admission value it evaluated. 21u appends `CommandExecutionContext::progress()` after `executeChild(name, args)`: the manager hands each execution a narrow `OperationProgress` surface, so a command reports into its own host (a background task never writes the bar owner's indicator); `ProgressHost::current()` is renamed `foregroundHost()` in the same source break (`appfw-progress.md` 4.1 / 9.3). 20u makes `gui::View3D` answer `viewer()` + `requestFrame()` instead of `renderControl()` (`appfw-render-view.md`). 19u appends `UserIO::readInputAsync`, adds `CommandParameter::require_existing`, and collapses `OutputFile` into `File` (`appfw-command-arguments.md` §9.3). 18u appends `CommandExecutionContext::executeChild(name, args)` after `arguments()` so the existing virtual slots keep their indices: a parent runs a registered child with typed values or tokens, the child's declaration validates them exactly like any name entry, a malformed invocation answers `InvalidArguments` instead of prompting, and the child reports itself under its own name (`appfw-command-arguments.md` F13); it also appends `Command::outputs()` after `parameterSets()` and gives `CommandResult` the named output values, checked against the declaration before a result leaves the manager (`appfw-command-arguments.md` F15). 17u caches a command's declaration in the console's completion entry: `ConsoleCommandEntry` gains `parameter_sets` (the popup completes options, choice values and File/Directory paths from the same table dispatch validates), and the value type crosses `ConsolePanel::setCommandEntries`, so the layout change alone rebuilds every plugin (`appfw-command-arguments.md` F11). 16u adds the declared command parameter model: `Command` gains the `parameterSets()` virtual (appended after `execute()`), `CommandStatus` gains `InvalidArguments` (appended, so the other values keep their numbers), `CommandArguments` gains the typed value view, and `CommandInfo` gains the cached `parameter_sets`; the layouts are part of the plugin ABI, so every plugin is rebuilt (`appfw-command-arguments.md` §2.1-§2.11). 15u adds `PluginInfo::min_framework_version` and one `VN_DECLARE_PLUGIN` argument (the floor, after the plugin version): the struct's layout is part of the plugin ABI, so every plugin is rebuilt and declares the release it needs (§2.9 / F11). The metadata blob moves to format **2u** because its payload gains the field; the ABI revision inside the blob still decides whether a host reads it at all, and a module without a readable blob is discovered the old way. A plugin declared with `VN_DECLARE_PLUGIN_DYNAMIC` has its floor checked at load instead (its arguments need not be constant expressions).

14u moves the 3D-area ability out of `DocumentView`: the base class loses `renderControl()`, and a view that has a render area derives `gui::View3D`; a command casts the target view to that interface and refuses with `NotApplicable` when the cast fails. 13u removes the view taxonomy: `CommandRequirements` carries `needs_view` instead of `view_kinds`, `CommandTarget` drops `view_kind`, `DocumentView` drops `viewKind()` and `CommandAvailabilityReason` drops `WrongViewKind`; a target's abilities are interfaces it derives, checked by the command against the cast. 12u adds `Application::started()`, the boot's serving beat, appended after `startupEnd()` so earlier virtual slots keep their indices; a command-driven host (the CLI) serves there because the startup progress sink is a foreground `ProgressHost` and the command gate refuses ordinary commands while it is current. `PluginEntry`'s `enabled` / `loaded` / `skipped` are replaced by `state` plus `blocked_by` / `detail`; `PluginEntry` and `PluginRegistration` gain `domain` / `product_id`; `installPlugin()` / `uninstallPlugin()` gain a domain argument (defaulted to `Shared`); `unloadOrder()` reads `state == Loaded`. Every plugin and consumer is rebuilt after a change to `Plugin`, `Command`, `DocumentView` or `Application`'s virtual set; the handshake refuses an old binary.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/Plugin.hpp`
- `src/fw/appfw/sdk/vine/appfw/plugin_export.hpp`
- `src/fw/appfw/sdk/vine/appfw/PluginManager.hpp`
- `src/fw/appfw/src/PluginManager.cpp`
- `src/fw/appfw/src/gui/PluginManagerDialog.cpp`
- `tests/test_gui` (`PluginLifecycleTest`); `tests/test_appfw` (`PluginMetadataBlobTest`), whose `fixtures/PoisonedStaticInitPlugin.cpp` aborts when it is loaded
- `tests/test_appfw` (`PluginFrameworkVersionTest`) for the floor's grammar and SemVer precedence, and the `fixtures/FutureFrameworkPlugin.cpp` / `fixtures/FutureFrameworkDynamicPlugin.cpp` pair that pins both readers of the floor

### 10.2 Documents and ADRs

- `appfw-startup-phases.md`
- `appfw-config.md`
- `ADR-2026-11-30-metadata-is-read-from-the-module-file.md`
- `ADR-2026-11-30-a-plugin-states-the-framework-release-it-needs.md`
- `ADR-2026-11-30-a-plugins-location-is-decided-by-the-file.md`
- `../backlog/`

### 10.3 External material

- `QStandardPaths`'s directory layout.
- `QSvgRenderer`'s SVG validation.
