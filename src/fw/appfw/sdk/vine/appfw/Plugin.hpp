#pragma once
#include "appfw_global.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <vine/Uuid.hpp>
#include <vine/async/Task.hpp>
#include <vine/Ptr.hpp>
#include <vine/appfw/CommandInfo.hpp>

/**
 * @brief ABI revision of the plugin-facing SDK.
 *
 * Bump it whenever anything a plugin compiles against changes incompatibly:
 * PluginAbi and this header, PluginInfo, Plugin, PluginLoadContext, the entry-point
 * signatures in plugin_export.hpp, the command-registration ABI, or the signature of
 * a virtual in an exported SDK class (2u: the integer prompt now yields an int
 * instead of an int8_t). The host refuses a plugin whose library reports another
 * revision (see PluginAbi), so a bump means "the plugins must be rebuilt" - which
 * is what such a change requires anyway.
 *
 * 3u: ProgressHost moved from the base progress module into appfw, so plugins that
 * reported progress through vn::progress::ProgressHost include it from here now.
 *
 * 4u: Application::init() was folded into the constructor. The virtual was removed [drift-ok]
 * from the middle of Application's vtable, so every slot after it moved - a plugin
 * built against 3u would call the wrong ones. AppConfig/SplashConfig also moved to
 * their own header (AppBuilder.hpp includes it, so existing includes still work).
 *
 * 5u: the boot's three phases became async methods (Application::startupStart(),
 * startup() and startupEnd() return vn::async::Task<void> instead of taking a
 * continuation) and are declared as one set at the end of the class, so
 * Application's vtable changed shape once more - a plugin built against 4u would
 * call the wrong slots.
 *
 * 6u: the plugin lifecycle's three hooks (preLoad(), load() and postLoad()) return
 * vn::async::Task<void> instead of void. A plugin's startup work happens on the
 * application thread (widgets, graphics objects, render sessions), so the only way an
 * application thread stretch stops blocking the loop is for the plugin itself to send
 * its UI-free half to the pool and come back - and that needs an await. The manager
 * does not turn the loop; it reports per phase instead (see PluginManager). unload()
 * deliberately stays synchronous: it runs while the loop is already down.
 *
 * 7u: the SDK's text and its cross-thread helpers were unified. The text a plugin hands
 * to the framework is vn::String, not std::string: StartupProgress::stage()/setLabel()/
 * label(), ProgressHost::setLabel()/label()/scope() and the AppConfig/SplashConfig
 * fields. StartupProgress::advance() became setDone() (the count was always absolute, [drift-ok]
 * the name said otherwise) and its isCounted()/fraction() pair became one
 * std::optional<double> fraction() - there is no longer a flag a caller can pair with
 * the wrong number. The MainThreadDispatcher helpers a worker can reach without an
 * object are static now (isMainThread(), hasEventLoop(), postToMainThread(),
 * invokeOnMainThread(), resumeOnMainThread()) and the instance-only postToMain() is
 * gone. Application::startupProgress() is gone too: StartupProgress::current() is the [drift-ok]
 * one way to reach the boot's sink.
 *
 * 8u: the GUI's boolean getters follow the is/has convention the rest of the framework uses. `Control::enabled()` [drift-ok]
 * became `isEnabled()` and `Control::visible()` became `isVisible()`; `RibbonAction::enabled()/checkable()/checked()` [drift-ok]
 * and `RibbonButton::checkable()/checked()` became `isEnabled()/isCheckable()/isChecked()`. The setters are [drift-ok]
 * unchanged, and `ProgressPresenter` inherits the renamed getters.
 *
 * 9u: `DocumentView` gained `renderControl() const` (appended last, so the earlier virtuals keep their slots) - the
 * view's answer to "which 3D area do commands act on". Views already had that getter; it is now the override rather
 * than a second accessor beside it. It is what lets the window DERIVE its primary control instead of taking a pointer
 * a view published into a window-wide slot - two visible areas cannot share one slot (see
 * `.ai/decisions/ADR-2026-10-24-command-target.md`). The slot went with it, and so did the window-level query:
 * `MainWindow::setPrimaryRenderControl()` and `primaryRenderControl()` are removed, replaced by the execution target [drift-ok]
 * (`gui::resolveCommandTarget()` at dispatch) - no active document, no target. The command side moved too: `CommandFlags` gained `NeedsDocument`/`NeedsView`,
 * and `CommandExecutionContext` gained `target()` returning a `CommandTarget{document, view}` (appended last), so the framework refuses a command whose
 * declared layer is missing instead of every command writing its own empty-chain guard.
 *
 * 10u: command executions carry their arguments. `CommandExecutionContext` gained `arguments()` (appended last) -
 * the tokens typed after the command name, split once by the framework so the quoting dialect is shared, and
 * interpreted by the command itself. `CommandExecutingEventArgs`/`CommandExecutedEventArgs` carry the same tokens
 * (their constructors and layout changed, hence the bump), and `CommandHistoryEntry` records them so an execution can
 * be replayed. The manager carries arguments only: it does not type, validate or store them, and it never writes them
 * into a command instance - see `.ai/design/appfw-command-manager.md`.
 *
 * 11u: availability is a declared value, evaluated in one place. `Command` gained `requirements()`,
 * `effectiveRequirements()` and `availability()` (appended, so the vtable grew); `CommandExecutionContext` gained
 * `context()`; `CommandTarget` gained `view_kind` and now carries EVERY document view, not only one with a 3D area;
 * `DocumentView` gained `viewKind()`; `UserIO` gained `isInteractive()`; `CommandInfo` gained `requirements`.
 * `AppConfig` replaced `persist_config` / `load_plugins` with `config_persistence` / `plugins`, and gained `host` and
 * `product_id`. A plugin built against 10u must be rebuilt (the command, view and user-IO vtables changed); the
 * handshake refuses the old binary.
 *
 * 12u: the boot gained a fourth beat, `Application::started()`, appended after `startupEnd()` so the earlier virtuals
 * keep their slots. A command-driven host (the CLI) serves its intent there because the boot's startup progress owns the
 * foreground ProgressHost, and the command serialization gate refuses ordinary commands while it is current. The
 * `Application` vtable grew, so a plugin built against 11u must be rebuilt; the handshake refuses the old binary.
 *
 * 13u: the framework stopped carrying a presentation taxonomy. `CommandRequirements` and `CommandTarget` changed layout
 * (`view_kinds` / `view_kind` removed, `needs_view` added), `DocumentView` lost `viewKind()` and
 * `CommandAvailabilityReason` lost `WrongViewKind`. A view's or a document's abilities are asked of the object itself -
 * a capability interface it derives - and a command that needs one checks it at the start of its body. All plugins are
 * rebuilt; the handshake refuses a binary built against 12u.
 *
 * 14u: the 3D area became a named ability interface. `DocumentView` lost `renderControl() const` (the slot 9u appended);
 * the 3D-area ability is `gui::View3D` (`renderControl() const`, a pure interface a 3D view derives beside its
 * `DocumentView` base), so "implements the interface" and "has an area" cannot disagree. A command casts the resolved
 * target view to `View3D` and refuses with `NotApplicable` when the cast fails. The `DocumentView` vtable shrank, so a
 * plugin built against 13u must be rebuilt; the handshake refuses it.
 *
 * 15u: a plugin states the framework release version it needs. `PluginInfo` gained `min_framework_version` (the
 * plugin's own version and the framework it was built with answer different questions), and the metadata blob carries
 * it so discovery can refuse a plugin that needs a newer framework without mapping the module. `PluginInfo`'s layout
 * changed, so every plugin must be rebuilt; the handshake refuses a binary built against 14u.
 *
 * 16u: a command declares its parameters. `Command` gained the `parameterSets()` virtual, `CommandStatus` gained
 * `InvalidArguments` and `CommandArguments` gained the typed value view; the manager caches the declaration in
 * `CommandInfo`, so the layout change alone rebuilds every plugin.
 *
 * 17u: the console completes a command's parameters. `ConsoleCommandEntry` gained `parameter_sets` - the cached
 * declaration the popup completes options, choice values and paths from. The value type crosses
 * `ConsolePanel::setCommandEntries`, so the layout change alone rebuilds every plugin.
 *
 * 18u: a parent runs a registered child with values, and a command declares the values it produces.
 * `CommandExecutionContext` gained `executeChild(name, args)`, appended after `arguments()` so the existing virtual
 * slots keep their indices; the child's declaration validates typed values and tokens exactly like any other name
 * entry, a malformed invocation answers `InvalidArguments` instead of prompting, and the child reports itself under
 * its own name. `Command` gained `outputs()` (appended after `parameterSets()`) and `CommandResult` carries the named
 * output values, checked against the declaration before a result leaves the manager, so a parent reads a child's
 * result instead of guessing with `any_cast`. The context vtable grew - a class plugins call into but do not
 * implement - and every plugin is rebuilt with the header.
 *
 * 19u: asking for a command's parameters is one seam. `UserIO::readInputAsync(command, title, sets)` was appended (the
 * base implementation is the console prompt loop; a windowed host overrides it with the generated form), so a GUI host
 * reaches the values through the seam instead of around it. `CommandParameter` gained `require_existing` and the
 * `OutputFile` value of `CommandParameterKind` collapsed into `File` (the direction is picker policy, not a value
 * kind), `CommandArguments` gained `setName()`, and `CommandFileFilter` / `file_filters` were removed. Appending the
 * virtual kept the existing slots, and every plugin is rebuilt with the header.
 *
 * 20u: the 3D-picture ability answers the picture request, not the widget. `gui::View3D` lost `renderControl() const`
 * and gained `viewer()` (a borrowed `gui::Viewer`, never null) and `requestFrame()`; a view returns the request object
 * it presents and asks its area for a frame, so a command never names a control and a headless host can answer the
 * same ability. Every plugin that derives `View3D` is rebuilt; the handshake refuses a binary built against 19u.
 *
 * 21u: every execution reports through its OWN progress surface. `CommandExecutionContext` gained `progress()`
 * (appended after `executeChild(name, args)`), returning a narrow `OperationProgress` the manager builds from the host
 * it created for that frame; `ProgressHost`'s `current()` is renamed `foregroundHost()`, because it names the host that
 * drives the bar and never "the operation's own". The context vtable grew, so every plugin is rebuilt.
 *
 * 22u: the admission value and its accessor are named for what they are. `CommandContext` became
 * `CommandAvailabilityContext` (now exported - it has an out-of-line method), `documentType()` became
 * `documentTypeId()`, `makeCommandContext()` became `makeCommandAvailabilityContext()`, and
 * `CommandExecutionContext`'s `context()` became `admission()`, returning the exact value the gate evaluated. A source
 * break with an unchanged vtable: a plugin compiled against 21u is refused.
 *
 * 23u: a nested child is a task or a stage of its parent. `CommandExecutionContext` gained
 * `executeChild(name, args, portion)` (appended last): the child reports inside a share of the CALLER's scale, so it
 * owns no progress host, the bar stays continuous and the task list never lists it as a task. The two-argument
 * overload states in its own documentation that its child is a separate task. The context vtable grew, so every plugin
 * is rebuilt.
 *
 * 24u: the interaction slot says whether it is busy. `UserIO` gained a pure `hasPendingInput()` (appended last), so an
 * entry point that is about to start a command asks the slot itself instead of comparing "is something running" - a
 * command that merely runs touches no interaction, and the serialization gate decides what may run beside what. Every
 * `UserIO` implementation answers it; the vtable grew, so every plugin is rebuilt.
 *
 * 25u: a command asks for work once its own execution has ended. `CommandExecutionContext` gained
 * `afterExecution(continuation)` (appended last), which runs the callable on the application thread once this run's stack
 * entry and run count are gone - the one safe place to close the document the command acted on. `DocumentManager::close()`
 * also returns a `CloseResult` (closed + reason), and `Window` gained a close gate; those are source-level changes for a
 * host, not a plugin entry point. The context vtable grew, so every plugin is rebuilt.
 *
 * 26u: a command states that it may only run at the top level. `CommandRequirements` gained `top_level_only` (a value
 * returned across the plugin boundary, so the layout grew) and the manager refuses a nested run of such a command with
 * `NotApplicable`. The reason is a defect `afterExecution()` cannot close by itself: a nested step runs once its own run
 * is released, which may be before or after the parent finishes, so the same call would answer differently depending on
 * whether the parent happened to suspend. Every plugin is rebuilt.
 *
 * 27u: a close that outlives its frame names the document by id. `DocumentManager` gained `documentId()` and
 * `close(DocumentId)`, `CloseRefusal` gained `NotOpen`, and `presentCloseRefusal()` joined the close vocabulary; the
 * outcome value itself is the 25u change above. Every plugin is rebuilt with the header.
 *
 * 28u: an availability answer is its reason. `CommandAvailability` drops the `available` flag - the same fact as
 * `reason == None`, which a caller could set apart - and answers `isAvailable()` from the stored reason. The value is
 * returned across the plugin boundary by `Command::availability()`, and `SubscriptionThreadMode` states `std::uint8_t`
 * (its width is part of `EventBusError`'s layout; the backlog parked that change on the next ABI batch), so both layout
 * changes rebuild every plugin.
 *
 * 29u: a command's input can be collected from a request that names its dispatch target. `UserIO` gained an appended
 * `readInputAsync(const CommandInputRequest&)` virtual (the earlier slots keep their indices), and
 * `CommandParameterDialog` gained `CommandInputForm` as its base, which changes its vtable and layout. The new
 * `CommandInputRequest`, `gui::CommandInputForm` and `gui::CommandInputFormRegistry` are SDK types, and
 * `GuiApplication::commandInputFormRegistry()` / `CommandManager::canonicalName()` are non-virtual additions.
 * Every plugin is rebuilt before it loads.
 *
 * 30u: a parameter states how its row is drawn. `CommandParameter` gained `label` (a word for the caption) and
 * `names_object` (the value names one of the open document's own objects, so a form may offer them), and
 * `CommandParameterDialog` gained the protected `objectNames()` hook its subclass answers. Every declared table crosses
 * the plugin boundary by value, so the layout change rebuilds every plugin.
 *
 * 31u: the document host answers through its window, and a created view is owned. `CentralDocumentHost` adopts the
 * window it installs into, so `MainWindow::centralDocumentHost()` answers it directly (no walk of the docking layout)
 * and `DockPanelManager::setWindow()` takes that `MainWindow*` (gained `window()`); `DocumentViewRegistry::create()`
 * returns `std::unique_ptr<DocumentView>` (a view factory still answers a new raw view whose ownership passes to the
 * registry). The changed exported signatures rebuild every plugin.
 *
 * 32u: a parameter declares the values it accepts. `CommandParameter` gained `constraint`, an optional
 * `CommandParameterConstraint` carrying a `CommandTextConstraint` (grapheme length, whole-value pattern) or a
 * `CommandNumberInterval` (bounds with excluded ends), with `CommandNumberBound` beside them. Dispatch checks it once
 * on the converted value, a declaration that contradicts its kind or its default is refused at registration, and
 * usage, help and the generated form read it. Every declared table crosses the boundary by value, so every plugin is
 * rebuilt; a command that states no constraint behaves exactly as before.
 *
 * 33u: a declared output carries a shape. `CommandOutput` states a `CommandShape` - a leaf kind, a record of named
 * shapes, or a list of one shape - instead of a bare kind, and `CommandValue` gained one sequence alternative that
 * holds either a record's fields or a list's items (the declaration says which). A produced value is checked against
 * its shape at the same result funnel, so a listing can answer its rows as data. Both types cross the plugin boundary
 * by value, so every plugin is rebuilt; a scalar output states `CommandShape::leaf(kind)` and behaves as before.
 *
 * 34u: the object that writes a machine document is named for what it does. `ICommandOutputFormatter` became
 * `ICommandOutputSerializer` and its virtual `format()` became `serialize()`; `CommandOutputFormatterInfo` became
 * `CommandOutputSerializerInfo`, and the manager's methods are `registerCommandOutputSerializer()`,
 * `unregisterCommandOutputSerializer()`, `commandOutputSerializer()` and `commandOutputSerializers()`, with
 * `PluginLoadContext::registerCommandOutputSerializer()` beside them. The format's name (`json`) and its document are
 * unchanged. A renamed plugin-facing SDK type changes the symbols a plugin links against, so every plugin is rebuilt.
 *
 * 35u: a command declaration has ONE spelling. `CommandFlags` lost `NeedsDocument` / `NeedsView` - target presence is
 * only `CommandRequirements::needs_document` / `needs_view` - and gained `TopLevelOnly` (`1 << 5`; the retired bits
 * stay unused). `CommandRequirements` lost `top_level_only`. `Command::effectiveRequirements()` is gone: the manager, [drift-ok]
 * the listing cache and the default `availability()` read `requirements()` directly. The layouts of
 * `CommandRequirements` and the flag values cross the boundary, so every plugin is rebuilt; a plugin that declared the
 * old flags moves them to `requirements()`.
 *
 * 36u: the user prompts are commands, not accessors. `UserIO`'s `getStringAsync` / `getIntAsync` / `getDoubleAsync` /
 * `getPoint3dAsync` / `getFileAsync` / `getFilesAsync` / `getDirAsync` / `getDirsAsync` became `askStringAsync` /
 * `askIntAsync` / `askDoubleAsync` / `askPoint3dAsync` / `askFileAsync` / `askFilesAsync` / `askDirectoryAsync` /
 * `askDirectoriesAsync`, and `DirReadOptions` (the `UserIO` alias and the detail type) became
 * `DirectoryReadOptions`. A member that asks the user is a command and takes a verb; `get*` stays for a cheap,
 * repeatable accessor. The virtual names change, so every plugin is rebuilt.
 *
 * 37u: installing and removing a plugin answer with an OUTCOME, not with an empty string / a bool.
 * `installPlugin()` returns `PluginInstallResult` (`id()`, `refusal()`, `reason()`, `isInstalled()`) and
 * `uninstallPlugin()` returns `PluginUninstallResult` (`refusal()`, `reason()`, `isRemoved()`). A caller can now tell
 * "the all-users root is not writable" from "the location holds no plugin" instead of printing one guessed sentence
 * for both. The return types cross the boundary by value, so every plugin is rebuilt.
 *
 * 38u: two names state their subject. `ConfigRegistry::getOrAddCategory()` / `ConfigCategory::getOrAddGroup()` became [drift-ok]
 * `ensureCategory()` / `ensureGroup()` - an ensure-exists command is not an accessor - and
 * `PluginManager::count()` / `names()` / `plugins()` became `loadedCount()` / `loadedNames()` / `loadedPlugins()`, the [drift-ok]
 * loaded set that sits beside `pluginEntries()`'s discovered set. The symbols change, so every plugin is rebuilt.
 *
 * 39u: every public enum states its width. The GUI vocabulary (`DockAreas` / `DockFeatures` / `RibbonTabPolicy` /
 * `BackstagePagePolicy` are `uint32` flag masks; `StartupPosition` / `WindowState` / `PlacementWhere` / the ribbon
 * style enums are `uint8`), `Theme`, `SurfaceState`, `ConsoleMessageType`, `ConsoleInputKind`, `InputBox::Kind`,
 * `ConfigItemType`, `StandardCategory` / `StandardGroup` and `PluginScope` all carry an explicit underlying type.
 * `PluginEntry::scope` and every public value that stores one shrink, so every plugin is rebuilt.
 *
 * 40u: the answer types state what they answer. The bool getters take the `is` prefix (`ConfigItem::readOnly()` /
 * `restartRequired()` became `isReadOnly()` / `isRestartRequired()`, the fluent builders keep the property name;
 * `EventBus::isShutDown()` became `isShutdown()`), the core counts are `std::size_t` instead of `int` [drift-ok]
 * (`ConfigRegistry::itemCount()`, `CommandManager::runningCount()` / `historyCount()`, and `historyAt()` takes the
 * index as `std::size_t` - an index below zero is no longer expressible), and `EventBusError::subscriber_id` is a
 * fixed-width `std::uint64_t` like every identifier that crosses the boundary. Ownership moved into the signature:
 * `CommandManager::registerCommand()`, `PluginLoadContext::registerCommand()`, `DocumentTypeRegistration::create`,
 * `DocumentOpenerRegistration::open` and `DocumentViewRegistry::ViewFactory` answer `std::unique_ptr`, so the transfer
 * is checked by the compiler instead of a doc sentence. `ConfigManager` states it is a concrete manager, not a base
 * class (its virtual destructor is gone), `CommandExecutionContext::application()` answers
 * `rptr<Application>`, and `ConfigItem::range()` no longer clears a step configured with `step()` - one setter
 * does not clear another's. `UserIO`'s path checks answer `std::optional` + message instead of a bool beside fields
 * that are only valid "when ok". Every symbol changed, so every plugin is rebuilt.
 *
 * 41u: a value states its own type. `ConfigChoice::value` is a `std::variant<bool, int, double, String>` (ConfigValue)
 * instead of `std::any`, `ConfigItem` keeps its default and numeric range without `std::any` (it answers
 * `defaultValue()`, and its typed accessors throw `bad_optional_access` / `bad_variant_access` instead of
 * `bad_any_cast`), and `ConfigManager::setValue()` stores a scalar through the setter its alternative names.
 * `Application::createUserIO()` answers `std::unique_ptr<UserIO>`. A borrowed object that OUTLIVES THE CALL, or that
 * an entry point answers with, is spelled `rptr`: `EventBus`'s dispatcher, `CommandTarget` /
 * `CommandAvailabilityContext`, `CommandManager`'s command entries and event arguments, `UserIO::setCommandManager()`,
 * `OperationProgress`'s host, `ProgressHost::foregroundHost()` and `Plugin::configItems()` /
 * `PluginManager::configItemsForPlugin()`; a call-scoped context object (`Command::execute()`'s, a plugin hook's)
 * stays a plain pointer. The choice value's layout changed, so every plugin is rebuilt.
 *
 * 42u: shared ownership is the factory control-block handles. `intrusive_ptr` / `weak_intrusive_ptr` and the
 * `RefCounted` base are gone from the SDK: `sptr` / `wptr` (16-byte `{block, T*}`) replace them in every plugin-facing
 * type, signature and member, and a self-keep call takes the caller's own handle instead of `weakRef()`. Every plugin
 * is rebuilt with the header.
 *
 * 43u: `Plugin` and `ICommandOutputSerializer` no longer derive `vn::Object`: nothing queries a plugin's or a
 * serializer's runtime type, and the metatype base stays only where an `obj_cast` or an `Object*` channel names a
 * type (`ADR-2026-12-19-what-derives-object.md`). The two exported classes lose the base and their metatype, so every
 * plugin is rebuilt with the header.
 *
 * 44u: the DI service registry is a command, and the lifetime is a fixed-width value. `di::Container::resolve()` and
 * `ServiceManager::service()` are non-const (resolving creates and caches a singleton) and reject a null type,
 * `di::Registration::impl()` accepts only a strict subtype of the service type, `di::Registration::hasProvider()` is
 * added, a factory result is checked against the resolution target (the impl type when set, otherwise the service
 * type), `di::Lifetime` states `std::uint8_t`, and `di::Container` no longer derives `vn::Object`. The
 * `di::Registration` layout and the `ServiceManager::service()` symbol changed, so every plugin is rebuilt.
 *
 * 45u: a document type states its file surface. `DocumentTypeRegistration` gains `open_command`, `open_argument` and
 * `save_extensions`; `DocumentTypeInfo` gains `can_open`, `open_command`, `open_argument`, `can_save` and
 * `save_extensions`; `DocumentManager` gains `types_changed` and `typeInfo()`, and the manager copies a type's
 * declared save formats onto a document it adopts (the default `Document::saveExtensions()`; drift-ok). `RecentDocuments` drops
 * `RecentOpener`, `registerOpener()` and `openerFor()`: the reopen command is the type's `open_command`, which
 * `reopenFor()` reads from the registry. The struct layouts and symbols changed, so every plugin is rebuilt.
 *
 * 46u: a document type is apart from the storage medium. `DocumentTypeRegistration` replaces `open_command` /
 * `open_argument` with an optional `DocumentOpenEntry { command; argument; }` and gains `can_save`;
 * `DocumentTypeInfo` carries the type's own facts (`open_entry`, `can_save`, `save_extensions`) without the derived
 * `can_open` boolean or the opener projections; `DocumentOpenerInfo` and `DocumentManager::openers()` list openers
 * separately, and the opener registration's source-scheme field is removed. `DocumentSource::valid()` names a location
 * (both halves non-empty, the scheme without ':'), `sourceText()` / `sourceFromText()` give it one spelling, and
 * `CommandParameterKind::Source` with `UserIO::askSourceAsync()` / `SourceReadOptions` ask for it. The struct
 * layouts, the `CommandParameterKind` enum and the `UserIO` vtable grew, so every plugin is rebuilt.
 *
 * 47u: a document format is a registered codec of a document type (`appfw-document-model.md` 2.12, F10).
 * `DocumentTypeRegistration` drops `open_entry`, `can_save` and `save_extensions` and gains `content` (document ->
 * payload); `DocumentTypeInfo` drops `open_entry` and derives `can_open`, `can_save` and `save_extensions` from the
 * formats; `DocumentOpenEntry` is removed. `DocumentFormatRegistration` / `DocumentFormatInfo` /
 * `DocumentFormatReader` and the manager's `registerFormat()`, `formats()`, `findFormat()`,
 * `formatForExtension()`, `readerForFormat()`, `readerForExtension()`, `openFormat()`, `openFormatPayload()`,
 * `canSave()`, `save()` and `saveAs()` are added. `Document` loses its `save()` / `saveAs()` / `saveExtensions()`
 * virtuals and gains `format()` and the protected `markSaved()` hook; `ContentDocument::markClean()` (drift-ok) gives way to its
 * `markSaved()` override. `UserIO::FileFilter` and the `filters` field of `FileReadOptions` / `SourceReadOptions` are
 * added; `RecentReopen` becomes `{ type_id, source }`. `Document`'s vtable and layout, the struct layouts and the
 * `UserIO` option structs changed, so every plugin is rebuilt.
 *
 * 48u: the file flow is appfw's and the format install takes its reader (`appfw-document-model.md` 2.12, F10).
 * `DocumentFileFlow` (`openFilters`, `saveFilters`, `readerForSource`, `writableFormatForPath`, `suffixOf`,
 * `readableSuffixText`, `writableSuffixText`) moves from `app_shell` into the appfw SDK, and `isFileSource()` is
 * added beside `fileSource()` / `fileSourcePath()`. `DocumentManager::openFormatPayload()` takes the
 * `DocumentFormatReader` value the read ran from instead of a type id and format name; `openFormat()` and
 * `openFormatPayload()` return `rptr<Document>`. `Document` records a manager-established source and format through
 * one private `recordOrigin()` before `markSaved()` runs. The new public header and the changed
 * `openFormatPayload()` symbol mean every plugin is rebuilt.
 *
 * 49u: a progress host says when it is WAITING for the user rather than working, and a stop request is a published
 * state change. `OperationProgress` gains `waiting()` returning the RAII `ProgressWait` scope that marks a
 * prompt/picker interval; while a scope is open the registry's presentation reads (`currentSnapshot()`, `currentView()`,
 * the snapshots) omit the host and the foreground chain it blocks, while `hasForegroundHost()` / `activeHostCount()`
 * keep counting it. `ProgressHost::changed()` also fires when a stop is requested through any copy of the host's
 * shared cancel state, so presenters draw a `Cancelling…` state from `Snapshot::cancelSource.stop_requested()` without
 * polling. `ProgressHost`'s layout changed (the stop observer and the waiting count), so every plugin is rebuilt.
 *
 * 50u: a recent document keeps the format it was opened with, and one resolver answers every open request.
 * `RecentDocument` and `RecentReopen` gain `format` (the document's recorded format name; empty = resolved by the
 * file suffix), `RecentDocuments::remember(Document)` records `Document::format()` and the persisted record carries
 * the field (a record written before it is read back with an empty format). `DocumentFileFlow::readerForOpen(documents,
 * source, type_id, format)` is the one ladder (`open_document` and the Recent page both ask it: a named format first,
 * else the file suffix, with no suffix fallback for a recorded format that no longer resolves). The two struct layouts
 * changed, so every plugin is rebuilt.
 *
 * 60u: `AppInfo` gains `logo_dark`, an optional dark-theme variant of `logo` used by the ribbon title mark, startup
 * frame and about panel (`appfw-app-info.md` 2.5); `GuiApplication` installs `logo` as the window icon and fills an
 * empty `SplashConfig::logo` from `logo` / `logo_dark`. The public `AppInfo` layout changed, so every plugin is rebuilt.
 *
 * 59u: the render picture's background becomes a style field (`appfw-render-view.md` 2.5): `vn::graphics::PictureStyle`
 * gains `background` (the picture pass' linear-light clear colour) and `ViewStyle` gains `background`; `RenderControl`
 * states it from `QPalette::Window` and follows `GuiApplication::theme_changed`. The `ViewerOptions` layout changed,
 * so every plugin is rebuilt.
 *
 * 58u: the render viewer owns the per-view interactive ViewCube (`graphics-view-cube.md`, `appfw-render-view.md` §2.11).
 * `PipelineRecipe` gains `view_cube_overlay`; `ViewStyle` gains `show_view_cube`; the `ViewerOptions` layouts changed, so
 * every plugin is rebuilt.
 *
 * 57u: a document format declares per-open read parameters (`appfw-format-read-parameters.md`). `DocumentFormatRegistration`
 * gains `read_parameters`, `read_defaults` and a `CommandArguments` read-value argument on `read`; `DocumentFormatReader`
 * carries the declaration and defaults provider; `DocumentReadPreparation` / `DocumentReadResolution` and
 * `DocumentManager::prepareReadParameters()` / `resolveReadValues()` are added, and `openFormat()` gains an explicit
 * supplied-read-values overload. `open_document` prompts interactive read parameters through the existing form seam.
 * The struct layouts, callback signatures and manager symbols changed, so every plugin is rebuilt.
 *
 * 56u: the status bar gains a user visibility menu, visibility state and width-aware overflow. `StatusBarItem` gains
 * `title()` / `setTitle()` (the translated label shown in the right-click visibility menu; empty omits the item from
 * the menu) and `overflowPriority()` / `setOverflowPriority()` (higher survives longer when the bar runs out of width);
 * both are read when the item is added. `StatusBar` gains `setItemUserVisible()` / `isItemUserVisible()` (the user's
 * visibility choice, separate from the programmatic `setItemVisible()` availability flag; `isItemVisible()` now
 * answers effective visibility). The public item/bar layouts changed, so every plugin is rebuilt.
 *
 * 55u: `gui::SelectionSummary` (`SelectionSummary.hpp`) is added as the view ability that reports the current
 * selection's display summary and change event to the shared status presenter; views implementing it gain the new
 * cross-plugin vtable/event, so every plugin is rebuilt.
 *
 * 54u: `SelectionDomainOption` gains an optional presentation `Icon` (`icon`, null for text-only), changing the struct
 * that crosses the plugin boundary; every plugin that builds or reads the option table is rebuilt.
 *
 * 53u: the status bar becomes a registered-item surface and views expose their selection domains as an ability.
 * `StatusBarItem` (`StatusBarItem.hpp`), `StatusBarPlacement` / `StatusBarPlaceResult` / `StatusBarPlaceStatus`
 * (`StatusBarPlacement.hpp`), `SelectionDomains` / `SelectionDomainOption` (`SelectionDomains.hpp`),
 * `CurrentViewEventArgs` and `CentralDocumentHost::currentViewChanged` are added; `StatusBar` replaces its raw
 * `Control*` overloads with item/placement/query/visibility/provider APIs, and `StatusBarSide` plus the new
 * `StatusBarItemRole` live in `Gui.hpp`. The new cross-plugin vtables/events and changed public layouts mean every
 * plugin is rebuilt. Command registrars (`VN_DECLARE_COMMAND` / `VN_DECLARE_COMMAND_ALIAS`) are module-local so two
 * mapped copies of one plugin cannot share a GNU-unique initialization guard and leave a loaded copy with no commands.
 * 52u: `PipelineRecipe` gains an optional forward-only `transparent` scene so a host can drive the built-in
 * transparent content path from `ViewerOptions`; the struct layout changed, so every plugin is rebuilt.
 * 51u: the manager announces the origin a save-as established and keeps a document closed during an event dispatch
 * alive for the rest of that dispatch. `DocumentManager` gains the `saved_as` event (`Event<DocumentManager,
 * DocumentEventArgs>`), fired after a successful `saveAs()` recorded the new source and format and called
 * `Document::markSaved()`; `RecentDocuments` subscribes to it so save-as callers no longer call `remember(Document)`
 * themselves. A close requested from an event handler defers the document's destruction until the enclosing dispatch
 * ends, so the remaining handlers of that event still read a valid document. `DocumentFileFlow` gains the named-format
 * `openFilters(documents, type_id, format)` overload and `reload_document` resolves the document's recorded format
 * first (`readerForOpen()`). `DocumentManager`'s layout changed (the new event member), so every plugin is rebuilt.
 *
 * The name says *plugin* ABI on purpose: it is not the release version (that is
 * VN_APPFW_VERSION in appfw_global.hpp, diagnostic by itself), and it says nothing about
 * the host's own binaries, which are built and rebuilt together with the framework.
 *
 * Not part of this revision: the metadata blob a plugin carries for discovery (see
 * kPluginInfoBlobMagic below). It is additive - a module without one is discovered by
 * loading it, exactly as before - so no plugin has to be rebuilt for it, and it
 * changed no entry point.
 */
