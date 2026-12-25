#pragma once
#include "appfw_global.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

#include <vine/String.hpp>
#include <vine/async/Task.hpp>
#include <vine/Ptr.hpp>

#include <vine/appfw/CommandInfo.hpp>
#include <vine/appfw/Plugin.hpp>
#include <vine/appfw/PluginInstallResult.hpp>

VN_APPFW_NS_BEGIN

class ConfigItem;

/**
 * @brief Where a plugin comes from; decides what a user may do with it.
 */
enum class PluginScope : std::uint8_t
{
    BuiltIn,  // Ships with the application (builtInPluginDirectory()); cannot be disabled or uninstalled.
    User,     // Registered for the current user only (per-user registration directory).
    AllUsers, // Registered for every user of the machine (system registration directory).
};

/**
 * @brief Which discovery root a plugin was found under.
 *
 * @details
 * - `Shared` is the root every product scans (`plugins/vine`, `installed.d`); `Product` is one product's own root
 *   (`plugins/vine/<product_id>`, `products/<product_id>/installed.d`).
 * - The domain is derived from the root, never declared by the plugin: `PluginInfo` carries no app list and no product
 *   id (C13). Moving the file changes visibility; it does not change compatibility.
 */
enum class PluginDomain : std::uint8_t
{
    Shared,
    Product,
};

/**
 * @brief The one answer to "will this plugin run, and if not, why".
 *
 * @details
 * - The states are decided in one fixed order, by the manager: metadata/ABI, shadowing, skip, product policy, BuiltIn,
 *   registration policy, user preference, dependency resolution, load. No consumer re-combines flags into a fourth
 *   interpretation (C4).
 * - `Loaded` says the instance exists now; the other states say why it does not (or would not on the next load). A
 *   plugin can be `DisabledByUser` and still running: disabling never unloads this session.
 */
enum class PluginState : std::uint8_t
{
    Unavailable,        // The library is there but cannot be used: it is not a Vine plugin, or its ABI revision or
                        // minimum framework version is incompatible with this host.
    Shadowed,           // A same-name copy lost the precedence rule; shadowed_by names the winner.
    Discovered,         // Eligible, not loaded (yet, or a load failed - see the log).
    Loaded,             // The instance exists.
    SkippedByHost,      // Refused by setSkipList() for this process.
    DeniedByPolicy,     // The product's deny list, or its allow list, selects it out (not a per-plugin user choice).
    DisabledByPolicy,   // A registration file disables it for every user.
    DisabledByUser,     // The user's plugins.disabled preference disables it.
    BlockedByDependency,// A declared dependency cannot be satisfied; blocked_by names it.
};

/**
 * @brief The stable machine spelling of a plugin state, the vocabulary a listing document carries.
 *
 * @details
 * - Lowercase and hyphenated (`loaded`, `disabled-by-user`), and independent of the UI language: a document consumer
 *   compares these words, so they never change when a sentence does. The word a person reads is the host's own
 *   translation, not this.
 * - One spelling serves every reader of a state - the CLI's plugin document and a command that lists plugins - so two
 *   surfaces cannot name one state two ways.
 *
 * @param state State to name.
 * @return The stable spelling.
 */
VN_APPFW_API String pluginStateName(PluginState state);

/**
 * @brief The stable machine name of a plugin's domain: `shared` or `product`.
 *
 * @details
 * - Same rule as pluginStateName(): lowercase and independent of the UI language. The word a person reads is the
 *   host's own translation, built from the value, not from this string.
 * - It is the `domain` field of the plugin listing, and it is here rather than in that listing because the domain is
 *   a fact of the plugin model: the next surface that names an origin reads this function instead of copying the
 *   spelling (`G1`).
 *
 * @param domain Domain to name.
 * @return The name; one lowercase word.
 */
VN_APPFW_API String pluginDomainName(PluginDomain domain);

/**
 * @brief The stable machine name of an install scope: `builtin`, `user` or `all-users`.
 *
 * @details
 * - `builtin` is the shipped spelling (a released token of the plugin listing): a rename would be a schema change,
 *   not a typo fix, so it stays as published even beside `all-users`.
 *
 * @param scope Scope to name.
 * @return The name; one lowercase word.
 */
VN_APPFW_API String pluginScopeName(PluginScope scope);

/**
 * @brief A plugin library found in one of the configured plugin locations.
 *
 * Discovery is independent of loading: a plugin that the user disabled, that the host
 * skips, that lost a precedence rule or that cannot be used at all is still discovered
 * and reported here (its metadata comes from the blob the module carries, so listing a
 * plugin does not run it; only a module without a readable blob is loaded to ask it, and
 * a library that cannot be read reports the file stem as its name). The state is
 * resolved by pluginEntries() at query time.
 */
struct VN_APPFW_API PluginEntry {
    /// Metadata declared by the plugin; for an Unavailable library, only name (the file stem) is meaningful.
    PluginInfo info;

