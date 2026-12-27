#pragma once

#include "appfw_global.hpp"

#include <filesystem>
#include <memory>
#include <vector>

#include <vine/async/DetachedTask.hpp>
#include <vine/async/Task.hpp>

#include <vine/Events.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/Ptr.hpp>

#include <vine/appfw/AppConfig.hpp>

#include "AppInfo.hpp"

VN_APPFW_NS_BEGIN

class CommandManager;
class PluginManager;
class ServiceManager;
class ConfigManager;
class ConfigRegistry;
class DocumentManager;
class EventBus;
class MainThreadDispatcher;
class RecentDirectories;
class RecentDocuments;
class StartupProgress;
class UserIO;
class ApplicationData;

class VN_APPFW_API Application : public Object {
    VN_OBJECT_META_DECL;

  private:
    /// The plugin loader installs each plugin's catalog in the language resolved by initialize(), so it reads that one
    /// fact from the data block instead of keeping a copy of it.
    friend class PluginManager;

  public:
    /**
     * @brief Builds the application from its configuration.
     *
     * The constructor does the whole initialization, in order: it applies the process identity (AppConfig::name and
     * AppConfig::organization, the default organization when the config sets none), builds the managers, and the leaf
     * constructor creates the Qt application object (see the protected constructor and initialize()), which is why no
     * Qt object may exist when this runs. The configuration file is loaded last (see AppConfig::config_file and
     * AppConfig::config_persistence).
     *
     * A host has nothing left to call before run().
     *
     * The host owns that Qt object, and it is destroyed with the application data - so the host must not have static
     * storage duration. Released from a static destructor, it would delete the Qt object after Qt's own global state
     * and plugin loader are gone, and the Qt destructor then calls through an address that is no longer mapped (an
     * exit-time crash, with everything else already finished). Build the host inside main(), or inside a test body.
     *
     * @param config Application configuration.
     * @param argc Command line argument count.
     * @param argv Command line arguments.
     */
    Application(const AppConfig& config, int argc, char** argv);

    /**
     * @brief Builds the application with a default configuration.
     *
     * For a test or a tool: the framework's services come up, the process identity is whatever the host set itself, and
     * the configuration is read from and saved to Application::defaultConfigFile() (pass an AppConfig with
     * persist_config = false to keep the process out of the user's data directory).
     *
     * @param argc Command line argument count.
     * @param argv Command line arguments.
     */
    Application(int argc, char** argv);

  protected:
    /**
     * @brief Builds the application data and everything that does not depend on the Qt application object.
     *
     * The leaf constructor finishes the job, because creating the Qt object cannot happen here: the process may hold
     * only one such object and the base cannot know whether a headless host or a GUI is being built. So the leaf stores
     * it in the application data (ApplicationData::app, a private detail of the framework) and then calls
     * initialize().
     *
     * @param data   Application data; a leaf inside this framework may pass its own extension of it (the data header
     *               is private and not installed, so a host outside this tree cannot name the type - it derives from
     *               Application or GuiApplication instead).
     * @param config Application configuration.
     * @param argc   Command line argument count.
     * @param argv   Command line arguments.
     */
    Application(ApplicationData* data, const AppConfig& config, int argc, char** argv);

    /**
     * @brief Completes construction: creates the user IO, applies the configuration file, then the UI language.
     *
     * The configuration file is loaded here (immediately, not at the start of run()) and saved by shutdown(); an
     * explicit AppConfig::config_file supplies the file to load and save, while AppConfig::config_persistence decides
     * whether it is read, written, or neither.
     *
     * The UI language follows the configuration, so it can only be applied here: the catalogs are installed before any
     * window exists (a constructor sets its text right away), and the language item is registered afterwards, because an
     * item's own label is translated text too.
     *
     * The Qt application object has to be in place before this is called (see the protected constructor).
     *
     * @param config Application configuration, for the configuration file.
     */
    void initialize(const AppConfig& config);

    /**
     * @brief Creates the application's UserIO.
     *
     * The base implementation answers a headless ConsoleUserIO; GUI applications override it to answer a visual
     * implementation.
     *
     * @return The new UserIO; this application takes ownership of what it answers.
     */
    virtual std::unique_ptr<UserIO> createUserIO();

    /**
     * @brief Creates and stores the application's UserIO.
     */
    void setupUserIO();

