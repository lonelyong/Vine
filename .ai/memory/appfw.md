# appfw notes (`src/fw/appfw`)

> **Last verified**: 2026-12-27.
> The current design is split by module across the appfw pages under `.ai/design/`; this file holds only
> the cross-module rules a working session must recall immediately.
> History, rejected options and round-by-round review records are in git; open items are in
> `.ai/backlog/`.

## Startup

- Four steps: `startupStart()` → `startup()` → `startupEnd()` → `started()`, all `vn::async::Task<void>`, protected,
  declared at the end of the class.
- `run()` calls `exec()` first, then posts one startup step; `startupSequence()` flattens the steps and
  pads each one with a `MainThreadDispatcher::resumeOnMainThread()` (after a `co_await` the code runs on the
  waking thread).
- The progress reporter is created and closed by the driver: `beginStartupProgress()` before the first step,
  `endStartupProgress()` after `startupEnd()`. `started()` then runs with the sink already closed - that is the
  first point where an ordinary top-level command is admitted, because `StartupProgress` owns a foreground
  `ProgressHost` and the serialization gate refuses commands while it is current. A command-driven host (the CLI)
  serves there; the GUI leaves the default empty.
- A startup exception is fatal: `failStartup(reason)` = log + close the progress reporter + `startupFailed(reason)`
  + `exit(1)`, and **does not** run `startupEnd()` (the main window never goes up). `startupFailed()` is the host's
  presentation hook: default no-op, `GuiApplication` shows `MessageBox::critical` owned by the startup frame (or the
  hidden main window). A required plugin (a plugin that ships with the application, `PluginScope::BuiltIn`, or a dependency it
  declares) failing to load is fatal: `loadPluginsAtBoot()` throws `PluginManager::requiredLoadFailure()`; an installed
  (third-party) plugin failure only logs a warning (`Some plugins failed to load; the application starts without them`).
- `PluginManager::loadAllAsync()` runs the plan as two batches: the required batch is BuiltIn plugins plus their
  dependency closure, the optional batch the rest. A required failure (instantiate/lifecycle failure, a built-in
  plugin left out by a missing/unusable/cross-domain dependency, an `Unavailable` library in the app's own roots)
  lands in `requiredLoadFailure()`; a dependency withdrawn by policy (disabled/skipped/denied) is not a failure. A
  failure known from the scan or the plan stops the pass before any plugin is instantiated; a runtime failure rolls
  back the required batch and skips the optional one. `requiredLoadFailure()` is cleared at the start of every load
  pass (a previous pass's failure never survives), and an optional batch failure is logged and rolled back alone while
  the required batch stays loaded. Progress is one stage over the whole planned set across both batches.
- The framework does not own threads for the host: the host overrides `startup()`, first
  `co_await Application::startup()` (plugins load first), then `co_await vn::async::run(...)` to put the
  heavy work on the pool; an exception thrown from that step is equally fatal.
- Startup is cancellable: `StartupProgress::stopToken()` / `requestCancel()`; `cancelStartup()` unloads the
  installed plugins + closes the progress reporter + `exit(0)`; a cancel is not a failure and the main window
  never goes on screen.
- A cancellation that arrives as an exception is the same cancellation: `vn::async::CancellationToken` *is*
  `std::stop_token`, so token-aware work (`sleepFor(d, token)`, `whenAll(…, token)`, `withCancellation`) throws
  `TaskCancelledException` (`Exception::CANCELLED`). The driver maps it to `cancelStartup()` (exit 0); a plain
  exception is still `failStartup()` (exit 1). `CommandManager` and `PluginManager::loadAllAsync()` classify the
  same exception the same way.
- The loop can stop while a phase is waiting: `shutdown()` closes a reporting door it still finds open, sets the
  abandoned flag, and every suspension point of `startupSequence()` (plus the end of the plugin load) returns on
  `bootAbandoned()` - otherwise `isBusy()` would stay true forever and the main window would go up in a torn-down
  application. `run()` is one per Application (it ends with `shutdown()`).
- One **live** `Application` per process: a second construction while one is alive throws
  `vn::Exception(INVALID_OPERATION, "only one Application may exist per process")`. Sequential construction after
  the previous instance was destroyed is supported (the test executables do it); the module command queue is kept
  for exactly that case.
- `Application::isBusy()` reads `ProgressHost::hasForegroundHost()` (the one-bit gate fact), never the borrowed
  `foregroundHost()` pointer: the question is asked by an observer (command admission, on whichever thread) that
  may outlive the operation it looks at.
- `Application::exit()` is safe from any thread; from a worker it is queued, and when no loop is running the request
  is **dropped with a warning** instead of being armed for the loop `run()` is about to start (`loop_running` is
  atomic for exactly that read).
- `GuiApplicationData` owns its widgets through `unique_ptr`, declared main window → view registry → document host →
  startup frame, so the frame dies first and the host hands its slot back before the window goes; `~GuiApplication`
  only reports a frame left up by a boot that never reached its last phase.
- Progress updates per phase; there is no continuous animation or heartbeat. The splash has only a status
  line and a spinner, never a percentage or a progress bar.
- An uncountable stage (`stage(name)`) resets the host's scale to zero and holds it there, so the status bar and the
  console show "busy" instead of the previous counted stage's finished 100 %. Both presenters derive "determinate"
  from the live position (`position == 0` = busy), never from a remembered flag.
- During startup the splash is the only thing on screen; the main window `show()`s for the first time in
  `startupEnd()`, and the splash is closed at the same time with `raise()`/`activate()`.
- The Windows question "an embedded surface already has a valid HWND before the main window is shown" is
  still unmeasured; see `.ai/backlog/appfw-startup.md`.

## Window background before the first paint

- On Windows a mapped top-level `QWidget` shows the blank platform surface (white) until Qt's first `WM_PAINT`;
  Qt's Windows QPA returns 1 from `WM_ERASEBKGND` without painting (its backing store repaints the whole window
  later), so waiting for the first paint hides only the startup frame's interval and does not fix dialogs.
- `GuiApplication` holds one `WindowBackgroundRule` (`gui/WindowBackgroundRule.hpp/.cpp`, owned by
  `GuiApplicationData::window_background_rule`) constructed right after the `QApplication`, before `initialize()`;
  the rule is also stated on `GuiApplication.hpp` (`theme`/`setTheme`) and `Window.hpp` (`show`/`exec`). On Windows
  the unit installs `EraseBackgroundFilter`: for `windows_generic_MSG` / `WM_ERASEBKGND` on a top-level `QWidget`
  (`QWidget::find`, `isWindow()`) it fills the client DC with `widget->palette().color(QPalette::Window)`, sets result
  1 and consumes the message; `WA_TranslucentBackground` (`BootSplash`) and `WA_NoSystemBackground` are left untouched.
- Test `test_gui_background` (ctest on Windows with `QT_QPA_PLATFORM=windows`; skips elsewhere); design
  `appfw-window-background.md`. `WM_ERASEBKGND` arrives inside `show()`, before the first `WM_PAINT`.

## Plugins

- Three lifecycle passes: `preLoad()` for everyone → `load()` for everyone → `postLoad()` for everyone; a
  declared dependency only orders the `load` pass.
- `loadAllAsync()` is the startup gate (a coroutine; the manager does not pump the loop itself); `loadAll()`
  is the synchronous gate for tools, tests and self-driven hosts that do not run a loop.
- Command registrars declared by `VN_DECLARE_COMMAND` / `VN_DECLARE_COMMAND_ALIAS` are module-local
  (`VN_MODULE_LOCAL`, hidden visibility on ELF): without that, GCC's GNU-unique inline-variable guard lets a second
  mapped copy of the same plugin share the first copy's guard and skip its static initialization, leaving the loaded
  copy's command queue empty (observed when `installPlugin` mapped the source copy and `loadAll` later mapped the
  installed copy). The command queue itself is already module-local.
- `load(name)` resolves a BARE name through discovery: `collectCandidates()` runs into a local list (the cached
  listing a UI shows is untouched) and the name's first entry - the winner - is loaded, so an explicit load runs
  the copy `loadAll()` would run (product root before shared, own roots before registrations). A path (an existing
  file with the plugin extension) is taken as given; an unknown name is logged and returns `nullptr`.
- The synchronous gate = `MainThreadDispatcher::runToCompletion()` (the pump only dispatches
  `deliverPostedCalls()`); **do not use `Task::result()`**, which blocks without dispatching, so the hook's
  "back to the application thread" step deadlocks.
- A hook returns `Task<void>` and **every exit needs `co_return;`**; without it the function is not a
  coroutine, returns an empty `Task`, and `co_await` hits `ud2`.
- `VN_APPFW_PLUGIN_ABI_VERSION` = **59u** (59u: `PictureStyle` / `ViewStyle` gain `background`, `PassChain::restyle` states it on the picture pass' attachment-0 clear colour (the deferred composite names its lighting pass as `picturePass`), and `RenderControl` states `QPalette::Window` then follows `GuiApplication::theme_changed`, changing `ViewerOptions`; every plugin is rebuilt (`appfw-render-view.md` §2.12). 58u: `PipelineRecipe` gains `view_cube_overlay`, `ViewStyle` gains `show_view_cube` and the `Viewer` owns one per-view interactive ViewCube, changing `ViewerOptions`; every plugin is rebuilt (`graphics-view-cube.md`, `appfw-render-view.md` §2.11). 57u: document formats declare per-open read parameters (`DocumentFormatRegistration::read_parameters` / `read_defaults`); `DocumentFormatReader` carries them; `DocumentReadPreparation` / `DocumentReadResolution` + `DocumentManager::prepareReadParameters()` / `resolveReadValues()` validate runtime defaults and resolve canonical `CommandArguments` for the read callback; `open_document` prompts interactive parameters through the generated form (`appfw-format-read-parameters.md`); layout/callback changes, every plugin rebuilt. 56u: `StatusBarItem` gains `title()`/`setTitle()` and `overflowPriority()`/`setOverflowPriority()` (both read at add time), `StatusBar` gains `setItemUserVisible()`/`isItemUserVisible()` separate from `setItemVisible()` and hides whole items by overflow priority when width runs out; `isItemVisible()` now answers effective `offered && user_visible && !overflow_hidden`; status-bar layouts/vtables changed, so every plugin is rebuilt. 55u: `gui::SelectionSummary` (`SelectionSummary.hpp`) is added as a cross-plugin view ability (`selectionSummary()` + `selectionSummaryChanged`); Brep/Mesh views implement it and the shared status presenter shows the summary; new vtable/event, every plugin is rebuilt. 54u: `SelectionDomainOption` gains an optional `Icon icon` after `id`/`label` for the shared status mode button/menu, changing the cross-plugin struct layout; every plugin is rebuilt. 53u: registered `StatusBarItem`/placement/query/visibility/provider APIs replace the raw `StatusBar` item overloads; `StatusBarSide`/`StatusBarItemRole` move to `Gui.hpp`; `gui::SelectionDomains` view ability, `CentralDocumentHost::currentViewChanged`/`CurrentViewEventArgs` added; cross-plugin vtables/events and layouts changed, so every plugin is rebuilt. 52u: `PipelineRecipe` gains an optional forward-only `transparent` scene, changing the `ViewerOptions` layout; every plugin is rebuilt. 51u: `DocumentManager` gains the `saved_as` event (`DocumentEventArgs`, fired after a successful `saveAs` recorded source + format and called `markSaved`); `RecentDocuments` records save-as from it and callers stop calling `remember(Document)`; a document closed inside an event dispatch stays alive until the enclosing dispatch ends; `DocumentFileFlow` gains named-format `openFilters(documents, type_id, format)`; `readerForOpen()` is used by the reloaders with the recorded format; 50u: `RecentDocument` / `RecentReopen` gain `format` (persisted; old records read back empty), `RecentDocuments::remember(Document)` records `Document::format()`, and `DocumentFileFlow::readerForOpen(documents, source, type_id, format)` is the one open-request ladder (`open_document` + Recent page; a named format first, else the file suffix, no suffix fallback); 49u: `OperationProgress` gains `waiting()` / `ProgressWait`; presentation reads omit waiting hosts and their blocked chain while occupancy still counts them, and a stop request publishes `changed()`; 48u: the file flow moves to appfw (`DocumentFileFlow` + `isFileSource()`), `openFormatPayload(reader, ...)` takes the `DocumentFormatReader`, `Document::recordOrigin()` records source + format through one manager call; 47u: document formats as registered codecs - types register `content`, formats derive `can_open` / `can_save` / `save_extensions`, `Document` gains `format()` / `markSaved()`, `UserIO` gains `FileFilter` + `filters`; 46u: a document type is apart from the storage medium - `CommandParameterKind::Source`, `UserIO::askSourceAsync()`, `RecentReopen` and the `DocumentTypeRegistration` / `DocumentTypeInfo` layouts changed; 45u: a document type states its file surface; 44u: `ServiceManager::service()` is non-const and rejects a null type, `di::Container` no longer derives `vn::Object`, `di::Lifetime` is `std::uint8_t`, `di::Registration::impl()` requires a strict subtype, `di::Registration::hasProvider()` is added and a factory result is checked against the resolution target - the `di::Registration` layout and the `ServiceManager::service()` symbol changed, so every plugin is rebuilt. 39u: every public enum states its underlying type - GUI vocabulary (flag masks `uint32`; style/status enums `uint8`), `Theme`, `SurfaceState`, `ConsoleMessageType`, `ConsoleInputKind`, `InputBox::Kind`, `ConfigItemType`, `StandardCategory`/`StandardGroup`, `PluginScope`; `PluginEntry::scope` shrinks, so every plugin is rebuilt. 38u: `ConfigRegistry::getOrAddCategory` / `ConfigCategory::getOrAddGroup` became `ensureCategory` / `ensureGroup` (ensure-exists commands, not accessors), and `PluginManager::count` / `names` / `plugins` became `loadedCount` / `loadedNames` / `loadedPlugins` (the loaded set beside `pluginEntries()`'s discovered set); the symbols changed, so every plugin is rebuilt. 37u: `installPlugin()` returns `PluginInstallResult` (`id()`, `refusal()`, `reason()`, `isInstalled()`) and `uninstallPlugin()` returns `PluginUninstallResult` (`refusal()`, `reason()`, `isRemoved()`), so a caller distinguishes "no writable root" (`RootNotWritable`), "bundle still mapped" (`BundleBusy`), "not one plugin" and a write failure instead of guessing; the return types cross by value, so every plugin is rebuilt. 36u: `UserIO`'s `get*Async` prompts became `ask*Async` (and `DirReadOptions` → `DirectoryReadOptions`), because a member that asks the user is a command; the virtual names changed, so every plugin is rebuilt. 35u: a command declaration has one spelling - `CommandFlags` lost `NeedsDocument` / `NeedsView` and gained `TopLevelOnly`, `CommandRequirements` lost `top_level_only`, `effectiveRequirements()` is gone; flag values and the requirements layout changed, so every plugin is rebuilt. 34u: the document writer is named for what it does - `ICommandOutputFormatter` → `ICommandOutputSerializer` (`format()` → `serialize()`), `CommandOutputSerializerInfo`, manager `registerCommandOutputSerializer()` / `unregisterCommandOutputSerializer()` / `commandOutputSerializer()` / `commandOutputSerializers()`, `PluginLoadContext::registerCommandOutputSerializer()`; the format name (`json`) and document are unchanged, no alias kept. 33u: a declared output states a `CommandShape` (leaf / record / list) and `CommandValue` gained one sequence alternative; 22u: `CommandContext` → `CommandAvailabilityContext` (exported),
  `CommandExecutionContext::context()` → `admission()` returning the admission value the gate evaluated,
  `CommandContext::documentType()` → `documentTypeId()`, `makeCommandContext()` → `makeCommandAvailabilityContext()`;
  21u: `CommandExecutionContext::progress()` returns the execution's `OperationProgress` surface, so a background task
  reports into its own host; `ProgressHost::current()` renamed `foregroundHost()`; 20u: `gui::View3D` answers
  `viewer()` + `requestFrame()` instead of
  `renderControl()`; 19u: `UserIO::readInputAsync` appended, `CommandParameter::require_existing`, `OutputFile` collapsed
  into `File`; 18u: `executeChild` + declared outputs; 17u: console completion; 16u: declared parameters; 15u:
  `PluginInfo::min_framework_version`; 14u: the 3D-area ability; 13u: the view-kind taxonomy removed; 12u:
  `Application::started()`; 11u: command requirements, one plugin state, shared/product domains).