#define VN_APPFW_PLUGIN_ABI_VERSION 60u

VN_APPFW_NS_BEGIN

class PluginLoadContext;
class ConfigItem;

/**
 * @brief ABI handshake a plugin library answers before the host reads its metadata.
 *
 * The host has to know *how* a plugin was built before it interprets anything the
 * plugin declares. PluginInfo is a struct whose layout follows this SDK, so reading
 * it from a library built against another SDK silently misinterprets its fields - a
 * String read at the wrong offset is a length and a pointer of garbage, and the
 * failure surfaces later as a crash or as nonsense in the UI.
 *
 * This struct is the small, deliberately stable prefix that is read first. Rules:
 *
 * - abi_version stays the first member, and the host reads no other member until it
 *   matches its own VN_APPFW_PLUGIN_ABI_VERSION (the static_asserts below keep it first);
 * - members may only be appended, never reordered or removed, and they must not use
 *   SDK types whose own layout can change (plain integers and const char* only);
 * - VN_APPFW_PLUGIN_ABI_VERSION is bumped by any change to that surface (its own
 *   documentation lists what counts), which is what turns "silently misread
 *   metadata" into one clear refusal.
 */
struct VN_APPFW_API PluginAbi {
    std::uint32_t abi_version{ 0 };    // VN_APPFW_PLUGIN_ABI_VERSION the library was compiled with.
    const char*   framework_version{}; // VN_APPFW_VERSION it was built against; never null, UTF-8.
};