    /// Library file the plugin was found in.
    std::filesystem::path path;

    /// Location class the plugin was found in.
    PluginScope scope{ PluginScope::BuiltIn };

    /// Discovery root the plugin was found under.
    PluginDomain domain{ PluginDomain::Shared };

    /// The product owning the root; empty for Shared.
    String product_id;

    /// Framework version the library was built with (PluginAbi); may be empty.
    String framework_version;

    /// The one resolved state; see PluginState.
    PluginState state{ PluginState::Discovered };

    /// The unsatisfied dependency when state == BlockedByDependency; empty otherwise.
    String blocked_by;

    /// The winning library when state == Shadowed; empty otherwise.
    String shadowed_by;

    /// Human-readable reason for the state; empty when there is nothing to explain.
    String detail;
};

/**
 * @brief One installed-plugin registration, read from an installed.d/<id>.plugin file.
 *
 * A registration is a drop-in file: a plugin (or an installer) writes it into the
 * per-user or the system registration directory, and the next start loads the
 * plugin it points at. Writing a file needs no application support, which is how
 * a package manager or an administrator installs a plugin.
 *
 * The domain is the root the file was read from, not a key in the file: a product
 * registration lives under `products/<product_id>/installed.d` and is invisible to
 * every other product.
 */
struct VN_APPFW_API PluginRegistration {
    /// Registration file name without the extension (unique per scope).
    String id;

    /// The registration file itself.
    String file;

    /// Registered plugin library or directory; required.
    String path;

    /// Plugin name recorded in the file; empty when unknown.
    String name;

    /// Plugin identity recorded in the file; null when unknown.
    Uuid uuid;

    /// Directory the file was read from.
    PluginScope scope{ PluginScope::User };

    /// Discovery root the file was read from.
    PluginDomain domain{ PluginDomain::Shared };

    /// The product owning the registration root; empty for Shared.
    String product_id;

    /// false: disabled for everyone (administrator policy).
    bool enabled{ true };
};

/**
 * @brief Loads and manages plugins.
 *
 * Provides the plugin search directory configuration and loads plugins from
 * dynamic libraries. Plugins are found in three kinds of locations, in this
 * order: the application's own directory (PluginScope::BuiltIn), the per-user
 * registration directory and the system registration directory (see
 * installPlugin() and pluginRegistrations()). The first location that provides a
 * plugin name wins, so an application-provided plugin is never overridden.
 *
 * What a user may do depends on that scope: an application-provided plugin
 * cannot be disabled or uninstalled (the application decides what it ships),
 * while a registered plugin can. Disabling is a per-user preference that is
 * persisted and, like installing and uninstalling, takes effect at the next
 * start; a registration file may also disable a plugin for every user
 * (administrator policy).
 *
 * Independent of all that, the host itself can refuse a plugin with
 * setSkipList(): that switch is process-local and wins over every other input,
 * including an application-provided plugin. A skipped plugin is still discovered
 * and listed (PluginState::SkippedByHost) so it stays visible, but it is never
 * instantiated.
 *
 * Discovery roots and precedence
 *
 * Two roots exist: the shared one (plugins/vine and installed.d), scanned by every
 * product, and this product's own (plugins/vine/<product_id> and
 * products/<product_id>/installed.d), scanned only by the product that names the id.
 * The install scope is compared first (BuiltIn > User > AllUsers), then the domain
 * (Product > Shared) within that scope; the first candidate for a plugin name wins
 * and a lower-precedence copy is reported as PluginState::Shadowed. A shared plugin
 * may depend only on shared plugins, while a product plugin resolves product first,
 * then shared (C14).
 *
 * Where a library came from is decided by the file: one inside the application's own
 * roots is BuiltIn whatever registration also indexes it, and only a library found
 * elsewhere takes its scope and domain from the registration that points at it. That
 * is the order a scan applies, so an explicit load(), a load pass and isPluginEnabled()
 * cannot classify one file differently.
 *
 * Compatibility has two questions with one answer each. The ABI handshake (PluginAbi)
 * decides whether this host may read the plugin's metadata at all; PluginInfo::
 * min_framework_version decides whether the release this host provides (VN_APPFW_VERSION)
 * is new enough to run it. Both refusals are reported as PluginState::Unavailable with the
 * reason in PluginEntry::detail, and both are decided from the module's metadata blob -
 * without mapping it - whenever the module carries one.
 *
 * Composition and identity
 *
 * One manager per process. The locations and the host's skip list are process-wide (the static members), and that is a
 * property of the system rather than a shortcut: a plugin library can be instantiated only once per process, and its
 * commands register into one process-global registry, so a second manager could neither own the instances
 * independently nor unload them - it would only be a second view of the same state. What the manager OWNS (the loaded
 * list, the discovery list, the process-local preference fallback) lives in the instance.
 *
 * Command attribution: a registration belongs to the plugin whose name the tag held at the moment the registration ran.
 * The manager sets that tag around the work it performs itself (flushing a plugin's module command table) and never
 * across a suspension - while a hook is suspended the main thread can deliver other work, and everything registered
 * there would inherit the paused plugin's name. A hook that registers a command therefore does so through
 * PluginLoadContext::registerCommand(), which sets the tag around that one call.
 *
 * Thread and re-entrancy contract: the manager is not thread-safe. load(), loadAll(), loadAllAsync() and unloadAll()
 * run on the thread that owns the Application, never from a plugin lifecycle callback (a nested loadAll() is refused and
 * logged), and the process-wide configuration (setBuiltInPluginDirectory(), setSkipList()) is set before the first load.
 *
 * The plugin lifecycle runs on the application thread, because that is where the widgets, graphics objects and render
 * sessions it builds belong. The manager does not turn the event loop for that: it reports its phases through
 * StartupProgress and a plugin that has long, UI-free work sends it to the pool itself (see Plugin::load()), which is
 * what keeps the application thread free while it waits. The synchronous doors (load(), loadAll()) drive the same
 * coroutines to completion on the calling thread, dispatching the calls that those hooks post to the application
 * thread so that a hook which hops to the pool and back still completes - see loadAll() for what that costs.
 *
 * Hard constraint: a plugin library can be instantiated only once per process,
 * because its commands register into a process-global, non-revocable type
 * registry. Instances are owned by their library and are never destroyed, so
 * unloadAll() followed by loadAll() runs the lifecycle again on the same
 * instances.
 */