- **Minimum framework version**: `PluginInfo::min_framework_version` (`MAJOR.MINOR.PATCH[-PRERELEASE]`) is compared with the
  host's `VN_APPFW_VERSION` before loading; an older host, an empty value and an unreadable value are `Unavailable` with the
  reason in `detail`. `VN_DECLARE_PLUGIN` static_asserts the literal; `VN_DECLARE_PLUGIN_DYNAMIC` is checked at load. The
  metadata blob format is **2u** (payload gained the field), and the blob stays an index: the library wins.
  A host whose own `VN_APPFW_VERSION` is not a version warns once and admits the plugin.
- **An unusable plugin library names its reason**: `unusableLibraryDetail(queried, fallback)` prefers the host's
  refusal (`rejection`), else the platform text `DynamicLibraryLoader::lastError()` of the failed map (a missing
  dependency names itself), else the caller's fallback. The blob path (discovery read the metadata without mapping
  the module) used to answer only "its metadata was read from the module, but the library is not usable now",
  which hid a `LoadLibrary` error 126 (missing dependency) behind a wording that read like a timing problem.
- The blob stays in the module only through its **emission spelling**, because nothing in the module references it: ELF
  marks it `__attribute__((used))`, Windows exports the definition (`__declspec(dllexport)` on `extern constexpr`).
  `__declspec(allocate(".vninfo"))` only *selects* a section for a definition the compiler already emits - MSVC emits no
  unreferenced definition at all, and `/GL` drops an unreferenced external one - so "simplifying" the Windows spelling
  back to `static constexpr` silently ships modules with no blob (discovery loads every one of them; `VINEPLUGINFO` is
  absent from the file).
- `VN_DECLARE_COMMAND` queues a registrar in the module-local queue; `vinePluginRegisterCommands` COPIES the queue
  into the current manager (it no longer consumes it), so a second `Application` in the same process still gets the
  plugin's commands. A duplicate registration into the same manager is refused by name and ignored.
- A plugin's own classes live in the plugin's namespace (`vn::app_shell`, `vn::test_plugin`, `vn::demo`,
  `vn::model_viewer`); `vn::appfw` holds only the SDK vocabulary (`Plugin`, `Command`, `PluginLoadContext`, `gui::*`),
  written fully qualified inside a plugin.
- `VN_DECLARE_PLUGIN` must expand at **global scope** with the class named in full
  (`VN_DECLARE_PLUGIN(vn::app_shell::AppShellPlugin, …)`): it also defines `vn::appfw::detail::moduleCommandQueue()`,
  and a namespace can only be reopened from one that encloses it. Inside the plugin's own namespace clang reports
  "namespace 'app_shell' does not enclose namespace 'detail'".
- `uuid` is the identity: same name with a different uuid (first position wins), different names with the
  same uuid (both stay), and a registration file that disagrees with the library (the library wins) are all
  only warnings.
- `Application::shutdown()` is protected: only `run()`'s teardown path calls it; the host, commands and
  plugins stop the process with `exit()`. Calling `shutdown()` while the loop still runs or from a
  non-application thread only warns; it is not refused.
- `CommandManager::cancelAllAndWait()` uses `MainThreadDispatcher::runToCompletion()` (not `Task::result()`) so on the
  application thread it delivers all posted `MetaCall` calls while waiting (the blocking drive pumps in 200 us slices):
  a cancelled chain parked on `resumeOnMainThread()` must unwind after the loop stopped, or shutdown burns the 2 s
  drain bound and destroys the manager with a live frame. For the duration of the call it refuses new top-level chains
  (`NotApplicable`, "The application is shutting down.", and `commandAvailability()` agrees) via a drain-caller count
  taken with the chain snapshot under `Impl::mutex`; nested children stay part of their chain and the count clears when
  the call returns. Off the application thread the pump is a no-op. `HeadlessBootTest.ShutdownDrainsACommandWaitingToResumeOnTheApplicationThread`,
  `HeadlessBootTest.ShutdownDrainRefusesATopLevelCommandStartedByAPostedCall` and
  `HeadlessBootTest.CancelAllAndWaitStaysBoundedWhilePumpingTheApplicationThread` cover it. The refusal is at the top
  of `executeRegisteredCommand` (before lookup/prompt/factory) as well as in `executeCommandAsyncImpl` and `admit()`;
  a `Chain` starts with `runs == 1` so an admitted root is never visible as idle before `enter()`
  (`HeadlessBootTest.DrainDoesNotConsiderAnAdmittedChainDrainedBeforeItsRootEnters`).
- The user's plugin preference has **two scopes**, both recording disabled names: `plugins.disabled` (every
  product) and `plugins.disabled.<product_id>`; the decision step unions them, so a product narrows and never
  widens. `setPluginEnabledForProduct()` writes the narrow key for `PluginManager::productId()` and answers
  false when there is no product id, the plugin is BuiltIn, or the wide key already disables it (that direction
  would need an enabled-override record). `PluginEntry::detail` says which scope decided.
- The manager dialog toggles the **product** preference, so a shared plugin disabled there still loads in the
  other product; its label starts with 禁用插件 / 启用插件 (one test finds the button by that prefix).

## CLI (`vntest-cli`)

- Target `src/apps/vntest/cli`, built with `vn_add_product(VnTestCli CONSOLE NAME vntest-cli)` (output name `vntest-cli`, console
  subsystem, install to `bin`); build tree `build/bin/vntest-cli`. The product id comes from the root one directory up
  (`vn_begin_product(vntest)` in `src/apps/vntest/CMakeLists.txt`). Product identity:
  `AppConfig::name = "Vine"` (shared data), `product_id = "vntest"` (the same id the GUI front end inherits), `AppInfo::name = "Vine Test CLI"`.
- Shared identity lives in `src/apps/common` (`apps::productConfig()`, `apps::buildFacts()`, `apps::buildKind()`,
  `apps::crashIdentityLine()`); it links into both products and takes the version from `PROJECT_VERSION`.
  `main` supplies only display name, product id, description, splash and the `Render` bit, then calls
  `apps::runGuiFrontEnd()` or `apps::runCliFrontEnd()`. The console boot is `appfw::runCliFrontEnd()` (called by the
  product wrapper `apps::runCliFrontEnd()` with a crash-identity hook): it owns table validation, `version` / `help` /
  product-action help before a host, declared product actions, console logging, streams, exceptions and exit codes; do not
  copy it back into a `main` (`appfw-cli.md` 2.6).
- The crash report and the GUI log are named after the **product id** (`<product-id>_crash.log`,
  `<data>/logs/<product-id>.log`), so the two front ends of one product never overwrite each other.
- Product identity/design contract: `../design/apps-product-template.md` (MeshStudio is the reference).
- Plugin targets are `vn_plugin_<short_name>` (`vn_add_plugin()` returns it) and the module file keeps `<short_name>`;
  `ninja meshstudio` therefore builds `bin/meshstudio`, and `ninja vn_plugin_meshstudio` builds the plugin. (Before
  2026-12-02 the target was the short name, so ninja's output alias shadowed it - `apps-product-template.md` 2.10.)
- `CliApplication` serves HOST actions in `started()` (not `startup()`: the boot's progress sink is a foreground host
  and commands are refused while it is current). The `version` / `help` / product-action pre-boot answers belong to
  `appfw::runCliFrontEnd()` before any `Application`; a directly constructed `CliApplication` with one refuses it as a
  usage error (exit 2). `-v`, `--version`, `-h` and `--help` are refused with the action they now name.
- Actions vs commands: a top-level CLI action is built-in (`list-commands`, `list-plugins`, `repl`, `version`,
  `help`) or an explicit `CliProductAction` declared by the product front end and passed to `runCliFrontEnd()`
  (`brepstudio-cli convert`; `meshstudio-cli convert` / `simplify` / `generate-normals`). `CliProductAction` owns `name`, required `summary`,
  `description`, `parameters` (`CommandParameterSet`), `outputs` (`CommandOutput`) and typed `run(context, arguments)`.
  `cliActionTableProblem()` validates the table before pre-boot answers (process setup failure `Failed` 1; names exact
  lookup, case-insensitive collision refusal against built-ins/siblings; summary/run/parameter/output checks); the parser
  also applies it. Product actions run before `Application`, plugins, config or QCoreApplication; the shared grammar
  parses their tokens into canonical `CommandArguments` (empty parameters = no arguments; multiple sets follow
  `selectParameterSet`), help/usage is generated, and handlers return `CliActionResult` (`CommandResult`). An option-word
  `--help` / `-h` before `--` prints generated action help without running the handler; option values and tokens after `--`
  are data; commands keep first-token `--help`. They are NOT `CommandManager` commands. Commands are session operations
  based on the open document/view and run only in the `repl` host command; `exec` is no longer a CLI action and a
  bare command name is an unknown action. Commands
  were removed from product plugins: `BrepConvertCommand` and `meshstudio::ConvertCommand` no longer exist; each
  product's declared table lives in `src/apps/<id>/cli/CliActions.cpp`: Brep `convert`, and Mesh `convert`
  (format/encoding only), `simplify` (`--ratio`) and `generate-normals` (`--mode`), all declaring positional
  input/output plus format/encoding and outputs `output`/`format`; handlers map canonical values through
  `vine/apps/CliMeshFile.hpp` and check `context.isCancelled()` after kit calls. `help`/`help <action>` cover built-in and declared product actions.
- Parser/help/version/action/runner SDK: `sdk/vine/appfw/cli/CliAction.hpp` (`CliAction`, `CliProductAction`,
  `CliActionContext`, `CliActionResult`, `CliProductActionRunner`, `cliActionTableProblem`), `CliFrontEnd.hpp`
  (`CliProcessHooks`, `runCliFrontEnd`), `CliOptions.hpp` (`CliExitCode`, `CliInvocation` with canonical
  `product_arguments` / `action_help` / `result_format`, `CliParseResult` with `usage`, `parseCliInvocation`, `cliHelpText`),
  `CliApplication.hpp` / `CliAppBuilder.hpp`. Implementation:
  `src/cli/CliActionTable.{hpp,cpp}` (built-in action table, lookup, `cliActionTableProblem`),
  `CliProcessOptions.{hpp,cpp}` (private `ProcessOptionSpec` table, lookup, `ProcessOptionState` value/duplicate/scope
  handling, conflict rules and reserved-name check; each row has a scope: `--quiet`/`--verbose`/`--debug` are
  `AnyAction`, `--result-format` is `ProductAction` and refused with host/pre-boot actions, the other rows are
  `HostAction` and refused with a product action naming host+option; process options appear after the action until
  `--` (refused before it), top-level `--help` alone prints the grammar, declared action option values stay intact, and
  their long names are reserved; nonrepeatable value options refuse a second spelling in the action's option area,
  `--skip-plugin`/flags repeatable; `--on-quit wait` and `--on-quit=wait` both work), `CliOptions.cpp` (action-first
  `InvocationParser` and `CliInvocation::applyTo`), `CliHelp.cpp` (help/version generators), `CliFrontEnd.cpp`,
  `CliProcess.{hpp,cpp}`, `TerminalColumns.{hpp,cpp}`, `CliResult.{hpp,cpp}`, `CliListing.hpp` (`CliListingText.cpp` /
  `CliListingJson.cpp`), `CliSignalSource.{hpp,cpp}`, `CliActionStopWatcher.{hpp,cpp}`, `CliStopWatcher.{hpp,cpp}`,
  `CliReplCommand.cpp`. `parseCliInvocation` returns `CliParseResult::error` bare for action arg errors plus
  `CliParseResult::usage`; shared `detail::validateInvocation()` in `CommandGrammar` returns canonical args + bare
  `problem` (callers append their usage); shared `detail::outputDeclarationProblem()` / `detail::outputsProblem()` check
  action/command output shapes; one `detail::cliWrite*` / `cliExitCodeFor()` / `cliProgramName()` implementation. The
  command listing and command result share `kCommandDocumentSchema`; the plugin listing has its own schema `1`; version
  has no schema. The REPL is the host command `repl`.
- Exit codes: 0 success, 1 failed, 2 usage, 3 not applicable, 130 cancelled, 143 terminated (signal-derived; not a
  `CommandStatus`). `detail::cliPrintResult` renders command/declared-action results (success stdout, non-success stderr;
  action `InvalidArguments` gets generated usage and an action-neutral fallback sentence; parse-time action argument
  errors use the same path). `detail::terminalColumns()` owns the TTY/COLUMNS/80 width query shared by CLI/runner; the
  GUI asks `ConsolePanel::columns()`. Config defaults to `ReadOnly`;
  `--save-config` is the only opt-in. `--json` is a query's own document (`list-commands`, `list-plugins`, `version`): one
  document on stdout with human text switched OFF; refused for the REPL, `help` and a product action (which uses
  `--result-format <name>`). Command results in the REPL are always rendered text; there is no command-result format flag.
- Log levels: `appfw::runCliFrontEnd()` installs the console sink/level before a product action or
  `createCliApplication()` (`Application::initialize()` logs the language decision); the one-shot default is `Warn`,
  `--verbose` = `Info`, `--debug` = `Debug`, `--quiet` = `Error`. Product actions accept these run-wide log options
  after the action (and `--quiet` mutes the pre-host progress reporter) but no host-scoped process option;
  pre-boot answers/parse errors/table failures install no logging or crash hook. `CliProcessHooks::prepare` supplies
  product crash identity only and must not read config/create data dir/Application. Process options are common CLI
  options accepted after the action until `--` and refused before it; top-level `--help` with no action prints the
  grammar; action option values stay intact, process-option long names are reserved from action parameters, and
  combination rules (exclusive log levels, conflicting host options) apply to product actions too. Built-in query
  `--json` is non-repeatable.
- Help is generated: `commandHelpText()` = usage + description + `arguments:` / `options:` / `outputs:`. `help <command>`
  lives on the NAME entry (`executeNamedCommand`) and answers the same text as `<command> --help` / `-h`, without
  instantiating. An unknown name is `InvalidArguments` (exit 2), not `Failed`.
- **A result is words + values, and ONE renderer shows both** (`appfw-command-arguments.md` 2.25 / C16): `message` is
  the command's prose, `outputs` its data. `commandResultText(result, declared)` (private `CommandResultText.hpp`)
  prints the message then every declared output by its shape - leaf `name: value`, record as field lines, list of
  records as a table of the declared headers, wide cell under its row, empty list nothing. The CLI (`cliResultText`:
  + its own English status line, stdout/stderr) and the console panel (`VisualUserIO`: + its colours and a translated
  sentence) call it. The declaration is read BEFORE the run (`commandOutputs(name)` or
  `commandOutputsForLine(line)`, the latter splitting the line with `splitCommandLine()`). Commands never paint their answer: `list_*` / `show_render_backends` declare `rows`
  and stop there; `show_help` / `toggle_console_log` answer in `message`; `putString` is only for non-result output.
  Generic table's cost: flags read 1/0, no `*`/`[disabled]` markers, no bracketed display name (6.18).
  Vocabulary: `--format` selects an output FORMAT (a document kind, `json`); the SDK object that writes it is a
  **serializer** (`ICommandOutputSerializer::serialize()`); the human text is the **renderer** (`commandResultText`).
  No `formatter` spelling exists - json/xml are documents, not layouts.
- REPL output: the REPL renders each line itself and `CliApplication::started()` uses its overall result only for the
  exit code (no second print after the REPL returns); quit/EOF notices go through `detail::cliWriteStderr`. `ConsoleUserIO` result/prompt/progress writes also go through `detail::cliWriteStdout` / `cliWriteStderr`, so all CLI streams share one serializer.
- Standalone-action machine result (`ADR-2026-12-27-standalone-action-results-have-a-machine-document.md`):
  process option `--result-format <name>` (scope `ProductAction`, nonrepeatable, validated at parse time against the
  built-in table in `CliResult.*`; `json` = `JsonCommandOutputSerializer::kFormatName`) sets
  `CliInvocation::result_format`. `CliSerializeResult()` renders the shared JSON result document
  (schema/status/message/declared outputs in declaration order; `data()` never serialized). With it selected the
  runner writes one document to stdout for every status, starts no progress reporter, and parse-time declared-action
  refusals preserve the partial invocation so they answer one document too; host/pre-boot actions refuse the option.
  Product action handlers read required declared values directly and leave only truly optional parameters optional.
  BrepStudio/MeshStudio file actions share the header-only app-support block `vine/apps/CliMeshFile.hpp`
  (`meshFileParameters/Outputs/Values/ArgumentProblem/Success`); each product supplies its format list and kit call.
  `CliOptions.cpp` keeps the partial invocation on every parse refusal; `CliFrontEnd.cpp` emits every pre-host result
  through one machine/text choice; `CliHelp.cpp` owns help and version text (the version document has no schema). `exec` was removed: session commands need context and run only in `repl`.
  MeshStudio `convert` is format conversion only; `simplify` and `generate-normals` are separate file actions, and
  the kit is at `MESHSTUDIO_KIT_ABI_VERSION` 7 (`MeshFileOptions`, `simplifyFile`, `generateNormalsFile`).
- **The medium states the width** (2.25): `commandResultText(result, declared, columns)` and
  `cliPluginListText(..., columns)`; `detail::terminalColumns()` (`TIOCGWINSZ` / `GetConsoleScreenBufferInfo` on stdout
  then stderr, then `COLUMNS`, then 80) is shared by `ConsoleUserIO::terminalColumns()` and the pre-host runner; the GUI
  asks `ConsolePanel::columns()` (fixed font advance over the viewport). `src/TextTable.hpp/.cpp` owns the table: the first
  eligible column is the row identity and always stays, later columns join while they fit the budget, the rest print as
  `field: value` under the row, the last column is unpadded, and prose lines are never wrapped by us.
- `CommandInfo::outputs` and `commandOutputs()` cache the result declaration; `commandOutputsForLine()` answers it for
  a raw console line through `splitCommandLine()` (the whole-line reading in `CommandArguments.hpp`, beside
  `tokenizeCommandLine`); `list-commands --json` carries `schema`,
  `parameter_sets` and `outputs` (a shaped output: `kind` = `record` + `fields`, or `list` + `element`);
  `--json <cmd>` emits `{schema,status,message,outputs:[{name,kind,value}]}` - a shaped output's `value` is an object
  (record) or an array (list). A document's words are SDK names (`commandStatusName()` etc. in
  `CommandDocumentVocabulary.hpp`); `pluginStateName()` / `pluginDomainName()` / `pluginScopeName()` are the plugin
  model's.