static_assert(std::is_standard_layout_v<PluginAbi>, "PluginAbi is read across a module boundary and must stay standard layout");
static_assert(offsetof(PluginAbi, abi_version) == 0, "abi_version must stay the first member: the host reads it before the layout is trusted");

/**
 * @brief Static metadata declared by a plugin.
 *
 * The layout is part of the plugin ABI: a field added or reordered here is a change
 * every plugin must be rebuilt for, so VN_APPFW_PLUGIN_ABI_VERSION is bumped together
 * with it.
 */
struct VN_APPFW_API PluginInfo {
    ///
    /// Stable plugin identity, hardcoded by the plugin (VN_DECLARE_PLUGIN) and
    /// independent of its name and of where its library is installed. The null
    /// UUID means "not declared": identity then falls back to name.
    Uuid   uuid;
    String name;         // Unique plugin name and translation context; "appfw" is reserved for the framework.
    String display_name; // Human-friendly name shown in UI; falls back to name when empty.
    String version;      // Plugin version, e.g. "1.2.0".
    ///
    /// Minimum framework release version the plugin needs, `MAJOR.MINOR.PATCH[-PRERELEASE]` (e.g. `u8"1.2.0"`).
    /// The manager refuses the library when the host's VN_APPFW_VERSION is lower, so a plugin can require behaviour
    /// that an ABI revision cannot express; a value that is empty or not a version is refused as well.
    String min_framework_version;
    String description;  // Human-readable description.
    String vendor;       // Author or vendor.
    String email;        // Contact address of the vendor; optional.
    String repo;         // Source repository or issue tracker URL; optional.
    ///
    /// Inline SVG source used as the plugin's icon in the UI. Empty means "no
    /// icon": the plugin manager then draws its own default one. Keep it to plain
    /// shapes - the host renders it with QSvgRenderer, which supports a static SVG
    /// subset - and a source that cannot be parsed falls back to the default icon
    /// as well.
    String              icon;
    std::vector<String> dependencies; // Plugin names required before this one.
};