    /**
     * @brief Tears the application down after the main loop has stopped.
     *
     * The teardown run() performs once the loop has stopped, while the application is
     * still fully alive (a host that writes its own run() uses the same one):
     * 1. cancels a pending user-input read (UserIO::cancelPendingInput()) and then
     *    cancels every command chain and waits, bounded, for them to finish
     *    (CommandManager::cancelAllAndWait()) - a command frame holds the manager,
     *    the user IO and plugin services, so it must not outlive them, a command
     *    parked on user input can only be woken by the first of the two, and the
     *    wait delivers calls posted to the application thread (while refusing new
     *    top-level commands) so a cancelled worker hop can finish,
     * 2. unloads the plugins in reverse dependency order (PluginManager::unloadAll()),
     * 3. drains and stops the event bus (EventBus::shutdownGracefully()),
     * 4. persists the configuration when a config file is set (setConfigFile()).
     *
     * Calling it twice is harmless: the chains are already gone, the plugin list is
     * empty and the bus is already stopped, so only the config save repeats.
     *
     * Protected on purpose: the teardown belongs to the run() being torn down. A host, a
     * command or a plugin that wants the application to stop asks the loop to exit
     * (exit()) - which is what the framework itself uses to end a boot early
     * (cancelStartup(), failStartup()) - so the loop returns and run() tears down, and
     * the order above cannot be entered from the middle.
     *
     * Called while the loop is still running, or from a thread that is not the application
     * thread, it reports that and continues: the caller may know something the framework does
     * not, and a teardown that refused to run would leave the process worse off.
     *
     * It must not be called from inside a command or a plugin's unload() either, although
     * the two fail differently: the drain cancels every live chain - including the one
     * making the call - so a command doing this sits out the whole bound and then tears
     * the application down under a frame that is still running, and a plugin unloading
     * would stop the event bus before the remaining plugins have been unloaded.
     *
     * A boot still in flight ends here too, because this is the teardown of the run that owned it: the loop stopped
     * while a phase was waiting, so the reporting door is closed and the phases still to come are skipped - they would
     * otherwise put a main window on screen in an application that is already being torn down.
     */
    void shutdown();

  public:
    /**
     * @brief Destroys the application: the managers and Qt object go in reverse declaration order, and the process-wide
     * slot is released.
     */
    ~Application() override;

  public:
    /**
     * @brief Runs the application: starts the loop, then boot and serves the host from inside it.
     *
     * This method starts the application's main loop and blocks until the application is exited. It returns the exit
     * code provided to the exit() method.
     *
     * The whole startup phase happens inside the loop, because the window system needs it: a window is on screen only
     * once the loop has dispatched the notification that says so, and what depends on a window being on screen - the
     * plugin load, an embedded render surface - can only run after that. So run() posts one step and starts the loop;
     * that step walks the boot's beats in order (startupStart(), startup(), startupEnd()), announces the boot-over
     * notification, then runs the serving beat (started()), each of them deciding on the main thread when the next one
     * may run. A host without a window walks the same beats, which is what makes the two differ only in what goes on
     * screen.
     *
     * The loop keeps turning for the whole boot except where a phase has to block it: the plugin load runs on the main
     * thread (a plugin's load() builds windows and views) - so what the boot reports, and anything the user does, stays
     * live while the loading goes on. A host whose own startup work is heavy overrides startup() and hands that work to
     * another thread itself (vn::async::run() is what the async library offers for a blocking callable, and it is what
     * the framework would do for the host anyway); blocking inside a phase instead stops the loop for as long as the
     * work takes, which is the "the window does not repaint, the progress does not update" case this shape exists to
     * avoid.
     *
     * The boot also loads the plugins (AppConfig::plugins.load) as the first thing its second phase does, which is what
     * lets a host call run() and nothing else.
     *
     * One run() per Application, because run() owns the teardown: it ends with shutdown(), which unloads the plugins and
     * stops the event bus, so a second run() would boot an application whose services are already down. A boot that
     * cannot be queued (a leaf that never stored the Qt application object) fails at once with a non-zero code instead
     * of running a loop that would never boot.
     *
     * @return The application's exit code.
     */
    virtual int run();

    /**
     * @brief Requests that the application's main loop stops with the given code.
     *
     * The loop stops once the event being processed finishes; run() then returns
     * the provided code and stops the event bus at that point, so no delivery
     * happens from inside this method.
     *
     * Any thread may call it: from a thread that is not the application thread (a host's startup work on the pool is
     * the usual case) the request is queued for the application thread, which owns the loop. Calling it while no loop
     * is running does nothing, and that holds for a queued request too - one that arrives before run() is dropped
     * rather than armed for the loop that is about to start.
     *
     * @param code The exit code to return from run().
     */
    void exit(int code);

    /**
     * @brief Returns the application's command manager.
     *
     * The command manager is a singleton that lives with the application and
     * manages the registered commands and their execution.
     *
     * @return The command manager, borrowed; it lives as long as the Application.
     */
    rptr<CommandManager> commandManager() const;

    /**
     * @brief Returns the application's plugin manager.
     *
     * The plugin manager is a singleton that lives with the application and
     * manages the loaded plugins and their interactions.
     *
     * @return The plugin manager, borrowed; it lives as long as the Application.
     */
    rptr<PluginManager> pluginManager() const;

    /**
     * @brief Returns what the application is: name, version, description, copyright, links, credits.
     *
     * @details
     * - The value comes from AppConfig::info; an empty name there is resolved to AppConfig::name, so the about text and
     *   the process identity cannot disagree.
     * - Every "about" surface reads this one copy: AboutPanel/AboutDialog, and whatever the host shows as its title.
     *
     * @return The application info, borrowed; it lives as long as the Application.
     */
    const AppInfo& appInfo() const;