- `--no-plugins` conflicts with `--plugins` / `--plugin-dir`; a list query rejects `--save-config`.
- Tests: `tests/test_cli` (`CliOptionsTest`, `CliActionTest` table/grammar/help, `CliFrontEndTest` runner/result/
  hook/context/SIGINT/progress, `CliListingTest`, `CliResultTest`, formatting and in-process host against the real plugin
  tree) plus the `vntest_cli_*` / `meshstudio_cli_*` / `brepstudio_cli_*` CTest smokes.
- Trap: a command dispatched from `startup()` is refused by the serialization gate (exit 2 if the host maps it to
  usage, no output); serve from `started()`. See `appfw-startup-phases.md` §6.4 / `appfw-app-hosts.md` §6.21.
- Signals (F8 / `appfw-cli.md` 2.7): `CliSignalSource` (private `src/cli`) installs the one POSIX self-pipe handler / Windows console-control handler and owns the wait primitive; on POSIX each delivered signal writes one signal-record byte to the process-wide non-blocking pipe and `takePending()` drains/counts records (no shared counter, errno saved/restored around the handler's write); Windows records atomically with a manual-reset event. The host `CliStopWatcher` uses `QSocketNotifier` / `QWinEventNotifier` on the application thread to cancelAll/cancelPendingInput/exit 130; the pre-host `CliActionStopWatcher` runs a watcher thread over the same source (blocking poll/wait until `wake()`) and requests stop on the action's shared `std::stop_source`. A pre-host action gets `CliActionContext{program, stop_token, OperationProgress(&host)}` with `ProgressHost` foreground and `ConsoleProgressReporter` writing stderr (unless `--quiet`); first signal requests cooperative stop, second exits immediately 130/143; watcher joins/restores dispositions before the runner renders result/exit. `CliFrontEndTest.ProductActionObservesSigint`, `ActionProgressIsReportedOnStderr` and `SignalSourceCarriesEveryRequestThroughThePipe` cover it (the host process-level signal scripts were retired with one-shot `exec`).
- Quit policy (F7, implemented 2026-12-06): the host watcher `CliStopWatcher` delivers both signals per request and the
  answer is `QuitPolicy` - `CancelWork` (default: cancel + 130/143) or `WaitForWork` (let the work finish, exit with its
  own code; a second request escalates). CLI: `--on-quit cancel|wait` or `--on-quit=cancel|wait`, product default
  `AppConfig::quit_policy`. A REPL parked on its own prompt is released by a wait stop; a command's read is not.
  `CliOptionsTest.OnQuitAcceptsBothValueSpellingsAndHelpMatches` covers policy selection; the host process-level wait/
  escalation/SIGTERM script was retired with one-shot `exec`. `DocumentManager::close()` now returns
  `CloseResult{closed, refusal(Gate|Document|Question|NotOpen), reason}`, `Window` has a close gate, `CommandExecutionContext` has
  `afterExecution()` (plugin ABI 25u) and `CommandManager::busyCommandName()` names the blocking command.
- `afterExecution()` is ordered against THIS run only, and its step is queued: a nested step may run before or after its
  parent finishes. A command whose action must observe the end of the chain therefore declares
  `CommandRequirements::top_level_only` (a value returned across the plugin boundary, so plugin ABI is 26u) and the
  manager refuses a nested run with `NotApplicable`; `close_document` declares it.
- A deferred step is CONTAINED (an exception is logged, not propagated) and runs whatever the run's outcome was; it is
  NOT ordered against the target's lifetime - a `Document*` captured there may already be closed, and `close()` then
  answers `None`. A stable identity across a close is backlog `T8` (`../backlog/appfw-close-and-quit.md`).
- **ONE answer type for every close rule** (2026-12-08, `CloseAnswer.hpp`): `CloseAnswer` = `allow()` / `refuse(reason)`
  / `cancel()`. `DocumentManager::CloseGate` is `CloseAnswer(const Document*)`, `CloseQuestion` is
  `CloseAnswer(Document&)`, `Window::CloseGate` is `CloseAnswer()`. No more "empty String = allowed" and no more
  `bool` question: a rule that has nothing to say returns `cancel()`, and a rule's sentence travels in
  `CloseResult::reason()` regardless of WHICH rule refused (`presentCloseRefusal` presents any of them; a cancelled
  question prints nothing).
- **The close path asks three rules, in this order** (2026-12-08): the gate (other work), `canClose()` (the document's
  own answer), and - only when that refused - the application's close question `setCloseQuestion()` (it MAY save).
  The framework chooses no dialog; a product installs the question (`robotstudio.md` `F28`), a headless host leaves it
  unset and keeps the silent `Document` refusal.
- **A question yields, so the gate is asked AGAIN after an allowed answer** (`2.14`, `P16`): a modal leaves the event
  loop live, a chain can start acting on the document while the user answers, and closing on the earlier answer would
  destroy what that chain holds. A gate sees up to TWO asks per close. `canClose()` is NOT re-asked (the question
  settled exactly its refusal; re-asking could loop on "discard"). The document is also RE-RESOLVED by id at that
  point: a second close delivered from inside the dialog may have ended it, and the outer request then answers
  `NotOpen` instead of using a stale iterator/pointer. A chain that starts AND finishes inside the dialog is not
  caught - that is the named residual cost, and no per-frame work is involved.
- `suggestedFileName(title, extensions)` sits beside `fileSource()`/`fileSourcePath()` (`Document.hpp`): the name a
  save-as picker starts with, so the shell's save-as command and a product's close question build one suggestion.
- **退出提问按同样的顺序，而且会重复扫**（2026-12-08，`2.15`、robotstudio `F29`）：`Window::setCloseGate` 取
  `CloseAnswer`。`askToQuit()` = 先查每个文档的 `isTargetBusy()`（命名命令）→ 对每个不能静默关闭的文档问同一个
  `CloseQuestion` → 问过之后再查一次忙。**扫描按“本轮没有新问题”结束**：每次提问都是 modal，期间文档可能被关（id 不再
  匹配，跳过）或被新建并编辑（下一轮问到），只读一次集合的退出会把它静默丢掉。已问过的 id 记住，不重复问。
  插件的 `unload()` 把 window gate 与 close question 都清掉（两者都指向模块代码）。

## Products and plugin deployment (CMake)

- **A product root is one source directory**: `src/apps/<id>/` holds that product's front ends (`gui/`, `cli/`) and its
own content plugins (`plugins/<short_name>/`); plugins every product loads stay in `src/plugins/<short_name>`.
  `vn_begin_product(<id>)` states the id there once (refuses nesting, a non-path-safe id, an id equal to a plugin short
  name, a duplicate id, and a directory whose name differs from the id) and hands it down as `VN_PRODUCT_ID`.
  `vn_add_product(<target> GUI|CONSOLE [NAME <exe>])` and `vn_add_plugin(<var> <short_name>)` inherit it, so a front end
  passes no `ID` and a product plugin passes no `PRODUCT` (`appfw-app-hosts.md` 2.16 /
  `ADR-2026-11-30-a-products-plugins-live-in-its-directory.md`). `PRODUCT` stays for callers outside a root: the
  `tests/test_cli/product_plugin` fixture and a plugin built for a host not in this tree.
- `vn_add_product(<target> GUI|CONSOLE [ID <id>] [NAME <exe>])` is one front end's statement: subsystem, `OUTPUT_NAME`
  (`NAME`, else the id, else the target name), folder `vine/apps`, install to `CMAKE_INSTALL_BINDIR`, and
  `VN_PRODUCT_ID` as a compile definition plus the same-named target property. `ID` must be path-safe
  (`[a-z0-9][a-z0-9_-]*`) and is refused when it disagrees with an enclosing product root.
- `vn_add_plugin(<target> <short_name> [PRODUCT <id>] [NO_INSTALL])`: shared root `plugins/vine`, product root
  `plugins/vine/<id>`. The build root comes from `CMAKE_RUNTIME_OUTPUT_DIRECTORY` (+ `$<CONFIG>` under a
  multi-config generator), never from an app target; `VN_APP_TARGET` is gone (a stale cache entry is ignored).
- RUNPATH: shared root `$ORIGIN;$ORIGIN/<short_name>;$ORIGIN/../..;$ORIGIN/../../lib`; product root is **two** path
  segments deeper (`<id>`), so it is `$ORIGIN;$ORIGIN/<short_name>;$ORIGIN/../../..;$ORIGIN/../../../lib`.
- **A plugin's private files** live in `<plugin root>/<short_name>/`; the module never moves (discovery stays one level
  deep, regular files only - a directory is never a plugin, `appfw-plugin-system.md` 2.6 / C12). `vn_add_plugin` copies
  there: SHARED/MODULE targets the plugin links that are built in this tree and are neither in the SDK export set
  (`VN_SDK_EXPORTED_TARGETS`, filled by `vn_add_library`; aliases resolved through `ALIASED_TARGET`) nor marked
  `VN_HOST_SHIPPED`, plus `PRIVATE_TARGETS` / `PRIVATE_FILES`. An SDK target in `PRIVATE_TARGETS` is a configure error.
  Windows reaches the directory through `PluginManager`'s `addDependencyPath(<module dir>/<stem>)` (the loader's
  `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR` alone covers only the module's own directory).
- **Product id is a build fact**: `vn_begin_product(<id>)` states it once at the product root, and `vn_add_product`
  publishes it (executable name + `plugins/vine/<id>` + the `VN_PRODUCT_ID` definition); the app reads
  `apps::kProductId` (`src/apps/common/vine/apps/BuildProductId.hpp`, `#error` when the helper was skipped) and never
  repeats the literal. Gate `check_product_ids` is three rules over `src/apps/**`: no declared id as a string literal in
  a front end's sources (RULE 1), every `.product_id` assignment must name `apps::kProductId` (RULE 2, because an app
  that declares no id but writes one scans a root the build never made), and no CMakeLists under `src/` may hand
  `PRODUCT <id>` for an id a product root declares (RULE 3 - the ownership is the directory). `CMAKE_DEBUG_POSTFIX d` is
  why deriving it from the executable name is wrong (`appfw-app-hosts.md` 2.10 / N12 / D23).
- Gates now read `cmake/**/*.cmake` and `scripts/**/*.py` for `x.md §N.M` references too (`check_cross_refs`); a
  sentence that must name a dead reference carries `<!-- drift-ok -->` on the same line.
- **Installing a plugin is a bundle**: `PluginManager::installPlugin()` copies one plugin (the module and its
  `<short_name>/` directory) into `<data>/plugins/<id>/` - `<data>/products/<product_id>/plugins/<id>/` for the product
  domain - and writes `installed.d/<id>.plugin` pointing at that directory; `uninstallPlugin()` deletes the
  registration and that bundle, never the plugin's data. `<id>` is the plugin name, or the module's stem when the
  name cannot be a file name (`isUsableRegistrationId()` also refuses a trailing '.' or space and the Windows device
  names CON/PRN/AUX/NUL/COM1-9/LPT1-9, because `<id>` is a directory name on both platforms); a location with no
  plugin or with more than one is refused. A reinstall **swaps**: `<id>` is renamed to `<id>.previous`, the staged
  `<id>.installing` takes its place, and only then is the old one deleted - so a failed copy *or* a failed swap leaves
  the previous install in place (a loaded module makes the first rename fail on Windows, which is reported, not
  papered over). Plugin data moved to `<data>/plugin-data/<name>` (it used to be `<data>/plugins/<name>`, which is now
  the install root); `Application::pluginInstallDirectory()` answers the root. Nothing below the install root is
  scanned - a bundle is found through its registration (`appfw-plugin-system.md` 2.7 / F6 / C12 / N8 / N9, trap 6.5).
- Trap: the derivation is deferred with `cmake_language(DEFER CALL)` because the caller links **after** `vn_add_plugin`.
  DEFER re-evaluates its arguments at execution time, where the function's parameters are gone - so the call is built
  through `cmake_language(EVAL CODE ...)` with the values inlined as literals, and empty lists passed as `__VN_NONE__`
  (an empty argument would be dropped and shift the parameters).
- T32 fixture: `tests/test_cli/product_plugin` builds `cli_product_fixture` with `PRODUCT vntest NO_INSTALL`; it links
  `libcli_fixture_dep` from `build/lib`, which no other module loads, so `state=loaded` proves the RUNPATH depth. The
  CTest is `vntest_cli_product_plugin` (`ProductPluginDeploys.cmake`).

## Document model

- The framework defines **document identity and lifetime only**: `Document` + `DocumentManager`; one per
  process, reachable as `Application::documentManager()`, created in `initialize()` before plugins load, so a
  plugin can register types in `load()`.
- Open = `open(payload)`: the opener is registered by the payload's C++ type; the framework does not
  interpret the payload, does not copy it and does not hold it. Refresh is the type's `reload()` action
  slot, not "replay `open(payload)`".
- A location is **`Vfs` + a virtual path**, not a bare `path`; core does not know `Vfs` (appfw does not link
  iobase).
- `DocumentSource` is a value type and is not derived; "no source" = an empty value. Saving goes through the
  registered document format: `DocumentManager::canSave` / `save` / `saveAs` run the type's `content` callback and a
  format's `write`; `Document::format()` names the format; the `Document` save virtuals are gone (F10, 2026-12-22).
- Three contracts: the `Vfs` is borrowed and must outlive the document; the `Vfs` is lock-free (one instance
  must not be touched by two threads); the payload is valid only during `open()`.
- The view layer exists only in `GuiApplication`: `DocumentView` + `DocumentViewRegistry` +
  `CentralDocumentHost`.
- A view is per **document instance**; `content()` is "the thing placed into the central area". A 2D view
  returns itself and a 3D view returns itself too ⇒ the host has one rule only: one page per instance.
- The central area is a single slot, and `setCentralWidget()` reparents (Qt recreates the native window) ⇒
  put one container there, set it once, and switch pages inside it with a `QStackedWidget`.
- Three displays have one source only (2026-10-28): `DocumentManager::current()` ⇒ the tab selection, the
  central-area content and the view `activate()` is called on, all derived in one place,
  `CentralDocumentHost::syncToCurrentDocument()`. Activating a floating window is only a `setCurrent()`
  request.
- While the current document floats, the central area shows an explanation page (`shownContent()`) and
  `currentView()` is still that document; the tab's context menu offers float / dock / close.
- Closing the current document: the manager emits `currentChanged(nullptr)` and then `closed`; in `closed`
  the host asks "the document that took over that slot" to become current, because the tab bar cannot
  express "nothing selected" (measured on Qt 6.10: `setCurrentIndex(-1)` is a no-op while tabs exist). With
  one or zero documents the bar is hidden.
- Each 3D document has its own `RenderControl` (its own surface / session / device / pipeline); only the
  DockPanel/Ribbon shell is shared at application level.