class VN_APPFW_API PluginManager {
  public:
    /**
     * @brief Creates a manager; the process-wide locations and skip list are static state, not instance state.
     */
    PluginManager();
    /**
     * @brief Destroys the manager; loaded plugin instances are owned by their libraries and stay alive.
     */
    ~PluginManager();

  public:
    /**
     * @brief Sets the application's own plugin directory (PluginScope::BuiltIn).
     *
     * Global static configuration; call before loading plugins. Registered
     * locations (installed.d) are scanned in addition to it, and it always wins
     * over them for the same plugin name.
     *
     * @param dir Built-in plugin directory.
     */
    static void setBuiltInPluginDirectory(const std::filesystem::path& dir);

    /**
     * @brief Returns the application's own plugin directory (PluginScope::BuiltIn).
     *
     * Where the plugins that ship with the application live: <exe>/plugins/vine
     * on Windows and <appdir>/plugins/vine on Linux (appdir is the directory
     * containing the bin/ directory). Plugins found here cannot be disabled or
     * uninstalled; the application decides what it ships.
     *
     * @return The built-in plugin directory.
     */
    static std::filesystem::path builtInPluginDirectory();

    /**
     * @brief Sets the product id that names this product's plugin domain.
     *
     * @details
     * - The id is a process-wide fact applied by the Application constructor from `AppConfig::product_id`; a plugin
     *   cannot name apps itself, so the id is what separates "installed once and shared" from "owned by one product".
     * - The product root is `builtInPluginDirectory()/<product_id>`. An empty id means the shared domain only:
     *   no product root is scanned and a product-scoped install is refused.
     * - Set it before the first discovery; the Application does that in its constructor.
     *
    * @param product_id Stable, lower-case, path-safe id ("vntest", "meshstudio", "robotstudio", "brepstudio"); empty for shared only.
     */
    static void setProductId(const String& product_id);

    /**
     * @brief Returns the product id that names this product's plugin domain.
     *
     * @return The id, borrowed; empty when this process uses only the shared domain.
     */
    static const String& productId();

    /**
     * @brief Returns this product's plugin directory, or an empty path when no product id is set.
     *
     * @details
     * - One level below the shared root, so a product plugin is invisible to every other product by location alone; no
     *   manifest names an app.
     * - Computed, never created here. Discovery scans it in addition to the shared root.
     *
     * @return `<built-in plugin directory>/<product_id>`, or an empty path.
     */
    static std::filesystem::path productPluginDirectory();

    /**
     * @brief Sets the host's skip list: plugin names that must not be loaded.
     *
     * The host's own, process-local switch: it is never persisted and takes
     * effect at the next load()/loadAll(), so it is how an application keeps a
     * plugin out of a specific run (headless mode, safe mode, a command-line
     * override) without touching the user's stored preference. It wins over every
     * other input, including a plugin that ships with the application, which a
     * user cannot disable.
     *
     * A skipped plugin is still discovered and listed by pluginEntries(), with
     * PluginState::SkippedByHost, so a UI can report "skipped by the host" instead
     * of showing nothing. Skipping does not unload anything: an already-loaded
     * plugin keeps running until unloadAll().
     *
     * @param names Plugin names to skip.
     */
    static void setSkipList(const std::vector<String>& names);

    /**
     * @brief Returns the host's skip list.
     *
     * Returns a const view of the internal list; no copy is made. Copy it before
     * calling setSkipList() when the previous list has to be restored.
     *
     * @return The skip list.
     */
    static const std::vector<String>& skipList();