    /**
     * @brief Returns this product's resolved host profile.
     *
     * @details
     * - The value is what the leaf resolved from `AppConfig::host`: a GUI leaf always carries `Widgets`; a headless leaf
     *   carries only what the product declared.
     * - This is the fact a plugin branches on for its contributions; `HostKind` is identity and policy metadata, never
     *   the criterion of a loadability or availability decision.
     *
     * @return The host profile, borrowed; it lives as long as the Application.
     */
    const AppHost& host() const;

    /**
     * @brief Reports whether the running process provides a host capability.
     *
     * @details
     * - This is the plugin-side spelling of `host().capabilities & capability`, so a contribution guard and a
     *   `CommandRequirements::host_capabilities` value cannot disagree about what the process provides.
     *
     * @param capability Capability to test; `HostCapability::None` is always provided.
     * @return true when the process provides it.
     */
    bool hasCapability(HostCapability capability) const;

    /**
     * @brief Returns the product-level plugin policy.
     *
     * @details
     * - The product's selection is one of three layers: this policy, the user's `plugins.disabled` preference and the
     *   run override (`PluginManager::setSkipList()`). `PluginManager` applies them in that order.
     *
     * @return The policy, borrowed; it lives as long as the Application.
     */
    const PluginPolicy& pluginPolicy() const;

    /**
     * @brief Returns the product-level command policy.
     *
     * @details
     * - The policy is read at the command layer: `CommandManager` refuses an `excluded` name whether it arrives as a
     *   command or as an alias, and the catalogue helpers (`gui::buildCommandGroup()`, `gui::addBackstageCommand()`)
     *   create no item for a name the policy does not show.
     * - This is one of two layers. The other is the user's `commands.disabled` preference, which narrows execution
     *   without changing what the product offers.
     *
     * @return The policy, borrowed; it lives as long as the Application.
     */
    const CommandPolicy& commandPolicy() const;

    /**
     * @brief Returns whether the configuration file is read and/or written.
     *
     * @return The persistence mode this run was built with.
     */
    ConfigPersistence configPersistence() const;

    /**
     * @brief Returns the product id that names the product plugin domain.
     *
     * @details
     * - The id is a process-wide fact whose one home is `PluginManager::setProductId()`; this accessor answers that
     *   same value instead of keeping a second copy that a later set could leave behind (`G1`).
     *
     * @return The id, borrowed; empty when this process uses only the shared plugin domain.
     */
    const String& productId() const;

    /**
     * @brief Returns the application's service manager.
     *
     * The service manager is a singleton that lives with the application and
     * manages the registered services and their lifecycle.
     *
     * @return The service manager, borrowed; it lives as long as the Application.
     */
    rptr<ServiceManager> serviceManager() const;

    /**
     * @brief Returns the application's config manager.
     *
     * The config manager is a singleton that lives with the application and
     * manages the application's configuration.
     *
     * @return The config manager, borrowed; it lives as long as the Application.
     */
    rptr<ConfigManager> configManager() const;

    /**
     * @brief Returns the application's config registry.
     *
     * The config registry is a singleton that lives with the application and
     * manages the configuration items.
     *
     * @return The config registry, borrowed; it lives as long as the Application.
     */
    rptr<ConfigRegistry> configRegistry() const;

    /**
     * @brief Returns the restart-required settings whose stored value differs from the one this run started with.
     *
     * @details
     * - A `ConfigItem` marked `restartRequired()` declares that its value is read once, at startup; this is the query
     *   that says whether that has happened. The language setting is the one item today: it is read in initialize().
     * - The baseline is the configuration as it was loaded there. Reading a value never moves it, and a setting changed
     *   back to its startup value stops being pending - so the answer is about the current state, not about history.
     * - The comparison is on stored values: a key that is absent and one holding its default count as different, so a
     *   value with two spellings for one meaning (`general.language`'s "follow the system", stored or omitted) can be
     *   reported although nothing would behave differently.
     * - A host decides what to do with the answer (a hint in a settings page, a status-bar note, a dialog on close);
     *   the framework does not restart itself, because a restart has to go through the host's own shutdown.    
     *
     * @return Pending keys, in registry order; empty when nothing needs a restart.
     */
    std::vector<String> pendingRestartKeys() const;

    /**
     * @brief Returns the application's document manager.
     *
     * The document manager is a singleton that lives with the application and owns the open documents: which
     * document types are available, which documents are open and which one is current. It is created before the
     * plugins are loaded, so a plugin that owns a document type (see Document) can register it from its load().
     *
     * @return The document manager, borrowed; it lives as long as the Application.
     */
    rptr<DocumentManager> documentManager() const;

    /**
     * @brief Returns the application's recent documents list: the product's sources opened recently, and how to reopen them.
     *
     * @details
     * - The list is the PRODUCT's: the service is built for `AppConfig::product_id` and persisted under that scope
     *   (see RecentDocuments::configKey()), because every product of this tree shares one configuration file.
     * - The service is built in initialize(), after the configuration file is loaded and before any plugin loads, so a
     *   plugin's load() may read the list and register its reopeners right away.
     *
     * @return The service, borrowed; it lives as long as the Application.
     */
    rptr<RecentDocuments> recentDocuments() const;