- No device-count ceiling: the old `VSG_MAX_DEVICES` = 4 one retired with the reference backend (2026-11-23).
  An attach the backend cannot serve still reports a reason (`deviceFailureMessage()` / `failureReason()`),
  and `RenderControl::init()` returns false and enters `Failed`.
- The multi-pane / shared-session machinery is gone: `RenderControl::present()`, a public
  `SceneView::removeWindowPass()` and the host "borrowing a page" no longer exist.
- Input reaches a view through one channel only: `SceneView`'s manipulator. Picking lives in the SDK;
  selection / highlight / rubber-band selection is business logic, and the framework has no selection state.

## Render control and viewer

- Construction only assembles; attach happens through `init()` / `initAsync()` or as a fallback on the first
  step. `init()` is synchronous and idempotent; it returns false while the surface is not laid out yet, and
  calling it again is the retry.
- `initAsync()` is just the coroutine spelling of `co_return init()`; it **does not suspend and does not go
  to the pool**. Device / session / pipeline and the warm-up frame are all paid once on the application
  thread (the longest measured stretch ~184 ms).
- Attach reads the scene graph (pipelines are built by passes and the warm-up has to record) ⇒ the host must
  not modify the scene from another thread while attach runs; there is no `isAttaching()` flag today, attach
  and content assembly on the application thread are naturally serial.
- `Viewer` is the **requesting half** of one render area: `viewerOptions()` / `setRecipe()` / `setStyle()` /
  `setShadingMode()` / `ownsPicture()` / `release(view)` / `view()` / `isActive()` / `takeArea()`. One area draws
  one picture; multi-pane is gone.
- If the host declares its own main pass on the area ⇒ `isActive()` is false and `takeArea()` does nothing;
  to take over, declare first or `release(view)` first.
- `ownsPicture()` is the recipe verbs' gate: true only while the view's live chain is absent or the viewer's. A host
  chain adopted **before the viewer's first build** (the demo: `install()` builds and adopts the chain before
  `initAsync()`) is NOT the viewer's - the old check compared only the viewer's remembered chain and missed it, so a
  recipe verb replaced the host's picture. The shell's recipe buttons (`set_pipeline_*`, `toggle_shadows`,
  `toggle_anti_aliasing`) ask this gate and grey; `isCurrentRenderPath()` answers false, so neither path is checked;
  the style buttons keep working through the host's chain. Each mode button's checked state asks the chain too
  (`canExpress(mode)` + `shadingMode() == mode`): a host forward chain and a deferred / full-screen chain both check
  Lit, a chain without a picture pass checks none, and the stored request stands in only before the first build.
- A central-area `setCentralWidget()` reparent recreates the native window ⇒ the `RenderControl` goes
  through `Pending -> Presenting` once.
- The picture's empty colour is `ViewStyle::background` (linear light, default `#333333`): `RenderControl` states the
  application palette's `QPalette::Window` on construction and on `GuiApplication::theme_changed` (requesting a
  frame), skipping a picture the host owns and a host-stated background (stored style differs from the last palette
  colour stated; stating the palette colour again resumes following). `PassChain::restyle` applies it as
  `attachments.color` on `picturePass()`; a deferred composite's `picturePass()` is `deferred_lighting`, not the
  present copy.

## Ribbon

- Tab/group identity, roles and order: see `.ai/design/appfw-ribbon.md`; the standard catalogue lives in
  app_shell and a plugin tab anchors with a role.
- Display controls are a base capability split into TWO dimensions: the two pipeline commands (`set_pipeline_forward` /
  `set_pipeline_deferred`) switch the structural path; the four non-Lit `set_shading_*` commands ask the chain's
  `canExpress` and answer NotApplicable (greyed) on Deferred, while `set_shading_lit` stays available and checked
  because the deferred picture means Lit. `toggle_shadows` / `toggle_anti_aliasing`
  are recipe switches (one field, one rebuild) and work on a picture the viewer owns; every recipe command is greyed
  while a host owns the picture. All nine declare `NeedsView` only and cast the target view to `gui::View3D`; the
  shell's View tab hosts their buttons. `model_viewer` owns no ribbon contribution.
- The state of a `setCommand()` item (button, menu item, Backstage) is **derived**: enabled follows
  `isCommandEnabled()` plus the `NeedsDocument` / `NeedsView` requirement on the dispatch target, the tooltip
  follows the description and the checked state comes from `setCheckedProvider()`; the implementation exists
  in one place, `src/gui/CommandBinding.hpp`. `setEnabled()` on a bound item is only a temporary effect. A greyed
  ribbon item visibly dims: `SvgIconEngine` fades SVG artwork for `QIcon::Disabled`, and `RibbonButton` restores the
  application palette's disabled `ButtonText` colour because the ribbon stylesheet otherwise flattens disabled onto
  the active colour.
- `gui::Menu` (`sdk/vine/appfw/gui/Menu.hpp`, `src/gui/Menu.cpp`) is a generic GUI popup menu: owns the native
  QMenu and every action is one menu-owned `RibbonAction` (`addAction(text, icon)` returns it unbound for
  `setCommand()`/event wiring; `addAction(text, on_trigger, icon, checked)` wires a callback and optional checked
  provider), plus `addSeparator()`, `addSubmenu()`, `isEmpty()`, `exec(Point)`. It trims leading/trailing/duplicate
  separators and empty submenus, sets tooltips visible on every level, and takes an optional non-owning
  `lifetime_guard` `QObject*` closing the menu on destruction. It knows no CommandManager/CommandPolicy/Application.
  Product-side `MeshSelectionMenu.hpp` applies `CommandPolicy` and binds `RibbonAction`s;
  `RenderControl::setContextMenuProvider()` receives a `Menu&` plus the click point, populates it, then SurfaceWindow
  appends `Fit to window` (`appfw-render-view.md` 2.13, `appfw-command-binding.md` 2.13).
- Window shortcuts are product-owned: MeshStudio's `MeshShortcuts.hpp` defines `MeshShortcut`, a window-level
  `QAction` over a `RibbonAction` bound through `CommandBinding` (`Qt::WindowShortcut`, removable on destruction);
  appfw has no shortcut class (`appfw-command-binding.md` 2.14).
- `RibbonAction::tooltip()` tracks the text written through the wrapper/binding (`Impl::tooltip_text`), because
  `QAction::toolTip()` falls back to the action text when no tooltip is set; reading the native getter back made
  `CommandBinding` treat the fallback as a caller-owned tooltip and drop the command description/refusal reason
  (`appfw-command-binding.md` P9). One helper maps an empty string to a single blank native tooltip for both the
  binding's apply callback and `setTooltip()`.
- A command started from the UI (`executeCommandFromUi`) closes the window's Backstage before dispatch, so the
  command's own form/picker is not left under the overlay. Navigation rows and page bodies do not; a command that
  opens the Backstage (About) runs after the close and wins.
- Backstage page order comes from the ROLE, not the load order: `appendIndexForRole` inserts an appended role-bearing
  page before the first page whose role value is HIGHER, so a product's `New` (110) / `Open` (120) / `Save` (130)
  pages read in that order although `app_shell` added `Plugins` (400) / `Help` (500) first. An explicit
  `before/after(anchor)` only looks BACKWARDS through pages already placed, so a host that loads first cannot anchor
  on a product's page - the role is the only order that works across load order.
- `CommandManager::commandFlags()` / `commandDescription()` read the cache made at registration; aliases
  resolve the same way as the execution entry.
- Do not leave row height to the style sheet: `min-height` constrains the content box only, so a 1 px bottom
  border makes the row taller (a Backstage item row 44 px ≠ a navigation row 40 px); use `setFixedHeight()`
  for the size and let the style sheet own colour and padding only.
- `border-*-color: palette(...)` does not necessarily resolve to the grey you want (`palette(midlight)` is
  white on this machine, so the line is drawn but invisible); use a neutral translucent grey
  `rgba(127,127,127,90)` for separators, which works on both light and dark backgrounds.
- In the default light palette `palette(midlight)` is `#ffffff` (the same colour as `Base`), so using it as a
  hover background gives no feedback; use `rgba(127,127,127,40)` / `rgba(127,127,127,70)` for hover / pressed.
- `QScrollArea::setWidget()` turns on `autoFillBackground` for the scrolled widget (it paints a block in the
  `Window` colour); call `setAutoFillBackground(false)` after setWidget, or a grey block appears on a
  transparent page.
- The top-level overlay window (Backstage) follows the main window: while dragging, synchronise the overlay
  geometry in the **same call**; relying on the main window's `Move` event depends on whether the platform
  dispatches it synchronously, and when queued the two windows are one frame apart.
- The status bar is a framework surface (`appfw-status-bar.md`): registered `StatusBarItem`s carry
  id/title/role/side/provider/overflowPriority and one borrowed content `Control`; `title` (translated, empty = omitted)
  and `overflowPriority` (higher survives longer, default 0; presets `StatusBarItem::kOverflowPriorityAction = 100`
  for stable action controls and `kOverflowPriorityReadout = -100` for passive variable readouts) are snapshotted at
  `addItem()` like id/role/side/provider; `addItem(item, StatusBarPlacement)` resolves same-side order (append/role order or
  before/after id or role, missing anchor falls back), and returns a `StatusBarPlaceResult` (`AlreadyAdded` carries the
  existing index; duplicate id/missing content/invalid anchor add nothing). Visibility has three independent facts:
  owner availability `setItemVisible()`, user choice `setItemUserVisible()` (menu-toggled), and computed overflow-hidden;
  effective `isItemVisible()` = all three; a presenter's offered toggle never overrides the user's hide; removal resets
  both to true. Right-clicking the bar or an item opens a `QMenu` object `statusBarVisibilityMenu` listing offered items
  with non-empty id+title in logical order (separator between left/right), checkable by user visibility; no listable
  item = no menu; menu created on demand, `WA_DeleteOnClose`, structural add/remove dismisses it, action connections
  use the bar's event-filter QObject as context and check the entry registration serial (stale action no-op). Overflow never squeezes: only offered+user-visible items compete for width; candidates sorted by
  overflowPriority desc then logical asc, greedy fit of whole natural sizeHint widths; a single oversized item also
  hides; recompute on add/remove/visibility/resize/show/container LayoutRequest; no generic per-item max width (content
  owns caps: selection summary 280, progress stage 260). `QStatusBar::messageChanged` schedules a relayout; `syncNative`
  explicitly reapplies container visibility after insertion so left items reinserted during a transient message (or
  hidden by Qt while it shows) return visible when the message clears. StatusBar uses a QObject event filter installed
  on the native bar and each item container for resize/show/layout/context-menu events; filter is owned by
  StatusBar::Impl and detached in `~StatusBar`. Items are parented to the native bar at add time before the first
  layout pass, so an immediately overflow-hidden item is still bar-owned rather than leaked. Native hidden items stay queryable/anchorable; `removeItem()`/`removeItems(provider)` hand the
  container back hidden/unparented and restore the wrapper's owns-native flag. The bar owns an item's NATIVE container
  and never the wrapper or content wrapper: delete wrappers only after removal. `numItems()`/`itemAt()` read the left
  block then the right block; the native mirror must pass QStatusBar's combined normal+permanent index for permanent
  widgets (`insertPermanentWidget` index = visible left count + right position; passing 0 with a left item warns and
  appends). `GuiApplicationData` keeps the progress item/presenter wrappers until after the main window and status bar
  are destroyed. The bar's row height is fixed from its font metrics (`font height + 14 px`), so adding/hiding/removing
  items never resizes the bar or moves the central area; the bar's item row keeps 6 px between cells and a 6 px inset
  at both bar ends, while each `StatusBarItem` container has zero horizontal/vertical inset and vertically centres its
  content. QStatusBar::reformat() recreates and zeroes the outer layout margins on item or strut changes, so the bar
  reapplies the end insets (outer left margin 4 + QStatusBar's fixed 2 px leading spacer = 6 px; right 6 px) after
  native changes, through a QStatusBar subclass event override and syncNative. Two zones divide by lifetime/role:
  Left is the variable/status zone (progress readout, selection summary; transient `showMessage()` replaces them),
  Right is the stable/action zone
  (anchored right: selection mode button and future action controls; right items laid left-to-right, a variable item
  that must outlast messages goes leftmost before fixed buttons and grows leftward). `overflowPriority` policy:
  action controls 100, default/neutral 0 (progress), variable readouts -100; on narrow bars passive readouts hide
  first, then neutral items, while action buttons stay. Controls that must move/hide/withdraw atomically stay in ONE
  `StatusBarItem` content (e.g. progress cluster); a stable action and a variable readout with different zone/
  lifetime are separate items coordinated by one presenter/provider (selection mode item on Right and selection
  summary item on Left). Do not derive bar height from the tallest item.
  The progress cluster is the first left-side item and reads slim square-cornered track (108 x 10 px, no border
  radius on track or chunk, no text painted on the chunk), fixed-width percentage readout (right-aligned, blank but
  space-reserved while indeterminate), close-glyph cancel control (18 x 18 px palette-painted glyph with translated
  tooltip), task-glyph + count background badge (tooltip `Background %1`), and message last (elided at 260 px with
  tooltip); only the message changes width and no control moves when the stage, percentage or
  indeterminate/determinate state changes. The glyphs are painted from
  palette text/disabled colours and re-tint on `PaletteChange`. The track, percentage and message follow the show gate
  TOGETHER (400 ms in, gone when the host leaves); a cluster kept up for the badge or the hide delay shows NO track,
  percentage or message. A presenter takes ONE `ProgressHost::currentView()` per refresh (chain + active from one
  lock) and writes the WHOLE cluster every time - no partial updates, so a stale value from the previous run is
  impossible. `showMessage()` passes its timeout to Qt. A host waiting for the user (`OperationProgress::waiting()` /
  `ProgressWait`) is omitted from the presentation reads (`currentView()`, `currentSnapshot()`, the snapshots) together
  with the foreground chain it blocks - occupancy queries still count it - so presenters need no waiting filter of
  their own (track/percentage/cancel/stage hide, show delay restarts on resume; task list omits the row, console prints
  nothing). A stop request (`cancelSource.stop_requested()`, published by `changed()`) disables the cancel control and
  shows "Cancelling…" until the host unwinds; the task list shows the same stage text and a disabled cancel.
- Selection presentation (`appfw-selection.md` 2.10-2.11, plugin ABI 53u; option icon 54u; summary ability 55u):
  `gui::SelectionDomains` is a view ability (`SelectionDomains.hpp`, key function in appfw) with `selectionDomains()`
  borrowed non-empty ordered `SelectionDomainOption{id,label,icon}` table (icon optional presentation, null =
  text-only/fallback glyph), string-id `activeSelectionDomain()` (empty for an unoffered internal domain),
  `setActiveSelectionDomain(const String&)` (`false` on empty/unknown, `true` including same-value no-op) and the one
  `Event<SelectionDomains, EventArgs> activeSelectionDomainChanged` fired after state update. `gui::SelectionSummary`
  (`SelectionSummary.hpp`) is the second view ability: `selectionSummary()` returns a product-translated summary
  (single item name, or a short count-and-noun phrase from a singular/plural `%1` template such as `3 faces` / `3面`
  with NO total count, empty when nothing selected), `selectionSummaryChanged` fires when the displayed text changes;
  only presentation text crosses (no sets/keys/ids). Product views compute and cache the summary; typed APIs use
  `activeDomain()` / `setActiveDomain(SelectionDomain)` to avoid the getter-name collision. BrepStudio supplies
  `:/brepstudio/icons/select_{part,face,edge,body}.svg`, MeshStudio `:/meshstudio/icons/select_{node,triangle}.svg`;
  MeshStudio's old `activeSelectionDomainChanged` signal and both structure-panel combos AND selection/domain
  readouts are gone (panels keep tree/visibility; Mesh keeps size). `CentralDocumentHost::currentViewChanged`
  carries `CurrentViewEventArgs::view()` and is not replayed (read `currentView()` once after connecting); closing the
  current document announces null before `closed` destroys the view. `app_shell`'s `SelectionStatusPresenter` owns
  TWO `StatusBarItem`s (both role `Document`, provider `app_shell`, Qt-free Pimpl), each with one direct content control:
  `app_shell.statusbar.selection_mode` on Right (title `Selection mode`, `kOverflowPriorityAction`) holds the icon-only
  `QToolButton` `selectionModeButton` (22 x 22, InstantPopup, `::menu-indicator` and `::menu-button` suppressed to no
  arrow/0 width so the icon stays centred; popup `QMenu` of option icon+label checkable actions, NO combobox);
  `app_shell.statusbar.selection_summary` on Left (title `Selection info`, `kOverflowPriorityReadout`) holds the plain
  `QLabel` `selectionSummary` (hidden when empty, elided at 280 px, full tooltip). The right action stays anchored
  while the left summary grows or a transient message replaces left items; each item is offered only while its own
  content exists (mode while options exist, summary while text non-empty), so a summary-only view shows the summary
  item alone and a domains-only view shows the mode item alone. The button mirrors the active option icon/tooltip
  (fallback `:/icons/select_mode.svg`), the menu checks the active id, user picks call the ability, external changes
  mirror silently, refused picks re-mirror; summary changes update the label and summary item. Unload withdraws both
  via `StatusBar::removeItems("app_shell")` before deleting wrappers.
  Teardown guards the native bar with `QPointer<QWidget>` (window destroyed first or the item removed externally then
  window destroyed) before dereferencing the borrowed `StatusBar*`.

## Dock panels

- `DockPanelManager` (on `MainWindow`) IS the registry of live panels: `createPanel` (the one factory) /
  `addPanel`, `findById` / `findByTitle`, `panels()`, `removePanel` (a closing panel may veto via `onClosing()`), and
  the window owns them until removed. The panel `id` is the lookup and layout key; `addPanel` refuses a duplicate, a
  missing `setWindow()`, and an area that is not exactly one side, and returns bool. There is no document-type → panel
  declaration: the panel follows the current document itself.
- A `DockPanel` wrapper is detached (constructed with no impl), so `attach()` installs the `UIElement` destroyed hook
  through `attachImpl()`: the wrapper self-destructs with its pane when the window goes away. `setId` is fixed after
  registration.
- A PANEL'S EXTENT IS DOCK-LAYOUT STATE: `DockingPaneGeometry` owns `defaultPaneSize()` (200x200),
  `minimumPaneSize()` (120x80) and `makePanePage()` (`QSizePolicy::Ignored` both axes); `DockingPaneContainer` (and
  the tab group) answers `sizeHint()` from its declared creation size, `minimumSizeHint()` from `minimumPaneSize()`,
  sets `SetNoConstraint` on its outer layout, and `setPageWidget()`/the tab stack bind every client page.
  `DockPanelManager` passes defaultPaneSize(); the `DockPanel` adapter has no size-policy patch. A page cannot take its policy back or set a minimum that pushes the splitter
  (`DockPanelSizingTest.*`, `BrepStudioTest.StructurePanelSelectionSyncDoesNotResizeOrExpandItsDockPane`). Do not
  move the rule back into a product page or a one-place setter content can undo. A window resize also leaves a
  docked pane's width/height alone: `updateAllSplitters()` returns whether its splitter subtree holds the central
  client and every parent marks that branch as the stretching one, so extra space goes to the central area, not to
  the panels (`DockPanelSizingTest.ResizingTheWindowLeavesDockedPaneExtentsAlone`).
- The managed set is derived from the live panes' `userData`: a pane destroyed with the window takes its entry with it
  (nothing to unregister); `removePanel()` clears the association before deleting a wrapper whose pane stays alive.
- A pane is created WHERE IT DOCKS (`createPane(pos, neighbour)`), never floated and docked afterwards: the library's
  tab group adopts only the pane's CLIENT widget, so a floated container stays a top-level tool window for good (a
  window of docked panels started as a stack of floating boxes). A docked pane is `show()`n after docking - a splitter
  that is already laid out does not show a child that was never shown - and a tab child never is (6.2 of the design
  doc).