/**
 * @brief Magic that opens a plugin's metadata blob inside its own module file.
 *
 * @details
 * - The blob carries the same facts as PluginInfo in a pointer-free encoding, so a host can read them from the module
 *   **file** without mapping it. Discovery then answers "what is this plugin" without running the plugin's static
 *   initializers, which is what lets a console host list (and refuse, or disable) a plugin whose static initialization
 *   assumes a GUI host instead of dying on it (`appfw-plugin-system.md` 2.8).
 * - `VN_DECLARE_PLUGIN` writes it from the same macro arguments that build PluginInfo: one statement, two encodings.
 * - The blob is an **index**, never the authority: `vinePluginQuery()` still answers at load, and a difference is
 *   reported with the library winning, exactly like a stale `installed.d` registration.
 */
inline constexpr std::array<char, 12> kPluginInfoBlobMagic{ 'V', 'I', 'N', 'E', 'P', 'L', 'U', 'G', 'I', 'N', 'F', 'O' };

///
/// Version of the blob encoding; a blob can gain a field without the plugin ABI moving, so this is its own axis.
/// 2u adds the minimum framework version to the payload; a host reads only the version it knows and otherwise falls
/// back to loading the module, which is authoritative.
inline constexpr std::uint32_t kPluginInfoBlobVersion{ 2u };