    /**
     * @brief Returns the directory the user last picked a file in, for this product.
     *
     * @details
     * - The framework's file pickers resolve where they open through it and state what the user picked to it (see
     *   RecentDirectories); a product's own dialog can ask the same service.
     *
     * @return The service, borrowed; it lives as long as the Application.
     */
    rptr<RecentDirectories> recentDirectories() const;

    /**
     * @brief Sets the tag registries record as the owner of what is being registered right now.
     *
     * The plugin loader sets it around a plugin's registration (its commands, its config items, its document types),
     * so a registry can say "this came from plugin X" without the plugin repeating its own name at every call - and
     * without every registry growing its own copy of the tag. A manager panel uses it to attribute what it lists.
     *
     * @param owner Name of the plugin that is registering; empty for host registrations.
     */
    void setRegistrationOwner(String owner);

    /**
     * @brief Returns the tag registries record as the owner of what is being registered right now.
     *
     * @return A copy of the current tag; empty when nothing is registering, or the host is.
     */
    String registrationOwner() const;

    /**
     * @brief Enables configuration persistence on the given JSON file.
     *
     * Loads the file immediately when it exists (a missing file is not an error,
     * the defaults apply), and saves the configuration to it during shutdown().
     * Passing an empty path disables persistence again.
     *
     * The path belongs to the application, not to the framework: appfw does not
     * decide where a host stores its settings, it only offers a layout through
     * defaultConfigFile(), which the application builders apply by default.
     *
     * @param file_path JSON file used to persist ConfigManager values.
     * @return true if the file was loaded or does not exist, false on a read error.
     */
    bool setConfigFile(std::filesystem::path file_path);

    /**
     * @brief Returns the file used to persist the configuration.
     *
     * @return The config file path, borrowed; empty when persistence is disabled.
     */
    const std::filesystem::path& configFile() const;

    /**
     * @brief Returns the organization name assumed when the host sets none.
     *
     * The Application constructor applies it as the process organization name
     * (QCoreApplication::organizationName) when that is still empty, so the
     * per-user paths below are always well formed. A host that needs its own
     * identity sets AppConfig::organization, which the builders apply on top.
     *
     * @return The default organization name, borrowed; it lives for the process.
     */
    static const String& defaultOrganizationName();

    /**
     * @brief Returns this application's data directory.
     *
     * <user data>/<organization>/<application name>, the same organization-and
     * application split Qt uses, for example ~/.local/share/Vine/Vine on Linux and
     * C:/Users/<user>/AppData/Local/Vine/Vine on Windows.
     *
     * The framework reserves five subdirectories: config/ for the persisted
     * configuration (defaultConfigFile()), logs/ for log files, plugin-data/ for
     * plugin-owned files, plugins/ for the plugin bundles installed for this user
     * and installed.d/ for their registrations. A product that installs plugins into
     * its own domain adds products/<product_id>/ holding the same last two directories,
     * so one product's plugins are invisible to every other one (see
     * pluginInstallDirectory()). The directory is only computed, never created here.
     *
     * @return The data directory.
     */
    std::filesystem::path dataDirectory() const;

    /**
     * @brief Returns the configuration file inside dataDirectory().
     *
     * <data directory>/config/<application name>.json. It is loaded and saved
     * when persistence is enabled: the application builders enable it unless
     * AppConfig::config_persistence is ConfigPersistence::None (tests), and an explicit
     * AppConfig::config_file or setConfigFile() takes precedence.
     *
     * @return The default config file path.
     */
    std::filesystem::path defaultConfigFile() const;

    /**
     * @brief Returns the root of the plugin-owned data files.
     *
     * <data directory>/plugin-data. Each plugin owns the subdirectory named after its
     * PluginInfo::name (see PluginLoadContext::ensureDataDirectory()); the name is the
     * plugin identity, so the directory follows a plugin that is installed
     * elsewhere later.
     *
     * This is for files only. A plugin's configuration values stay in the host
     * ConfigManager, registered through PluginLoadContext::registerConfigItem().
     * The directory is only computed, never created here.
     *
     * @note
     * - Plugin data is separate from the installed plugin itself: uninstalling a plugin (see
     *   PluginManager::uninstallPlugin()) deletes its bundle and never this directory.
     * - The folder was named plugins/ before the bundle root took that name; the data written under the
     *   old path is not migrated.
     *
     * @return The plugin data root.
     */
    std::filesystem::path pluginDataDirectory() const;