    /**
     * @brief Adds a plugin name to the host's skip list.
     *
     * @param name Plugin name to skip.
     */
    static void addToSkipList(String name);

    /**
     * @brief Removes a plugin name from the host's skip list.
     *
     * Unlike disabling, the skip list is not persisted, so removing a name is
     * enough for the next load()/loadAll() to load the plugin again within the
     * same run.
     *
     * @param name Plugin name.
     */
    static void removeFromSkipList(const String& name);

    /**
     * @brief Returns whether the host skips a plugin name.
     *
     * @param name Plugin name.
     * @return true if skipped.
     */
    static bool isSkipped(const String& name);

    /**
     * @brief Returns the ConfigManager key holding the plugin names the user disabled for EVERY product.
     *
     * @details
     * - The value is a string array; the key is a dotted path so it is written to
     *   the nested "plugins" object of the configuration JSON.
     * - The array records DISABLED names. Absence is "no opinion", which resolves to enabled - never an enabled-list,
     *   because a discovered plugin loads unless something says no. productDisabledConfigKey() is the same record with a
     *   narrower scope, and the effective answer is the union of the two.
     *
     * @return The config key, borrowed; it lives for the process.
     */
    static const String& disabledConfigKey();

    /**
     * @brief Returns the ConfigManager key holding the plugin names the user disabled FOR ONE PRODUCT.
     *
     * @details
     * - `plugins.disabled.<product_id>`: the same string array and the same polarity as disabledConfigKey(), so the two
     *   keys are one preference with two scopes rather than two mechanisms.
     * - The effective answer is the union: this product can disable a shared plugin the other products still load, and a
     *   plugin disabled for every product cannot be re-enabled for one of them. That direction would need an
     *   enabled-override list, and no consumer asks for it (see `appfw-plugin-system.md` 2.6).
     * - The key exists only while it has entries; a product that never narrowed anything contributes nothing.
     *
     * @param product_id Product the preference applies to (AppConfig::product_id). An empty id names no product and
     *        therefore has no key.
     * @return The key, or an empty string when @p product_id is empty.
     */
    static String productDisabledConfigKey(const String& product_id);

    /**
     * @brief Reports whether a plugin's declared ABI revision fits this host.
     *
     * This is the rule the manager applies before it reads anything else a plugin
     * declares (see PluginAbi): a library built against a different SDK reports a
     * different revision and is refused, because reading its PluginInfo with this
     * SDK's layout would misinterpret it. Exposed so that the rule has exactly one
     * implementation and a host can check a library before handing it to load().
     *
     * @param abi Build description reported by the library's vinePluginAbi().
     * @return true when the manager may read the plugin's metadata.
     */
    static bool isPluginAbiCompatible(const PluginAbi& abi) noexcept;


  public:
    /**
     * @brief Loads a plugin by name or library path.
     *
     * A path (a file that exists and carries the platform plugin extension) is taken as given. A name is resolved
     * through discovery - the same locations and precedence a load pass applies (this product's root before the
     * shared one, the application's own roots before any registration) - and the locations are walked first into a
     * local list (the cached listing a UI shows is untouched), so the name runs the copy loadAll() would run and the
     * answer does not depend on an earlier call. An unknown name is logged and returns `nullptr`; a library that is
     * present but unusable reports why in `pluginEntries()`.
     *
     * The library is queried for the Vine plugin entry points and the DLL-global plugin instance is created
     * (two-step load).
     *
     * A disabled plugin (see setPluginEnabled) and a plugin the host skips (see
     * setSkipList) are refused: neither is instantiated even when its library is
     * named explicitly. The library and the plugin's metadata are still
     * discovered and reported by pluginEntries().
     *
     * Unlike loadAll(), this entry point does not resolve dependencies: a plugin
     * whose declared dependency is not loaded is loaded anyway (with a warning),
     * and its position in the load list carries no dependency meaning. Unloading
     * does not rely on that position (see unloadOrder()).
     *
     * The lifecycle hooks are coroutines now (Plugin::preLoad() and friends): this door drives them to completion on
     * the calling thread with MainThreadDispatcher::runToCompletion(), which delivers the calls they post to the
     * application thread (`resumeOnMainThread()`) while it waits - so a plugin that sends its heavy work to the pool and
     * comes back still loads here. It does not turn the event loop otherwise: on the application thread this call blocks
     * it for as long as the plugin's own stretches take, which is why the boot uses loadAllAsync() (see the note on
     * Plugin::load()).
     *
     * @param name_or_path Plugin name or library path.
     * @return The plugin instance (borrowed: it belongs to its library and lives for the rest of the process), or
     *         nullptr on failure.
     */
    rptr<Plugin> load(const String& name_or_path);