/// Bytes before the payload: magic (12), blob version (4), ABI revision (4), payload size (4), payload CRC-32 (4).
inline constexpr std::size_t kPluginInfoBlobHeaderSize{ 28u };

namespace detail
{
/**
 * @brief CRC-32 (IEEE 802.3) of a byte range.
 *
 * @details
 * - The blob is read from a file nobody vouched for, so a truncated or edited copy must be rejected rather than
 *   decoded into nonsense; the checksum is what turns that into "no metadata, fall back to loading the module".
 * - Evaluated at compile time for the writer, at run time for the reader: one implementation, so the two sides cannot
 *   disagree about what they are summing.
 *
 * @param bytes Bytes to checksum.
 * @return The CRC-32 of @p bytes.
 */
constexpr std::uint32_t pluginInfoBlobCrc32(std::span<const std::byte> bytes) noexcept
{
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const std::byte byte : bytes) {
        crc ^= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(byte));
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1u) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

/**
 * @brief Bytes one length-prefixed UTF-8 field occupies: a u32 length and the text itself.
 */
constexpr std::size_t pluginInfoBlobTextBytes(std::u8string_view text) noexcept
{
    return sizeof(std::uint32_t) + text.size();
}

/**
 * @brief Returns the exact size of the blob @ref makePluginInfoBlob() produces for the same arguments.
 *
 * @details
 * - The macro uses this as the array bound and the builder asserts it, so a field added on one side and not on the
 *   other fails that build instead of writing a blob the reader decodes wrongly.
 *
 * @return The blob's size in bytes.
 */
consteval std::size_t pluginInfoBlobSize(std::u8string_view uuid,
                                         std::u8string_view framework_version,
                                         std::u8string_view name,
                                         std::u8string_view display_name,
                                         std::u8string_view version,
                                         std::u8string_view min_framework_version,
                                         std::u8string_view description,
                                         std::u8string_view vendor,
                                         std::u8string_view email,
                                         std::u8string_view repo,
                                         std::u8string_view icon,
                                         std::initializer_list<std::u8string_view> dependencies)
{
    std::size_t size = kPluginInfoBlobHeaderSize + pluginInfoBlobTextBytes(uuid) + pluginInfoBlobTextBytes(framework_version) +
                       pluginInfoBlobTextBytes(name) + pluginInfoBlobTextBytes(display_name) + pluginInfoBlobTextBytes(version) +
                       pluginInfoBlobTextBytes(min_framework_version) + pluginInfoBlobTextBytes(description) + pluginInfoBlobTextBytes(vendor) +
                       pluginInfoBlobTextBytes(email) + pluginInfoBlobTextBytes(repo) + pluginInfoBlobTextBytes(icon) + sizeof(std::uint32_t);
    for (const std::u8string_view dependency : dependencies) {
        size += pluginInfoBlobTextBytes(dependency);
    }
    return size;
}

/**
 * @brief Appends one little-endian u32 (the blob is defined in bytes, so its layout cannot depend on the machine).
 */
consteval void appendPluginInfoBlobU32(std::vector<std::byte>& out, std::uint32_t value)
{
    out.push_back(static_cast<std::byte>(value & 0xFFu));
    out.push_back(static_cast<std::byte>((value >> 8u) & 0xFFu));
    out.push_back(static_cast<std::byte>((value >> 16u) & 0xFFu));
    out.push_back(static_cast<std::byte>((value >> 24u) & 0xFFu));
}

/**
 * @brief Appends one length-prefixed UTF-8 field.
 */
consteval void appendPluginInfoBlobText(std::vector<std::byte>& out, std::u8string_view text)
{
    appendPluginInfoBlobU32(out, static_cast<std::uint32_t>(text.size()));
    for (const char8_t unit : text) {
        out.push_back(static_cast<std::byte>(unit));
    }
}

/**
 * @brief Returns a narrow build-time literal as UTF-8 text of the unit type the u8 literals use.
 *
 * @details
 * - `VN_APPFW_VERSION` reaches the build as a narrow literal, while every other metadata value is a `u8` literal; C++20
 *   makes the two kinds distinct, and a cast inside a constant expression is not allowed. Converting the code units
 *   here keeps the blob builder's parameter list uniform.
 *
 * @tparam N Size of @p text including its terminator, so the returned array drops the terminator.
 * @param text Narrow UTF-8 literal.
 * @return The same code units as `char8_t`.
 */
template <std::size_t N>
consteval std::array<char8_t, N - 1> pluginInfoBlobText(std::string_view text)
{
    std::array<char8_t, N - 1> out{};
    for (std::size_t index = 0; index + 1 < N; ++index) {
        out[index] = static_cast<char8_t>(text[index]);
    }
    return out;
}

/**
 * @brief Builds the metadata blob a plugin module carries.
 *
 * @details
 * - Header: magic, blob version, the plugin ABI the module was built with, payload size, payload CRC-32.
 * - Payload, in this order and all length-prefixed: the UUID text, the framework version, then PluginInfo's strings in
 *   its own order (name, display_name, version, min_framework_version, description, vendor, email, repo, icon), then the
 *   dependency count and one entry per dependency.
 * - `N` comes from @ref pluginInfoBlobSize() for the same arguments; the builder refuses to produce a different size.
 *
 * @tparam N Blob size in bytes, as computed by pluginInfoBlobSize().
 * @return The blob, ending up in the module's read-only data as a retained constant.
 */