- One placement decision (`dockPlacementFor()` -> `DockPlacement` in `DockPlacement.hpp`): position AND neighbour
  together, because the library takes both and a wrong pairing docks beside a neighbour instead of tabbing into it. A
  placement names the tab group that side already holds (or the side itself, `dockRight` when the value is not one
  side). The neighbour (`tabNeighbourFor`, file-local) is the first pane that is on that side IN THE LIVE TREE
  (`dockPositionOf`), expressed as the TAB GROUP that holds it. `dockIntoGroup()` is the placement plus `dockPane()`
  plus `revealPane()`, and `addPanel()` (before the pane exists - `createPane()` takes the placement),
  `DockPanel::expand()` and `setFloating(false)` all use it, so expanding a side's panels rebuilds its group instead of
  stacking splits. A pane's home side lives on the panel (`Impl::home_area`), not in a Qt property on the pane, and
  `liveSide()` is the one "side the live tree says" answer behind `dockArea()` and `rememberSide()`.
  `tabGroupHolding()` is the one "which group holds this member" answer (neighbour rule and the content swap both read
  it).
- CLOSING A PANEL HIDES IT: the hook installed on the pane (`DockPanel::CloseRequest::answer`, defined in the private
  `src/gui/DockPanelRequest.hpp`) asks `onClosing()` (a veto leaves everything), then `collapse()` and refuses the
  library's close. The library asks that hook on TWO paths - the title button and a tab group letting a member go - and
  our own commands travel the second one, so `collapse()` and `setFloating(true)` remove it for their duration
  (`MutedCloseRequest`). That is the rule; the old `Impl::collapsing` flag only covered the collapse path and let
  floating a tab raise a close prompt.
- STATE REACHES THE PANE: `attach()` applies title, id AND `features` - default `DockFeatures::All`, the pane's own
  default, so `None` really means no close button. `setContent()` on a TAB MEMBER replaces that group's stack page
  (`DockingPaneTabbedContainer::replaceClientWidget()`, added to the vendored library): setting the container's client
  alone reparents the widget into a container the window does not show, and the tab keeps the old page. `content()`
  names only what the pane shows.
- THE PUBLIC HEADER NAMES NO DOCKING-LIBRARY TYPE: its headers are not installed, so `DockPanel.hpp` declares the
  nested `CloseRequest` / `MutedCloseRequest` by name only, the definitions live in the private `DockPanelRequest.hpp`,
  and `attach()` takes `UIObject*` (the pane downcast stays in the .cpp).
- `removePanel()` asks `onClosing()` itself, once, for EVERY state: the library's close asks only for a tab member,
  so a docked panel used to be destroyed without being asked.
- Presence is one value: `state()` (`Detached`/`Collapsed`/`Docked`/`Tabbed`/`Floating`/`Pinned`), with `isDocked()` /
  `isTabbed()` / `isCollapsed()` / `isPinned()` / `isFloating()` as its cases and `isOnScreen()` the derived question
  (docked/tabbed/floating; NOT `Control::isVisible()`, whose answer for a tab child is the hidden container).
  `dockArea()` reads the live tree while the pane is in it and the home side while it is not; `onScreenChanged` fires
  from collapse/expand/pin/unpin/float/close. `toggleOnScreen()` is the three-state rule (collapse / expand /
  unpin), and `DockPanelToggles` is only the ribbon over it, keeping one `vn::Connection` per panel and owning the
  check state through it - the object must outlive its buttons, and a panel must outlive its toggle.
- A START STATE IS THE INSTALLER'S STATEMENT: dock every panel first, then collapse the ones that start hidden, or the
  side carries one splitter per panel on the way in.
- BrepStudio docks its Information and Structure panels visible at start and offers them on `brepstudio.tab.view`
  after its Edit tab (one `Document` group of `DockPanelToggles`); closing a panel hides it and its toggle restores
  it. Product-private panel icon headers must not share RobotStudio's `PanelIcons.hpp` include name (BrepStudio uses
  `BrepPanelIcons.hpp`).

## Commands

- Arguments are only **carried**: `executeCommandLineAsync(line)` tokenises (`tokenizeCommandLine`, Windows C
  runtime quoting rules), the remaining tokens go into `CommandArguments` and the command reads them from
  `context.arguments()`; the meaning (positional, `--name`, missing, type) belongs to the command.
- Arguments are **not written into the command object**: the instance is default-constructed by the factory
  and destroyed after the run; the exception is binding them into a local struct at the top of `execute()`.
- History and `executing` / `executed` record `args_record = toString()`, which round-trips identically with
  `tokenizeCommandLine` ⇒ replayable.
- The instance entry `executeCommandAsync(Command*, target)` takes no arguments (the fields are the
  arguments); a blank line is rejected before dispatch.
- Argument variants use an **explicit mode token** (`size` / `corners`, plus a unique unambiguous
  abbreviation), never inference from the argument count; the mode goes into `args_record` first, so replay
  does not drift.
- Availability has two named answers: `CommandManager::commandAvailability(name, ctx)` is the **full** one
  (cached declared requirements, then `Command::availability()` on a throwaway instance) and
  `declaredCommandAvailability()` is the cheap half the CLI listing uses — a listing walks every command and
  must not build them. A factory that returns nothing, or an `availability()` that throws, answers
  `Unavailable` with a diagnostic `detail` and a log line instead of throwing out of a refresh.
- A dynamic fact is announced, not polled: its owner calls `CommandManager::notifyAvailabilityChanged()`
  once per change, and every `CommandBinding` re-asks through `availabilityChanged`. One notification is
  priced per bound item, so a producer must not notify per frame.
- The busy gate's ambient half (a `ProgressHost` no chain explains: the startup sink, an embedder's block) is
  announced by the manager itself: it watches the process-wide `ProgressHost::changed()`, records the sampled
  `GateState` and fires only when the ANSWER moves, so a command's own host push/pop stays silent. Without this,
  the catalogue built during the boot stays greyed forever (the startup host is gone but nothing announced it).
- `CommandAvailabilityReason` has two values beyond the declared checks: `NotApplicable` (the command's own
  refuse) and `Unavailable` (it could not be asked); `commandAvailabilityReasonName()` (CommandDocumentVocabulary.hpp)
  must name both.
- `AppConfig::commands` (`CommandPolicy`) is the PRODUCT's answer, fixed at construction: `excluded` is refused by
  `registerCommand()` before the factory runs (info log, not a warning) and by `registerAlias()` for an excluded
  spelling or target (`CommandPolicy::isExcluded()` is the one predicate both funnels read), so the name is unknown
  to the listing, `help`, the console and the alias map; `hidden` stays
  registered and runnable and only keeps off generated items (`CommandPolicy::isShown()`, asked by
  `gui::buildCommandGroup()` / `gui::addBackstageCommand()` in `gui/CommandItems.hpp` BEFORE creating an item; an
  empty group, tab or navigation page is not added, and a divider survives only between two shown entries). The
  user's `commands.disabled` preference is a separate fact, and hiding is never enforcement — a command that must not
  run is excluded. There is no `denied` state: "visible but refuses" is `Command::availability()`. A spelling is
  either a command or an alias, never both (either registration order is refused). A policy name that matched nothing
  is a typo, and `Application::run()` reports it after the startup phase
  (`CommandManager::unmatchedCommandPolicyNames()`, one warning per name).
- A GUI command item runs its command through `gui::executeCommandFromUi(name)` (`sdk/vine/appfw/gui/CommandTarget.hpp`):
  a non-empty declaration opens `gui::CommandParameterDialog` (one row per parameter, the description as the
  label, the default written with `CommandValue::toString()`, kind to widget, a set drop-down for several sets) and
  the answer is dispatched as the text entry's record (discriminant + `--name value`); no declaration ⇒ dispatch
  with no arguments, cancel ⇒ nothing at all. The form keeps no grammar: it refuses only a blank required field or
  unreadable number, and an empty optional row is OMITTED (a whole-number editor always sends its value).
  Traps: `QDoubleValidator` defaults to the system locale while the row is read with `QString::toDouble()` (C
  locale) - pin `setLocale(QLocale::c())`; the set drop-down must live outside the rebuilt content, or changing it
  deletes the sender mid-signal.
- A parameter form is an OWNED WINDOW of `MainWindow::current()` and carries `Qt::WA_QuitOnClose = false`
  (`showArgumentsFormNow`): a parentless form is a PRIMARY window, so closing the main window neither closed it nor
  quit the application. The collector's `arguments_form` is a raw pointer, released only while
  `arguments_form_alive` (a `QPointer`) holds the widget, because the wrapper deletes itself with its widget
  (`appfw-command-arguments.md` 6.13, `ADR-2026-12-01-parameter-collection-is-one-modeless-seam.md` correction).
- A console line's detached dispatch is the named coroutine `VisualUserIO::Impl::reportCommandResult()`, never an
  immediately invoked capturing coroutine lambda: a coroutine lambda's captures sit in the closure temporary, which
  dies at the end of the full expression while the run is suspended at its first `co_await` (the `async_global.hpp`
  caveat) - the resumed run read the dead `declared` vector (`appfw-console-result-reads-dead-coroutine-closure.md`).
  Pass values as coroutine parameters; they are copied into the frame.
- A collection may be asked for from ANY thread: `VisualUserIO::readInputAsync` has the form's show posted to the
  application thread and resumes the caller with the answer, and answers `nullopt` when there is no event loop to show
  it on. It does NOT fall back to the console's item-by-item prompts - that made the surface depend on the caller's
  thread and waits forever when no console panel is bound (`appfw-command-arguments.md` 6.16 / T21,
  `GuiTest.ACommandNeedingInteractionFromAWorkerShowsTheForm`).
- The base `UserIO::readInputAsync()` (item-by-item prompts) is covered in `test_appfw` by `UserIOPromptTest`: it
  derives a scripted `UserIO`, because the collector reaches only the single-item reads - no production seam is
  needed. A host that overrides ONLY the older three-parameter seam must re-expose the request overload for its own
  callers (`using UserIO::readInputAsync;`); the dispatcher calls through `UserIO*`, so virtual dispatch still reaches
  its override (`appfw-command-arguments.md` T10).
- `test_appfw`'s `CommandArgumentsManagerTest` pins `ConsoleUserIO::setNonInteractive(true)` in `SetUp`: the cases
  assert the non-interactive answers (missing required parameter = `InvalidArguments` + usage), and `isInteractive()`
  reads stdin - a suite run from a developer's terminal would otherwise legitimately prompt and the case would read
  `Cancelled`. Pin a host's interactivity in the fixture; never inherit it from the terminal.
- The GUI entries are thread-agnostic for the same reason: both `gui::executeCommandFromUi()` overloads post
  themselves through ONE helper (`postedToApplicationThread()` in `CommandTarget.cpp`) when called elsewhere - they
  close the Backstage and resolve the target before they ask, so those widget writes must not happen on the caller's
  thread; the values overload dispatches what it states and opens no form
  (`GuiTest.AFormCommandStartedFromAWorkerAsksOnTheApplicationThread`,
  `GuiTest.AValuesCommandStartedFromAWorkerDispatchesOnTheApplicationThread`).
- **A command is an entry point, not the home of the domain** (`appfw-command-manager.md` 2.10): the body owns the
  declaration, identity, host words (progress / cancel / worker hop / target / `UserIO` / children) and the mapping
  to `CommandResult`; the algorithm, format rule or edit rule lives in an image every consumer can link (a framework
  module or a product `kit/`), because a plugin is a `MODULE` no other image can link. Parsing is dispatch's, not the
  body's. Domain workflow composition (`kit::runOperations`) is the library's; host orchestration (`OpenRobotFile`)
  stays in the command. No action layer above `Command`. Test of the split: the library links no `vn::Appfw` /
  `vn::Graphics` and a suite drives it headless.

## Public surface

- SDK text is always `vn::String` (literals are written `u8"…"`); base's progress module uses `std::string`
  and the appfw boundary converts once with `as_std_str()`.
- Advancing a phase is called `setDone(double)`; whether it is countable is answered only by
  `std::optional<double> fraction()`.
- The cross-thread helpers live on `MainThreadDispatcher`'s static surface: `isMainThread` / `hasEventLoop` /
  `postToMainThread` / `invokeOnMainThread` / `resumeOnMainThread`; the instance carries only
  `deliverPostedCalls()`.
- `Application::d` is private now; leaves go through `dptr()`; `argv()` returns `char* const*`.

## Known gaps

- `MeshLoader::load()` / `loadMerged()` take only a path or a stream and have no `Vfs` entry ⇒ the document
  model's "`Vfs` + virtual path" cannot read a model file today.
- 3D documents are unlimited in count but each owns a device (memory + compilation); device sharing is S10b.

## Translation

- Source strings in the code are **English**; Chinese lives in `<module>/res/translations/<id>_zh_CN.ts`;
  there is no `en` directory, and a missing translation falls back to English.
- A whole sentence with parameters uses `formatQt(translate("appfw", "… %1 …"), value…)`
  (`src/TextConversion.hpp`, the same semantics as `QString::arg`); never concatenate fragments. The standard
  dialect is core's `vn::format` (`vine/Format.hpp`, `{}`, plus a String-list overload).