    /**
     * @brief Loads every plugin library found in the configured locations.
     *
     * The blocking door: MainThreadDispatcher::runToCompletion() drives the loadAllAsync() coroutine on the calling
     * thread, delivering what it posts to the application thread. A tool, a test or a host that runs no loop uses it.
     *
     * Scans builtInPluginDirectory() and every registered location
     * (pluginRegistrations(); each one a library file or a directory) and
     * collects the metadata of every valid Vine plugin without creating
     * instances yet. Dependencies are then resolved against the newly
     * discovered plugins and the already-loaded ones; when every dependency is
     * satisfiable, instances are created in dependency order and the three-phase
     * lifecycle runs: preLoad() for all plugins, then load() for all plugins, then
     * postLoad() for all plugins.
     *
     * A plugin provided by several locations is discovered once, from the first
     * location that provides it, so builtInPluginDirectory() wins over an installed copy
     * of the same plugin. A registered location that does not exist or holds no
     * plugin library is reported and skipped.
     *
     * Plugins disabled through setPluginEnabled() and plugins skipped through
     * setSkipList() are discovered and reported by pluginEntries(), but no
     * instance is created and no lifecycle phase runs.
     *
     * Dependencies are resolved as a closure: a plugin joins the batch only once
     * every dependency of it is already loaded or already in the batch. A plugin
     * whose dependencies cannot be satisfied - one is missing, disabled, skipped, or
     * blocked itself - is therefore left out together with everything that depends on
     * it, while the remaining plugins still load: one broken third-party plugin must
     * not cost the application its shell. Every plugin left out is reported with its
     * own reason, so the log tells "install it", "enable it" and "stop skipping it"
     * apart, and a declared cycle is called out as such. The return value reports that
     * something was left out.
     *
     * The load runs as two batches: the required batch is every plugin that ships with the application
     * (PluginScope::BuiltIn) together with the dependencies they declare, and the optional batch is the installed
     * (registered) plugins. Each batch is atomic as seen from the manager: when a plugin cannot be instantiated, or
     * throws out of preLoad()/load()/postLoad(), the instances that batch created are unloaded again (best effort,
     * newest first) and none of them is kept. It stays atomic there because a plugin that failed at run time may
     * already have left state behind, while an unsatisfiable dependency is a static property of the set that can be
     * isolated to the plugin and its dependents. A failed optional batch is logged and the required batch stays
     * loaded; a failed required batch is recorded in requiredLoadFailure() and the optional batch is not attempted. A
     * nested call from a plugin lifecycle callback is refused and logged.
     *
     * A plugin left out because a dependency was withdrawn by policy (disabled, skipped or denied) is not a failure.
     * A required plugin left out because a dependency is missing, unusable or cross-domain is one, and is recorded in
     * requiredLoadFailure(). A required failure already known from the scan (an unusable library in the application's
     * own roots) or the plan stops the pass before any plugin is instantiated.
     *
     * @return false if plugins were left out because their dependencies cannot be satisfied (including a dependency
     *         cycle), or if a plugin failed to instantiate or threw out of its lifecycle. Read requiredLoadFailure()
     *         to tell a failure of the required batch from an installed plugin that was left out.
     */
    [[nodiscard]] bool loadAll();

    /**
     * @brief Rescans the configured locations without loading anything.
     *
     * The discovery half of loadAll() on its own: the application's directory and every registration are walked and each
     * plugin's metadata is read, but no instance is created, no lifecycle runs and no registration is touched. It is
     * what a UI needs after a registration file was added or removed - installing a plugin takes effect at the next
     * load, while the list a user looks at can be current right away.
     *
     * The state of the resulting list is still resolved at query time (see pluginEntries()).
     * A plugin this manager already loaded keeps running; a scan never unloads anything.
     */
    void rescan();

    /**
     * @brief Loads every plugin, as a coroutine: the door a boot uses.
     *
     * The same load as loadAll() - the same scan, the same dependency closure, the same lifecycle in the same order -
     * with one difference: a plugin's hooks are coroutines, so a plugin with heavy, UI-free startup work can send it to
     * the thread pool (`co_await vn::async::run(...)`) and come back with `resumeOnMainThread()` before touching UI
     * again. While it waits, the event loop runs freely, which keeps the interface alive and delivers reports made on
     * the pool thread.
     *
     * Nothing about the result changes: the plugins are still loaded in dependency order, the required and optional
     * batches keep the contract loadAll() states (a required-batch failure lands in requiredLoadFailure(), an optional
     * one is logged and leaves the required batch running), and a nested call from a lifecycle callback is still
     * refused.
     *
     * The manager does not turn the event loop between its own steps (see the implementation: pumping the queue during
     * a boot would let the render surface's attach backoff run before the host has laid its window out).
     *
     * @return A task that completes with the same answer as loadAll().
     */
    [[nodiscard]] vn::async::Task<bool> loadAllAsync();