template <std::size_t N>
consteval std::array<std::byte, N> makePluginInfoBlob(std::u8string_view uuid,
                                                      std::u8string_view framework_version,
                                                      std::u8string_view name,
                                                      std::u8string_view display_name,
                                                      std::u8string_view version,
                                                      std::u8string_view min_framework_version,
                                                      std::u8string_view description,
                                                      std::u8string_view vendor,
                                                      std::u8string_view email,
                                                      std::u8string_view repo,
                                                      std::u8string_view icon,
                                                      std::initializer_list<std::u8string_view> dependencies)
{
    std::vector<std::byte> payload;
    appendPluginInfoBlobText(payload, uuid);
    appendPluginInfoBlobText(payload, framework_version);
    appendPluginInfoBlobText(payload, name);
    appendPluginInfoBlobText(payload, display_name);
    appendPluginInfoBlobText(payload, version);
    appendPluginInfoBlobText(payload, min_framework_version);
    appendPluginInfoBlobText(payload, description);
    appendPluginInfoBlobText(payload, vendor);
    appendPluginInfoBlobText(payload, email);
    appendPluginInfoBlobText(payload, repo);
    appendPluginInfoBlobText(payload, icon);
    appendPluginInfoBlobU32(payload, static_cast<std::uint32_t>(dependencies.size()));
    for (const std::u8string_view dependency : dependencies) {
        appendPluginInfoBlobText(payload, dependency);
    }

    std::vector<std::byte> blob;
    for (const char unit : kPluginInfoBlobMagic) {
        blob.push_back(static_cast<std::byte>(unit));
    }
    appendPluginInfoBlobU32(blob, kPluginInfoBlobVersion);
    appendPluginInfoBlobU32(blob, VN_APPFW_PLUGIN_ABI_VERSION);
    appendPluginInfoBlobU32(blob, static_cast<std::uint32_t>(payload.size()));
    appendPluginInfoBlobU32(blob, pluginInfoBlobCrc32(payload));
    blob.insert(blob.end(), payload.begin(), payload.end());

    if (blob.size() != N) {
        // pluginInfoBlobSize() and this builder describe one format; a difference is a compile error, not a short blob.
        throw "pluginInfoBlobSize() and makePluginInfoBlob() disagree";
    }
    std::array<std::byte, N> out{};
    for (std::size_t index = 0; index < N; ++index) {
        out[index] = blob[index];
    }
    return out;
}

/**
 * @brief A framework release version: `MAJOR.MINOR.PATCH[-PRERELEASE][+BUILD]`.
 *
 * @details
 * - This is a RELEASE version (VN_APPFW_VERSION), not the plugin ABI revision: it answers "does this host provide the
 *   behaviour the plugin needs", while the ABI revision only moves when the binary layout does.
 * - Precedence follows SemVer 2.0: the numeric core compares first, a prerelease sorts before the release it precedes,
 *   identifiers compare numerically when both are numeric and lexically otherwise, and build metadata is ignored.
 * - VN_DECLARE_PLUGIN validates the declared floor as a constant expression, and PluginManager compares it with the
 *   host's version before loading the library.
 *
 * @note @ref prerelease borrows the text the version was parsed from; it is not a copy.
 */
struct FrameworkVersion
{
    std::uint32_t      major{};             ///< Major version.
    std::uint32_t      minor{};             ///< Minor version.
    std::uint32_t      patch{};             ///< Patch version.
    bool               has_prerelease{};    ///< true when the text carried a `-PRERELEASE` part.
    std::u8string_view prerelease{};        ///< Prerelease identifiers without the leading '-'; borrowed.
};

/**
 * @brief Returns whether @p unit is an ASCII decimal digit.
 */
constexpr bool isVersionDigit(char8_t unit) noexcept
{
    return unit >= u8'0' && unit <= u8'9';
}

/**
 * @brief Returns whether @p unit may appear in a prerelease or build identifier (`[0-9A-Za-z-]`).
 */
constexpr bool isVersionIdentifierCharacter(char8_t unit) noexcept
{
    return isVersionDigit(unit) || (unit >= u8'A' && unit <= u8'Z') || (unit >= u8'a' && unit <= u8'z') || unit == u8'-';
}

/**
 * @brief Reads one dotted numeric component of the version core.
 *
 * @details
 * - The component must start with a digit, must not carry a leading zero ("01" is not a SemVer number) and must fit a
 *   `std::uint32_t`; the caller reads the separating '.' itself.
 *
 * @param text   Version text.
 * @param cursor Read position; advanced past the number.
 * @return The number, or `std::nullopt` when there is none or it is malformed.
 */
constexpr std::optional<std::uint32_t> parseVersionNumber(std::u8string_view text, std::size_t& cursor) noexcept
{
    if (cursor >= text.size() || !isVersionDigit(text[cursor])) {
        return std::nullopt;
    }
    if (text[cursor] == u8'0' && cursor + 1 < text.size() && isVersionDigit(text[cursor + 1])) {
        return std::nullopt;
    }
    std::uint32_t value = 0;
    while (cursor < text.size() && isVersionDigit(text[cursor])) {
        const std::uint32_t digit = static_cast<std::uint32_t>(text[cursor] - u8'0');
        if (value > (std::numeric_limits<std::uint32_t>::max() - digit) / 10u) {
            return std::nullopt;
        }
        value = value * 10u + digit;
        ++cursor;
    }
    return value;
}

/**
 * @brief Validates a dot-separated identifier list (prerelease or build metadata).
 *
 * @param identifiers                  Identifiers, without a leading '-' or '+'.
 * @param reject_numeric_leading_zero  true for prerelease identifiers, where a numeric one must not start with '0';
 *                                     build identifiers allow it.
 * @return true when the list is `IDENT('.'IDENT)*` with every identifier non-empty and `[0-9A-Za-z-]+`.
 */
constexpr bool isValidVersionIdentifiers(std::u8string_view identifiers, bool reject_numeric_leading_zero) noexcept
{
    if (identifiers.empty()) {
        return false;
    }
    std::size_t cursor = 0;
    for (;;) {
        const std::size_t begin = cursor;
        while (cursor < identifiers.size() && identifiers[cursor] != u8'.') {
            if (!isVersionIdentifierCharacter(identifiers[cursor])) {
                return false;
            }
            ++cursor;
        }
        const std::u8string_view identifier = identifiers.substr(begin, cursor - begin);
        if (identifier.empty()) {
            return false;
        }
        if (reject_numeric_leading_zero && identifier.size() > 1 && identifier[0] == u8'0') {
            bool numeric = true;
            for (const char8_t unit : identifier) {
                if (!isVersionDigit(unit)) {
                    numeric = false;
                    break;
                }
            }
            if (numeric) {
                return false;
            }
        }
        if (cursor >= identifiers.size()) {
            return true;
        }
        ++cursor; // Skip the '.'.
    }
}

/**
 * @brief Parses a release version.
 *
 * @details
 * - Grammar: `MAJOR.MINOR.PATCH` followed by an optional `-PRERELEASE` and an optional `+BUILD`. The core numbers have
 *   no leading zeros, prerelease identifiers are `[0-9A-Za-z-]+` separated by '.', and a numeric prerelease identifier
 *   has no leading zeros either. Build identifiers allow leading zeros and take no part in precedence.
 *
 * @param text Version text, UTF-8.
 * @return The parsed version, or `std::nullopt` when @p text is not one.
 */
constexpr std::optional<FrameworkVersion> parseFrameworkVersion(std::u8string_view text) noexcept
{
    FrameworkVersion version;
    std::size_t      cursor = 0;

    const std::optional<std::uint32_t> major = parseVersionNumber(text, cursor);
    if (!major.has_value()) {
        return std::nullopt;
    }
    version.major = *major;
    if (cursor >= text.size() || text[cursor] != u8'.') {
        return std::nullopt;
    }
    ++cursor;

    const std::optional<std::uint32_t> minor = parseVersionNumber(text, cursor);
    if (!minor.has_value()) {
        return std::nullopt;
    }
    version.minor = *minor;
    if (cursor >= text.size() || text[cursor] != u8'.') {
        return std::nullopt;
    }
    ++cursor;

    const std::optional<std::uint32_t> patch = parseVersionNumber(text, cursor);
    if (!patch.has_value()) {
        return std::nullopt;
    }
    version.patch = *patch;

    if (cursor < text.size() && text[cursor] == u8'-') {
        ++cursor;
        const std::size_t begin = cursor;
        while (cursor < text.size() && text[cursor] != u8'+') {
            ++cursor;
        }
        const std::u8string_view prerelease = text.substr(begin, cursor - begin);
        if (!isValidVersionIdentifiers(prerelease, true)) {
            return std::nullopt;
        }
        version.has_prerelease = true;
        version.prerelease     = prerelease;
    }
    if (cursor < text.size()) {
        if (text[cursor] != u8'+' || !isValidVersionIdentifiers(text.substr(cursor + 1), false)) {
            return std::nullopt;
        }
        cursor = text.size();
    }
    return std::optional<FrameworkVersion>(version);
}

/**
 * @brief Returns whether @p identifier is non-empty and all digits (a numeric prerelease identifier).
 */