    /**
     * @brief Returns the root the plugin bundles installed for this user live in.
     *
     * <data directory>/plugins, the sibling of the registration directory it is indexed by. Each
     * PluginManager::installPlugin() call creates one bundle directory below it, named after the
     * registration id, holding the plugin module and the module's private files
     * (appfw-plugin-system.md 2.6). Nothing is discovered here directly: a bundle is found through
     * its installed.d/<id>.plugin registration, exactly like a plugin installed anywhere else.
     *
     * A product's bundles live under <data directory>/products/<product_id>/plugins, beside that
     * product's installed.d; the manager derives that root (PluginManager::installPlugin() takes
     * the domain).
     *
     * @note
     * - The directory is only computed, never created here.
     *
     * @return The plugin install root.
     */
    std::filesystem::path pluginInstallDirectory() const;

    /**
     * @brief Returns the per-user plugin registration directory (installed.d).
     *
     * <data directory>/installed.d: the directory PluginManager::installPlugin()
     * writes a PluginScope::User registration into. One file per registration,
     * named <id>.plugin, so installing or removing one plugin never rewrites
     * another.
     *
     * @return The registration directory (not created by this call).
     */
    std::filesystem::path pluginRegistrationDirectory() const;

    /**
     * @brief Returns the system-wide plugin registration directories (installed.d).
     *
     * The per-machine data roots (Windows ``%ProgramData%``, Linux
     * ``/usr/local/share`` and ``/usr/share``, macOS ``/Library/Application
     * Support``), each with the same <organization>/<application>/installed.d
     * layout as the per-user directory. They hold the registrations
     * installed for every user, in preference order; writing there needs
     * administrator rights, so they are read here.
     *
     * @return The system registration directories, possibly empty.
     */
    std::vector<std::filesystem::path> allUsersPluginRegistrationDirectories() const;

    /**
     * @brief Returns the application's event bus.
     *
     * The event bus is a singleton that lives with the application and
     * facilitates communication between different parts of the application.
     *
     * @return The event bus, borrowed; it lives as long as the Application.
     */
    rptr<EventBus> eventBus() const;

    /**
     * @brief Returns the main-thread marshaller the EventBus was built with.
     *
     * Everything that moves work between threads is on the type (its statics - see MainThreadDispatcher); this accessor
     * hands over the one object the bus pumps through and keeps the "was this bus given a marshaller at all" answer.
     *
     * @return The main thread dispatcher, borrowed; it lives as long as the Application.
     */
    rptr<MainThreadDispatcher> mainThreadDispatcher() const;

    /**
     * @brief Returns the application's user I/O interface.
     *
     * The user I/O interface is a singleton that lives with the application and
     * provides a way to interact with the user (e.g., console, GUI).
     *
     * @return The user I/O interface, borrowed; it lives as long as the Application.
     */
    rptr<UserIO> userIO() const;

    /**
     * @brief Returns the argument count the application was constructed with.
     *
     * @return The count passed to the constructor.
     */
    int argc() const;

    /**
     * @brief Returns the arguments the application was constructed with.
     *
     * A read-only view of what the constructor stored: Qt keeps the array for the application's lifetime, so the
     * pointer stays valid, but nothing here may change it (Qt registered the command line it saw).
     *
     * @return The arguments, valid for the application's lifetime.
     */
    char* const* argv() const;

    /**
     * @brief Returns whether a foreground operation is in progress (a boot host or a task that owns the bar).
     *
     * @details
     * - While busy, the framework refuses top-level commands that declare a document target and the UI may grey the
     *   items from the same answer (see CommandFlags::LongRunning and appfw-command-manager.md 2.3).
     * - A background task - a non-document LongRunning command admitted beside a running one - is NOT reported here:
     *   it runs in parallel and does not close the gate. Ask `ProgressHost::activeHostCount()` when the question is
     *   "is any work running at all"; the presenter's `isBusy()` answers the same "any host" question.
     *
     * @return true while a foreground host exists (the startup/boot host, or a command holding the bar).
     */
    bool isBusy() const;

    /**
     * @brief The boot-over notification: fired once, after the boot has ended and before the host serves.
     *
     * @details
     * - It fires after `startupEnd()` has put the main window on screen, after the startup progress sink has been
     *   closed, and before `started()` runs: the boot's own work is over, the host's serving body is next, and this is
     *   exactly the window in which a top-level command is admitted (N6). A subscriber may therefore start its first
     *   top-level execution from the handler (`appfw-startup-phases.md` F8).
     * - It fires ONCE per successful boot, on the application thread, synchronously. A boot that was cancelled, failed
     *   or abandoned never fires it: there is no window and no serving phase in that process.
     * - It is a fact about the APPLICATION, not about one plugin's feature: a product whose startup work is a command
     *   (open the files the process was launched with, restore a session) asks here instead of guessing a beat with a
     *   posted timer - a timer would race the startup sink and be refused by the serialization gate.
     * - A handler is user code that runs from the boot driver: an exception out of it is logged and the boot goes on,
     *   the same rule the manager events follow.
     *
     * @warning
     * - The handler runs while the boot driver is still on its frame, so it must hand long work to its own coroutine
     *   rather than await it: the application is already serving through the loop.
     *
     * @return The signal to connect to; the connection is cancelled by the returned handle's destruction.
     */
    Event<Application, EventArgs>& bootFinished();