    /**
     * @brief Returns why the most recent load pass could not load a plugin the application requires.
     *
     * @details
     * - "Required" is the batch rule: a plugin ships with the application (PluginScope::BuiltIn), or a required plugin
     *   declares it as a dependency. Non-empty when the required batch of loadAll()/loadAllAsync() failed: a required
     *   plugin could not be instantiated or threw out of a lifecycle hook, or was left out because a dependency is
     *   missing, unusable or cross-domain, or a library in the application's own roots could not be used (a dependency
     *   withdrawn by policy - disabled, skipped, denied - is deliberate and is not a failure). The text names the
     *   plugin and the reason.
     * - Cleared at the start of every load pass and not touched by load(), rescan() or pluginEntries(). A failure
     *   known from the scan or the plan stops the pass before any plugin is instantiated. The boot (Application)
     *   refuses to start when it is non-empty; a tool that calls loadAll() directly reads it to tell a vital failure
     *   from an installed plugin that was left out.
     *
     * @return The failure text, or an empty string when no required plugin failed.
     */
    const String& requiredLoadFailure() const;

    /**
     * @brief Unloads every loaded plugin in reverse dependency order.
     *
     * Runs Plugin::unload() for each loaded plugin, always unloading a plugin
     * before the plugins it depends on, while the application, the command
     * manager and the event bus are still alive. The order is computed from the
     * declared dependencies (see unloadOrder()), not from the position in the
     * load list, so it stays correct even when a plugin was appended by an
     * explicit load() after its dependency.
     *
     * A plugin whose unload() throws is logged and skipped so that the remaining
     * plugins are still unloaded; the plugin is considered unloaded in both
     * cases, so a second call is a no-op.
     *
     * The host does not roll back the plugin's registrations here: an unload is
     * only performed while shutting down, and the host's registries are destroyed
     * right afterwards. unload() must therefore release plugin-owned resources
     * (threads, workers, sinks, subscriptions), not host registrations.
     *
     * A plugin that throws is reported through the return value, so a shutdown
     * path that cannot act on it should cast the result to void deliberately.
     *
     * @return true if every unload() completed without throwing.
     */
    [[nodiscard]] bool unloadAll();

    /**
     * @brief Returns the order unloadAll() unloads the given plugins in.
     *
     * Reverse dependency order: a plugin appears before every plugin it depends
     * on (transitively, via the declared PluginInfo::dependencies), so a
     * dependent is always unloaded before its dependency. Entries that are not
     * loaded, and dependencies that are not in the set, are ignored; plugins that
     * depend on each other keep their entry order, so the result is well defined
     * even for a cycle that only an explicit load() can create.
     *
     * The order is a pure function of the entries, which is exactly what
     * unloadAll() uses, so a host can inspect (or test) the sequence before
     * shutting down.
     *
     * @param entries Plugin entries, as reported by pluginEntries().
     * @return The names of the loaded plugins, in unload order.
     */
    static std::vector<String> unloadOrder(const std::vector<PluginEntry>& entries);

  public:
    /**
     * @brief Returns the loaded plugin with the given name.
     *
     * @param name Plugin name.
     * @return The plugin instance (borrowed: it belongs to its library), or nullptr if not loaded.
     */
    rptr<Plugin> plugin(const String& name) const;

    /**
     * @brief Returns whether a plugin with the given name is loaded.
     *
     * @param name Plugin name.
     * @return true if loaded.
     */
    bool isLoaded(const String& name) const;

    /**
     * @brief Returns the number of loaded plugins.
     *
     * @return The plugin count.
     */
    std::size_t loadedCount() const;

    /**
     * @brief Returns the library file path of the loaded plugin.
     *
     * Plugins that were discovered but not loaded (disabled or failed to
     * instantiate) are reported as well.
     *
     * @param name Plugin name.
     * @return The library path, or an empty path if the plugin is unknown.
     */
    std::filesystem::path libraryPath(const String& name) const;

    /**
     * @brief Returns the metadata and runtime state of every discovered plugin.
     *
     * Includes plugins that are disabled, plugins the host skips, plugins that lost the precedence rule and plugins
     * that cannot be used at all, so a UI can list them without instantiating anything.
     * Entries are ordered by plugin name, then by path; a plugin that was never seen by a
     * directory scan but loaded from an explicit path (load()) is included as
     * well.
     *
     * The state is resolved here, at query time, in the documented order (metadata/ABI, shadowing, skip, product
     * policy, BuiltIn, registration policy, user preference, dependency resolution, load), so the list cannot go
     * stale and no consumer has to re-combine flags.
     *
     * @return The plugin entries.
     */
    std::vector<PluginEntry> pluginEntries() const;

    /**
     * @brief Returns the names of all loaded plugins in load order.
     *
     * @return The plugin names.
     */
    std::vector<String> loadedNames() const;

    /**
     * @brief Returns the instances of all loaded plugins in load order.
     *
     * @return The plugin instances (borrowed: they belong to their libraries).
     */
    std::vector<rptr<Plugin>> loadedPlugins() const;