- A framework `String` reaches Qt's text types only through `src/TextConversion.hpp`
  (`vn::appfw::detail::toQString` / `fromQString` / `toQByteArray` / `fromQByteArray`); never convert one with
  `QString::fromUtf8` / `String::fromUtf16` at a call site. A filesystem path's text goes through the same header
  (`toQString(path)` / `toPath` / `toUtf8(path)`), and the log side's `toUtf8View` / `toUtf8` delegate to
  `String::std_str_view()` / `as_std_str()`. In a `gui` TU the name must be qualified:
  `vn::appfw::gui::detail` (`CommandBinding.hpp`, `TableStyle.hpp`) shadows the module's `detail`.
- `system` = the system language: on Windows it is the OS UI language (do not trust `LANG`, MSYS / Git Bash /
  a VS Code terminal carries one), on Unix it is `QLocale::system()`.
- Changing a string ⇒ run `lupdate -locations none -no-obsolete <module>/src <module>/sdk -ts <file>` in the
  same commit and add the Chinese.

## Product identity update (2026-12-01)

- The former `model-viewer` product is now `meshstudio` (display name `Vine Mesh Studio`); its product plugin and C++ namespace are `meshstudio`.
- The MeshStudio plugin keeps its UUID. `AppConfig::name` remains `Vine`; only the product-scoped plugin root and disable preference use the new ID.
- `brepstudio` now has GUI and console (`brepstudio-cli`) front ends, a kit and its product plugin; `robotstudio` has its GUI front end, kit and product plugin.


## Display request: recipe and style (2026-12-03, decided)

- `ViewerOptions` mixes two costs. The decided model (ADR-2026-12-03) is `PipelineRecipe` (`path` / `shadows` / `samples` /
  off-screen sizes / `layer_mask` / overlay EXISTENCE; a change = one build) + `ViewStyle` (`mode` + overlay VISIBILITY;
  a change never builds); `ViewerOptions` becomes `{recipe, style}`.
- Verbs: `setRecipe` (differential, one build in the VIEW's scope), `setStyle` (one declaration diff, replayed by every
  rebuild), `setViewerOptions` (routes by whether the recipe changed), `setShadingMode` (one-line `setStyle`).