  public:
    /**
     * @brief Gets the process's Application, or null when none exists.
     *
     * @details
     * - ONE per process: it is set when an Application is constructed and cleared when that instance is destroyed,
     *   so a static, a plugin entry point or a Qt slot with no reference in hand can still reach the services
     *   (command manager, config registry, event bus, main-thread dispatcher).
     * - An ATOMIC read: safe to call from any thread. Every current() call site in the framework still guards on
     *   null, because "no application yet" and "the application is being torn down" are both legal.
     * - It is NOT a service locator. Code that is HANDED an application - a command's
     *   CommandExecutionContext::application(), a plugin's hook argument, a widget's parent chain - must use that
     *   one; reaching for current() there hides a dependency the caller could have stated, and makes a test that
     *   runs two applications in one process untestable. The legitimate users are exactly the places with no
     *   reference: static registrars, plugin entry points, and GUI slots reached through Qt's signal routing.
     *
     * @return The live Application, or null when none was constructed or one is already gone.
     */
    static rptr<Application> current();

  protected:
    // Declared after every other virtual function on purpose: a new virtual inserted anywhere earlier in this class
    // moves the vtable slots of the ones after it. The slots of everything below were reset by the ABI revision that
    // folded init() into the constructor, so keeping the additions at the end is what lets the next one be appended
    // without another bump. (The three boot phases live here as one set; their signatures changed when they became
    // async, which is why VN_APPFW_PLUGIN_ABI_VERSION moved to 5u, and the plugin lifecycle hooks themselves became
    // tasks in 6u.)

    /**
     * @brief Phase one of the boot: puts up what the user should see while it runs, and returns once it is up.
     *
     * The framework calls this from inside the event loop, once the boot has started, and the boot does not go on -
     * neither the plugin load nor the host's own startup work - until this returns: what it puts up has to be really on
     * screen first, or the user spends the boot looking at an empty window (a window is painted only once the loop has
     * dispatched the window system's notice that it is there - see Window::hasPainted()).
     *
     * Nothing to put up by default: a headless application has nothing to show. A GUI application shows the startup frame
     * the configuration asked for and waits for its first paint here - which is what makes the two differ only in what
     * goes on screen.
     *
     * Waiting is written as `co_await`, and that is the point of the async shape: the phase suspends and the loop keeps
     * turning, so the very notification it waits for can be dispatched. Blocking here would stop that loop, and pumping
     * the queue to force a paint is what the startup phase must not do (it would run the timers and settles of everything
     * else that is starting up).
     *
     * A leaf may well finish on another thread (a timer, an I/O completion): the framework comes back to the application
     * thread itself after every phase, because everything the boot touches - windows, the sink, the managers - belongs
     * there. What a leaf does *inside* its own phase still has to respect that (see
     * MainThreadDispatcher::resumeOnMainThread()).
     *
     * The wait is a deadline as well: a window system that never reports a window as visible must not keep the boot from
     * running (see GuiApplication::startupStart()).
     *
     * @return A task that completes once what this shows is on screen; the framework awaits it.
     */
    virtual vn::async::Task<void> startupStart();

    /**
     * @brief Phase two of the boot: loads the plugins, runs the host's startup work, and returns when both are through.
     *
     * The framework's part is the plugin load (AppConfig::plugins.load), which runs on the main thread because a plugin's
     * load() builds windows, views and render surfaces; it is the first thing the phase does, so the commands, services
     * and UI the plugins register are there before anything the host adds.
     *
     * This is also the phase a host with startup work of its own overrides: it does its own part and then awaits
     * Application::startup(), so the plugin load keeps coming first. Heavy work goes to another thread - vn::async::run()
     * is what the async library offers for a blocking callable - and `co_await`ing it is what keeps the loop turning
     * (progress reaches the frame, the windows keep painting, the host's own input stays answered) while it runs; a host
     * that blocks here instead stops the loop for as long as its work takes. Whatever is done on another thread must not
     * touch what belongs to the main thread - windows, widgets, the render surface, the Qt application object - and
     * reaches it through MainThreadDispatcher::postToMainThread() where it has to.
     *
     * Nothing here reports progress of its own: the plugin load is reported by PluginManager ("Loading plugins" and a
     * per-plugin label).
     *
     * A failure here - an exception out of a leaf's own part, or out of the host's startup work - is fatal: the boot is
     * over and the application exits with a non-zero code. A required plugin failing to load is one too: a plugin that
     * ships with the application (PluginScope::BuiltIn) or a dependency it declares - the product's own shell cannot
     * do its work without it. An installed plugin that fails to load is not: the application starts without it.
     *
     * @return A task that completes once the boot's own work is done.
     */
    virtual vn::async::Task<void> startup();