    /**
     * @brief Reports the commands registered by the given plugin.
     *
     * Delegates to the host CommandManager; commands are attributed to a plugin
     * while it is being loaded (see CommandManager::setRegistrationOwner).
     *
     * @param name Plugin name.
     * @return The plugin's command metadata (may be empty).
     */
    std::vector<CommandInfo> commandInfosForPlugin(const String& name) const;

    /**
     * @brief Reports the config items registered by the given plugin.
     *
     * Delegates to the host ConfigRegistry; items are recorded with their owner
     * when the plugin registers them through PluginLoadContext.
     *
     * @param name Plugin name.
     * @return The plugin's config items (may be empty).
     */
    std::vector<rptr<const ConfigItem>> configItemsForPlugin(const String& name) const;

    /**
     * @brief Returns the effective enabled state of a plugin.
     *
     * The state is the result of the refusal layers, in order: a plugin on the
     * host's skip list (setSkipList) is refused, because the host's own switch
     * wins over everything; the product's plugin policy (PluginPolicy::deny) is
     * next; an application-provided plugin (PluginScope::BuiltIn) is always
     * enabled from here on; a registration file that disables the plugin wins over
     * the user (administrator policy); otherwise the per-user preference from
     * setPluginEnabled() applies. The allow list is not answered here: it selects
     * roots for a whole load set, so pluginEntries() reports its effect as
     * PluginState::DeniedByPolicy; PluginPolicy::load gates the boot's own load,
     * not an explicit loadAll().
     *
     * A registration that disables a plugin for every user is matched by the name it records, and by the location it
     * points at when it records none (a directory registration says nothing about the plugins inside it). Pass
     * @p library when the caller knows the file - an explicit load() must not resurrect a plugin an administrator
     * disabled through its location.
     *
     * Reads the per-user preference from the host ConfigManager when one is
     * available and falls back to the process-local preference otherwise.
     *
     * @param name Plugin name.
     * @return true if the plugin may be loaded.
     */
    bool isPluginEnabled(const String& name) const;

    /**
     * @brief Returns the effective enabled state of a plugin that would be loaded from @p library.
     *
     * Same four inputs as the other overload, plus the one fact a name cannot carry: a registration may disable a
     * plugin by the location it points at, because a directory registration records no name (see installPlugin()). A
     * caller that knows the file - an explicit load() - must ask this overload, or an administrator's location-keyed
     * policy would not be applied.
     *
     * An empty @p library means "only the name is known" and answers like the one-argument overload.
     *
     * @note This is an overload rather than a defaulted parameter on purpose: a default argument would replace the
     *       one-argument symbol, and a plugin built against the previous SDK would fail to resolve it at load time.
     *
     * @param name    Plugin name.
     * @param library Library the plugin is loaded from, or an empty path.
     * @return true if the plugin may be loaded.
     */
    bool isPluginEnabled(const String& name, const std::filesystem::path& library) const;

    /**
     * @brief Enables or disables a plugin and persists the user's preference.
     *
     * The preference is written to the host ConfigManager (disabledConfigKey())
     * so it survives a restart; without a config manager it is kept in memory.
     * The running state is deliberately untouched: disabling does not unload an
     * already-loaded plugin, and enabling does not load one. Both take effect at
     * the next loadAll(), i.e. at the next start.
     *
     * An application-provided plugin (PluginScope::BuiltIn) is refused, because
     * the application decides what it ships; use setSkipList() to keep a plugin
     * out of the process instead. A plugin that a registration file disables for
     * every user can be enabled here, but the policy keeps it disabled; the same
     * holds for a plugin on the host's skip list, which is only released by
     * removeFromSkipList().
     *
     * @param name Plugin name.
     * @param enabled true to enable, false to disable.
     * @return true if the preference was accepted (and handed to the host
     *         ConfigManager when there is one), false when it was refused. A failing
     *         config write is not reported here, because
     *         ConfigManager::setStringArray() reports none.
     */
    [[nodiscard]] bool setPluginEnabled(const String& name, bool enabled);

    /**
     * @brief Enables or disables a plugin for THIS product, leaving every other product's answer alone.
     *
     * @details
     * - The preference is written to productDisabledConfigKey(PluginManager::productId()) - the same kind of record as
     *   setPluginEnabled(), narrowed to one product. A discovered plugin loads unless a record says no, so this
     *   product's list can be empty while the plugin still loads here.
     * - No product argument: a process runs one product (the id in AppConfig::product_id), and it cannot know whether
     *   another product is installed, so writing another product's preference would be a side channel with no reader.
     * - Refused when this process has no product id (there is no scope to write), and for a plugin the application
     *   ships (PluginScope::BuiltIn), exactly like the every-product door.
     * - Enabling a plugin the every-product key disables returns false: the union keeps it off here, and pretending the
     *   preference took effect would leave a checkbox that snaps back.
     * - The running state is untouched, like setPluginEnabled(): the change applies at the next loadAll().
     *
     * @param name Plugin name.
     * @param enabled true to load it in this product, false to leave it out.
     * @return true if the preference was recorded, false when it was refused (no product id, a BuiltIn plugin, or an
     *         enable the every-product preference overrides).
     */
    [[nodiscard]] bool setPluginEnabledForProduct(const String& name, bool enabled);