constexpr bool isNumericVersionIdentifier(std::u8string_view identifier) noexcept
{
    if (identifier.empty()) {
        return false;
    }
    for (const char8_t unit : identifier) {
        if (!isVersionDigit(unit)) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Returns the next dot-separated identifier of @p text and advances @p cursor past it.
 */
constexpr std::u8string_view nextVersionIdentifier(std::u8string_view text, std::size_t& cursor) noexcept
{
    const std::size_t begin = cursor;
    while (cursor < text.size() && text[cursor] != u8'.') {
        ++cursor;
    }
    const std::u8string_view identifier = text.substr(begin, cursor - begin);
    if (cursor < text.size()) {
        ++cursor; // Skip the '.'.
    }
    return identifier;
}

/**
 * @brief Compares two prerelease identifiers by SemVer precedence.
 *
 * @details
 * - Numeric identifiers compare as numbers and sort before alphanumeric ones; two numeric identifiers here have no
 *   leading zeros, so the longer text is the larger number.
 * - Identifiers of the same kind compare lexically by code unit.
 *
 * @param lhs Left-hand identifier.
 * @param rhs Right-hand identifier.
 * @return A negative value when @p lhs sorts lower, a positive value when it sorts higher, 0 when equal.
 */
constexpr int compareVersionIdentifier(std::u8string_view lhs, std::u8string_view rhs) noexcept
{
    const bool lhs_numeric = isNumericVersionIdentifier(lhs);
    const bool rhs_numeric = isNumericVersionIdentifier(rhs);
    if (lhs_numeric != rhs_numeric) {
        return lhs_numeric ? -1 : 1;
    }
    if (lhs_numeric && lhs.size() != rhs.size()) {
        return lhs.size() < rhs.size() ? -1 : 1;
    }
    const std::size_t length = lhs.size() < rhs.size() ? lhs.size() : rhs.size();
    for (std::size_t index = 0; index < length; ++index) {
        if (lhs[index] != rhs[index]) {
            return lhs[index] < rhs[index] ? -1 : 1;
        }
    }
    if (lhs.size() == rhs.size()) {
        return 0;
    }
    return lhs.size() < rhs.size() ? -1 : 1;
}

/**
 * @brief Compares two prerelease strings identifier by identifier.
 *
 * @param lhs Left-hand prerelease text.
 * @param rhs Right-hand prerelease text.
 * @return A negative value when @p lhs sorts lower, a positive value when it sorts higher, 0 when equal.
 */
constexpr int comparePrerelease(std::u8string_view lhs, std::u8string_view rhs) noexcept
{
    std::size_t lhs_cursor = 0;
    std::size_t rhs_cursor = 0;
    while (lhs_cursor < lhs.size() && rhs_cursor < rhs.size()) {
        const int comparison = compareVersionIdentifier(nextVersionIdentifier(lhs, lhs_cursor), nextVersionIdentifier(rhs, rhs_cursor));
        if (comparison != 0) {
            return comparison;
        }
    }
    if (lhs_cursor >= lhs.size() && rhs_cursor >= rhs.size()) {
        return 0;
    }
    return lhs_cursor >= lhs.size() ? -1 : 1; // A shorter set of identifiers sorts lower.
}

/**
 * @brief Maps a three-way comparison sign to std::strong_ordering.
 */
constexpr std::strong_ordering versionOrdering(int sign) noexcept
{
    return sign < 0 ? std::strong_ordering::less : (sign > 0 ? std::strong_ordering::greater : std::strong_ordering::equal);
}

/**
 * @brief Compares two release versions by SemVer precedence.
 *
 * @param lhs Left-hand version.
 * @param rhs Right-hand version.
 * @return `less` when @p lhs is older, `greater` when newer, `equal` when they have the same precedence (build metadata
 *         is ignored).
 */
constexpr std::strong_ordering compareFrameworkVersions(const FrameworkVersion& lhs, const FrameworkVersion& rhs) noexcept
{
    if (lhs.major != rhs.major) {
        return lhs.major < rhs.major ? std::strong_ordering::less : std::strong_ordering::greater;
    }
    if (lhs.minor != rhs.minor) {
        return lhs.minor < rhs.minor ? std::strong_ordering::less : std::strong_ordering::greater;
    }
    if (lhs.patch != rhs.patch) {
        return lhs.patch < rhs.patch ? std::strong_ordering::less : std::strong_ordering::greater;
    }
    if (lhs.has_prerelease != rhs.has_prerelease) {
        return lhs.has_prerelease ? std::strong_ordering::less : std::strong_ordering::greater;
    }
    if (!lhs.has_prerelease) {
        return std::strong_ordering::equal;
    }
    return versionOrdering(comparePrerelease(lhs.prerelease, rhs.prerelease));
}

/**
 * @brief Returns whether @p text is a release version.
 *
 * @details
 * - This is the compile-time check VN_DECLARE_PLUGIN applies to its floor argument: a literal that is not a version is
 *   a build error, not a plugin the host has to refuse at run time.
 *
 * @param text Version text, UTF-8.
 * @return true when @p text parses as a release version.
 */
constexpr bool isFrameworkVersion(std::u8string_view text) noexcept
{
    return parseFrameworkVersion(text).has_value();
}
} // namespace detail

/**
 * @brief A plugin's metadata decoded from its module file.
 *
 * @details
 * - @ref abi_version and @ref framework_version are the handshake answers `vinePluginAbi()` would give, so an
 *   incompatible module can be refused from its bytes instead of after running its static initializers.
 * - @ref info holds the same values `vinePluginQuery()` answers; the host treats the library as the authority when the
 *   two disagree.
 */
struct PluginInfoBlob {
    std::uint32_t abi_version{};      ///< VN_APPFW_PLUGIN_ABI_VERSION the module was built with.
    String        framework_version;  ///< VN_APPFW_VERSION the module was built with.
    PluginInfo    info;               ///< The plugin's metadata.
};

/**
 * @brief Decodes one metadata blob.
 *
 * @details
 * - The input starts at the magic and must be exactly the blob @ref detail::makePluginInfoBlob() produced: the size
 *   the header declares, a recognised blob version and a matching CRC-32.
 * - A UUID the blob cannot parse, a truncated field or an unknown blob version yields `std::nullopt`; the caller then
 *   discovers the module the old way (by loading it).
 *
 * @param blob Bytes starting at kPluginInfoBlobMagic.
 * @return The decoded metadata, or `std::nullopt` when @p blob is not a readable blob.
 */
inline std::optional<PluginInfoBlob> parsePluginInfoBlob(std::span<const std::byte> blob)
{
    constexpr std::size_t kHeader = kPluginInfoBlobHeaderSize;

    if (blob.size() < kHeader) {
        return std::nullopt;
    }
    for (std::size_t index = 0; index < kPluginInfoBlobMagic.size(); ++index) {
        if (std::to_integer<char>(blob[index]) != kPluginInfoBlobMagic[index]) {
            return std::nullopt;
        }
    }
    const auto read_u32 = [blob](std::size_t offset) noexcept {
        std::uint32_t value = 0;
        for (std::size_t byte = 0; byte < 4; ++byte) {
            value |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(blob[offset + byte])) << (8u * byte);
        }
        return value;
    };

    const std::uint32_t blob_version = read_u32(kPluginInfoBlobMagic.size());
    const std::uint32_t abi_version  = read_u32(kPluginInfoBlobMagic.size() + 4);
    const std::uint32_t payload_size = read_u32(kPluginInfoBlobMagic.size() + 8);
    const std::uint32_t payload_crc  = read_u32(kPluginInfoBlobMagic.size() + 12);
    if (blob_version != kPluginInfoBlobVersion || payload_size > blob.size() - kHeader) {
        return std::nullopt;
    }

    const std::span<const std::byte> payload = blob.subspan(kHeader, payload_size);
    if (detail::pluginInfoBlobCrc32(payload) != payload_crc) {
        return std::nullopt;
    }

    // Every field is a little-endian u32 length followed by that many UTF-8 code units; the cursor refuses to run past
    // the payload, which is what keeps a corrupt length from reading a neighbouring object's bytes.
    std::size_t cursor = 0;
    const auto  read_text = [payload, &cursor](String& out) {
        if (payload.size() - cursor < sizeof(std::uint32_t)) {
            return false;
        }
        const std::uint32_t length = static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[cursor])) |
                                     (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[cursor + 1])) << 8u) |
                                     (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[cursor + 2])) << 16u) |
                                     (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[cursor + 3])) << 24u);
        cursor += sizeof(std::uint32_t);
        if (payload.size() - cursor < length) {
            return false;
        }
        out = String::fromUtf8(std::string_view(reinterpret_cast<const char*>(payload.data() + cursor), length));
        cursor += length;
        return true;
    };

    PluginInfoBlob decoded;
    String         uuid_text;
    if (!read_text(uuid_text) || !read_text(decoded.framework_version) || !read_text(decoded.info.name) ||
        !read_text(decoded.info.display_name) || !read_text(decoded.info.version) ||
        !read_text(decoded.info.min_framework_version) || !read_text(decoded.info.description) || !read_text(decoded.info.vendor) ||
        !read_text(decoded.info.email) || !read_text(decoded.info.repo) || !read_text(decoded.info.icon)) {
        return std::nullopt;
    }
    if (!uuid_text.empty()) {
        try {
            decoded.info.uuid = Uuid::parse(uuid_text);
        }
        catch (...) {
            return std::nullopt; // A blob whose UUID is not one: fall back to loading the module, which is authoritative.
        }
    }
    decoded.abi_version = abi_version;

    // The dependency count is a raw u32, read the same way the lengths are, then one text per dependency.
    if (payload.size() - cursor < sizeof(std::uint32_t)) {
        return std::nullopt;
    }
    std::uint32_t count = 0;
    for (std::size_t byte = 0; byte < 4; ++byte) {
        count |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[cursor + byte])) << (8u * byte);
    }
    cursor += sizeof(std::uint32_t);
    if (count > payload.size() / sizeof(std::uint32_t)) {
        return std::nullopt; // A count the payload cannot hold: the bytes are not this blob.
    }
    decoded.info.dependencies.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        String dependency;
        if (!read_text(dependency)) {
            return std::nullopt;
        }
        decoded.info.dependencies.push_back(std::move(dependency));
    }
    return decoded;
}