    /**
     * @brief Phase three of the boot: puts the boot's face away and lets what it was hiding come up.
     *
     * The framework's *end of the boot* is not here: the startup progress sink is destroyed right after this returns (so
     * the presenters go back to following whatever runs next once the last phase is through). GuiApplication takes the
     * startup frame down and shows the main window for the first time; a headless application has nothing to put away.
     *
     * This is deliberately not the mirror image of startupStart(): that one waits for something only the loop can
     * deliver, so it has to suspend; this one is over as soon as it is done, and would be a plain call if the three
     * phases were not one shape.
     *
     * A host that drives its own boot calls this from its own class (it is protected: ending the boot is the framework's
     * move, and a host does not reach into a running boot from outside) - that is also the call that brings the windows
     * up for a host that never runs the loop.
     *
     * It is a lazy task, so it has to be awaited: Task::result() drives it to completion on the calling thread, which only
     * works while it does not need the event loop.
     *
     * Idempotent by contract, because that host may call it when the boot has already ended (the framework calls it once
     * per boot): the second call does nothing - GuiApplication remembers the boot ended, so the frame is not taken down
     * twice and the main window is not shown again.
     *
     * @return A task that completes once the boot's face is away.
     */
    virtual vn::async::Task<void> startupEnd();

    /**
     * @brief The serving beat: the boot is over and the host serves.
     *
     * @details
     * - Called once, after the startup progress sink is closed and after `bootFinished()` has been fired: it is the
     *   first point where a host may run a top-level command, because the boot's sink is a foreground ProgressHost and
     *   the serialization gate refuses ordinary commands while it is current. A host whose whole job begins when the
     *   boot is over - the CLI's command dispatch and REPL - does its work here and calls exit() when it is done; the
     *   GUI, whose work is the running window, leaves the default (nothing) and keeps serving through its event loop.
     * - A host that needs the boot's reporting while it works still does that work in startup(); this beat is for work
     *   that must not hold the boot's foreground slot.
     * - An exception here is a failure of the host's serving phase: the application exits with the startup-failure code.
     *
     * @return A task that completes when the host's serving phase is done; the loop keeps running until the host exits.
     */
    virtual vn::async::Task<void> started();

    /**
     * @brief Reports why the boot is failing, before the process exits with the startup-failure code.
     *
     * @details
     * - Called once on the application thread from `failStartup()`, after the startup progress sink is closed and
     *   before the loop is stopped. The default does nothing: the failure is already logged, which is all a headless
     *   host can do.
     * - A GUI host overrides it to put the reason in front of the user (GuiApplication shows an error box); for a
     *   failed boot `startupEnd()` is not called, so the main window is never shown.
     *
     * @note Declared after every other virtual function on purpose: it is appended at the end of the vtable without
     *       moving the slots of the earlier ones.
     *
     * @param reason Human-readable description of the failure (the exception's what()); empty when none was logged.
     */
    virtual void startupFailed(const String& reason);

  private:
    /**
     * @brief Walks the boot's beats, announces the boot-over notification, then runs the serving beat.
     *
     * The order - startupStart() -> startup() -> startupEnd() -> bootFinished() -> started() - lives in this one place
     * and it is flat: each beat followed by a return to the application thread reads as a sequence under a single `try`.
     *
     * The phases cannot be bare calls: a phase returning is not a phase being done (the first one waits for what
     * the boot puts up to be really on screen), and in an ordinary function "the next statement" means "after the
     * previous one returned", so a flat sequence of phases that suspend is not expressible. The coroutine straightens
     * "wait for the next phase" into `co_await`: the loop keeps turning while the boot waits, which is what "wait for
     * it without holding the message loop" means.
     *
     * Each phase is followed by a `resumeOnMainThread()`: a phase may finish on another thread (a timer, I/O, the
     * host's own work posted to the pool), and both the next phase and the end of this boot belong on the application
     * thread. There it is a no-op, so the fast path pays nothing.
     *
     * An exception out of the boot is not swallowed: a failure in any phase (including one the host's own startup work
     * carries up) tears the progress sink down and stops the main loop with a non-zero code (see failStartup()) - a
     * failed boot must not leave a half-started application running. That teardown belongs on the application thread
     * as well, and `co_await` cannot be written inside a catch handler, so the failing path is padded first and the two
     * paths rejoin after the `try`.
     *
     * A cancellation is not a failure, and both spellings are recognised: the sink's stop token (checked after every
     * phase) and the TaskCancelledException the async library throws when work a phase awaits observes that same
     * token. An abandoned boot - the loop stopped while a phase was waiting, see bootAbandoned() - stops here without
     * calling either exit, because there is no loop left to stop.
     *
     * `DetachedTask` is not a return value in the usual sense: it is the marker that says "this is a coroutine" (C++
     * requires a coroutine function's return type to be a coroutine type) and holds nothing - no value, nothing to
     * await. Calling it starts it (eager start) and the frame destroys itself past the last line, which is why it is
     * used instead of `Task`: this boot has no owner, so nobody wants its result and nobody may await or destroy it.
     * (An exception thrown outside this function's `try` would reach the handler installed with
     * vn::async::setDetachedExceptionHandler(), or terminate the process.)
     */
    vn::async::DetachedTask startupSequence();