    /**
     * @brief Installs one plugin: copies it into the application's own plugin root and registers the copy.
     *
     * @details
     * - The bundle it creates is <install root>/<id>, where the install root is Application::pluginInstallDirectory()
     *   (<data>/plugins) and, for a product install, <data>/products/<product_id>/plugins. The module and the private
     *   directory beside it (a plugin's own files, appfw-plugin-system.md 2.6) are copied unchanged, so the layout the
     *   build produced is the layout that is installed.
     * - The call also writes <root>/installed.d/<id>.plugin, pointing at the bundle, so the plugin is found at the next
     *   start. Nothing is loaded here: use load() to also run it immediately, like the plugin manager dialog does.
     * - PluginScope::User writes into the per-user directory (no privileges needed), PluginScope::AllUsers into the
     *   system directory (needs write access, so a normal user gets an empty result and should be offered the per-user
     *   scope instead). PluginScope::BuiltIn is refused: what ships with the application is not installed by the user.
     * - The domain selects the root: PluginDomain::Shared installs it for every product, PluginDomain::Product for this
     *   product only. A product install is refused when no product id is set, because there would be no root to own it.
     * - One install carries one plugin: a location holding no plugin library, or more than one, is refused. A
     *   registration written by hand may still point at a whole directory of libraries.
     *
     * The id is the plugin name when it can be a file name and the module's stem otherwise; it names both the bundle and
     * the registration file. It is only an identifier - the identity stays the name and uuid in the library's
     * PluginInfo (C6) - but it makes a reinstall replace the existing bundle instead of adding a second copy.
     *
     * @note
     * - The bundle is staged and swapped in: a bundle already installed under the same id is moved aside, the staged
     *   one takes its place, and only then is the previous one deleted - a failed copy or a failed swap leaves the
     *   previous install in place.
     * - A reinstall cannot move aside a bundle whose module is still mapped (Windows locks a loaded DLL and the
     *   directory holding it). The call then fails, logs why and leaves the existing install untouched; installing
     *   takes effect at the next start, so a host offers it there rather than mid-session.
     * - Installing reads the library's metadata (that is the ABI handshake), so the library is mapped by this call.
     *
     * @param path Library file or directory holding exactly one plugin library.
     * @param scope Scope to install it in; defaults to the current user.
     * @param domain Root to install it in; defaults to the shared domain.
     * @return The registration id and the refusal that explains a failure; `isInstalled()` is the answer, `id()` is
     *         the registration id, and `refusal()` names the case a UI can act on (`RootNotWritable` offers the
     *         per-user scope, `BundleBusy` asks for a restart).
     */
    [[nodiscard]] PluginInstallResult installPlugin(const String& path, PluginScope scope = PluginScope::User, PluginDomain domain = PluginDomain::Shared);

    /**
     * @brief Uninstalls a plugin: removes its registration and the bundle the install created.
     *
     * @details
     * - The bundle is whatever the registration points at, and it is deleted only while that is a directory inside the
     *   install root of the same scope and domain. A registration that points at a build tree or at a library the user
     *   owns is removed on its own; those files are left where they are, because the application did not install them.
     * - A plugin's data directory (Application::pluginDataDirectory(), one per plugin name) is never touched: user data
     *   outlives the install.
     * - It takes effect at the next start; a plugin that is currently loaded keeps running until then (see unloadAll()
     *   for the shutdown path).
     *
     * @param id Registration id as returned by installPlugin().
     * @param scope Scope the registration was written in.
     * @param domain Root the registration was written in; defaults to the shared domain.
     * @return The removal outcome; `isRemoved()` is the answer, and `refusal()` says why not.
     */
    [[nodiscard]] PluginUninstallResult uninstallPlugin(const String& id, PluginScope scope, PluginDomain domain = PluginDomain::Shared);

    /**
     * @brief Returns every installed-plugin registration that is readable now.
     *
     * The per-user directory is listed before the system ones, so display order
     * and the precedence used when the same plugin name is registered twice both
     * have the user's own choice first. A malformed file is reported and skipped.
     *
     * @return The registrations, in precedence order.
     */
    std::vector<PluginRegistration> pluginRegistrations() const;

  private:
    /**
     * @brief Returns the library file discovery provides for @p name.
     *
     * @details
     * - The locations are walked first (into a local list, so the cached listing a UI shows is untouched), so the
     *   answer is the copy a load pass would run and does not depend on an earlier call; the first discovery entry for
     *   a name is the winner (a losing copy is appended after it).
     * - An empty path means no location provides the name - a library that is there but unusable claims no name, and
     *   reports why through pluginEntries() and the log instead.
     *
     * @param name Plugin name.
     * @return The library file, or an empty path.
     */
    std::filesystem::path discoverLibrary(const String& name);

    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFW_NS_END