/**
 * @brief Finds the metadata blob in a module file's bytes.
 *
 * @details
 * - Scans for the magic and accepts only a header that is self-consistent (recognised blob version, payload inside the
 *   file, matching CRC-32). The container format is deliberately not parsed: one scan works on ELF, PE and Mach-O
 *   alike, and the checksum plus the version make a false hit a rejection rather than a misread.
 * - The returned span starts at the magic and reaches to the end of @p file; @ref parsePluginInfoBlob() reads exactly
 *   the payload the header declares.
 *
 * @param file Whole file contents.
 * @return The blob's bytes, or `std::nullopt` when @p file carries none.
 */
inline std::optional<std::span<const std::byte>> findPluginInfoBlob(std::span<const std::byte> file) noexcept
{
    constexpr std::size_t kHeader = kPluginInfoBlobHeaderSize;

    if (file.size() < kHeader) {
        return std::nullopt;
    }
    for (std::size_t start = 0; start + kHeader <= file.size(); ++start) {
        if (std::to_integer<char>(file[start]) != kPluginInfoBlobMagic[0]) {
            continue;
        }
        if (file.size() - start < kHeader) {
            break;
        }
        bool matches = true;
        for (std::size_t index = 1; index < kPluginInfoBlobMagic.size() && matches; ++index) {
            matches = std::to_integer<char>(file[start + index]) == kPluginInfoBlobMagic[index];
        }
        if (!matches) {
            continue;
        }
        const auto read_u32 = [file, start](std::size_t offset) noexcept {
            std::uint32_t value = 0;
            for (std::size_t byte = 0; byte < 4; ++byte) {
                value |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(file[start + offset + byte])) << (8u * byte);
            }
            return value;
        };
        const std::uint32_t blob_version = read_u32(kPluginInfoBlobMagic.size());
        const std::uint32_t payload_size = read_u32(kPluginInfoBlobMagic.size() + 8);
        const std::uint32_t payload_crc  = read_u32(kPluginInfoBlobMagic.size() + 12);
        if (blob_version != kPluginInfoBlobVersion || payload_size > file.size() - start - kHeader) {
            continue; // Another producer's bytes, or a damaged copy: keep looking rather than trust a guess.
        }
        const std::span<const std::byte> payload = file.subspan(start + kHeader, payload_size);
        if (detail::pluginInfoBlobCrc32(payload) != payload_crc) {
            continue;
        }
        return file.subspan(start);
    }
    return std::nullopt;
}

/**
 * @brief Base class of a loadable plugin.
 *
 * A plugin is loaded by the PluginManager. The lifecycle is: preLoad()
 * for every plugin, then load() for every plugin, then postLoad() for every
 * plugin once all have loaded (cross-plugin wiring); on shutdown unload() runs
 * for every loaded plugin in reverse dependency order (dependents first).
 *
 * A throw out of preLoad(), load() or postLoad() is caught by the manager, which
 * unloads the instance again (best effort) and reports the load as failed: a
 * plugin library can be created only once per process, so unload() must tolerate
 * being called on a plugin whose load() did not complete.
 */
class VN_APPFW_API Plugin {
  public:
    /** @brief Destroys the plugin instance; virtual so a plugin is destroyed through its own type. */
    virtual ~Plugin() = default;

  public:
    /**
     * @brief Returns the plugin's static metadata.
     *
     * Populated by the PluginManager from the plugin's vinePluginQuery() entry
     * when the plugin is created; VN_DECLARE_PLUGIN is the single source of the
     * metadata.
     *
     * @return The plugin metadata, borrowed; it lives as long as the plugin instance.
     */
    const PluginInfo& info() const;

    /**
     * @brief Returns the plugin name (convenience for info().name).
     *
     * @return The plugin name.
     */
    String name() const;

    /**
     * @brief Reports the commands registered by this plugin.
     *
     * Queries the host CommandManager for commands attributed to this plugin
     * (see CommandManager::setRegistrationOwner).
     *
     * @return The plugin's command metadata (may be empty).
     */
    std::vector<CommandInfo> commandInfos() const;

    /**
     * @brief Reports the config items registered by this plugin.
     *
     * Queries the host ConfigRegistry for items owned by this plugin.
     *
     * @return The plugin's config items (may be empty).
     */
    std::vector<rptr<const ConfigItem>> configItems() const;

  public:
    /**
     * @brief Called before load(); used for dependency checks and early setup.
     *
     * A coroutine, like the two hooks after it: see load() for what the await buys.
     *
     * @param context Load context exposing host capabilities.
     * @return A task that completes when this phase is done on the application thread.
     */
    virtual vn::async::Task<void> preLoad(PluginLoadContext* context);

    /**
     * @brief Registers the plugin's contributions (services, configs, ...).
     *
     * Runs on the application thread and returns once the plugin is usable. Its work is SPLIT, not moved: a plugin that
     * has something expensive and UI-free to do sends it to the pool - `co_await vn::async::run(...)`, then
     * `co_await MainThreadDispatcher::resumeOnMainThread()` before touching UI again - while the widgets and
     * graphics objects it builds stay on this thread, as they must.
     *
     * What this buys the boot: while the hook is suspended on the pool the event loop runs freely, so a progress report
     * made there is delivered, and the interface stays alive. What it does NOT do is keep a long application-thread
     * stretch animated - nothing can paint that window while its thread is inside that stretch - so keep those stretches
     * short, and prefer the pool for anything that does not need a widget or a graphics object.
     *
     * @note A hook that does only synchronous work is still a coroutine and must end with `co_return;`: without a
     *       `co_await`/`co_return` the body compiles as an ordinary function returning an empty task, and the call site
     *       waits for something that never runs (the framework's own driver hit this as a `ud2` at run time).
     *
     * @note A command a hook registers must go through PluginLoadContext::registerCommand(), not through an owner tag
     *       the manager keeps set: while the hook is suspended the main thread may deliver other work, so the manager
     *       holds no tag across it.
     *
     * @param context Load context exposing host capabilities.
     * @return A task that completes when the plugin is usable.
     */
    virtual vn::async::Task<void> load(PluginLoadContext* context);

    /**
     * @brief Called after every plugin has loaded; used for cross-plugin wiring.
     *
     * A coroutine, like the two hooks before it: see load() for what the await buys.
     *
     * @param context Load context exposing host capabilities.
     * @return A task that completes when this phase is done on the application thread.
     */
    virtual vn::async::Task<void> postLoad(PluginLoadContext* context);

    /**
     * @brief Releases the plugin's resources on shutdown.
     *
     * Called by the PluginManager for every loaded plugin, in reverse dependency
     * order (a plugin is unloaded before the plugins it depends on), after the
     * main loop has stopped but while the application, the command manager, the
     * event bus and the UI are still alive, so the plugin can still publish on
     * the bus or remove its own subscriptions.
     *
     * A disabled plugin was never loaded and is therefore never unloaded. The host
     * does not revoke the plugin's registrations before calling this (its managers
     * are destroyed right afterwards), so unload() releases plugin-owned resources
     * (workers, threads, sinks, subscriptions), not host registrations. Throwing
     * from unload() is caught and logged; the remaining plugins are still
     * unloaded.
     *
     * unload() is also called after a failed load() (see the class comment), so it
     * must not assume that preLoad()/load()/postLoad() all ran; an implementation
     * that registers resources in load() must release them defensively here.
     *
     * @param context Load context exposing host capabilities.
     */
    virtual void unload(PluginLoadContext* context);

  private:
    friend class PluginManager;

    /**
     * @brief Sets the plugin's static metadata.
     *
     * Called by the PluginManager when the plugin is created (from the plugin's
     * vinePluginQuery() entry); plugin authors do not call this.
     *
     * @param info Plugin metadata.
     */
    void setInfo(PluginInfo info);

    /// Static metadata set by the PluginManager at load time.
    PluginInfo info_;
};

VN_APPFW_NS_END