    /**
     * @brief The framework's half of the second beat: loads the plugins when AppConfig::plugins.load asks for it, and returns once the load is through.
     *
     * A step of its own so the virtual stays readable: startup() is the beat a host overrides, and a host's own work
     * starts by awaiting it - which is this load. The load reports through PluginManager ("Loading plugins", then one
     * label per plugin) and releases what a cancelled or interrupted pass created; it returns early on an abandoned
     * boot instead of blaming the plugins for a shutdown. An installed plugin that failed to load only leaves a warning
     * and the boot goes on; when a required plugin (a built-in plugin or a dependency it declares) did not load
     * (PluginManager::requiredLoadFailure()), this throws with that reason so the boot fails (failStartup(),
     * startupFailed()).
     *
     * @return A task that completes once the plugins are loaded, or at once when the configuration disables the load.
     */
    vn::async::Task<void> loadPluginsAtBoot();

    /**
     * @brief Reports every AppConfig::commands name this boot never applied, so a misspelled policy name leaves a trace.
     *
     * @details
     * - A policy is textual data: an `excluded` name no plugin offered, or a `hidden` name no plugin registered, would
     *   otherwise leave the surface exactly as if the entry were absent. One warning per name, logged after startup()
     *   and before the host serves - every registration this boot makes has happened by then.
     * - It changes nothing else; `CommandManager::unmatchedCommandPolicyNames()` is the query a test or a tool uses.
     */
    void reportUnmatchedCommandPolicy();

    /**
     * @brief The boot failed: tears the progress sink down (so nobody keeps reporting into a dead boot), reports @p reason through
     *   startupFailed() and stops the main loop with a non-zero code - run() returns at once, the process exits with that code, and
     *   shutdown() still runs to the end. **startupEnd() is deliberately skipped**: the boot did not happen, and putting a half-built
     *   main window on screen would be worse.
     *
     * @param reason Human-readable failure description; empty when none was raised.
     */
    void failStartup(const String& reason);
    /**
     * @brief Whether this boot was asked to stop (a host calling StartupProgress::requestCancel(), or a cancel affordance it draws itself - the startup frame
     *   has none: it refuses to be closed).
     *
     * Cancellation is not a failure: the framework looks at it after every phase and before it instantiates each
     * plugin, and takes cancelStartup() when it is set.
     *
     * A phase may also observe the same token through the async library, which reports a stop as a
     * TaskCancelledException (`vn::Exception::CANCELLED`); startupSequence() takes that exception as this answer.
     *
     * @return true when this boot should stop.
     */
    bool startupCancelled() const;

    /**
     * @brief Whether this boot was abandoned: shutdown() found it in flight (the loop stopped while a phase was waiting), or the application it belongs to is
     *   already gone.
     *
     * Read after every suspension of startupSequence() and after the plugin load: the phases of an abandoned boot must
     * not run, because they would report into a closed door and put the main window on screen in an application that is
     * being torn down. The identity is compared first, so a detached boot frame that outlived its application reads
     * nothing off it - and a use-after-free is exactly what that would be.
     *
     * @return true when the boot must not go on.
     */
    bool bootAbandoned() const;

    /**
     * @brief Cancels this boot: logs it, unloads the plugins that were already loaded, tears the progress sink down and stops the main loop with 0 (cancelling
     *   is not failing). The main window never goes up - this is not startupEnd()'s path - and nothing that was loaded stays in the process.
     */
    void cancelStartup();
    /**
     * @brief Creates the boot's progress sink (idempotent: an existing one is returned). For the startup sequence only - the sink's lifetime is the startup
     *   phase's, and a host does not create one ahead of time (that would make `isBusy()` true before the boot, which refuses every top-level command); report
     *   from inside the startup beats instead.
     *
     * @return The application's progress sink.
     */
    StartupProgress* beginStartupProgress();

    /**
     * @brief Tears the boot's progress sink down (`complete()` and then destroy). Destroying it rather than only completing it is deliberate: a live host would
     *   sit on the foreground stack and shadow the progress of every command that runs afterwards. Idempotent (nothing happens without a sink), and on a boot
     *   that succeeded it runs **after** startupEnd().
     */
    void endStartupProgress();

    /**
     * @brief Fires bootFinished() into a contained call: a subscriber's exception is logged and the boot goes on.
     *
     * A handler is user code (a plugin registering post-boot work), and `Signal::trigger()` does not contain
     * exceptions; letting one reach the boot driver would turn a plugin bug into a failed startup. The wrapper is the
     * same one the manager events use (`DocumentManager.cpp`'s `fireEvent()`).
     */
    void fireBootFinished();

  protected:
    /**
     * @brief Returns the private data block (see the private ApplicationData): leaves read their state through this, and nothing outside the framework can name
     *   the type (its header is private and not installed).
     */
    ApplicationData*       dptr();
    const ApplicationData* dptr() const;

  private:
    /// The data block. Private on purpose: a leaf reaches it through dptr() and never replaces it.
    std::unique_ptr<ApplicationData> d;
};

VN_APPFW_NS_END