- Invariants: `style.mode != Lit => recipe.path == Forward` (an incoherent pair is refused, not repaired - this replaces
  the `builtPath` idea and the ribbon's "two groups are exclusive" policy); the viewer builds only the chain it adopted
  (a host `present(pass)` or `setChain(...)` makes the recipe verbs refuse); a rebuild passes the view as `owner` so rows
  restate in place.
- Two cost traps found 2026-12-03: built-in programs are new objects per call (`makeProgram`) and vk keys the program
  cache by the description pointer, so even a mode switch recompiles; and `Viewer::buildPipeline` builds without `owner`,
  so a rebuild is a new scope. Backlog `T93` / `T94` fix them before the display split moves the API.
- Batches: B1 `T93`, B2 `T94`, B3 `ViewStyle`, B4 `PipelineRecipe` + coherence, B5 ownership, B6 the command layer
  (`StyleCommand` / `RecipeCommand`), B7 `S8` + `S9`. Tests that change: `RenderControlTest.ADeferredViewerSwitchesChainOnlyWhenTheRequestNeedsIt`,
  `ARebuildCarriesTheLiveChainsRuntimeChoices`, `AppShellDisplayTest`'s host-chain case.

## Display request, revised: split by what it owns (2026-12-03, supersedes the entry above)

- The axis is WHAT A VALUE OWNS, not what a change costs: a `ViewStyle` field is a fact ONE `PassDesc` carries
  (`program_override` / `polygon_mode` / `enabled`); everything else is a `PipelineRecipe` field (row existence, target
  existence and shape, and facts stated on every row such as `layer_mask`). Cost is the corollary. The peer pairs and
  their axis: Vulkan PSO vs dynamic state, Filament `RenderTarget` vs `View`, Unreal project settings vs
  `FEngineShowFlags`, Blender target vs `View3DShading`.
- Three review findings landed with it: (a) a scoped `applyPlan` NEVER removes (`PassTable::applyValidatedPlan`), so a
  rebuild that passes the view as `owner` would keep a dropped pass - open as `T95` (scoped REPLACE), which `T94` now
  depends on; (b) `setStyle` can be REFUSED (the chain's own rule, or a frame in flight), so `StyleCommand` /
  `RecipeCommand` carry an outcome and availability needs an ASK - `PassChain::canExpress`; (c) a style verb through a
  host's chain must NOT write the viewer's style, and the checked state reads the live chain (falling back to the
  request) - that is what closes the old "request stops describing the picture" fact.
- `BuiltinPipeline::effectivePath` and `BuiltinPipelineDesc::mode` are DELETED (`B4`): the pass set is decided by recipe
  fields only, so a non-Lit mode no longer builds forward and `Deferred + Flat` is a refusal. `ViewerOptions` keeps no
  live setter (`D13`); it is the construction pair.
- Batches: B1 `T93` (a shared program factory), B2 `T95`, B3 `T94`, B4 delete the repair, B5 `ViewStyle` +
  `canExpress`, B6 `PipelineRecipe`, B7 ownership + truth, B8 the command layer + `S8` / `S9`.

## Display split landed (2026-12-03, batches B1-B8)

- `B1` every built-in program factory holds a `static const` handle (one object per text, process-wide):
  `fullscreenCopyProgram` keys on (attachment, channels). Pin: `EmbeddedShadersTest.EveryBuiltInProgramIsOneObjectPerText`.
  One trap the ADR predicted: a static handed out as an `intrusive_ptr` must be owned by the static, and the identity
  has to be process-wide because the vk cache is keyed by the description pointer.
- `B2` `PlanScope { Merge, Replace }` on `applyPlan(plan, owner, scope)`; `PassChain`'s commit passes `Replace` (its rows
  ARE the shape). Pin: `PlanTest.AScopedReplaceDropsTheRowsItNoLongerStatesAndOnlyThose`.
- `B3` the viewer builds with the VIEW as `owner` (rows restate in place, dropped rows leave). **Deviation**: still a
  new chain object in that scope, not a restatement into one held chain - same observable contract, no consumer of
  chain identity.
- `B4` `BuiltinPipeline::effectivePath` and `BuiltinPipelineDesc::mode` deleted; the shadow pass follows the recipe field
  and no longer the mode (a chain styled Unlit keeps its map and does not sample it). `PassChain::canExpress(mode)` is
  the ask `setShadingMode` used to answer by writing.
- `B5`-`B7` `ViewOptions.hpp` is now `PipelineRecipe` (row/target existence, shape, `layer_mask`) + `ViewStyle`
  (`mode`, `show_gizmo`, `show_stats`) + `ViewerOptions` as the construction pair with NO live setter. `Viewer` keeps
  the chain it built, so `setRecipe` can refuse a host's picture and `setStyle` can decide to remember or not.
  `setStyle` writes the stored style only for a chain the viewer built (a host chain's mode reads through it, and the
  ribbon's provider reads the LIVE chain, falling back to the request).
- `B8` `StyleCommand` / `RecipeCommand` (one `choose` each, an outcome carried), availability asks `canExpress` and the
  field's own precondition; `toggle_shadows` / `toggle_anti_aliasing` are real (`recipe.shadows`, `recipe.samples`).
- Trap met twice this session: a `namespace {` opened at the top of a file that already had a helper namespace closed
  early compiles into "unknown type `intrusive_ptr`" at the first public function - read the file's brace balance
  before inserting.
- Tests that changed name/meaning: `ADeferredViewerSwitchesChainOnlyWhenTheRequestNeedsIt` ->
  `ADeferredViewerRefusesANonLitModeAndKeepsItsPicture`; `ARebuildCarriesTheLiveChainsRuntimeChoices` ->
  `ARebuildReplaysTheWholeStyleOnTheNewChain`; the two deferred/non-Lit geometry tests became one refusal test; the
  shadow test now pins the recipe field.

## EventBus

- Admission and the stop handshake live in one type, `StopGate` (`EventBus.cpp`): `Ticket` admits a call,
  `request(Deadline)` answers `Perform` / `Completed` / `Reentrant` / `TimedOut`, and `finish(clean)` publishes the
  outcome. `shutdown()`, `shutdownGracefully()` and `~EventBus()` differ only in what they do after `Perform`.
- `Deadline::max()` means "no bound", so one `request()` and one `awaitCallers()` cover the bounded and the unbounded
  wait instead of two functions each.
- The delivery thread mode is a `SubscriptionState` property, not a channel entry's: a parked `PendingDelivery` reads
  it from the state it already holds, and the queued lambda captures only a `DeliveryTask`.
- Two locks, two facts: `Impl::channels_mutex` decides which channels exist (exclusive only for `subscribe()`), a
  channel's own mutex decides its list and is always taken while the map lock is held.
- TSan over `test_gui` (2026-11-18): 12 reports, all Qt's DBus / `QWaitCondition` teardown inside the fixture's
  `QCoreApplication` destruction, none with a frame in `EventBus.cpp`; the repo's TSan gate is graphics-scoped, so a
  clean `test_gui` TSan run is not something to expect. `scripts/asan_check.sh` is the EventBus gate.

## Display model, iteration 2 (2026-12-03, after `B1`-`B8`)

- **A style statement is ONE plan.** `PassChain::restyle(PictureStyle, rows)` states the picture's style (`mode` +
  `cull_backfaces`) and the other rows (an overlay's `enabled`) in ONE plan; `setShadingMode(mode)` is the mode-alone
  verb, and `restate(desc)` / `restate(std::span<const PassDesc>)` are the general per-row forms. The table follows
  only a shape the engine took. `Viewer::Impl::styleChain` reads every field off the LIVE chain (`style()`,
  `isPassEnabled(role)`) and states only the differences, so an equal style commits nothing (a host may restate its
  style on every refresh - a model change, a repaint). Before: three plan applications per statement, and a refusal
  between two of them left the picture half styled.
- **One authority for "can this picture express this mode".** `BuiltinPipeline::canExpress(desc, mode)` answers from
  the DESCRIPTION (`mode == Lit || path == Forward`); `PassChain::canExpress(mode)` answers from the built picture
  pass (`DrawKind::Scene`). A viewer asks the builder before a rebuild - asking the chain would mean building it, and
  the build already restates the view's rows - and the ribbon asks the chain. `T14`
  (`PassChainTest.TheBuildersModeAnswerAgreesWithTheChainItBuilds`) ties the two answers together.
- **Trap found on the way**: `BuiltinPipeline.hpp` still carried a doc block for the deleted `effectivePath` (teaching
  "a Deferred request carrying a non-Lit mode is built forward"), `ShadingMode.hpp` and `graphics-rendering.md` §2.7
  still said the mode decides the shadow pass, and `appfw-render-surface.md` §2.2 still called the withdrawn
  `setViewerOptions`. Since `B4` a mode never decides a pass set: a chain styled Unlit keeps its declared map and does
  not sample it. Grep a retired symbol in `src/` and `.ai/design/` after every rename - the code compiled the whole
  time.

## Display model, iteration 3 (2026-12-03, the path asks)

- **The two description-side asks take the PATH, not a desc**: `BuiltinPipeline::canExpress(path, mode)` and the new
  `canSample(path, samples)`. The path is the whole answer for both (only the forward picture has a geometry pass, and
  only it can be multisampled), and every consumer - the viewer's pre-rebuild check, the ribbon's mode-group guard,
  the AA button's grey - holds a `PipelineRecipe`, not a `BuiltinPipelineDesc`. `buildDeferredPath`'s
  `samples_refused_on_deferred_path` refusal now calls `canSample`, so ask and refusal are one predicate (`T16`).
- **The AA button asks the count the click would STATE** (`choose(next)` on a copy, then `canSample(next.path,
  next.samples)`): asking about the current count would leave the toggle one-directional and would not offer the way
  back from a picture that somehow carries samples on the deferred path.
- **`takeArea` asks `ownsPicture()` before building**: an area another view already presents keeps its picture, so the
  second viewer builds nothing (and emits no second-presentation diagnostic). The present half stays independent: a
  chain the HOST adopted on this view is still declared (`RenderControlTest.ASecondViewersTakeArea...`, red without
  the guard).
- **`ViewerOptions`' note is about ACCEPTANCE, not holding**: `setRecipe` refuses an incoherent pair, so a pair a live
  viewer accepted is coherent; a pair handed at construction (or completed by `setStyle` before the first picture) is
  validated where it becomes a picture, and the first build refuses it with the viewer's own sentence.
- Another leftover of the split found by reading tests: `RenderControlTest`'s `barePane` doc still described
  `Viewer::addView`. Tests teach the API too - grep `src/` AND `tests/` for a withdrawn name.

## Display switches carry their checked state (2026-12-04)

- **The two recipe switches were uncheckable.** `toggle_shadows` / `toggle_anti_aliasing` passed an empty checked
  predicate to `buildCommandGroup`, so `CommandBinding::checkedNow()` answered `nullopt` and `RibbonButton` never
  called `setCheckable(true)`: the click rebuilt the picture, but the button never showed the mode. They now pass
  `isShadowsEnabled()` / `isAntiAliasingEnabled()` (`ShadingModeCommands.hpp`) - the request fact
  (`recipe.shadows`, `recipe.samples > 1`) under the same `ownsPicture()` gate as `isCurrentRenderPath()`, so a
  host's picture checks neither switch. Shadows report true by default (`shadows = true`), AA false (`samples = 1`).
- **A checked provider is part of a toggle command's definition, not an optional extra.** All nine Render-tab
  buttons now carry one; the empty `{}` on a new display switch is the defect this fixes
  (`AppShellDisplayTest.ThePipelineAndItsFeaturesAreSeparateSwitches` S8/S9 assert the provider follows the request).

## Commands and progress: one child-start question, one transition publish (2026-12-06)

- **`Context::beginChild(name)`** is the ONE child-start answer (one live child + the chain's depth budget); the four
  `executeChild` shapes no longer repeat the pair before their hop. A refusal leaves the slot free; `ChildGuard`
  releases a claim. The instance overload checks `command == nullptr` first - only a real instance has a name.
- **A frame computes its task title once** (`description()` else `name()`): the host's `title` and the label a stage
  borrows are the same words (`G1`), so the bar cannot name one execution two ways.
- **`ProgressHost::scope()` publishes a stage transition exactly once**: the reset announces itself only when
  `ProgressIndicator::announcedPosition()` was non-zero; otherwise `scope()` publishes the label. Publishing
  unconditionally announced the same state twice on every rename after progress. Pinned both directions by
  `ProgressHostTest.ScopePublishesTheNewStageAtTheResetPosition` (size 1) and
  `ProgressHostTest.ScopePublishesALabelChangeTheResetCannotAnnounce`.
- **`StartupProgress` holds ONE stage scope**: a counted stage takes steps, an indeterminate one takes none (the
  scope holds the bar at zero), and the stage is named through `host.scope()`, which stores the label BEFORE the
  reset - a transition is never announced under the previous stage's name
  (`StartupProgressTest.ANewStageIsAnnouncedUnderItsOwnName`).



## Commands: a typed call has two shapes (2026-12-08)

- **`CommandArguments::fromValues` takes an initializer list OR a `std::vector` of the same pairs.** The vector form is
  for a caller whose entries depend on a value it just read (robotstudio's geometry pages state `size` for a primitive
  row and `input` for a mesh row); both build one proposed carrier and reach one canonical record
  (`CommandArgumentsTest.ARunTimeValueListIsTheSameTypedCall`). A braced list still selects the initializer-list
  overload.

## Close vocabulary: one fact, one presentation (2026-12-08)

- **`CloseResult` stores ONE fact**: the answering rule (`CloseRefusal`, `None` = closed) plus its sentence, and
  `isClosed()` is `refusal() == CloseRefusal::None`. The constructor is `(CloseRefusal, String = {})`; the default
  constructor is deleted - it used to spell `{closed=false, refusal=None}`, a pair that cannot exist.
- **`presentCloseRefusal()` has two entry forms over one implementation**: `(const CloseResult&)` for a close that
  returned, `(const CloseAnswer&)` for a party that holds the answer (the window's `CloseGateFilter`). Before this the
  window carried its own inline `putString` - a second presentation the design page already claimed did not exist.
- Trap: `GuiTest.AWindowCloseGateCanRefuseTheCloseAndNamesItsReason` binds a console to assert the sentence;
  `Application::current()` is set by the Application constructor, so it works without `run()`.

## Command availability: one fact (2026-12-08)

- **`CommandAvailability` stores only the reason**: `None` is available and `isAvailable()` is
  `reason == CommandAvailabilityReason::None`. The old `available` bool was the same fact spelled twice, and a caller
  could set the two apart. Build one as `{reason, detail}` (that is the aggregate order now); read it through
  `isAvailable()`.
- Plugin ABI is **28u** (`Plugin.hpp`): the value is returned across the plugin boundary by `Command::availability()`,
  so dropping the bool rebuilds every plugin. The same 28u carries `SubscriptionThreadMode : std::uint8_t` (its width is
  part of `EventBusError`'s layout, which crossed the boundary; the backlog's T2 rode this batch). `Plugin.hpp` now also
  records 27u (the close vocabulary: `documentId()` / `close(DocumentId)` / `presentCloseRefusal()`,
  `CloseRefusal::NotOpen`).
- The CLI's JSON keeps its `"available"` key (computed from `isAvailable()`), so `list-commands --json` keeps its
  shape.

## The document host answers through its window (2026-12-09)

- **`MainWindow::centralDocumentHost()` is adoption, not a cast.** `CentralDocumentHost` installs into the docking
  layout's central slot and calls `MainWindow::adoptDocumentHost(*this)`; the window stores the borrowed pointer and
  clears it in the host's destructor. Before this, the accessor `dynamic_cast`ed `docks->centralWidget()` at every
  command dispatch - an answer derived from the layout that went null if the slot held anything else.
- **The docking manager states its window**: `DockPanelManager::setWindow(MainWindow*)` (was `UIElement*`) stores it
  and `window()` answers it; the host reaches adoption through that. `GuiApplication::centralDocumentHost()` still
  answers the host the application BUILT (non-null once constructed), a different subject from the window's adopted
  host (null before install); both are the same object after install.
- **A page is detached while hidden, and Qt does the hiding.** `FloatingDocumentWindow::takePage()` calls
  `setParent(nullptr)`; Qt hides a visible widget as part of that call, so the page is never mapped as a top-level
  window and the move needs no explicit `hide()` (measured on Qt 6 with the window on screen; removing an explicit
  `hide()` changes nothing). The `appfw-dock-panels.md` 2.9 black box comes from paths that SHOW the detached widget
  (the docking library does), which a page move never does. Gate:
  `DocumentViewTest.MovingAPageBetweenTabAndWindowNeverShowsItAsAWindow` - an application-level `ParentChange` watcher
  that requires AT LEAST ONE observed detach and ZERO that were visible. The window must be SHOWN first, and the page
  must be current/visible before the watch starts, or the gate observes nothing.
- **No host factory exists**: `GuiApplication` builds the default host; a product composes around it
  (`appfw-document-model.md` D10). Do not add a replacement seam without a product that needs one.
- Layout: a host ctor still takes `(DocumentManager&, DocumentViewRegistry&, DockPanelManager&)` - 90 test call sites
  depend on it; the window is reached through the manager instead of through a fourth argument.
- Plugin ABI is **31u**: `DocumentViewRegistry::create()` returns `std::unique_ptr<DocumentView>`, and the
  `DockPanelManager::setWindow` signature changed. The view factory stays `std::function<DocumentView*(Document&)>`
  (ownership passes to the registry) so the ~18 test lambdas that `return new ...` do not change.

- **The end of the boot is observable**: `Application::bootFinished()` (`Event<Application, EventArgs>&`) fires
  once, in `startupSequence()` between `endStartupProgress()` and `co_await started()` (so the boot's own work is
  over and the serving beat has not run). That is the first
  moment a top-level command is admitted AND the main window is already up (`startupEnd()` ran); a handler's
  exception is logged and the boot continues. A plugin uses it instead of a posted timer / `isBusy()` poll -
  those run while the startup sink is current and are refused by the serialization gate
  (`appfw-startup-phases.md` F8).
- **The GUI command line has one parser**: `appfw::gui::parseGuiInvocation()`
  (`sdk/vine/appfw/gui/GuiOptions.hpp`) reads `QCoreApplication::arguments()`, NOT `Application::argv()`
  (the raw vector still holds options Qt consumed, e.g. `-platform offscreen`). `--open` consumes its value
  as a type id; `--` makes every token after it a file; another `-` token is an unknown option; the rest are
  `files`, in order. `app_shell` reads `open_type_id`; a product reads `files` and subscribes only in a windowed host
  (a CLI host's own command line is a command line, not a GUI invocation: MeshStudio subscribes from `load()`'s
  `Widgets` branch).
- **A programmatic run's answer is presented once**: `presentCommandResult(const CommandResult&)`
  (`CommandManager.hpp`) is the rule `executeDetached()` uses - `Failed`/`InvalidArguments` with the
  command's sentence (or "The command failed"), `NotApplicable` as its explanation, `Cancelled`/`Success`
  silent, marshalled to the application thread. A caller that awaits `executeCommandAsync()` shows its
  answers through it instead of logging them (`appfw-command-manager.md` 2.11 / F12).

## Vocabulary headers sit beside their concept (2026-12-14)

- **`CommandInfo` lives in `CommandInfo.hpp`**, not `CommandManager.hpp`: `Plugin::commandInfos()` and
  `PluginManager::commandInfosForPlugin()` return it, and a plugin consumer must not include the command manager to
  name the value (`CommandManager.hpp` still includes the new header, so existing includes keep working).
- **`CommandOutputSerializerInfo` lives in `ICommandOutputSerializer.hpp`**, beside the format interface whose name and
  description it reports.
- **The close vocabulary has two directional homes**: `CloseAnswer.hpp` is the INPUT (`CloseAnswer`, `refuse`/`cancel`,
  and its `presentCloseRefusal(const CloseAnswer&)`), `CloseResult.hpp` is the OUTCOME (`CloseRefusal`, `CloseResult`,
  and `presentCloseRefusal(const CloseResult&)`). `DocumentManager.hpp` includes both. Both presentation overloads are
  one implementation in `src/CloseResult.cpp`; `gui::Window` no longer includes `DocumentManager.hpp` for a vocabulary
  function.

## Command declarations: scheduling vs context (2026-12-14)

- **`CommandFlags` is the scheduling vocabulary** (`Undoable`, `Exclusive`, `LongRunning`, `TopLevelOnly` = `1 << 5`);
  target presence is NOT a flag. `NeedsDocument` / `NeedsView` were removed in plugin ABI **35u**; their bits stay
  unused. A command that acts on a document sets `CommandRequirements::needs_document`, one that acts on a view sets
  `needs_view`.
- **`CommandRequirements` is the context vocabulary** (`needs_document`, `needs_view`, `document_types`,
  `host_capabilities`, `interactive`). `top_level_only` is gone: the call's place is an admission fact, so
  `close_document` declares `CommandFlags::TopLevelOnly`.
- **`Command::effectiveRequirements()` is gone**: the manager, the registration cache and the default `availability()`
  read `requirements()` directly. A non-empty `document_types` implies a document through
  `declaresDocumentTarget()`/`evaluate()`, never by writing `needs_document` back into the value; the CLI listing
  derives its `needs_document` field the same way.
- ADR: `../decisions/ADR-2026-12-14-a-command-declaration-has-one-spelling.md`. The test
  `GuiTest.DeclaredDocumentTypeImpliesTheDocumentRequirement` pins both halves: `declaresDocumentTarget()` is true
  while the raw `needs_document` stays false (the value is the declaration, not a synthesized merge).

## User prompts are commands (2026-12-14)

- **`UserIO`'s eight reads are `ask*Async`**: `askStringAsync` / `askIntAsync` / `askDoubleAsync` / `askPoint3dAsync`
  and `askFileAsync` / `askFilesAsync` / `askDirectoryAsync` / `askDirectoriesAsync`, with
  `DirectoryReadOptions` (was `DirReadOptions`) beside `FileReadOptions`. A member that asks the user is a command
  and takes a verb; `get*` stays for a cheap, repeatable accessor. The virtual names changed, so plugin ABI is **36u**
  and every plugin is rebuilt. The directory words follow `CommandParameterKind::Directory`, not the `Dir`
  abbreviation.
## Console and UserIO structure (2026-12-21)

- `ConsolePanel` is coordination only. Its collaborators live beside it in `src/fw/appfw/src/gui/`:
  `ConsoleOutputView` (theme colors, scrollback, `columns()`), `ConsoleInputLine` (key routing), `ConsoleCompletion`
  (candidate rows + frameless Qt::Tool popup + outside-click filter), `ConsoleInputPicker` (trailing button, dialog,
  path insertion). `CommandCompleter` is the fifth private collaborator (`CommandCompleter.hpp/.cpp`, `VN_APPFW_API` for `CommandCompleterTest`).
- `VisualUserIO::Impl::ReadSlot` owns the interaction slot (`pending / ui / answer / done / closed / form widget`) under one lock (`claim / release /
  waiting / complete / cancel / close / ticket / wait`); `read<T>` and `readArguments()` await `slot.wait()`. `claim(kind, ui)` stores the read's `ReadUi`, so `waiting()` hands
  kind + ticket + UI out as one snapshot and a line answered before the queued prompt show runs is parsed against THAT read's options (not a stale `prompt_state`; a shared
  one threw `std::bad_variant_access` on the first read). `claim()` issues a `PromptTicket`, `release()` revokes it; the posted prompt show, the queued form show
  (`showArgumentsFormNow`) and `complete(ticket, ...)` / `cancel(ticket)` from stored callbacks all check the ticket, so a stale call cannot re-arm, answer or cancel the next
  read (`UserIOTest.AQueuedPromptFromACancelledReadDoesNotReachThePanel`, `UserIOTest.ALineEnteredBeforeTheQueuedPromptShowsIsCheckedAgainstItsOwnRead`).
- `VisualUserIO`'s waiting read owns one typed answer: `ReadAnswer` (`std::variant<monostate, String, int, double,
  Point3d, path, PathList, CommandArguments>`) held in `ReadSlot`; `parseAnswer(kind, ui, text)` is pure and returns answer or
  refusal (+ keeps_text), `ReadSlot::complete(ticket, ReadAnswer)` stores and wakes `done`, `read<T>` takes `std::get<T>`.
  Every console touch goes through `Impl::postToConsole(fn)` (unbound no-op + QPointer guard).
- `UserIO::parseInt() / parseDouble() / parsePoint3d()` are the shared answer-text rules for both backends.
  `checkPath()` / `checkPathLine()` map both option types onto one internal `PathRule` (directory flag,
  require_existing, extensions) - the directory list overload passes `directory=true`; before 2026-12-21 it validated
  each entry as a file.
- `ConsoleUserIO::StdinReader` owns the reader thread, buffer, cancellation and wake event behind methods
  (`beginWait / requestCancel / wake / stop / readLineAsync`); lock order stays state mutex then reader mutex, and
  `wake()` runs outside both.
- `VisualUserIO::Impl::console` is `std::atomic<ConsolePanel*>` (bound on the application thread, posted to from any
  thread); `reportCommandResult` renders inside `postToConsole` on the application thread and reads `target->columns()`
  there, never from the thread the command resumed on.
- `ConsoleInputPicker` bumps `action_generation_` on every `setAction()`; `open()` compares it after the dialog's nested
  loop, so a stale pick is dropped even when a same-kind read replaced the action.
## Plugin install/uninstall answer with an outcome (2026-12-14)

- **`installPlugin()` returns `PluginInstallResult`**, not a `String` whose emptiness means failure:
  `isInstalled()` derives from `refusal()`, `id()` is the registration id on success, and `reason()` is the manager's
  English sentence. Refusals: `InvalidSource`, `NotOnePlugin`, `UnusablePlugin`, `ScopeRefused`, `NoProductRoot`,
  `InvalidId`, `RootNotWritable`, `BundleBusy`, `WriteFailed`. **`uninstallPlugin()` returns
  `PluginUninstallResult`** (`isRemoved()`, `refusal()`, `reason()`; `InvalidId` / `NotFound` / `WriteFailed`).
- The plugin manager dialog reads the refusal kind instead of guessing: `RootNotWritable` for AllUsers says
  administrator rights are required (and the per-user scope is the alternative), `BundleBusy` asks for a restart, and
  `NotOnePlugin` / `UnusablePlugin` / `InvalidSource` each say what is wrong with the location.
- Plugin ABI **37u** (return types cross the boundary by value). Tests use `.isInstalled()` / `.id()` /
  `.refusal()` / `.isRemoved()`; `PluginLifecycleTest.InstallWritesRegistrationFile` pins the success path and the
  refusal kinds, and `PluginLifecycleTest.InstallIdFollowsTheNameOrTheStem` pins `InvalidId` on the uninstall side.

## Signal members are fields, so snake_case (2026-12-14)

- Public `Signal`/`Event` members now follow the field rule: `commands_changed`, `availability_changed`,
  `current_changed`, `on_screen_changed`, `line_entered`, `escape_pressed`, `selection_changed`, `tasks_requested`.
  Single-word members keep their spelling (`executing`, `executed`, `opened`, `closed`, `clicked`, `triggered`,
  `changed`, `first_paint`). The GUI module already used `<property>_changed`; the rest caught up.
- No plugin ABI bump: a signal member's NAME is source-level; its layout is unchanged, so an existing binary keeps the
  offset, but every plugin is rebuilt to compile the new spelling. `CommandManager`/`DocumentManager`/`DockPanel`/
  `ConsolePanel`/`RibbonComboBox`/`ProgressPresenter` are the renamed declarations.

## Window title and document rows (2026-12-27)

- The main window title is composed by `MainWindow` from `Application::appInfo().name` and the presented document
  title (`MainWindow::setDocumentTitle()` / `documentTitle()`); `CentralDocumentHost::Impl::syncTitles()` is the only
  caller, updating tabs, floating windows and the main window title on construction, `current_changed` and
  `saved_as`. Empty restores the application name; a custom host sets it itself. New non-virtual methods only, so no
  plugin ABI bump at that change (the ABI was 52u then; later revisions are listed above).
- `current_document` and `list_documents` share `documentRowShape()` / `documentRowValue()` in
  `src/plugins/app_shell/src/commands/ListSupport.hpp`; rows carry `source` (`sourceText()`) and `path`
  (`fileSourcePath()` only for a `file` source, empty otherwise).
- Witnesses: `DocumentViewTest.TheWindowTitleFollowsTheCurrentDocument`,
  `DocumentViewTest.ASavedAsTitleChangeReachesTabsAndTheWindowTitle`,
  `MainWindowTest.TheWindowTitleComposesTheApplicationNameAndTheDocumentTitle`.

## Contracts and one-fact answers (2026-12-14)

- **A standard config node is configured once**: `ConfigRegistry::standardCategory()` / `standardGroup()` write the
  translated label (and the category's order) only when they CREATE the node; an existing node is returned unchanged.
  Before this, every `addItem()` re-applied the canonical values, silently undoing a product's own title/order. The
  presenter owns the fallback to `name()`, so `ConfigCategory::label()` / `ConfigGroup::label()` answer "not
  configured" with an empty string. Witness: `ConfigTest.AStandardNodeKeepsTheTitleItsCreatorChose`.
- **`ConfigItem::defaultType()` answers Bool** for a bool default (it used to fall through to String). Witness:
  `ConfigTest.EveryDefaultValueAnswersItsOwnType`.
- **One product id, one home**: `Application::productId()` answers `PluginManager::productId()`; the duplicate
  `ApplicationData::product_id` copy is deleted. A later `setProductId()` (a test scope, an embedder) can no longer
  leave the two answers disagreeing. Witness:
  `PluginVocabularyTest.TheApplicationAndThePluginManagerAnswerOneProductId`.
- **Command-manager contract text now matches the code**: an unknown name is `InvalidArguments` (not `Failed`) at every
  name entry; `executeCommandAndWait()` has a real production caller (robotstudio `PanelBase::runEdit`, synchronous
  refuse-and-restore, never `LongRunning`); `runningCount()` is the chain stack size (a lone top-level run is 1);
  `CommandArguments::empty()` means "no token in this carrier" (a declared command always carries its canonical record,
  defaults included).
- **Borrowed answers say so**: `DocumentManager`'s open-set views, `StartupProgress::current()`, the config tree's nodes
  and `PluginLoadContext`'s host pointers are spelled `rptr<T>`; a raw `T*` would read as a fifth ownership spelling.
  `DocumentTypeRegistration::create` / `DocumentOpenerRegistration::open` still return a raw pointer because ownership
  passes to the manager; converting them to `unique_ptr` is an API batch of its own.
- **Contract-first cleanup**: the borrowed command entries no longer tolerate a null instance (the owning entry and the
  factory entry check their own boundary; the funnel asserts), `admit()` asserts a nested chain instead of inventing a
  second one, and `ConfigGroup::addItem()` drops the unreachable null-owner guard.
- Design docs: `appfw-config.md` §2.2 (standard node rule), `appfw-command-manager.md` §2.0 / §2.1 / §4.1 (the
  declaration split commit `e22f1369` landed was still described there with `effectiveRequirements()` /
  `top_level_only`), `appfw-app-hosts.md` §4.1 (product id delegates).
- i18n: the plugin-install refusal messages from `5f0e964d` had never been added to `appfw_zh_CN.ts`; the catalogue was
  regenerated and the 12 new strings translated.

## The answer types and the ownership are in the signature (2026-12-14)

- **Bool getters**: `ConfigItem::readOnly()` / `restartRequired()` became `isReadOnly()` / `isRestartRequired()`
  (the fluent builders keep the property name, like `required(bool)` / `isRequired()`), and
  `EventBus::isShutDown()` became `isShutdown()` - one spelling with the `shutdown()` verbs it names.
- **Counts and ids**: the core counts are `std::size_t` (`ConfigRegistry::itemCount()`,
  `CommandManager::runningCount()` / `historyCount()`; `historyAt()` takes the index), matching the counts that
  already were (`loadedCount()`, `pendingDeliveryCount()`, `ProgressHost::backgroundCount()`). A negative history
  index is no longer expressible; a past-the-end one still answers `std::nullopt`. `EventBusError::subscriber_id`
  is `std::uint64_t` - an identifier read across the plugin boundary states its width, like the enum note above it.
- **Ownership in the signature**: `CommandManager::registerCommand()` and `PluginLoadContext::registerCommand()`
  take `std::function<std::unique_ptr<Command>()>`, and `DocumentTypeRegistration::create`,
  `DocumentOpenerRegistration::open` and `DocumentViewRegistry::ViewFactory` answer
  `std::function<std::unique_ptr<T>(...)>`. The sentence "ownership passes to the manager" is now the type; the
  product openers (`openMeshDocumentPayload`, `openDeviceFilePayload`, `createRenderView`, `createSceneRenderView`,
  `createDemoView`) followed, answering `std::make_unique`.
- **One answer, not two**: `UserIO::PathCheckResult` / `PathLineCheckResult` dropped the `ok` flag beside fields that
  were only valid "when ok"; they answer `std::optional<path>` / `std::optional<PathList>` plus the refusal message,
  so `path.has_value()` cannot disagree with the message. An empty line is refused with the same sentence as an
  empty single path.
- **A setter does not clear another's**: `ConfigItem::range()` no longer resets a step configured with `step()`
  (the "call step() last" note is gone); `range()` changes bounds only.
- **Concrete, not a base**: `ConfigManager`'s virtual destructor is gone - the class has no virtual member and no
  override point, and the class doc says it is composed, not derived from. `CommandExecutionContext::application()`
  answers `rptr<Application>`.
- `Plugin.hpp` gained the `40u` history entry. The `[drift-ok]` hatch went on the lines naming removed members
  (`EventBus::isShutDown()`, and - pre-existing, the gate had been red since 38u - `Command::effectiveRequirements()`
  and the 38u renames): the ABI history exists to name what no longer exists, which is exactly what the hatch is for.
- Witnesses: `ConfigTest.OnlyRestartRequiredItemsCanBePending`, `EventBusTest.IsShutdownTurnsTrueWhileAGracefulStopDrains`,
  `UserIOTest.PathCheckTable`, `GuiTest.CommandManager_HistoryIsBounded` (size_t index), `DocumentViewTest.*`
  (unique_ptr view factories), `GuiTest.CommandManager_ThrowingFactoryDoesNotEscape` (unique_ptr factory that throws).






## A value states its own type; a borrowed reference says so (2026-12-14, plugin ABI 41u)

- **ConfigValue is the config layer's value vocabulary** (`ConfigValue.hpp`): `std::variant<bool, int, double,
  String>`. `ConfigChoice::value`, `ConfigItem`'s stored default and `ConfigManager::setValue()` all carry it, so a
  value never travels as a type-erased `std::any` that each reader casts back. The internal store alias in
  `ConfigManager.cpp` was renamed `StoredValue` (it adds `monostate` and the four array types) so the two names cannot
  be confused.
- **`ConfigItem` answers the value once**: `defaultValue()` returns `optional<ConfigValue>`; `defaultType()` derives
  from the alternative instead of a second field, and the typed accessors are narrowings whose failure is the standard
  `bad_optional_access` / `bad_variant_access` (no invented `std::bad_any_cast`, no `std::any` left in the header).
  `min_value` / `max_value` / `step_value` are `optional<double>` - they always held a double.
- **`ConfigManager::setValue()` is the one generic write** - a choice's selected option has a runtime type. There is
  deliberately no generic getter: the caller's type is what decides which stored value answers (`getString()` ignores
  a stored int instead of guessing). `configItemDefault<T>` collapsed to `get_if<T>` on the item's `defaultValue()`:
  the builder already refuses a default that does not fit the item type, so the extra type comparisons repeated a
  guarantee.
- **`ConfigWindow` writes and compares values, not types**: the choice editor calls `setValue(key, option.value)`,
  `choiceIndex` compares with the typed getters through a `visit`, and `reset()` writes `item->defaultValue()` (the
  empty-String-for-optional rule stays).
- **`Application::createUserIO()` answers `std::unique_ptr<UserIO>`**; `setupUserIO()` assigns it. The three leaves
  (base, CLI, GUI) answer `std::make_unique`.
- **The rptr rule, now stated**: an appfw public signature spells a borrowed object `rptr` when it OUTLIVES THE
  CALL or is an ANSWER (`EventBus`'s dispatcher, `CommandTarget` / `CommandAvailabilityContext`, `CommandManager`'s
  command entries and event arguments, `UserIO::setCommandManager()`, `OperationProgress`'s host,
  `ProgressHost::foregroundHost()`, `Plugin::configItems()`, `PluginManager::configItemsForPlugin()`). A call-scoped
  context object (`Command::execute(CommandExecutionContext*)`, a plugin hook's `PluginLoadContext*`) stays a plain
  pointer: the framework hands it over for the duration of the call and the callee cannot keep it.
- Trap: `*optional` on an empty optional is UB, not `bad_optional_access`; use `optional::value()`. Caught by
  `GuiTest.ConfigItem_DefaultTypeCheck` in the debug build.
- Witnesses: `GuiTest.ConfigItem_Descriptor` (choice values read with `std::get`), `GuiTest.ConfigItem_DefaultTypeCheck`
  (`bad_optional_access`), `GuiTest.ConfigItem_RangeAndStep`,
  `TranslationTest.TheLanguageItemDescribesAChoiceWithTheSystemDefault`,
  `ConfigManager_UsesRegisteredItemDefaultsWithoutStoringThem`.

## Recent documents and the last directory (`RecentDocuments`, `RecentDirectories`)

- **`RecentDocuments`** (`RecentDocuments.hpp`): the product's recent documents - `entries()` most recent first,
  `remember(RecentDocument)` / `remember(Document)` (the same source moves to the front, capped at `kMaxEntries` = 10,
  persisted, fires `changed`), `clear()`, `reopenFor(entry)` -> `RecentReopen{type_id, source, format}` when the
  entry's type can open (`DocumentTypeInfo.can_open`; the shell's Recent page lists only a row
  `DocumentFileFlow::readerForOpen()` opens and dispatches `open_document` with `{type, format (when recorded),
  input: sourceText}`). `RecentDocument` / `RecentReopen` carry `format` (`Document::format()` at record time; empty
  = resolved by the file suffix). It follows `DocumentManager::types_changed` and re-fires `changed` when a type or a
  format is registered. Key `files.recent.<product_id>` (`configKey`): a String array of compact JSON objects
  (`scheme`, `address`, `type`, `format`, `title`; `format` optional on read) (ADR-2026-12-22, ADR-2026-12-24,
  `appfw-document-model.md` 2.7 / 2.9).
- **Recording is automatic**: the service connects `DocumentManager::opened` and `DocumentManager::saved_as`, calling
  `remember(Document)` for both (source + type id + recorded format + title; a document without a source is ignored).
  A successful save-as has already recorded the new origin and cleared dirty when `saved_as` fires; no caller calls
  `remember()` for it.
- **Document types declare a content callback; the formats derive the open/save facts (F10, landed 2026-12-22 ABI 47u; file flow + reader install revised 48u)**:
  `DocumentTypeRegistration` carries `type_id / display_name / description / icon / creation / create / content`;
  `DocumentTypeInfo` derives `can_open` / `can_save` / `save_extensions` from `formats(type_id)` (`typeInfo()` builds
  the record on demand); `DocumentManager::openers()` returns `DocumentOpenerInfo`; `types_changed` fires after
  `registerType()` and `registerFormat()`. Source helpers: `sourceText()` / `sourceFromText()` (`Document.hpp`),
  `CommandParameterKind::Source`, `UserIO::askSourceAsync()` (base implementation = local file picker returning
  `fileSource(path)`), and `open_document` declares `type` (optional) + optional `input` as `Source` + optional
  `format` (named only), parses via `sourceFromText()`, accepts the `file` scheme only unless a `format` is named, and
  resolves the format by the file suffix (app-wide when `type` is omitted) or by the named format (the product open
  commands are retired).
- **Document-format registry (landed 2026-12-22, plugin ABI 47u; file flow + reader install 48u)**:
  `DocumentManager::registerFormat(DocumentFormatRegistration { type_id, name, extensions, read, write })`; a format
  is readable when `read` is set, writable when `write` is set. `read(source, range)` is WORKER-SAFE and returns a
  payload (Object) the type's opener accepts (NEVER a Document; it decides the schemes it accepts);
  `write(const Object& content, source)` runs on the APPLICATION THREAD (no progress range: the manager runs it between
  the type's `content` callback and the origin record + `Document::markSaved()`) and receives the type's content payload (`DocumentTypeRegistration::content`, the document -> payload inverse of the opener; a `write` format whose
  type has no `content` callback is refused). `formats(type_id)` -> `DocumentFormatInfo { type_id, name, extensions,
  owner, can_read, can_write }` (no callbacks); `findFormat(type_id, name)` / `formatForExtension(type_id, ext)` and the
  app-wide `formatForExtension(ext)` / `readerForExtension(ext)` (ASCII case-insensitive, leading '.' ok; a suffix is
  unique across the manager - `registerFormat` refuses one another type claims, so the app-wide lookup names the one
  format and its type); `readerForFormat` / `readerForExtension` -> `DocumentFormatReader { type_id, name,
  read }` (the worker value); `openFormat(type_id, format, source, progress)` (whole flow) / `openFormatPayload(reader,
  source, payload)` (app-thread install half, taking the `DocumentFormatReader` the read ran from, so the payload and
  recorded format stay one identity - `reader.type_id` / `reader.name`); `canSave(document)` (= recorded format writable + source valid),
  `save(document)`, `saveAs(document, source, format)` (a successful save-as records source + format, calls
  `markSaved()`, then fires `DocumentManager::saved_as` with the document); a close requested inside an event dispatch
  retires the document to the outermost dispatch so the remaining handlers still read a valid object; `openFormat` /
  `openFormatPayload` refuse an invalid source; `Document::format()` beside `source()`, `Document::markSaved()`
  the protected virtual hook (the manager records source + format through the private `Document::recordOrigin()` on
  `openFormat` / `openFormatPayload` before `opened` and after a successful `saveAs`; `markSaved()` runs once the
  write succeeded, after that origin record on save-as; `ContentDocument` overrides it, and its `markClean()` is gone). `DocumentTypeRegistration` loses `can_save` / `save_extensions` / `open_entry` and gains `content`;
  `DocumentTypeInfo` derives `can_open` / `can_save` / `save_extensions` from the formats (and `open_entry` is
  removed, as is `DocumentOpenEntry`); `Document::save()` / `saveAs()` / `saveExtensions()` virtuals are removed;
  `types_changed` also fires on `registerFormat()`; `meshio` stays a built-in library. Open flow (ONE command, the
  formats are the door): the file flow (`DocumentFileFlow`, in appfw beside `fileSource()` / `fileSourcePath()` /
  `isFileSource()`, one module reading the registry at call time: app-wide `openFilters(documents)` = every readable
  format with a file suffix in registry order, `readerForSource(documents, source)` = a `file` source's path suffix ->
  app-wide `readerForExtension()`, `readableSuffixText(documents)`; per type `openFilters(documents, type_id)`,
  `readerForSource(documents, type_id, source)`, named format `openFilters(documents, type_id, format)`;
  `readerForOpen(documents, source, type_id, format)` = the one
  open-request ladder (named format first, else the file suffix, no suffix fallback for a named format; the reloaders
  ask it with the document's recorded format); `saveFilters()`
  = writable formats with a file suffix, recorded format first, `writableFormatForPath()` = a picked path's suffix ->
  a writable format, `writableSuffixText()`).
  `open_document` (`type` optional, `input` optional Source, `format` optional named only) is file-first: a named
  `format` (with `type`) skips the suffix and hands any scheme to `read`; otherwise a `file` source's suffix resolves
  type-scoped when `type` is named and app-wide when not; it asks through `UserIO::askSourceAsync()` with
  `SourceReadOptions.filters = openFilters()` of the same scope (`FileFilter { label, extensions }`), refuses a
  non-`file` scheme (naming it and the `--format` remedy) / an unknown suffix (naming the readable suffixes), runs
  `read` on a worker (`runOnWorker` inside `workerStage`), then `openFormatPayload(reader, ...)` + `setCurrent()` in
  `installStage`, outputs `document`/`type`; product open commands (`open_mesh`, `open_device`, `open_scene`) retired;
  `FilePages`'s Open page is ONE entry (`Open…`, `open_document` with no values) and the shell's `OpenDocumentForm`
  presents the file picker with the app-wide filters, answering `--input file:<path>`;
  `RecentDocuments::reopenFor()` -> `{type_id, source, format}` and the Recent page lists only a row
  `readerForOpen()` opens and dispatches `open_document` with `{type, format (when recorded), input}`.
  Save-as: `FileReadOptions.filters` = the writable formats with a suffix (recorded format first; no askChoiceAsync);
  the picked path resolves through `writableFormatForPath()` to a writable format, otherwise refused listing the
  writable suffixes; `save_document` gate = `canSave()`. `UserIO` gains `FileFilter` + `filters` on `FileReadOptions` /
  `SourceReadOptions` (no new virtual). ADR-2026-12-22-a-document-format-is-a-registered-codec.md,
  `appfw-document-model.md` 2.12 / F10.
- **The shell's standard pages**: `app_shell::FilePages` (provider `app_shell.files`) builds the Backstage
  `vine.backstage.open` and `vine.backstage.save` pages from the registry, rebuilt on `types_changed`; a page
  exists only when at least one shown entry does. Products contribute only product-specific pages (meshstudio
  `Export`, robotstudio `New`); the Open page is one file-first entry ("Open…", bound to the shell's `open_document`
  with no values) whenever some readable format has a file suffix, and the shell's `OpenDocumentForm` presents the
  file picker with the app-wide filters.
  `gui::buildBackstageCommandPage()` in `CommandItems.hpp` is the filtered page-builder
  used by `FilePages`. Trap: `CommandArguments::empty()` reports tokens only - typed `fromValues()` arguments have
  empty()==true, so check `values().empty()` too when deciding "entry states no arguments".
- **`RecentDirectories`** (`RecentDirectories.hpp`): `lastDirectory()` (empty when the stored directory is gone),
  `startPath(suggested)` (a suggestion with a parent stands; a bare name joins the last directory; empty -> platform
  default), `remember(picked)` (a directory is stored, a file contributes its parent). Key
  `files.last_directory.<product_id>`.
- **The pickers** (`CommandParameterDialog` Browse, `ConsoleInputPicker`) call `fileDialogPathStart` /
  `rememberFileDialogPick` (`FileDialogDirectory.hpp`); robotstudio's close-time save dialog and geometry picker call the
  service directly.
- **The shell's `RecentPage`** (app_shell): page `vine.backstage.recent`, provider `app_shell.recent`, placed after
  role `Open`, rebuilt on `changed`, absent when nothing is reopenable (`DocumentFileFlow::readerForOpen()`
  resolves no readable format for the entry, or `open_document` is hidden by `CommandPolicy`).
- Traps: the page is built before product plugins register document types or formats (`DocumentManager::types_changed`
  after `registerType` / `registerFormat`, which `RecentDocuments` re-announces as `changed`); the configuration is
  shared across products (`Vine.json`), so every key is product-scoped.
- Witnesses: `RecentDocumentsTest.*`, `RecentDirectoriesTest.*` (test_appfw),
  `RecentPageTest.OneItemPerReopenableEntryAndAnEmptyListIsNoPage`,
  `RecentPageTest.ARecordedFormatReopensASuffixlessEntryAndAStaleFormatIsNotOffered` (test_gui).
