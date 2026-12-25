#include <vine/appfw/PluginManager.hpp>

#ifdef VN_CC_MSVC
#    include <Windows.h>
#endif // VN_CC_MSVC

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef __linux__
#    include <unistd.h>
#endif // __linux__

#include <vine/Exception.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/Plugin.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/StartupProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/async/StopToken.hpp>
#include <vine/logging/Log.hpp>
#include <vine/runtime/DynamicLibraryLoader.hpp>

#include "ApplicationData.hpp"
#include "RegistrationOwnerScope.hpp"
#include "TextConversion.hpp"
#include "TranslationCatalog.hpp"

VN_APPFW_NS_BEGIN

namespace
{

using detail::toUtf8;
using detail::toUtf8View;

/**
 * @brief Returns the text without surrounding spaces, tabs and newlines.
 */
std::string trimmed(const std::string& text)
{
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

/**
 * @brief Returns the directory containing the current executable.
 */
std::filesystem::path executableDir()
{
#if defined(_WIN32)
    std::array<wchar_t, MAX_PATH> buf{};
    const DWORD                   len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len > 0 && len < buf.size()) {
        return std::filesystem::path(std::wstring(buf.data(), len)).parent_path();
    }
#elif defined(__linux__)
    std::array<char, 4096> buf{};
    const auto             len = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
    if (len > 0) {
        return std::filesystem::path(std::string(buf.data(), static_cast<std::size_t>(len))).parent_path();
    }
#endif
    return std::filesystem::current_path();
}

/**
 * @brief Returns the platform-specific default plugin directory.
 *
 * Windows: <exe>/plugins/vine. Linux: <appdir>/plugins/vine where appdir is the directory containing the bin/
 * directory (the executable lives in bin). The framework claims one subdirectory of the application's plugin
 * container, not the container itself: on Windows `windeployqt` deploys Qt's own plugins into
 * `<exe>/plugins/<category>`, so that directory already has other tenants.
 */
std::filesystem::path defaultBuiltInPluginDirectory()
{
#if defined(_WIN32)
    return executableDir() / "plugins" / "vine";
#elif defined(__linux__)
    return executableDir().parent_path() / "plugins" / "vine";
#else
    return executableDir() / "plugins" / "vine";
#endif
}

/**
 * @brief Plugin search directory storage, initialized on first access.
 */
std::filesystem::path& builtInPluginDirectoryStorage()
{
    static std::filesystem::path dir = defaultBuiltInPluginDirectory();
    return dir;
}

/**
 * @brief Skip-list storage: plugin names that load() must not load.
 */
std::vector<String>& skipListStorage()
{
    static std::vector<String> list;
    return list;
}

/**
 * @brief Product-id storage: the id naming the product plugin domain (empty = shared domain only).
 */
String& productIdStorage()
{
    static String id;
    return id;
}

/**
 * @brief Returns the host config manager, or nullptr when none is available.
 */
ConfigManager* hostConfigManager()
{
    Application* app = Application::current();
    return app ? app->configManager() : nullptr;
}

/**
 * @brief Reads the user's disabled plugin names from the host config.
 *
 * This is the per-user preference (PluginManager::disabledConfigKey()) and not
 * the administrator policy, which lives in the registration files. Returns an
 * empty list when no config manager is available, in which case the manager's
 * process-local list is authoritative.
 */
std::vector<String> userDisabledFromConfig()
{
    if (ConfigManager* cfg = hostConfigManager(); cfg != nullptr) {
        return cfg->getStringArray(PluginManager::disabledConfigKey());
    }
    return {};
}

/**
 * @brief Returns the names the user disabled: the stored preference when the host
 * has a ConfigManager, the process-local list otherwise.
 *
 * @param fallback Process-local preference of the manager; used without a config.
 * @return The disabled plugin names.
 */
std::vector<String> disabledNames(const std::vector<String>& fallback)
{
    return hostConfigManager() != nullptr ? userDisabledFromConfig() : fallback;
}

/**
 * @brief Reads the names the user disabled for THIS product.
 *
 * @details
 * - One preference with two scopes: this is the narrow one (PluginManager::productDisabledConfigKey()), and refusal()
 *   takes the union of the two. A process that names no product has no narrow scope and contributes nothing.
 *
 * @param fallback Process-local per-product preference of the manager; used without a config.
 * @return The names this product leaves out.
 */
std::vector<String> productDisabledNames(const std::vector<String>& fallback)
{
    const String& product_id = PluginManager::productId();
    if (product_id.empty()) {
        return {};
    }
    if (ConfigManager* cfg = hostConfigManager(); cfg != nullptr) {
        return cfg->getStringArray(PluginManager::productDisabledConfigKey(product_id));
    }
    return fallback;
}

/**
 * @brief The first reason a plugin will not load, in the documented decision order.
 */
enum class PluginRefusal : std::uint8_t
{
    None,
    SkippedByHost,
    DeniedByPolicy,
    DisabledByPolicy,
    DisabledByUser,
};

/**
 * @brief Logs why a plugin is not being loaded, keeping the reasons apart.
 *
 * The reason decides what the operator has to change: the host's own skip list
 * (setSkipList), the product's policy, an administrator's registration file, or the
 * user's preference - which is why a skipped plugin is logged as a decision and a
 * disabled one as a warning.
 *
 * @param name    Plugin name.
 * @param refusal The refusal reported by PolicySnapshot::refusal().
 */
void logRefusal(const String& name, PluginRefusal refusal)
{
    switch (refusal) {
    case PluginRefusal::None: return;
    case PluginRefusal::SkippedByHost: VN_LOGI("Plugin '{}' is skipped by the host; not loading it", toUtf8(name)); return;
    case PluginRefusal::DeniedByPolicy: VN_LOGI("Plugin '{}' is not selected by the product's plugin policy; not loading it", toUtf8(name)); return;
    case PluginRefusal::DisabledByPolicy:
        VN_LOGW("Plugin '{}' is disabled for all users by its registration file; not loading it", toUtf8(name));
        return;
    case PluginRefusal::DisabledByUser: VN_LOGW("Plugin '{}' is disabled; not loading it", toUtf8(name)); return;
    }
}

/**
 * @brief Records a discovered plugin in the discovery list.
 *
 * Discovery is independent of loading: the list holds every valid Vine plugin found in any plugin location, including
 * the disabled ones, the ones the host skips and the copies that lost the precedence rule. The state of the returned
 * entries is resolved by pluginEntries() at query time; the one fact recorded here is whether a copy is the winner for
 * its name (Discovered) or a loser (Shadowed).
 *
 * @param discovered        Discovery list of the manager.
 * @param info              Plugin metadata.
 * @param path              Library the plugin was found in.
 * @param scope             Location class the plugin was found in.
 * @param domain            Discovery root the plugin was found under.
 * @param product_id        Product owning the root; empty for the shared domain.
 * @param framework_version Framework version the library was built with.
 * @param record_shadow     true during a directory scan: a lower-precedence copy is kept as Shadowed. An explicit
 *                          load() passes false, because it adds no discovery information.
 */
void rememberDiscovered(std::vector<PluginEntry>&    discovered,
                        const PluginInfo&            info,
                        const std::filesystem::path& path,
                        PluginScope                  scope,
                        PluginDomain                 domain,
                        const String&                product_id,
                        const String&                framework_version,
                        bool                         record_shadow)
{
    const auto known = std::find_if(discovered.begin(), discovered.end(), [&info](const PluginEntry& entry) { return entry.info.name == info.name; });
    if (known != discovered.end()) {
        // The same library reached through two locations (for example a registration that points at the application's
        // own directory): not a second copy, so neither a warning nor a Shadowed row.
        if (known->path == path) {
            return;
        }
        // The same name provided by a second location: the first one (higher precedence) is the plugin, and the copy
        // is reported as Shadowed rather than dropped - a user has to see which copy lost and why.
        if (!info.uuid.isNull() && !known->info.uuid.isNull() && info.uuid != known->info.uuid) {
            VN_LOGW("Two different plugins are named '{}': keeping '{}', ignoring '{}'", toUtf8(info.name), toUtf8(known->path), toUtf8(path));
        }
        if (record_shadow) {
            discovered.push_back(PluginEntry{ .info              = info,
                                              .path              = path,
                                              .scope             = scope,
                                              .domain            = domain,
                                              .product_id        = product_id,
                                              .framework_version = framework_version,
                                              .state             = PluginState::Shadowed,
                                              .shadowed_by       = String(known->path.u8string()) });
        }
        return;
    }

    // The other way round: two different names claiming one identity. The uuid is hardcoded by the
    // plugin (VN_DECLARE_PLUGIN), so the only way this happens is a copy-paste that forgot to change
    // it - which means two libraries are really the same plugin under two names. Both stay in the
    // list (a human has to see them to fix it) and the log names both, because nothing else would
    // ever tell: the names differ, so every other check here passes.
    if (!info.uuid.isNull()) {
        const auto same_identity =
            std::find_if(discovered.begin(), discovered.end(), [&info](const PluginEntry& entry) { return entry.info.uuid == info.uuid; });
        if (same_identity != discovered.end()) {
            VN_LOGW("Two plugins declare the same identity: '{}' at '{}' and '{}' at '{}' both report uuid '{}'; "
                    "a plugin's uuid must be its own",
                    toUtf8(same_identity->info.name),
                    toUtf8(same_identity->path),
                    toUtf8(info.name),
                    toUtf8(path),
                    toUtf8(info.uuid.toString()));
        }
    }

    discovered.push_back(PluginEntry{ .info              = info,
                                      .path              = path,
                                      .scope             = scope,
                                      .domain            = domain,
                                      .product_id        = product_id,
                                      .framework_version = framework_version });
}

/**
 * @brief Records a library that is there but cannot be used (PluginState::Unavailable).
 *
 * @details
 * - The name is taken from the file stem because the metadata cannot be read: that is exactly what makes the library
 *   unavailable, so a listing still has something to show (N8).
 * - Unavailable libraries are kept apart from the discovery list: they claim no plugin name, so a broken copy in a
 *   higher-precedence root cannot shadow a working one in a lower one.
 *
 * @param unavailable Manager's unavailable list.
 * @param path        Library file.
 * @param scope       Location class the library was found in.
 * @param domain      Discovery root the library was found under.
 * @param product_id  Product owning the root; empty for the shared domain.
 * @param detail      Diagnostic explaining why the library cannot be used.
 */
void rememberUnavailable(std::vector<PluginEntry>&    unavailable,
                         const std::filesystem::path& path,
                         PluginScope                  scope,
                         PluginDomain                 domain,
                         const String&                product_id,
                         const String&                detail)
{
    PluginEntry entry;
    entry.info              = PluginInfo{};
    entry.info.name         = String(path.stem().u8string());
    entry.path              = path;
    entry.scope             = scope;
    entry.domain            = domain;
    entry.product_id        = product_id;
    entry.state             = PluginState::Unavailable;
    entry.detail            = detail;
    unavailable.push_back(std::move(entry));
}

/**
 * @brief Returns the discovery entry of a plugin, or nullptr when unknown.
 */
const PluginEntry* findDiscovered(const std::vector<PluginEntry>& discovered, const String& name)
{
    for (const auto& entry : discovered) {
        if (entry.info.name == name) {
            return &entry;
        }
    }
    return nullptr;
}

/// Extension of a plugin registration file (installed.d/<id>.plugin).
constexpr const char* kRegistrationExtension = ".plugin";

/// The data directory's per-product folder: <data>/products/<product_id>/ holds that product's own `plugins/` and
/// `installed.d/`. The distribution tree needs no such level - one plugin root serves the application, so a product
/// root is simply `<plugin root>/<product_id>` - but the data root already holds `config/`, `logs/`, `plugin-data/`,
/// `plugins/` and `installed.d/`, and a product id must not be able to collide with those names (`appfw-plugin-system.md` 2.7).
constexpr const char* kDataProductsFolder = "products";

/// Names installPlugin() derives from a bundle while it works on it, and never leaves in place afterwards. They are
/// RESERVED: an id ending with one of them would share a path with another plugin's bundle, so isUsableRegistrationId()
/// refuses it - the derived name is not allowed to collide with a primary one.
constexpr const char* kInstallingSuffix = ".installing";
constexpr const char* kPreviousSuffix   = ".previous";

/**
 * @brief One registration root to scan, with the facts the directory itself carries.
 */
struct RegistrationRoot {
    std::filesystem::path path;    ///< The installed.d directory itself.
    std::filesystem::path install; ///< The bundle root beside it: <parent>/plugins.
    PluginScope           scope;
    PluginDomain          domain;
    String                product_id; ///< Non-empty only for PluginDomain::Product.
};

/**
 * @brief Returns the per-user and system plugin registration roots, in precedence order.
 *
 * The order is the install scope first and the domain second: the per-user roots come
 * before the machine-wide ones, and within a scope this product's own root wins over the
 * shared one. Empty without an Application.
 *
 * @return The registration roots, highest precedence first.
 */
std::vector<RegistrationRoot> registrationDirectories()
{
    std::vector<RegistrationRoot> roots;
    Application*                  app = Application::current();
    if (app == nullptr) {
        return roots;
    }

    const String& product_id = PluginManager::productId();

    // installed.d and the bundle root it indexes are siblings: <data>/installed.d with <data>/plugins, and
    // <data>/products/<product_id>/installed.d with <data>/products/<product_id>/plugins. The leaf folder name comes
    // from Application::pluginInstallDirectory(), so the layout is stated in one place.
    const std::filesystem::path install_folder = app->pluginInstallDirectory().filename();

    // The product root sits beside installed.d: <data>/products/<product_id>/installed.d. It is the root, so a product
    // registration is invisible to every other product without a manifest naming an app.
    const auto addScope = [&roots, &product_id, &install_folder](const std::filesystem::path& shared, PluginScope scope) {
        if (!product_id.empty()) {
            // The product root repeats the shared layout with one more level: products/<product_id>/installed.d and
            // products/<product_id>/plugins. Both leaf names come from the shared root, so neither is spelled twice.
            const std::filesystem::path product =
                shared.parent_path() / kDataProductsFolder / std::filesystem::path(product_id.as_std_str());
            roots.push_back(RegistrationRoot{ product / shared.filename(), product / install_folder, scope, PluginDomain::Product, product_id });
        }
        roots.push_back(RegistrationRoot{ shared, shared.parent_path() / install_folder, scope, PluginDomain::Shared, {} });
    };

    addScope(app->pluginRegistrationDirectory(), PluginScope::User);
    for (const auto& directory : app->allUsersPluginRegistrationDirectories()) {
        addScope(directory, PluginScope::AllUsers);
    }
    return roots;
}

/**
 * @brief Parses one installed.d/<id>.plugin registration file.
 *
 * Format: one "key = value" per line, "#" or ";" starts a comment. The required
 * key is "path" (a plugin library or a directory of libraries); "name", "uuid"
 * and "enabled" are optional and only describe the registration ("enabled =
 * false" disables the plugin for every user).
 *
 * @param file       Registration file.
 * @param scope      Directory the file was read from.
 * @param domain     Root class the file was read from.
 * @param product_id Product owning the root; empty for the shared domain.
 * @param id         Registration id (file name without the extension).
 * @return The registration, or std::nullopt when the file is unreadable or has no
 *         usable path.
 */
std::optional<PluginRegistration> parseRegistration(const std::filesystem::path& file,
                                                    PluginScope                  scope,
                                                    PluginDomain                 domain,
                                                    const String&                product_id,
                                                    const String&                id)
{
    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
        VN_LOGW("Cannot read plugin registration '{}'", toUtf8(file));
        return std::nullopt;
    }

    PluginRegistration registration;
    registration.id         = id;
    registration.file       = String(file.u8string());
    registration.scope      = scope;
    registration.domain     = domain;
    registration.product_id = product_id;

    std::string line;
    while (std::getline(stream, line)) {
        const std::string unpadded = trimmed(line);
        if (unpadded.empty() || unpadded[0] == '#' || unpadded[0] == ';') {
            continue;
        }
        const auto separator = unpadded.find('=');
        if (separator == std::string::npos) {
            VN_LOGW("Plugin registration '{}' has a malformed line: '{}'", toUtf8(file), unpadded);
            continue;
        }

        const std::string key   = trimmed(unpadded.substr(0, separator));
        const std::string value = trimmed(unpadded.substr(separator + 1));
        if (key == "path") {
            registration.path = String::fromUtf8(value);
        }
        else if (key == "name") {
            registration.name = String::fromUtf8(value);
        }
        else if (key == "uuid") {
            registration.uuid = Uuid::parse(String::fromUtf8(value));
        }
        else if (key == "enabled") {
            registration.enabled = !(value == "false" || value == "0" || value == "no");
        }
        else {
            // Unknown keys are kept harmless: an installer may add its own
            // bookkeeping next to the keys the manager understands.
            VN_LOGI("Plugin registration '{}' has an unknown key '{}'", toUtf8(file), key);
        }
    }

    if (registration.path.empty()) {
        VN_LOGW("Plugin registration '{}' has no 'path'; ignoring it", toUtf8(file));
        return std::nullopt;
    }
    return registration;
}

/**
 * @brief Reads every installed.d/<id>.plugin file of the given root.
 *
 * @param directory  Registration directory.
 * @param scope      Scope to tag the registrations with.
 * @param domain     Domain to tag the registrations with.
 * @param product_id Product owning the root; empty for the shared domain.
 * @return The registrations, ordered by id.
 */
std::vector<PluginRegistration> registrationsIn(const std::filesystem::path& directory,
                                                PluginScope                  scope,
                                                PluginDomain                 domain,
                                                const String&                product_id)
{
    std::vector<PluginRegistration> registrations;

    std::error_code ec;
    if (!std::filesystem::is_directory(directory, ec)) {
        return registrations;
    }

    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == kRegistrationExtension) {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());

    for (const auto& file : files) {
        const String id = String(file.stem().u8string());
        if (auto registration = parseRegistration(file, scope, domain, product_id, id); registration.has_value()) {
            registrations.push_back(std::move(*registration));
        }
    }
    return registrations;
}

/**
 * @brief Returns a path without "." and ".." components, never throwing.
 *
 * weakly_canonical() (the non-throwing overload) needs the filesystem to answer;
 * when that fails (permission, symlink loop, path too long) the lexical form is
 * still good enough for the containment test below.
 *
 * @param path Path to normalize.
 * @return The normalized path, or the lexically normal form on failure.
 */
std::filesystem::path normalizedPath(const std::filesystem::path& path)
{
    std::error_code       ec;
    std::filesystem::path result = std::filesystem::weakly_canonical(path, ec);
    if (ec) {
        result = path.lexically_normal();
    }
    return result;
}

/**
 * @brief Returns whether a path lies inside a directory (the directory itself does not count).
 *
 * @details
 * - Both sides are normalized first, so ".." and symlinked prefixes cannot move the comparison.
 * - A relative path that escapes (starts with "..") is not inside, and neither is an empty one.
 *
 * @param directory Directory that must contain the path.
 * @param path      Path to test.
 * @return true when path is below directory.
 */
bool isWithin(const std::filesystem::path& directory, const std::filesystem::path& path)
{
    const std::filesystem::path dir  = normalizedPath(directory);
    const std::filesystem::path file = normalizedPath(path);
    if (dir.empty() || file.empty()) {
        return false;
    }
    const auto relative = file.lexically_relative(dir);
    if (relative.empty() || relative == std::filesystem::path(".")) {
        return false;
    }
    return *relative.begin() != std::filesystem::path("..");
}

/**
 * @brief Returns whether a path is provided by the application itself.
 *
 * @param path Plugin library path.
 * @return true for a library inside PluginManager::builtInPluginDirectory().
 */
bool isBuiltInPath(const std::filesystem::path& path)
{
    return isWithin(PluginManager::builtInPluginDirectory(), path);
}

/**
 * @brief Returns whether a directory exists or could be created.
 *
 * @param directory Directory to ensure.
 * @return true when the directory is there afterwards.
 */
bool ensureDirectory(const std::filesystem::path& directory)
{
    std::error_code ec;
    if (std::filesystem::is_directory(directory, ec)) {
        return true;
    }
    std::filesystem::create_directories(directory, ec);
    return !ec && std::filesystem::is_directory(directory, ec);
}

/**
 * @brief Converts a UTF-8 String carrying a path to a filesystem path.
 */
std::filesystem::path toPath(const String& text)
{
    return std::filesystem::path(std::u8string_view(text.data(), text.size()));
}

/**
 * @brief The location a library was found in: install scope, domain and owning product.
 */
struct PathLocation {
    PluginScope  scope{ PluginScope::User };
    PluginDomain domain{ PluginDomain::Shared };
    String       product_id;
};

/**
 * @brief One registration plus the canonical form of the path it points at.
 *
 * @details
 * - A policy decision asks "does this registration name the library?" once per plugin it is told about, and a list
 *   question (pluginEntries()) asks it for every entry: computing the canonical form here, once per snapshot, keeps
 *   that comparison from walking the filesystem per plugin per registration.
 * - The registration and its path travel in one object, so the two cannot drift out of step.
 */
struct PolicyRegistration {
    PluginRegistration    registration;
    std::filesystem::path normalized_path; ///< registration.path canonicalized once; empty when the file records none.
};

/**
 * @brief The inputs that decide whether a plugin may be loaded, read once per question.
 *
 * @details
 * - The registration files belong to the locations and the per-user preference to the configuration; every caller
 *   needs both, and reading either per plugin turned one directory scan into one per candidate (see
 *   collectCandidates()).
 * - refusal() applies the documented order (skip, product policy, BuiltIn, registration policy, user preference)
 *   through one function, so the list a UI shows and the decision a load takes cannot disagree.
 * - locationOf() is the one answer to "where did this library come from". The application's own roots decide first and a
 *   registration only indexes a library found elsewhere - the order a scan applies, because the own roots are scanned
 *   before any registration - so a load(), a scan and a host's isPluginEnabled(name, library) cannot classify one file
 *   differently.
 * - The allow list is not part of refusal(): "allow selects roots and pulls dependencies" is a property of the whole
 *   set, so the dependency closure applies it (see resolveLoadPlan() and the state resolver in pluginEntries()).
 */
struct PolicySnapshot {
    /// installed.d registrations, in precedence order (scope first, then product over shared), with their canonical paths.
    std::vector<PolicyRegistration> registrations;

    /// Per-user preference, or the manager's process-local list when there is no ConfigManager.
    std::vector<String> user_disabled;

    /// The same preference narrowed to this process's product; empty when the process names no product.
    std::vector<String> user_disabled_for_product;

    /// Plugin names the product denies; deny wins over every other selection.
    std::vector<String> deny;

    /// Roots the product selects; empty means every otherwise-eligible plugin is a root.
    std::vector<String> allow;

    /**
     * @brief Returns whether a registration disables the plugin for every user.
     *
     * @details
     * - Matched by name when the file records one, and by the location it points at otherwise: a hand-written
     *   registration that names a directory records no name, and an explicit load() must not resurrect a plugin an
     *   administrator disabled that way.
     * - The location comparison accepts the library itself or the directory holding it.
     *
     * @param name    Plugin name.
     * @param library Library the plugin is loaded from, or an empty path when only the name is known.
     * @return true when a registration disables the plugin for all users.
     */
    bool isPolicyDisabled(const String& name, const std::filesystem::path& library) const
    {
        const std::filesystem::path loaded = library.empty() ? std::filesystem::path{} : normalizedPath(library);
        for (const auto& entry : registrations) {
            const PluginRegistration& registration = entry.registration;
            if (registration.enabled) {
                continue;
            }
            if (!registration.name.empty() && registration.name == name) {
                return true;
            }
            if (loaded.empty() || entry.normalized_path.empty()) {
                continue;
            }
            if (entry.normalized_path == loaded || entry.normalized_path == loaded.parent_path()) {
                return true;
            }
        }
        return false;
    }

    /**
     * @brief Returns whether the product denies the plugin outright.
     *
     * @note PluginPolicy::load is deliberately not read here: it tells the boot not to load plugins at all, while a
     *       host that manages its own list (a tool, a test, the CLI's explicit load) may still call loadAll(). Deny is
     *       the per-plugin product answer.
     *
     * @param name Plugin name.
     * @return true when the name is denied.
     */
    bool isDeniedByPolicy(const String& name) const
    {
        return std::find(deny.begin(), deny.end(), name) != deny.end();
    }

    /**
     * @brief Returns whether the plugin is a policy root (subject to its dependencies).
     *
     * An empty allow list selects every plugin; a non-empty one selects the listed roots and, through the dependency
     * closure, what they need.
     *
     * @param name Plugin name.
     * @return true when the name may start a load set.
     */
    bool isAllowedRoot(const String& name) const
    {
        return allow.empty() || std::find(allow.begin(), allow.end(), name) != allow.end();
    }

    /**
     * @brief Returns the location of a library: the application's own roots first, a registration second.
     *
     * @details
     * - A library inside the application's own roots ships with the application, whatever registration also indexes it:
     *   the own roots are scanned before any registration, so this is the order a scan applies, and an explicit load()
     *   of the same file cannot reach a different answer.
     * - This product's root is a product-domain location, the shared root a shared one.
     * - A registration matches the library itself or the directory holding it, and is the authority for what the
     *   application did not ship.
     * - Anything else was named explicitly by a caller and is reported as a shared per-user plugin.
     *
     * @param library Plugin library.
     * @return The location.
     */
    PathLocation locationOf(const std::filesystem::path& library) const
    {
        const std::filesystem::path loaded = normalizedPath(library);
        if (isBuiltInPath(library)) {
            const std::filesystem::path product_root = normalizedPath(PluginManager::productPluginDirectory());
            if (!product_root.empty()) {
                const auto relative = loaded.lexically_relative(product_root);
                if (!relative.empty() && *relative.begin() != std::filesystem::path("..")) {
                    return PathLocation{ PluginScope::BuiltIn, PluginDomain::Product, PluginManager::productId() };
                }
            }
            return PathLocation{ PluginScope::BuiltIn, PluginDomain::Shared, {} };
        }

        for (const auto& entry : registrations) {
            if (entry.normalized_path.empty()) {
                continue;
            }
            if (entry.normalized_path == loaded || entry.normalized_path == loaded.parent_path()) {
                return PathLocation{ entry.registration.scope, entry.registration.domain, entry.registration.product_id };
            }
        }
        return PathLocation{ PluginScope::User, PluginDomain::Shared, {} };
    }

    /**
     * @brief Returns the first refusal, in the documented order, or None.
     *
     * @details
     * - "Ships with the application" is asked of the library itself (see locationOf()), not of the caller: each caller
     *   used to derive that flag from its own view - a scan root, the discovered entry, a registration - and those
     *   views could disagree about one file.
     *
     * @param name    Plugin name.
     * @param library Library the plugin is loaded from; empty when only the name is known.
     * @param skipped Whether the host's skip list refuses it.
     * @return The refusal; PluginRefusal::None when the plugin may be loaded.
     */
    PluginRefusal refusal(const String& name, const std::filesystem::path& library, bool skipped) const
    {
        // The host's own switch wins over everything, including what ships with the application: that is how a single
        // run (headless, safe mode) keeps a plugin out without touching the user's stored preference.
        if (skipped) {
            return PluginRefusal::SkippedByHost;
        }
        // The product decides what it ships and loads; deny always wins, and load = false selects nothing.
        if (isDeniedByPolicy(name)) {
            return PluginRefusal::DeniedByPolicy;
        }
        // What ships with the application is not the user's to disable, and neither is it subject to a registration
        // policy (the application itself decided to ship it).
        if (locationOf(library).scope == PluginScope::BuiltIn) {
            return PluginRefusal::None;
        }
        // An administrator policy is not user-togglable either.
        if (isPolicyDisabled(name, library)) {
            return PluginRefusal::DisabledByPolicy;
        }
        if (isDisabledByUser(name)) {
            return PluginRefusal::DisabledByUser;
        }
        return PluginRefusal::None;
    }

    /**
     * @brief Returns whether the user's preference disables the plugin for THIS product.
     *
     * @param name Plugin name.
     * @return true when the narrow scope names it.
     */
    bool isDisabledForThisProduct(const String& name) const
    {
        return std::find(user_disabled_for_product.begin(), user_disabled_for_product.end(), name) != user_disabled_for_product.end();
    }

    /**
     * @brief Returns whether the user's preference disables the plugin in this process at all.
     *
     * @details
     * - The union of the two scopes: "not for this product" and "not for any product" both mean "do not load it here".
     * - The union only narrows. A plugin the every-product key names cannot be re-enabled for one product, because that
     *   would need an enabled-override record and a precedence rule between the two keys; no consumer asks for it
     *   (`appfw-plugin-system.md` 2.6).
     *
     * @param name Plugin name.
     * @return true when either scope names it.
     */
    bool isDisabledByUser(const String& name) const
    {
        return std::find(user_disabled.begin(), user_disabled.end(), name) != user_disabled.end() || isDisabledForThisProduct(name);
    }

    /**
     * @brief Applies the decision order to one name.
     *
     * @param name    Plugin name.
     * @param library Library the plugin is loaded from; empty when only the name is known.
     * @param skipped Whether the host's skip list refuses it.
     * @return true if the plugin may be loaded.
     */
    bool allows(const String& name, const std::filesystem::path& library, bool skipped) const
    {
        return refusal(name, library, skipped) == PluginRefusal::None;
    }
};

/**
 * @brief Reads the policy snapshot for one question.
 *
 * @param registrations    installed.d registrations, in precedence order.
 * @param fallback         Process-local preference for every product, used when no host ConfigManager exists.
 * @param product_fallback Process-local preference for this product, same condition.
 * @return The snapshot.
 */
PolicySnapshot readPolicy(const std::vector<PluginRegistration>& registrations,
                          const std::vector<String>&             fallback,
                          const std::vector<String>&             product_fallback)
{
    PolicySnapshot policy;
    policy.registrations.reserve(registrations.size());
    for (const auto& registration : registrations) {
        // Canonicalized where the snapshot is taken: the comparison below is asked once per plugin, and a list question
        // asks it for every entry (see PluginManager::pluginEntries()).
        policy.registrations.push_back(
            PolicyRegistration{ registration, registration.path.empty() ? std::filesystem::path{} : normalizedPath(toPath(registration.path)) });
    }
    policy.user_disabled = disabledNames(fallback);
    policy.user_disabled_for_product = productDisabledNames(product_fallback);

    // The product's selection is a layer of its own (AppConfig::plugins): deny always wins, and allow names the roots
    // whose dependencies are pulled in. PluginPolicy::load is not read here - it tells the boot not to load plugins at
    // all, which is a startup decision, not a per-plugin one.
    if (const Application* app = Application::current(); app != nullptr) {
        const PluginPolicy& selection = app->pluginPolicy();
        policy.allow                  = selection.allow;
        policy.deny                   = selection.deny;
    }
    return policy;
}

/**
 * @brief Writes a registration file, replacing it atomically.
 *
 * A temporary file is written next to the target and renamed over it, so a
 * concurrent reader (or another installer) never sees a half-written file.
 *
 * @param target       Registration file to write.
 * @param registration Registration to store.
 * @return true on success.
 */
bool writeRegistrationFile(const std::filesystem::path& target, const PluginRegistration& registration)
{
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);

    std::filesystem::path temporary = target;
    temporary += ".tmp";

    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) {
            VN_LOGW("Cannot write the plugin registration '{}'", toUtf8(temporary));
            return false;
        }
        stream << "# Vine plugin registration; written by PluginManager::installPlugin().\n";
        stream << "path = " << toUtf8View(registration.path) << "\n";
        if (!registration.name.empty()) {
            stream << "name = " << toUtf8View(registration.name) << "\n";
        }
        if (!registration.uuid.isNull()) {
            stream << "uuid = " << toUtf8View(registration.uuid.toString()) << "\n";
        }
        if (!registration.enabled) {
            stream << "enabled = false\n";
        }
    }

    std::filesystem::rename(temporary, target, ec);
    if (ec) {
        std::filesystem::remove(temporary, ec);
        VN_LOGW("Cannot create the plugin registration '{}'", toUtf8(target));
        return false;
    }
    return true;
}

/**
 * @brief Returns whether a platform would read a name as a legacy device instead of a file.
 *
 * @details
 * - Windows reserves CON, PRN, AUX, NUL, COM1-COM9 and LPT1-LPT9 with every extension, so "CON.plugin" cannot be
 *   created either: one id would name the bundle directory and the registration file, and both would fail on one
 *   platform while working on the other.
 * - Only the part before the first '.' is compared, case-insensitively, because that is what Windows reads as the
 *   device name.
 *
 * @param id Registration id candidate.
 * @return true when a platform would read the id as a device.
 */
bool isReservedFileName(const String& id)
{
    std::string base;
    for (auto it = id.cbegin(); it != id.cend() && base.size() < 16; ++it) {
        const auto c = static_cast<unsigned>(*it);
        if (c == u8'.') {
            break;
        }
        base.push_back(static_cast<char>(c >= u8'A' && c <= u8'Z' ? c - u8'A' + u8'a' : c));
    }
    static constexpr std::string_view kDeviceNames[] = { "con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5",
                                                         "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5",
                                                         "lpt6", "lpt7", "lpt8", "lpt9" };
    return std::find(std::begin(kDeviceNames), std::end(kDeviceNames), base) != std::end(kDeviceNames);
}

/**
 * @brief Returns whether a registration id can be used as a file and directory name on every supported platform.
 *
 * The id becomes installed.d/<id>.plugin and the bundle directory <id>, so it must not be able to leave the registration
 * directory: path separators, the reserved names "." and ".." and control characters are rejected. ':' is rejected
 * because Windows reads it as a drive or stream separator, a trailing '.' or space because Windows strips it (so the id
 * would name a different bundle than the one written), and a device name through isReservedFileName(). Everything else
 * is kept, UTF-8 included, because the file is opened through the wide-character API on Windows. An id that fails here
 * is not an error the user has to see: installPlugin() falls back to the module's stem.
 *
 * @param id Registration id candidate.
 * @return true if the id is usable as a file and directory name.
 */
bool isUsableRegistrationId(const String& id)
{
    if (id.empty() || id == u8"." || id == u8"..") {
        return false;
    }
    unsigned last = 0;
    for (auto it = id.cbegin(); it != id.cend(); ++it) {
        const auto c = static_cast<unsigned>(*it);
        if (c == '/' || c == '\\' || c == ':' || c < 0x20) {
            return false;
        }
        last = c;
    }
    // Windows strips a trailing '.' or space, so "name." would name a different bundle than the one written.
    if (last == u8'.' || last == u8' ') {
        return false;
    }
    // An install derives <id>.installing and <id>.previous beside the bundle; an id that ends with such a suffix would
    // share a path with another plugin's bundle (see kInstallingSuffix).
    const std::string name = id.as_std_str();
    if (name.ends_with(kInstallingSuffix) || name.ends_with(kPreviousSuffix)) {
        return false;
    }
    return !isReservedFileName(id);
}

/**
 * @brief Returns whether a plugin declares the given plugin as a dependency.
 */
bool dependsOn(const PluginEntry& entry, const String& name)
{
    const auto& deps = entry.info.dependencies;
    return std::find(deps.begin(), deps.end(), name) != deps.end();
}

/**
 * @brief Returns the platform plugin library file extension.
 */
std::filesystem::path pluginExtension()
{
#if defined(_WIN32)
    return ".dll";
#elif defined(__APPLE__)
    return ".dylib";
#else
    return ".so";
#endif
}

/**
 * @brief Builds the refusal text for a module that declares another ABI revision.
 *
 * @details
 * - One wording for both readers of that fact: the mapped module (queryLibrary) and the module's metadata blob, which
 *   is read without mapping it. A reader must not have to tell which path produced the line.
 *
 * @param library           Module file the revision came from.
 * @param declared          ABI revision the module reports.
 * @param framework_version Framework version the module was built with; may be empty.
 * @return The refusal text, naming both sides and the fix.
 */
String pluginAbiMismatchText(const std::filesystem::path& library, std::uint32_t declared, const String& framework_version)
{
    const bool newer = declared > VN_APPFW_PLUGIN_ABI_VERSION;
    return String::fromUtf8("Plugin library '" + toUtf8(library) + "' declares ABI revision " + std::to_string(declared) + " (built with framework " +
                            (framework_version.empty() ? std::string("unknown") : toUtf8(framework_version)) + "), which is " +
                            (newer ? "newer" : "older") + " than this host's " + std::to_string(VN_APPFW_PLUGIN_ABI_VERSION) + " (framework " VN_APPFW_VERSION
                            "). Rebuild the plugin against this framework.");
}

/**
 * @brief Returns this host's release version as UTF-8 text.
 *
 * @details
 * - VN_APPFW_VERSION reaches the build as a narrow literal (PROJECT_VERSION) while every metadata value is UTF-8 code
 *   units; the bytes are handed over unchanged, which is safe because the literal is ASCII by construction.
 *
 * @return VN_APPFW_VERSION.
 */
std::u8string_view hostFrameworkVersion() noexcept
{
    return std::u8string_view(reinterpret_cast<const char8_t*>(VN_APPFW_VERSION), sizeof(VN_APPFW_VERSION) - 1);
}

/**
 * @brief Returns why this host cannot run a plugin that declares @p required_text as its minimum framework version.
 *
 * @details
 * - One wording for both readers of the fact: the mapped module (queryLibrary) and the module's metadata blob, which
 *   is read without mapping it. A listing must not have to tell which path produced the line.
 * - An empty or unreadable floor is refused: the plugin states nothing this host can honour, and running it anyway is
 *   exactly the silent mismatch the field exists to prevent.
 * - The host's answer is VN_APPFW_VERSION. A build that never defined it (an include without the target, value
 *   "unknown") cannot compare; that is warned about once and the plugin is admitted, because refusing every plugin
 *   would be the worse failure.
 *
 * @param library       Module file the floor came from, named in the refusal.
 * @param required_text Framework floor the plugin declares (PluginInfo::min_framework_version).
 * @return The refusal text, or an empty string when the plugin may run on this host.
 */
String pluginFrameworkRefusal(const std::filesystem::path& library, const String& required_text)
{
    const std::optional<detail::FrameworkVersion> required = detail::parseFrameworkVersion(required_text.std_u8str_view());
    if (!required.has_value()) {
        return String::fromUtf8("Plugin library '" + toUtf8(library) + "' declares no readable minimum framework version ('" + toUtf8(required_text) +
                                "'); a plugin must state the framework release it needs (MAJOR.MINOR.PATCH).");
    }

    const std::optional<detail::FrameworkVersion> available = detail::parseFrameworkVersion(hostFrameworkVersion());
    if (!available.has_value()) {
        // A header used without the target's compile definition leaves VN_APPFW_VERSION as "unknown"; the floor
        // cannot be compared then, and admitting the plugin is the lesser failure. Say it once, not per plugin.
        static bool warned = false;
        if (!warned) {
            warned = true;
            VN_LOGW("Cannot enforce plugin minimum framework versions: this host's VN_APPFW_VERSION ('" VN_APPFW_VERSION
                    "') is not a MAJOR.MINOR.PATCH version");
        }
        return {};
    }

    if (!std::is_lt(detail::compareFrameworkVersions(*available, *required))) {
        return {};
    }
    return String::fromUtf8("Plugin library '" + toUtf8(library) + "' requires framework " + toUtf8(required_text) +
                            " or newer, but this host provides " VN_APPFW_VERSION
                            ". Upgrade the host, or rebuild the plugin with the older floor it can actually run on.");
}

/**
 * @brief Bytes read from one module at most while looking for its metadata blob.
 *
 * A plugin module is a few hundred kilobytes; the limit is the difference between "read the file" and "read whatever
 * somebody named as a plugin".
 */
constexpr std::uintmax_t kMaxPluginModuleBytes = 64u * 1024u * 1024u;

/**
 * @brief Reads a module's metadata blob without mapping the module.
 *
 * @details
 * - This is the discovery-time counterpart of queryLibrary(): it answers the same facts (the ABI revision, the
 *   framework version and PluginInfo) from the file, so no static initializer runs for a plugin that is only being
 *   listed, disabled or refused.
 * - `std::nullopt` means "this module carries no readable blob" - an older or third-party build, a stripped or packed
 *   module, an unreadable file, or a file too large to be a plugin. The caller then discovers it by loading it, which
 *   is what this code did before blobs existed.
 * - A blob whose ABI revision differs is still returned: the caller reports the mismatch, which is exactly the case
 *   that must not touch the module.
 *
 * @param library Module file.
 * @return The decoded blob, or `std::nullopt` when the file has none.
 */
std::optional<PluginInfoBlob> readPluginInfoBlob(const std::filesystem::path& library)
{
    std::error_code       ec;
    const std::uintmax_t size = std::filesystem::file_size(library, ec);
    if (ec || size == 0 || size > kMaxPluginModuleBytes) {
        return std::nullopt;
    }

    std::ifstream stream(library, std::ios::binary);
    if (!stream) {
        return std::nullopt;
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!stream) {
        return std::nullopt;
    }

    const auto blob = findPluginInfoBlob(std::span<const std::byte>(bytes.data(), bytes.size()));
    if (!blob.has_value()) {
        return std::nullopt;
    }
    return parsePluginInfoBlob(*blob);
}

/**
 * @brief A plugin library that was loaded and vetted for this host.
 *
 * The library stays mapped for the process lifetime (see DynamicLibraryLoader), so
 * loading one before any decision to install or load it has no lifetime consequence.
 */
struct QueriedLibrary {
    vn::runtime::DynamicLibrary* lib{};
    const PluginInfo*            info{};
    String                       framework_version; // Version the library reported as built with.
    String                       rejection;         // Non-empty: why this host refuses the library.

    /**
     * @brief true when the host may read the plugin's metadata.
     */
    bool isUsable() const noexcept
    {
        return lib != nullptr && info != nullptr;
    }
};

/**
 * @brief Loads a plugin library, checks its ABI handshake and reads its metadata.
 *
 * The single place that knows how a Vine plugin is recognized, and the only place
 * that decides whether the metadata may be read at all: the handshake comes first,
 * because PluginInfo is a struct whose layout follows the SDK and misreading it is
 * silent. A file that is not a Vine plugin yields an unusable result without a
 * message (it is skipped like any unrelated library); a library that *looks* like a
 * plugin but cannot be trusted yields a rejection explaining why, with the versions
 * both sides speak, so the fix (rebuild the plugin) is obvious from the log.
 *
 * @param library Plugin library file.
 * @return The library handle, its metadata and the rejection, if any.
 */
QueriedLibrary queryLibrary(const std::filesystem::path& library)
{
    QueriedLibrary result;

    // The plugin's own files live in <module dir>/<stem>/ (appfw-plugin-system.md 2.6 / F10): ELF reaches them through
    // the module's RPATH ($ORIGIN/<stem>, written by vn_add_plugin), Windows through the directory registered here,
    // because LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR only covers the module's own directory. Registering it is cheap and
    // idempotent on POSIX (the loader only records it); the private directory may not exist at all.
    {
        const std::filesystem::path private_dir = library.parent_path() / library.stem();
        std::error_code             exists_ec;
        if (std::filesystem::is_directory(private_dir, exists_ec)) {
            vn::runtime::DynamicLibraryLoader::instance().addDependencyPath(String(private_dir.u8string()));
        }
    }

    result.lib = vn::runtime::DynamicLibraryLoader::instance().load(String(library.u8string()));
    if (result.lib == nullptr) {
        return result; // not loadable at all: not a plugin location the host can use
    }

    using AbiFn               = const PluginAbi*();
    const auto       abi      = result.lib->resolveSymbol<AbiFn*>(u8"vinePluginAbi");
    const PluginAbi* declared = abi != nullptr ? abi() : nullptr;
    if (declared == nullptr) {
        result.rejection = String::fromUtf8("Plugin library '" + toUtf8(library) +
                                            "' declares no ABI handshake (vinePluginAbi), so it was built against a framework "
                                            "older than this one. Rebuild the plugin against this framework.");
        return result;
    }
    if (!PluginManager::isPluginAbiCompatible(*declared)) {
        result.rejection = pluginAbiMismatchText(library,
                                                 declared->abi_version,
                                                 declared->framework_version != nullptr ? String::fromUtf8(declared->framework_version) : String{});
        return result;
    }
    result.framework_version = declared->framework_version != nullptr ? String::fromUtf8(declared->framework_version) : String{};

    using QueryFn    = const PluginInfo*();
    const auto query = result.lib->resolveSymbol<QueryFn*>(u8"vinePluginQuery");
    if (query == nullptr) {
        result.lib = nullptr; // Not a Vine plugin: no metadata to report, no complaint either.
        return result;
    }
    result.info = query();
    if (result.info != nullptr && result.info->name == String::fromUtf8(kFrameworkContext)) {
        result.rejection =
            String::fromUtf8("Plugin library '" + toUtf8(library) + "' uses the reserved translation context 'appfw'. Choose a unique plugin id.");
        result.info = nullptr;
    }
    if (result.info != nullptr) {
        result.rejection = pluginFrameworkRefusal(library, result.info->min_framework_version);
        if (!result.rejection.empty()) {
            result.info = nullptr; // The metadata is readable; this host just does not provide the release it needs.
        }
    }
    return result;
}

/**
 * @brief Explains why a library that was expected to be a Vine plugin cannot be used.
 *
 * @details
 * - The host's own refusal wins (an ABI mismatch, an unreadable release floor, a reserved translation context): it
 *   already names the versions and the fix.
 * - A library the host does not refuse either failed to map or mapped without answering vinePluginQuery(). The
 *   loader keeps the platform's reason for a failed load (a missing dependency names itself), which is what a
 *   reader needs; @p fallback only covers a module that loaded but answered nothing.
 *
 * @param queried  Query result for the library.
 * @param fallback Text placed when neither the host nor the loader has a reason; should name the library.
 * @return The text to record and log.
 */
String unusableLibraryDetail(const QueriedLibrary& queried, const String& fallback)
{
    if (!queried.rejection.empty()) {
        return queried.rejection;
    }
    const String& loader_error = vn::runtime::DynamicLibraryLoader::instance().lastError();
    return loader_error.empty() ? fallback : loader_error;
}

/**
 * @brief Returns the plugin libraries provided by one location.
 *
 * The location may be a library file or a directory, in which case it is scanned
 * one level deep (a per-plugin subdirectory layout is not supported yet). The
 * result is sorted so that the scan order - and therefore which copy of a plugin
 * is discovered first - does not depend on the filesystem iteration order.
 *
 * @param location Library file or directory to scan.
 * @return The library files, in a deterministic order.
 */
std::vector<std::filesystem::path> pluginLibrariesIn(const std::filesystem::path& location)
{
    std::vector<std::filesystem::path> libraries;
    std::error_code                    ec;

    if (std::filesystem::is_regular_file(location, ec)) {
        if (location.extension() == pluginExtension()) {
            libraries.push_back(location);
        }
        return libraries;
    }
    if (!std::filesystem::is_directory(location, ec)) {
        return libraries;
    }

    for (const auto& entry : std::filesystem::directory_iterator(location, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == pluginExtension()) {
            libraries.push_back(entry.path());
        }
    }
    std::sort(libraries.begin(), libraries.end());
    return libraries;
}

/**
 * @brief Returns whether @p given names a file the caller pointed at, rather than a plugin name.
 */
bool isLibraryPath(const std::filesystem::path& given)
{
    std::error_code ec;
    return given.has_extension() && std::filesystem::exists(given, ec);
}

/**
 * @brief RAII: keeps a flag set for the duration of an operation.
 *
 * loadAll() uses it to refuse re-entrant calls: a plugin that calls back into the
 * manager from its own lifecycle would interleave with the local batch of
 * instances the outer call is creating, which its rollback path cannot untangle.
 */
class ScopedFlag {
  public:
    /**
     * @brief Sets the flag; it is cleared when the scope ends.
     *
     * @param flag Flag to hold for the object's lifetime.
     */
    explicit ScopedFlag(bool& flag)
      : flag_(flag)
    {
        flag_ = true;
    }

    ~ScopedFlag()
    {
        flag_ = false;
    }

    ScopedFlag(const ScopedFlag&)            = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;

  private:
    bool& flag_;
};

/**
 * @brief A loaded plugin, its instance, the library it came from and the catalog installed for it.
 *
 * The location class and the framework version travel with the entry: they are facts about where the library came
 * from, and pluginEntries() reports a loaded plugin even after a scan stopped listing its location.
 */
struct LoadedPlugin {
    String                name;
    rptr<Plugin>       plugin;
    std::filesystem::path path;    ///< Library file the plugin was loaded from.
    PluginScope           scope;   ///< Location class the library came from.
    PluginDomain          domain;  ///< Discovery root the library came from.
    String                product_id; ///< Product owning the root; empty for Shared.
    String                framework_version; ///< Framework version the library was built with (see PluginAbi).
    TranslationCatalog    catalog; ///< Released before unload() runs, and with the entry when a load fails (R3).
};

/**
 * @brief A discovered plugin library whose metadata has been queried.
 *
 * The instance is not created yet; only the library is loaded so that
 * vinePluginQuery() can be resolved for dependency resolution.
 */
struct Candidate {
    std::filesystem::path        path;
    vn::runtime::DynamicLibrary* lib{};          ///< The module, once it is mapped; null while only its blob is known.
    const PluginInfo*            library_info{}; ///< The module's own metadata; set together with `lib`.
    std::optional<PluginInfo>    blob_info{};    ///< Metadata read from the module file, without mapping the module.
    PluginScope                  scope;          ///< Location class it was found in.
    PluginDomain                 domain;         ///< Discovery root it was found under.
    String                       product_id;     ///< Product owning the root; empty for Shared.
    String                       framework_version; ///< Framework version the library or its blob reports.

    /**
     * @brief The metadata this candidate is known by: the module's once it is mapped, the blob's until then.
     */
    const PluginInfo& info() const noexcept
    {
        return library_info != nullptr ? *library_info : *blob_info;
    }
};

/**
 * @brief Runs the unload lifecycle of one plugin, swallowing and logging exceptions.
 *
 * @param loaded Plugin entry; its catalog is released first and its instance is ignored when nullptr.
 * @return true if unload() completed without throwing.
 */
bool unloadOnePlugin(LoadedPlugin& loaded)
{
    // The plugin's translations go away with it: a catalog left installed would keep translating strings of a module
    // that is no longer running, and R3 says one plugin's catalog must not outlive its code.
    loaded.catalog = {};

    Plugin* plugin = loaded.plugin;
    if (plugin == nullptr) {
        return true;
    }

    Application*           app = Application::current();
    RegistrationOwnerScope owner_scope(app ? app->commandManager() : nullptr, loaded.name);
    PluginLoadContext      context(app, loaded.name);
    try {
        plugin->unload(&context);
        return true;
    }
    catch (const std::exception& e) {
        VN_LOGE("Plugin '{}' threw while unloading: {}", toUtf8(loaded.name), e.what());
    }
    catch (...) {
        VN_LOGE("Plugin '{}' threw an unknown exception while unloading", toUtf8(loaded.name));
    }
    return false;
}

/**
 * @brief Unloads a batch of plugins, newest first, so a dependent goes before its dependency.
 *
 * @param loaded Plugins created by a failed loadAll(); emptied on return.
 * @return true if every unload() completed without throwing.
 */
bool unloadLoadedPlugins(std::vector<LoadedPlugin>& loaded)
{
    bool ok = true;
    while (!loaded.empty()) {
        LoadedPlugin plugin = std::move(loaded.back());
        loaded.pop_back();
        if (unloadOnePlugin(plugin)) {
            VN_LOGI("Plugin '{}' unloaded after a failed load", toUtf8(plugin.name));
        }
        else {
            ok = false;
        }
    }
    return ok;
}

} // namespace

struct PluginManager::Impl {
    /// Loaded plugins, in load order (dependencies before their dependents).
    std::vector<LoadedPlugin> plugins;

    /// Discovered plugins, in precedence order of the last loadAll()/load()/rescan(); not all loaded.
    ///
    /// The first entry for a name is the winner; a lower-precedence copy follows it as PluginState::Shadowed.
    std::vector<PluginEntry> discovered;

    /// Libraries that cannot be used (PluginState::Unavailable); they claim no plugin name.
    std::vector<PluginEntry> unavailable;

    /// Disabled plugin names, used only when no host config manager exists.
    std::vector<String> disabled_fallback;

    /// Disabled plugin names for this product, same condition.
    std::vector<String> product_disabled_fallback;

    /// Set while loadAll() runs, so a nested call from a plugin lifecycle callback
    /// is refused instead of interleaving with the batch being created.
    bool loading{ false };

    /// Why the most recent load pass could not load a required plugin; cleared at its start.
    String required_failure;
};

PluginManager::PluginManager()
  : d(new Impl())
{}

PluginManager::~PluginManager() = default;

void PluginManager::setBuiltInPluginDirectory(const std::filesystem::path& dir)
{
    builtInPluginDirectoryStorage() = dir;
}

std::filesystem::path PluginManager::builtInPluginDirectory()
{
    return builtInPluginDirectoryStorage();
}

void PluginManager::setProductId(const String& product_id)
{
    productIdStorage() = product_id;
}

const String& PluginManager::productId()
{
    return productIdStorage();
}

std::filesystem::path PluginManager::productPluginDirectory()
{
    const String& id = productIdStorage();
    if (id.empty()) {
        return {};
    }
    // One level below the shared root: the location IS the domain, so a product plugin needs no app list in its
    // metadata and cannot be discovered by another product.
    return builtInPluginDirectory() / std::filesystem::path(id.as_std_str());
}

void PluginManager::setSkipList(const std::vector<String>& names)
{
    skipListStorage() = names;
}

const std::vector<String>& PluginManager::skipList()
{
    return skipListStorage();
}

void PluginManager::addToSkipList(String name)
{
    skipListStorage().push_back(std::move(name));
}

void PluginManager::removeFromSkipList(const String& name)
{
    auto& list = skipListStorage();
    list.erase(std::remove(list.begin(), list.end(), name), list.end());
}

bool PluginManager::isSkipped(const String& name)
{
    const auto& list = skipListStorage();
    return std::find(list.begin(), list.end(), name) != list.end();
}

const String& PluginManager::disabledConfigKey()
{
    static const String kKey{ u8"plugins.disabled" };
    return kKey;
}

String PluginManager::productDisabledConfigKey(const String& product_id)
{
    if (product_id.empty()) {
        return {};
    }
    return String(u8"plugins.disabled.") + product_id;
}

bool PluginManager::isPluginAbiCompatible(const PluginAbi& abi) noexcept
{
    // One rule, one place: anything else would let a path read a layout it was not told it may read. The framework
    // version reported by the library is the one it was BUILT with, not the one it NEEDS - that floor is
    // PluginInfo::min_framework_version, asked where the metadata is read (queryLibrary() and the blob path), because
    // two builds of one revision are layout-compatible while one can still require a newer release.
    return abi.abi_version == VN_APPFW_PLUGIN_ABI_VERSION;
}

rptr<Plugin> PluginManager::load(const String& name_or_path)
{
    // A path names a file and is taken as given. A name is answered by discovery - the sources and precedence a load
    // pass applies (this product's root before the shared one, the application's own roots before any registration) -
    // so load("x") runs the copy loadAll() would run. Probing one directory made the explicit door disagree with the
    // batch door whenever the name lived in the product root or came from a registration.
    std::filesystem::path path;
    const std::filesystem::path given = toPath(name_or_path);
    if (isLibraryPath(given)) {
        path = given;
    }
    else {
        path = discoverLibrary(name_or_path);
        if (path.empty()) {
            VN_LOGW("No plugin location provides a usable plugin named '{}'", toUtf8(name_or_path));
            return nullptr;
        }
    }

    // Step 1 and 2: load the plugin library (cached by the shared loader), check its
    // ABI handshake and ask it for its metadata.
    const QueriedLibrary queried = queryLibrary(path);
    if (!queried.rejection.empty()) {
        VN_LOGW("{}", toUtf8(queried.rejection));
        return nullptr;
    }
    if (!queried.isUsable()) {
        return nullptr;
    }
    const PluginInfo* info = queried.info;

    // One policy snapshot per load: it answers both questions - which location the library belongs to, and whether
    // this host may run it at all.
    const PolicySnapshot policy   = readPolicy(pluginRegistrations(), d->disabled_fallback, d->product_disabled_fallback);
    const PathLocation  location = policy.locationOf(path);

    // The metadata of a plugin that is not loaded is still reported, so a
    // disabled or skipped plugin stays visible in the plugin list.
    rememberDiscovered(d->discovered, *info, path, location.scope, location.domain, location.product_id, queried.framework_version, false);

    // Reuse an already-loaded plugin with the same name.
    for (const auto& lp : d->plugins) {
        if (lp.name == info->name) {
            return lp.plugin;
        }
    }

    // A disabled plugin, or one the host skips, is never instantiated, not even
    // when its library is named explicitly: the decision applies to every load. The
    // discovery above happened first, so the plugin stays visible in
    // pluginEntries() together with the reason it was refused. The path travels with the question, because a
    // directory registration disables a plugin without naming it.
    const bool          skipped = isSkipped(info->name);
    const PluginRefusal refusal = policy.refusal(info->name, path, skipped);
    if (refusal != PluginRefusal::None) {
        logRefusal(info->name, refusal);
        return nullptr;
    }

    // Unlike loadAll(), an explicit load does not resolve dependencies: load the
    // plugin anyway, but say so, because it may assume its dependencies are
    // already initialized.
    for (const auto& dep : info->dependencies) {
        const bool dep_loaded = std::any_of(d->plugins.begin(), d->plugins.end(), [&dep](const LoadedPlugin& lp) { return lp.name == dep; });
        if (!dep_loaded) {
            VN_LOGW("Plugin '{}' declares dependency '{}', which is not loaded", toUtf8(info->name), toUtf8(dep));
        }
    }

    // Step 3: create the DLL-global plugin instance and run its lifecycle. The
    // whole block is guarded: a plugin that throws, or that returns no instance,
    // must not be left half-initialized, because a plugin library can be created
    // only once per process and a retry would reuse that same instance. The
    // instance itself belongs to the library (it is never destroyed), so the only
    // way back to a consistent state is running the unload lifecycle.
    using CreateFn    = Plugin*();
    const auto create = queried.lib->resolveSymbol<CreateFn*>(u8"vinePluginCreate");
    if (!create) {
        return nullptr;
    }

    // The catalog is installed before any of the plugin's own code runs (create(), the command table, the lifecycle):
    // this is the point where the module is in memory - so its embedded resources are registered - and where we
    // already know its id. No directory is scanned: the id is the file-name prefix. The entry below owns it, so a load
    // that stops before the entry exists installs nothing that survives.
    const Application* const application  = Application::current();
    const String             language_tag = application != nullptr ? application->dptr()->language_tag : String();
    TranslationCatalog       catalog      = TranslationCatalog::forModule(info->name, language_tag, path);

    LoadedPlugin loaded{
        info->name, nullptr, path, location.scope, location.domain, location.product_id, queried.framework_version, std::move(catalog)
    };
    rptr<Plugin> plugin = nullptr;
    try {
        // A plugin whose construction throws is a failed load, not an exception escaping load(): the catalog goes away
        // with the entry, and the caller sees the same nullptr an unusable library produces.
        plugin        = create();
        loaded.plugin = plugin;
        if (plugin == nullptr) {
            return nullptr;
        }

        // The query entry (from VN_DECLARE_PLUGIN) is the single metadata source.
        plugin->setInfo(*info);

        // Register the plugin's commands (VN_DECLARE_COMMAND) inside its own module:
        // the DLL exports vinePluginRegisterCommands, which runs in the plugin's
        // code and flushes its per-module queue into the CommandManager. The scope
        // closes before anything can suspend, which is what the attribution rule
        // requires (see PluginLoadContext::registerCommand()).
        using RegisterFn              = void(CommandManager*);
        const auto      register_cmds = queried.lib->resolveSymbol<RegisterFn*>(u8"vinePluginRegisterCommands");
        Application*    app           = Application::current();
        CommandManager* cm            = app ? app->commandManager() : nullptr;
        {
            RegistrationOwnerScope owner_scope(cm, info->name);
            if (register_cmds) {
                register_cmds(cm);
            }
        }

        // Three-phase lifecycle, aligned with loadAll(): preLoad(), then load(),
        // then postLoad() for cross-plugin wiring. The hooks are coroutines, and this is the synchronous door: it
        // drives each of them to completion on this thread, delivering what they post to the application thread
        // (MainThreadDispatcher::runToCompletion(), over vn::async::runToCompletion()) so a plugin that runs its
        // heavy half on the pool still loads here. This door does not turn the event loop otherwise - loadAllAsync()
        // is the one the boot uses.
        //
        // No registration owner is held across a hook: this door pumps, so a callable delivered in that window would
        // inherit the plugin's name. A hook that registers a command does so through
        // PluginLoadContext::registerCommand(), which tags that one call.
        PluginLoadContext context(app, info->name);
        // Each hook runs inside this boot's environment: the hook reads the same stop token with
        // `co_await async::currentStopToken()`, so the framework neither passes it as a parameter nor makes the hook
        // reach for the process-wide reporting door.
        static_cast<void>(MainThreadDispatcher::runToCompletion(async::withEnvironmentToken(context.stopToken(), plugin->preLoad(&context))));
        static_cast<void>(MainThreadDispatcher::runToCompletion(async::withEnvironmentToken(context.stopToken(), plugin->load(&context))));
        static_cast<void>(MainThreadDispatcher::runToCompletion(async::withEnvironmentToken(context.stopToken(), plugin->postLoad(&context))));
    }
    catch (const std::exception& e) {
        VN_LOGE("Plugin '{}' threw while loading: {}", toUtf8(info->name), e.what());
        unloadOnePlugin(loaded);
        return nullptr;
    }
    catch (...) {
        VN_LOGE("Plugin '{}' threw an unknown exception while loading", toUtf8(info->name));
        unloadOnePlugin(loaded);
        return nullptr;
    }

    d->plugins.push_back(std::move(loaded));
    VN_LOGI("Plugin '{}' loaded from '{}'", toUtf8(info->name), toUtf8(path));
    return plugin;
}

namespace
{

/**
 * @brief The one sentence a required plugin's load failure is reported with: which plugin, and why.
 *
 * @param name    Plugin name (the library stem when no metadata was readable); empty for a failure of the batch as
 *                a whole, which names no single plugin.
 * @param detail  What went wrong.
 * @param builtin true when the plugin ships with the application (PluginScope::BuiltIn).
 * @return "Built-in plugin '<name>' could not be loaded: <detail>", or the same with "Plugin"; an empty name answers
 *         "The application's plugins could not be loaded: <detail>".
 */
String pluginFailureText(const String& name, const String& detail, bool builtin)
{
    std::string text;
    if (name.empty()) {
        text = "The application's plugins could not be loaded: ";
    }
    else {
        text = builtin ? "Built-in plugin '" : "Plugin '";
        text += toUtf8(name);
        text += "' could not be loaded: ";
    }
    text += toUtf8(detail);
    return String::fromUtf8(text);
}

/**
 * @brief A plugin the application requires that could not be loaded.
 *
 * @details
 * - "Required" is the batch rule: a plugin ships with the application (`PluginScope::BuiltIn`), or a required plugin
 *   declares it as a dependency. The required batch is one unit of failure: when any of it cannot be loaded the
 *   application's boot fails, unlike an installed plugin, whose failure is a warning.
 */
struct RequiredFailure {
    String plugin;          // Plugin name, or the library stem when its metadata could not be read.
    String detail;          // Why it could not be loaded.
    bool   builtin{ true }; // true when the plugin ships with the application; false for an installed dependency.
};

/**
 * @brief What one load pass may load, whether the plan covers everything it found, and whether a required plugin is
 *        left out.
 */
struct LoadPlan {
    std::vector<Candidate*>        planned;          // In dependency order; points into the pass's candidate list.
    bool                           complete{ true }; // false: something was left out (its reason is already logged).
    std::optional<RequiredFailure> required_failure; // Set when a built-in plugin is left out for an unsatisfied dependency.
};

/**
 * @brief Finds the plugins a load pass may load: every configured location, scanned and filtered.
 *
 * Step 1 and 2 of a load (see loadAllAsync()): the install scope comes first and the domain second - the
 * application's own roots (this product's, then the shared one), then the per-user registrations and finally the
 * machine-wide ones, each root ordered product before shared - so the first location that provides a name wins and an
 * application-provided plugin is never overridden. Every library that answers the ABI handshake is remembered in
 * @p discovered - loadable or not, because a UI reports the disabled ones too - a lower-precedence copy is recorded as
 * Shadowed, and every library that cannot be used is recorded in @p unavailable. The loadable ones come back as
 * candidates.
 *
 * @param policy          Policy snapshot of this pass: registrations and the per-user preference, read once.
 * @param discovered      Discovery list; it is cleared and refilled here.
 * @param unavailable     Unusable libraries; cleared and refilled here; the load pass reads a built-in entry as a
 *                        required failure.
 * @param loaded          Plugins already loaded; they are no candidates again.
 * @return The candidates, in precedence order.
 */
std::vector<Candidate> collectCandidates(const PolicySnapshot&             policy,
                                         std::vector<PluginEntry>&        discovered,
                                         std::vector<PluginEntry>&        unavailable,
                                         const std::vector<LoadedPlugin>& loaded)
{
    discovered.clear();
    unavailable.clear();

    // Step 1: the library files of every configured location.
    struct Source {
        std::filesystem::path     path;
        const PluginRegistration* registration{}; ///< the file this source came from; null for the application's roots.
    };

    std::vector<Source> sources;

    // The application's own roots: this product's first, then the shared one. The same order the registration roots
    // use - install scope first, domain second - so "product over shared within a scope" holds for BuiltIn too.
    if (!PluginManager::productId().empty()) {
        sources.push_back(Source{ PluginManager::productPluginDirectory(), nullptr });
    }
    sources.push_back(Source{ PluginManager::builtInPluginDirectory(), nullptr });

    // Registrations are read on every scan, so installing or removing a plugin (or editing a
    // registration file by hand) only needs a restart - or a PluginManager::rescan().
    for (const auto& entry : policy.registrations) {
        const PluginRegistration& registration = entry.registration;
        if (!registration.enabled) {
            VN_LOGI("Plugin registration '{}' disables its plugin for all users", toUtf8(registration.id));
        }
        sources.push_back(Source{ toPath(registration.path), &registration });
    }

    // Step 2: the metadata of every unfiltered, valid Vine plugin. No instance is created yet.
    std::vector<Candidate> candidates;
    for (const auto& source : sources) {
        const auto found = pluginLibrariesIn(source.path);
        if (found.empty()) {
            if (source.registration != nullptr) {
                VN_LOGW("Registered plugin location '{}' does not exist or holds no plugin library", toUtf8(source.path));
            }
            continue;
        }

        for (const auto& path : found) {
            // Where the library is decides its scope and domain, never which root happened to list it: a file inside
            // the application's own roots ships with the application even when a registration also names it, and the
            // rule is asked here so a scan, a load and isPluginEnabled() cannot report one file differently.
            const PathLocation location = policy.locationOf(path);
            // The module's own metadata blob answers first: it carries the same facts as vinePluginQuery() without
            // mapping the library, so a plugin whose static initialization assumes another host cannot abort a scan
            // (appfw-plugin-system.md 2.8). A module without one - an older or third-party build - is discovered the
            // way it always was, by loading it.
            std::optional<PluginInfoBlob> blob = readPluginInfoBlob(path);
            if (blob.has_value() && blob->abi_version != VN_APPFW_PLUGIN_ABI_VERSION) {
                // Refused from its bytes: the module is never mapped, so a build this host will not load cannot run
                // its initializers first (the handshake used to come after them).
                const String detail = pluginAbiMismatchText(path, blob->abi_version, blob->framework_version);
                rememberUnavailable(unavailable, path, location.scope, location.domain, location.product_id, detail);
                VN_LOGW("{}", toUtf8(detail));
                continue;
            }
            if (blob.has_value()) {
                // The blob states the same release floor the library would report, so a plugin that needs a newer
                // framework is refused from its bytes - with a reason a user can act on, and without running its
                // static initializers.
                const String framework_refusal = pluginFrameworkRefusal(path, blob->info.min_framework_version);
                if (!framework_refusal.empty()) {
                    rememberUnavailable(unavailable, path, location.scope, location.domain, location.product_id, framework_refusal);
                    VN_LOGW("{}", toUtf8(framework_refusal));
                    continue;
                }
            }

            QueriedLibrary queried;
            if (!blob.has_value()) {
                queried = queryLibrary(path);
                if (!queried.isUsable()) {
                    // N8: a library in a plugin location that cannot be used is reported with its diagnostic, not
                    // omitted. It claims no plugin name (see rememberUnavailable).
                    const String detail = unusableLibraryDetail(
                        queried,
                        String::fromUtf8("Library '" + toUtf8(path) +
                                         "' is not a usable Vine plugin (no vinePluginQuery entry point, or it could not be loaded)."));
                    rememberUnavailable(unavailable, path, location.scope, location.domain, location.product_id, detail);
                    if (!queried.rejection.empty()) {
                        // The one case worth a warning per scan: the library is a plugin, but this host cannot read it.
                        VN_LOGW("{}", toUtf8(queried.rejection));
                    }
                    continue;
                }
            }
            const PluginInfo* info              = blob.has_value() ? &blob->info : queried.info;
            const String      framework_version = blob.has_value() ? blob->framework_version : queried.framework_version;

            // A registration that points at one library also records that plugin's name and identity.
            // The library is the authority (see the design doc), so a file that disagrees is reported
            // and the plugin still loads under what its own metadata says - the point of the warning is
            // to tell a human that the file (or the library) is wrong, not to refuse the plugin. Only
            // single-library registrations are compared: that is what installPlugin() writes name and
            // uuid for, and a directory registration says nothing about the plugins inside it.
            if (source.registration != nullptr && found.size() == 1) {
                if (!source.registration->name.empty() && source.registration->name != info->name) {
                    VN_LOGW("Plugin registration '{}' names plugin '{}', but the library at '{}' reports '{}'; the library wins",
                            toUtf8(source.registration->id),
                            toUtf8(source.registration->name),
                            toUtf8(path),
                            toUtf8(info->name));
                }
                if (!source.registration->uuid.isNull() && !info->uuid.isNull() && source.registration->uuid != info->uuid) {
                    VN_LOGW("Plugin registration '{}' records uuid '{}', but the library at '{}' reports '{}'; the library wins",
                            toUtf8(source.registration->id),
                            toUtf8(source.registration->uuid.toString()),
                            toUtf8(path),
                            toUtf8(info->uuid.toString()));
                }
            }

            // Discovery is independent of loading: a disabled plugin, or one the host skips, is still
            // reported (metadata + library path) so a UI can show it and explain why it is not running. A
            // lower-precedence copy of a name recorded above stays in the list as Shadowed and is never a load
            // candidate - not even when the winning copy is disabled (R21: the loser is not loaded).
            const bool shadowed = findDiscovered(discovered, info->name) != nullptr;
            rememberDiscovered(discovered, *info, path, location.scope, location.domain, location.product_id, framework_version, true);
            if (shadowed) {
                continue;
            }

            const bool already_loaded = std::any_of(loaded.begin(), loaded.end(), [&info](const LoadedPlugin& lp) { return lp.name == info->name; });
            if (already_loaded) {
                continue;
            }

            // The same plugin can be provided by several locations (the application's roots, a
            // per-user registration, a machine-wide registration): load it once, from the first one.
            const bool already_candidate =
                std::any_of(candidates.begin(), candidates.end(), [&info](const Candidate& c) { return c.info().name == info->name; });
            if (already_candidate) {
                continue;
            }

            // Disabled plugins (by the user, by a registration, by the product's policy or by the host's skip
            // list) are not instantiated and do not take part in dependency resolution; a dependent is therefore
            // reported as unresolved instead of being loaded with a missing dependency.
            const PluginRefusal refusal = policy.refusal(info->name, path, PluginManager::isSkipped(info->name));
            if (refusal != PluginRefusal::None) {
                logRefusal(info->name, refusal);
                continue;
            }

            candidates.push_back(Candidate{ .path              = path,
                                            .lib               = queried.lib,
                                            .library_info      = queried.info,
                                            .blob_info         = blob.has_value() ? std::optional<PluginInfo>(std::move(blob->info)) : std::nullopt,
                                            .scope             = location.scope,
                                            .domain            = location.domain,
                                            .product_id        = location.product_id,
                                            .framework_version = framework_version });
        }
    }
    return candidates;
}

/**
 * @brief The first library in the application's own roots that cannot be used, or nullptr.
 *
 * @details
 * - The scan already records every unusable library in the manager's unavailable list with its scope and diagnostic;
 *   a built-in one is a failure of the application (a file it shipped cannot run), while an installed one is a stray
 *   file the boot can do without.
 *
 * @param unavailable Libraries the scan could not use, in scan order.
 * @return The first built-in entry, or nullptr when every unusable library is installed.
 */
const PluginEntry* firstUnavailableBuiltIn(const std::vector<PluginEntry>& unavailable)
{
    for (const auto& entry : unavailable) {
        if (entry.scope == PluginScope::BuiltIn) {
            return &entry;
        }
    }
    return nullptr;
}

/**
 * @brief Resolves which candidates may be loaded, in which order, and reports the rest.
 *
 * Step 3 of a load (see loadAllAsync()). "Can be loaded" is not a property of one plugin but of the
 * whole set, so it is computed as a fixpoint: a candidate joins the batch once every dependency of it
 * is already loaded or already in the batch. One computation answers three questions - the load order
 * falls out (a dependency is always in before its dependent, so no separate topological sort is
 * needed), the report can name *every* plugin that will not be loaded with the reason (its own, or
 * the dependency that blocks it, chain by chain), and everything else still loads: one third-party
 * plugin with a missing or disabled dependency must not cost the application its shell.
 *
 * Two rules narrow the set before the fixpoint:
 * - A non-empty PluginPolicy::allow selects the roots; the set is their dependency closure, so an
 *   allow-listed root still loads what it depends on. Everything outside it is reported as denied.
 * - A shared plugin may depend only on shared plugins (C14). A product plugin resolves product first,
 *   then shared; by the time the set is resolved the winner for a name is unique, so "product first"
 *   is already decided by the precedence order of the scan.
 *
 * @param policy     Policy snapshot of this pass.
 * @param candidates What collectCandidates() found.
 * @param loaded     Plugins already loaded: satisfied dependencies.
 * @param discovered Discovery list, to tell "missing" from "disabled" from "blocked".
 * @return The plan; the reason for everything left out is logged here.
 */
LoadPlan resolveLoadPlan(const PolicySnapshot&        policy,
                         std::vector<Candidate>&      candidates,
                         const std::vector<LoadedPlugin>& loaded,
                         const std::vector<PluginEntry>&  discovered)
{
    const auto findCandidate = [&candidates](const String& name) -> Candidate* {
        for (auto& c : candidates) {
            if (c.info().name == name) {
                return &c;
            }
        }
        return nullptr;
    };

    // The policy's roots and their dependency closure. Without an allow list every eligible candidate is a root.
    std::vector<Candidate*> selected;
    if (policy.allow.empty()) {
        for (auto& c : candidates) {
            selected.push_back(&c);
        }
    }
    else {
        std::vector<String> reachable;
        const auto          addReachable = [&reachable, &findCandidate](const String& name) {
            if (std::find(reachable.begin(), reachable.end(), name) != reachable.end()) {
                return false;
            }
            if (findCandidate(name) == nullptr) {
                return false;
            }
            reachable.push_back(name);
            return true;
        };
        for (const auto& root : policy.allow) {
            addReachable(root);
        }
        for (std::size_t i = 0; i < reachable.size(); ++i) {
            Candidate* c = findCandidate(reachable[i]);
            for (const auto& dep : c->info().dependencies) {
                addReachable(dep);
            }
        }
        for (auto& c : candidates) {
            if (std::find(reachable.begin(), reachable.end(), c.info().name) != reachable.end()) {
                selected.push_back(&c);
            }
            else {
                VN_LOGI("Plugin '{}' is not selected by the product's plugin policy; not loading it", toUtf8(c.info().name));
            }
        }
    }

    // What is already satisfied: a name and the domain that provides it. The winner for a name is unique, so one
    // entry per name is enough.
    struct Satisfied {
        String       name;
        PluginDomain domain;
    };
    std::vector<Satisfied> satisfied;
    satisfied.reserve(loaded.size() + selected.size());
    for (const auto& lp : loaded) {
        satisfied.push_back(Satisfied{ lp.name, lp.domain });
    }
    const auto findSatisfied = [&satisfied](const String& name) -> const Satisfied* {
        for (const auto& s : satisfied) {
            if (s.name == name) {
                return &s;
            }
        }
        return nullptr;
    };
    const auto dependencySatisfied = [&findSatisfied](const Candidate& c, const String& dep) {
        const Satisfied* provider = findSatisfied(dep);
        if (provider == nullptr) {
            return false;
        }
        // A shared plugin may depend only on shared plugins. A product plugin accepts either domain.
        return c.domain == PluginDomain::Product || provider->domain == PluginDomain::Shared;
    };

    std::vector<Candidate*> planned;
    planned.reserve(selected.size());
    for (bool progressed = true; progressed;) {
        progressed = false;
        for (Candidate* c : selected) {
            if (findSatisfied(c->info().name) != nullptr) {
                continue;
            }
            const bool ready = std::all_of(c->info().dependencies.begin(), c->info().dependencies.end(), [&](const String& dep) {
                return dependencySatisfied(*c, dep);
            });
            if (ready) {
                planned.push_back(c); // its dependencies are in the set: it may join it
                satisfied.push_back(Satisfied{ c->info().name, c->domain });
                progressed = true;
            }
        }
    }

    // Everything outside the closure cannot be loaded. Each of those is reported with its own reason,
    // so the reader can tell "install it", "enable it" and "stop skipping it" apart - and can follow a
    // chain, because the dependency that blocks a plugin is reported on its own line as well.
    struct LoadProblem {
        String              plugin;
        PluginScope         scope{ PluginScope::User };
        std::vector<String> missing;
        std::vector<String> disabled;
        std::vector<String> skipped;
        std::vector<String> blocked;
        std::vector<String> cross_domain;
    };

    std::vector<LoadProblem> problems;
    for (Candidate* c : selected) {
        if (findSatisfied(c->info().name) != nullptr) {
            continue; // planned
        }
        LoadProblem problem{ c->info().name, c->scope };
        for (const auto& dep : c->info().dependencies) {
            if (const Satisfied* provider = findSatisfied(dep); provider != nullptr) {
                if (c->domain == PluginDomain::Shared && provider->domain != PluginDomain::Shared) {
                    problem.cross_domain.push_back(dep);
                }
                continue;
            }
            if (PluginManager::isSkipped(dep)) {
                problem.skipped.push_back(dep);
            }
            else if (const PluginEntry* entry = findDiscovered(discovered, dep); entry != nullptr && !policy.allows(dep, entry->path, false)) {
                problem.disabled.push_back(dep);
            }
            else if (findDiscovered(discovered, dep) != nullptr) {
                problem.blocked.push_back(dep); // discovered and enabled, but not loadable
            }
            else {
                problem.missing.push_back(dep);
            }
        }
        problems.push_back(std::move(problem));
    }

    // A cluster whose members only depend on each other is a declared cycle; saying so beats leaving
    // the reader with mutual "not loadable" lines.
    const bool cyclic = !problems.empty() && std::all_of(problems.begin(), problems.end(), [&problems](const LoadProblem& problem) {
        return std::all_of(problem.blocked.begin(),
                           problem.blocked.end(),
                           [&problems](const String& blocked) {
                               return std::any_of(problems.begin(), problems.end(), [&blocked](const LoadProblem& other) { return other.plugin == blocked; });
                           }) &&
               problem.missing.empty() && problem.disabled.empty() && problem.skipped.empty() && problem.cross_domain.empty();
    });

    if (!problems.empty()) {
        std::string report = "Plugin dependency resolution: " + std::to_string(problems.size()) + " plugin(s) will not be loaded (the rest still loads):";
        for (const auto& problem : problems) {
            report += "\n  Plugin '";
            report += toUtf8(problem.plugin);
            report += "':";
            for (const auto& dep : problem.missing) {
                report += "\n    - missing dependency: ";
                report += toUtf8(dep);
            }
            for (const auto& dep : problem.disabled) {
                report += "\n    - disabled dependency: ";
                report += toUtf8(dep);
            }
            for (const auto& dep : problem.skipped) {
                report += "\n    - skipped by the host: ";
                report += toUtf8(dep);
            }
            for (const auto& dep : problem.blocked) {
                report += "\n    - dependency not loadable: ";
                report += toUtf8(dep);
            }
            for (const auto& dep : problem.cross_domain) {
                report += "\n    - cross-domain dependency: ";
                report += toUtf8(dep);
                report += " (a shared plugin may depend only on shared plugins)";
            }
        }
        if (cyclic) {
            report += "\n  These plugins depend on each other in a cycle.";
        }
        VN_LOGE("{}", report);
    }

    // A built-in plugin left out because a dependency is missing, unusable or cross-domain is a failure of the
    // application; a dependency withdrawn by policy (disabled, skipped, denied) is the user's or host's choice.
    // A plugin whose own dependency is missing or cross-domain names the root cause, so it is preferred over one that
    // only names a blocked intermediate plugin.
    LoadPlan plan;
    plan.planned  = std::move(planned);
    plan.complete = problems.empty();
    std::optional<RequiredFailure> blocked_failure;
    for (const auto& problem : problems) {
        if (problem.scope != PluginScope::BuiltIn) {
            continue;
        }
        if (!problem.missing.empty()) {
            plan.required_failure = RequiredFailure{ problem.plugin,
                                                     String::fromUtf8("declared dependency '" + toUtf8(problem.missing.front()) + "' was not found"),
                                                     true };
            break;
        }
        if (!problem.cross_domain.empty()) {
            plan.required_failure =
                RequiredFailure{ problem.plugin,
                                 String::fromUtf8("declared dependency '" + toUtf8(problem.cross_domain.front()) +
                                                  "' is provided only by this product's domain; a shared plugin may depend only on shared plugins"),
                                 true };
            break;
        }
        if (!problem.blocked.empty() && !blocked_failure.has_value()) {
            blocked_failure = RequiredFailure{ problem.plugin,
                                               String::fromUtf8("declared dependency '" + toUtf8(problem.blocked.front()) + "' is not loadable"),
                                               true };
        }
    }
    if (!plan.required_failure.has_value()) {
        plan.required_failure = std::move(blocked_failure);
    }

    return plan;
}

/**
 * @brief How one batch (required or optional) of a load ended.
 */
enum class PhaseResult : std::uint8_t
{
    Completed, // Every plugin of the batch was instantiated and its lifecycle ran.
    Failed,    // A plugin could not be instantiated or threw; the batch is rolled back and the caller records it.
    Cancelled, // The boot was asked to stop; the batch is rolled back and this is not a failure.
};

/**
 * @brief The answer of one step: completed, cancelled, or failed at a plugin with the reason.
 */
struct PhaseOutcome
{
    PhaseResult result{ PhaseResult::Completed };
    String      plugin;    // Failed: the plugin that failed; empty when the failure was not in a plugin.
    String      detail;    // Failed: what went wrong.
    bool        builtin{}; // Failed: the failing plugin ships with the application.

    /**
     * @brief The step completed.
     */
    static PhaseOutcome completed()
    {
        return {};
    }

    /**
     * @brief The boot was asked to stop before the step finished.
     */
    static PhaseOutcome cancelled()
    {
        return PhaseOutcome{ .result = PhaseResult::Cancelled };
    }

    /**
     * @brief A plugin step failed.
     *
     * @param candidate The planned plugin the step belongs to.
     * @param detail    What went wrong.
     */
    static PhaseOutcome failed(const Candidate& candidate, const String& detail)
    {
        return PhaseOutcome{ .result  = PhaseResult::Failed,
                             .plugin  = candidate.info().name,
                             .detail  = detail,
                             .builtin = candidate.scope == PluginScope::BuiltIn };
    }
};

/**
 * @brief Startup progress for the whole planned set, across both batches.
 *
 * @details
 * - The two batches are one unit of work to the user: opening a stage per batch would take the bar back to zero when
 *   the optional batch begins, so the stage is opened once for the planned set and the loaded count runs on.
 */
struct LoadProgress
{
    StartupProgress* sink{};   // Startup sink; may be null (no splash, headless host).
    std::size_t      total{};  // Planned plugins across both batches.
    std::size_t      loaded{}; // Plugins whose load() has returned so far.

    /**
     * @brief Opens the counted stage for the whole planned set.
     */
    void open()
    {
        if (sink != nullptr) {
            sink->stage(translate("appfw", "Loading plugins"), static_cast<double>(total));
        }
    }

    /**
     * @brief Returns whether the boot was asked to stop.
     *
     * @return true when a stop request arrived.
     */
    bool cancelled() const
    {
        return sink != nullptr && sink->stopToken().stop_requested();
    }

    /**
     * @brief Sets the status text of the stage.
     *
     * @param text New status text.
     */
    void setLabel(const String& text)
    {
        if (sink != nullptr) {
            sink->setLabel(text);
        }
    }

    /**
     * @brief Records that one plugin's load() returned.
     */
    void advance()
    {
        ++loaded;
        if (sink != nullptr) {
            sink->setDone(static_cast<double>(loaded));
        }
    }
};

/**
 * @brief Creates the instances of one batch of planned plugins and registers each one's commands.
 *
 * Step 4 of a load (see loadAllAsync()). Nothing is registered in the manager here: the caller owns
 * @p created and decides what happens to the batch - a load that does not finish unloads it, because
 * a plugin library can be created only once per process and a retry would reuse the same,
 * half-initialized instance.
 *
 * @param planned      What to create, in dependency order.
 * @param progress     Startup progress of the whole load pass; may have a null sink.
 * @param created      Filled with the instances created here, in order (also on Failed, so the caller can release
 *                     them and tag them - Plugin::setInfo() is private to the manager, so handing the metadata over is
 *                     the caller's step).
 * @param language_tag UI language the plugins' catalogs are installed in; empty installs none.
 * @return Completed when every planned plugin was instantiated; Failed with the plugin and reason when one could not
 *         be, or Cancelled when a stop request arrived.
 */
PhaseOutcome instantiatePlugins(const std::vector<Candidate*>& planned,
                                LoadProgress&                  progress,
                                std::vector<LoadedPlugin>&     created,
                                const String&                  language_tag)
{
    for (Candidate* candidate : planned) {
        // A candidate discovered from its blob has not been mapped yet: the blob answered what the plugin is without
        // loading it, and only now is the module asked to run. Mapping it here also re-reads the metadata through the
        // entry points, so the library stays the authority - a blob that disagrees is reported, and the library wins
        // (the rule an installed.d registration already follows).
        if (candidate->lib == nullptr) {
            const QueriedLibrary queried = queryLibrary(candidate->path);
            if (!queried.isUsable()) {
                const String detail = unusableLibraryDetail(
                    queried, String::fromUtf8("its metadata was read from the module, but the library is not usable now"));
                VN_LOGE("Plugin '{}' could not be loaded from '{}': {}",
                        toUtf8(candidate->info().name),
                        toUtf8(candidate->path),
                        toUtf8(detail));
                return PhaseOutcome::failed(*candidate, detail);
            }
            if (queried.info->name != candidate->info().name || queried.info->uuid != candidate->info().uuid ||
                queried.info->version != candidate->info().version) {
                VN_LOGW("Plugin '{}' at '{}': its metadata blob disagrees with the library; the library wins",
                        toUtf8(queried.info->name),
                        toUtf8(candidate->path));
            }
            candidate->lib          = queried.lib;
            candidate->library_info = queried.info;
            candidate->framework_version = queried.framework_version;
        }

        const String& name = candidate->info().name;

        // Cancellation: a boot that was asked to stop installs no further plugin (the caller decides what happens to
        // the ones already created: an application-level cancellation unloads them).
        if (progress.cancelled()) {
            VN_LOGI("the plugin load was cancelled; '{}' and the plugins after it are not loaded", toUtf8(name));
            return PhaseOutcome::cancelled();
        }

        progress.setLabel(formatQt(translate("appfw", "Creating plugin %1"), name));

        try {
            using CreateFn    = Plugin*();
            const auto create = candidate->lib->resolveSymbol<CreateFn*>(u8"vinePluginCreate");
            if (!create) {
                VN_LOGE("Plugin '{}' has no create entry point", toUtf8(name));
                return PhaseOutcome::failed(*candidate, String::fromUtf8("has no create entry point"));
            }
            // Installed before create(): the plugin's own strings are translated from its very first line (see load()).
            // The entry owns the catalog, so a plugin that fails to be created leaves nothing installed.
            TranslationCatalog catalog = TranslationCatalog::forModule(name, language_tag, candidate->path);

            Plugin* const plugin = create();
            if (!plugin) {
                VN_LOGE("Plugin '{}' failed to create its instance", toUtf8(name));
                return PhaseOutcome::failed(*candidate, String::fromUtf8("failed to create its instance"));
            }

            LoadedPlugin loaded{ name,
                                 plugin,
                                 candidate->path,
                                 candidate->scope,
                                 candidate->domain,
                                 candidate->product_id,
                                 candidate->framework_version,
                                 std::move(catalog) };

            // Register the plugin's commands (VN_DECLARE_COMMAND) inside its own module. The owner scope
            // tags these module commands with the plugin name.
            using RegisterFn              = void(CommandManager*);
            const auto      register_cmds = candidate->lib->resolveSymbol<RegisterFn*>(u8"vinePluginRegisterCommands");
            Application*    app           = Application::current();
            CommandManager* cm            = app ? app->commandManager() : nullptr;
            {
                RegistrationOwnerScope owner_scope(cm, name);
                if (register_cmds) {
                    register_cmds(cm);
                }
            }

            VN_LOGI("Plugin '{}' loaded", toUtf8(name));
            created.push_back(std::move(loaded));
        }
        catch (const Exception& error) {
            if (error.code() == Exception::CANCELLED) {
                return PhaseOutcome::cancelled();
            }
            VN_LOGE("Plugin '{}' failed while being created: {}", toUtf8(name), error.what());
            return PhaseOutcome::failed(*candidate, String::fromUtf8(error.what()));
        }
        catch (const std::exception& error) {
            VN_LOGE("Plugin '{}' failed while being created: {}", toUtf8(name), error.what());
            return PhaseOutcome::failed(*candidate, String::fromUtf8(error.what()));
        }
        catch (...) {
            VN_LOGE("Plugin '{}' threw an unknown exception while being created", toUtf8(name));
            return PhaseOutcome::failed(*candidate, String::fromUtf8("unknown exception"));
        }
    }
    return PhaseOutcome::completed();
}

/**
 * @brief Awaits one lifecycle hook inside the boot's token and classifies what it did.
 *
 * @param context   The hook's load context (its stop token is the boot's).
 * @param candidate The planned plugin the hook belongs to.
 * @param phase     Hook name for the log line.
 * @param call      Invokes the hook (returns its task); passed by value so the coroutine frame owns it.
 * @return Completed when the hook returned; Failed with the plugin and reason when it threw; Cancelled when it threw
 *         the boot's cancellation.
 */
template <typename HookCall>
vn::async::Task<PhaseOutcome> runHook(PluginLoadContext& context,
                                      const Candidate*   candidate,
                                      const char*        phase,
                                      HookCall           call)
{
    PhaseOutcome outcome;
    try {
        // Each hook runs inside this boot's token (see the three phases below): `co_await currentStopToken()` reads the
        // same token as `context.stopToken()`.
        co_await async::withEnvironmentToken(context.stopToken(), call());
    }
    catch (const Exception& error) {
        if (error.code() == Exception::CANCELLED) {
            outcome = PhaseOutcome::cancelled();
        }
        else {
            VN_LOGE("Plugin '{}' failed in {}: {}", toUtf8(candidate->info().name), phase, error.what());
            outcome = PhaseOutcome::failed(*candidate, String::fromUtf8(error.what()));
        }
    }
    catch (const std::exception& error) {
        VN_LOGE("Plugin '{}' failed in {}: {}", toUtf8(candidate->info().name), phase, error.what());
        outcome = PhaseOutcome::failed(*candidate, String::fromUtf8(error.what()));
    }
    catch (...) {
        VN_LOGE("Plugin '{}' threw an unknown exception in {}", toUtf8(candidate->info().name), phase);
        outcome = PhaseOutcome::failed(*candidate, String::fromUtf8("unknown exception"));
    }
    co_return outcome;
}

/**
 * @brief Runs the three lifecycle phases of one batch of plugins.
 *
 * Step 5 of a load (see loadAllAsync()): preLoad() for every plugin (each one registers its own
 * commands), then load() for every plugin, then postLoad() for every plugin for cross-plugin wiring.
 * Each plugin gets its own context so it can query pluginName() and its own registered configs, and
 * every phase runs inside a per-plugin owner scope so lifecycle-registered commands are attributed
 * to the plugin.
 *
 * This is the only part of a load that has to be a coroutine: the hooks are (`Plugin::preLoad()` and
 * friends return a task), so a plugin can send heavy, UI-free work to the pool and come back with
 * resumeOnMainThread() before touching UI again.
 *
 * @note No command-registration owner is held across a hook. While a hook is suspended the main thread may deliver
 *       other work, and every registration made there would inherit the paused plugin's name; a hook that registers
 *       a command does so through PluginLoadContext::registerCommand(), which tags that one call (and therefore still
 *       attributes a registration made after a `co_await`).
 *
 * @param created  Instances to run the lifecycle on, in dependency order; the caller owns (and releases) them.
 *                 @p planned[i] is the planned plugin @p created[i] was built from.
 * @param planned  The batch's planned plugins, parallel to @p created.
 * @param progress Startup progress of the whole load pass; may have a null sink.
 * @return Completed when every phase ran; Failed with the plugin and reason when a hook threw; Cancelled when a stop
 *         request arrived or a hook threw the boot's cancellation.
 */
vn::async::Task<PhaseOutcome> runLifecycle(const std::vector<LoadedPlugin>& created,
                                           const std::vector<Candidate*>&   planned,
                                           LoadProgress&                    progress)
{
    // Every turn is a `co_await` for two reasons: the hooks are coroutines (a plugin splits its own work and hops to
    // the pool inside them), and the loop gets to turn once the callback returns.
    for (std::size_t i = 0; i < created.size(); ++i) {
        const LoadedPlugin& lp      = created[i];
        PluginLoadContext   context(Application::current(), lp.name);
        const PhaseOutcome  outcome = co_await runHook(context, planned[i], "preLoad", [&] { return lp.plugin->preLoad(&context); });
        if (outcome.result != PhaseResult::Completed) {
            co_return outcome;
        }
    }

    for (std::size_t i = 0; i < created.size(); ++i) {
        const LoadedPlugin& lp = created[i];
        PluginLoadContext   context(Application::current(), lp.name);
        progress.setLabel(formatQt(translate("appfw", "Loading plugin %1 (%2/%3)"), lp.name, progress.loaded + 1, progress.total));
        if (progress.cancelled()) {
            VN_LOGI("the plugin load was cancelled; '{}' and the plugins after it are not loaded", toUtf8(lp.name));
            co_return PhaseOutcome::cancelled();
        }
        const PhaseOutcome outcome = co_await runHook(context, planned[i], "load", [&] { return lp.plugin->load(&context); });
        if (outcome.result != PhaseResult::Completed) {
            co_return outcome;
        }
        progress.advance();
    }

    for (std::size_t i = 0; i < created.size(); ++i) {
        const LoadedPlugin& lp = created[i];
        PluginLoadContext   context(Application::current(), lp.name);
        progress.setLabel(formatQt(translate("appfw", "Finishing plugin %1"), lp.name));
        const PhaseOutcome outcome = co_await runHook(context, planned[i], "postLoad", [&] { return lp.plugin->postLoad(&context); });
        if (outcome.result != PhaseResult::Completed) {
            co_return outcome;
        }
    }
    co_return PhaseOutcome::completed();
}

/**
 * @brief Splits the planned set into the required batch (built-in plugins and their dependency closure) and the
 *        optional batch (installed plugins).
 *
 * @details
 * - A planned plugin is required when it ships with the application (`PluginScope::BuiltIn`) or when a required
 *   plugin declares it as a dependency. @p planned is in dependency order, so the two batches are the filtered
 *   sequences of that order: a required plugin's dependencies are always earlier in @p required, and an optional
 *   plugin's dependencies are either in @p required or earlier in @p optional.
 * - A required batch that fails is the application's own; an optional batch that fails is logged and the required
 *   batch keeps running.
 *
 * @param planned  The planned plugins, in dependency order.
 * @param required Filled with the required batch (in plan order).
 * @param optional Filled with the optional batch (in plan order).
 */
void splitRequiredBatch(const std::vector<Candidate*>& planned,
                        std::vector<Candidate*>&       required,
                        std::vector<Candidate*>&       optional)
{
    // Walk backwards so a required dependent marks its dependencies (always earlier in the plan) before they are seen.
    std::vector<bool> is_required(planned.size(), false);
    for (std::size_t i = planned.size(); i-- > 0;) {
        if (planned[i]->scope == PluginScope::BuiltIn) {
            is_required[i] = true;
        }
        if (!is_required[i]) {
            continue;
        }
        for (const String& dep : planned[i]->info().dependencies) {
            for (std::size_t j = 0; j < i; ++j) {
                if (planned[j]->info().name == dep) {
                    is_required[j] = true;
                    break;
                }
            }
        }
    }
    required.clear();
    optional.clear();
    for (std::size_t i = 0; i < planned.size(); ++i) {
        (is_required[i] ? required : optional).push_back(planned[i]);
    }
}

} // namespace

bool PluginManager::loadAll()
{
    // The synchronous door: a tool, a test, or a host that runs no loop drives the same load to completion on its own
    // thread. What that costs is the event loop: on the application thread this blocks it for as long as the plugins'
    // own stretches take, which is exactly why the boot uses loadAllAsync() instead. It dispatches while it waits (see
    // MainThreadDispatcher::runToCompletion()) because a plugin that hops to the pool comes back through the application
    // thread, which is the thread this call is holding.
    return MainThreadDispatcher::runToCompletion(loadAllAsync());
}

std::filesystem::path PluginManager::discoverLibrary(const String& name)
{
    // Ask discovery the same question a load pass asks, without disturbing the cached listing (a load by name must not
    // rewrite what a UI is showing). collectCandidates() applies the one source order and records the name's winner
    // first; a library that is present but unusable claims no name and lands in `unavailable` instead.
    const PolicySnapshot     policy = readPolicy(pluginRegistrations(), d->disabled_fallback, d->product_disabled_fallback);
    std::vector<PluginEntry> discovered;
    std::vector<PluginEntry> unavailable;
    static_cast<void>(collectCandidates(policy, discovered, unavailable, d->plugins));
    const PluginEntry* entry = findDiscovered(discovered, name);
    return entry != nullptr ? entry->path : std::filesystem::path{};
}

void PluginManager::rescan()
{
    if (d->loading) {
        // A scan during a batch would clear the discovery list that batch reports from.
        VN_LOGW("rescan() was called from a plugin lifecycle callback; ignoring the nested scan");
        return;
    }

    // Discovery only: every location is walked and every plugin's metadata is read, but no instance is created and no
    // lifecycle runs (see the class comment on what discovery means). This is what a UI needs after a registration
    // file was added or removed by hand.
    const PolicySnapshot policy = readPolicy(pluginRegistrations(), d->disabled_fallback, d->product_disabled_fallback);
    static_cast<void>(collectCandidates(policy, d->discovered, d->unavailable, d->plugins));
    VN_LOGI("Plugin locations rescanned: {} plugin(s) discovered, {} unusable", d->discovered.size(), d->unavailable.size());
}

vn::async::Task<bool> PluginManager::loadAllAsync()
{
    // The load is four steps, and only the last one is a coroutine: the hooks are coroutines (a plugin
    // can send heavy, UI-free startup work to the pool with `co_await vn::async::run(...)` and come back
    // with `resumeOnMainThread()`), while scanning, dependency resolution and instantiation are plain
    // synchronous code (see collectCandidates(), resolveLoadPlan() and instantiatePlugins()).
    //
    // The manager itself does NOT turn the loop between steps. The startup frame repaints synchronously
    // whenever a report changes it (see BootSplash::onStartupChanged()), and pumping the queue during a
    // boot is something this codebase rejects on purpose: it would also run the timers of everything
    // else that is starting up - an embedded render surface drives its own attach backoff that way, and
    // letting it run before the host has laid its window out makes it build a swapchain on a window that
    // has no native handle yet. What the animation needs is a repaint source of its own, not a loop turn
    // here. A caller that has to block while driving this (loadAll()) gets the same load with the
    // dispatcher as its pump - see MainThreadDispatcher::runToCompletion().

    // A plugin that calls loadAll() again from its own preLoad()/load()/postLoad() would interleave with
    // the batch this call owns; refuse the nested call instead of leaving half-initialized instances.
    if (d->loading) {
        VN_LOGW("loadAll() was called from a plugin lifecycle callback; ignoring the nested call");
        co_return false;
    }
    ScopedFlag loading_scope(d->loading);

    // One pass owns one answer: the previous pass's failure does not survive into this one.
    d->required_failure.clear();

    // Startup progress is optional: without a startup frame (or a host that reports a headless boot)
    // there is no sink and every report below is a no-op.
    StartupProgress* const startup = StartupProgress::current();
    if (startup != nullptr) {
        startup->stage(translate("appfw", "Looking for plugins"));
    }

    // One policy snapshot for the whole pass: the same answer for the scan and for the dependency report.
    const PolicySnapshot policy = readPolicy(pluginRegistrations(), d->disabled_fallback, d->product_disabled_fallback);
    std::vector<Candidate> candidates = collectCandidates(policy, d->discovered, d->unavailable, d->plugins);
    const LoadPlan plan = resolveLoadPlan(policy, candidates, d->plugins, d->discovered);

    // The required batch's failure is the application's own and fatal to the boot. A failure known after the scan or
    // the plan stops the pass before any plugin is created: the required batch is not installed halfway and the
    // optional batch is not attempted. The first failure wins - an unusable built-in library is the root cause of the
    // dependency problems it shows up as in the plan.
    std::optional<RequiredFailure> required_failure;
    if (const PluginEntry* entry = firstUnavailableBuiltIn(d->unavailable); entry != nullptr) {
        required_failure = RequiredFailure{ entry->info.name, entry->detail, true };
    }
    else if (plan.required_failure.has_value()) {
        required_failure = plan.required_failure;
    }
    if (required_failure.has_value()) {
        d->required_failure = pluginFailureText(required_failure->plugin, required_failure->detail, required_failure->builtin);
        co_return false;
    }

    // The language every catalog of this batch is installed in: one fact, read from the application that resolved it
    // instead of being kept a second time here.
    const Application* const application  = Application::current();
    const String             language_tag = application != nullptr ? application->dptr()->language_tag : String();

    // Two batches: the required batch is what ships with the application (the plugins the product is made of)
    // together with their dependency closure; installed (third-party) plugins are the optional batch, whose failure
    // is logged and leaves the required batch running.
    std::vector<Candidate*> required;
    std::vector<Candidate*> optional;
    splitRequiredBatch(plan.planned, required, optional);

    // Progress covers the planned set as one stage: one per batch would take the bar back to zero when the optional
    // batch begins.
    LoadProgress progress{ startup, plan.planned.size() };
    progress.open();

    // Created here, registered only at the end: until a batch has run its whole lifecycle it belongs to this call, so
    // a pass that does not finish can release it (a plugin library can be created only once per process, and a retry
    // would reuse the same, half-initialized instance).
    std::vector<LoadedPlugin> created;

    // How far the pass got: an unexpected exception's answer depends on which batch was in flight.
    enum class Step
    {
        Required,
        Optional,
        Done
    };
    Step step   = Step::Required;
    bool loaded = false;

    // An exception that escaped the steps (a hook failure is classified by the steps themselves): release the batch
    // and keep the pass's rule - a required batch that did not complete fails the pass; an optional one is logged.
    const auto note_unexpected_failure = [this, &step, &loaded, &created](const String& detail) {
        if (step == Step::Required) {
            d->required_failure = pluginFailureText(String(), detail, true);
        }
        else {
            VN_LOGW("The installed plugins could not be loaded (the application starts without them): {}", toUtf8(detail));
        }
        loaded = false;
        unloadLoadedPlugins(created);
    };

    try {
        // The required batch: its failure is the application's own (requiredLoadFailure()), so the optional batch is
        // not attempted and the call answers false.
        created.reserve(required.size());
        PhaseOutcome outcome = instantiatePlugins(required, progress, created, language_tag);
        if (outcome.result == PhaseResult::Completed) {
            // The query entry (from VN_DECLARE_PLUGIN) is the single metadata source, and handing it to
            // the instance is the manager's own step (Plugin::setInfo() is private; the file-local
            // creation step above cannot reach it).
            for (std::size_t i = 0; i < created.size(); ++i) {
                created[i].plugin->setInfo(required[i]->info());
            }
            outcome = co_await runLifecycle(created, required, progress);
        }
        if (outcome.result != PhaseResult::Completed) {
            if (outcome.result == PhaseResult::Failed) {
                d->required_failure = pluginFailureText(outcome.plugin, outcome.detail, outcome.builtin);
            }
            else {
                VN_LOGI("The plugin load was cancelled, releasing the instances created by this call");
            }
            // A plugin could not be created, or the load was cancelled: neither keeps the batch (the instances are
            // library-level singletons, so a retry would reuse the same half-initialized objects), and the caller
            // reports a cancelled boot as such.
            unloadLoadedPlugins(created);
            co_return false;
        }
        for (auto& lp : created) {
            d->plugins.push_back(std::move(lp));
        }
        step   = Step::Optional;
        loaded = plan.complete;

        // The optional batch: its failure is an installed plugin's, logged and left out while the required batch
        // (already registered above) keeps running.
        if (!optional.empty()) {
            created.clear();
            created.reserve(optional.size());
            outcome = instantiatePlugins(optional, progress, created, language_tag);
            if (outcome.result == PhaseResult::Completed) {
                for (std::size_t i = 0; i < created.size(); ++i) {
                    created[i].plugin->setInfo(optional[i]->info());
                }
                outcome = co_await runLifecycle(created, optional, progress);
            }
            if (outcome.result == PhaseResult::Completed) {
                for (auto& lp : created) {
                    d->plugins.push_back(std::move(lp));
                }
            }
            else {
                if (outcome.result == PhaseResult::Failed) {
                    VN_LOGW("Plugin '{}' could not be loaded (the application starts without it)", toUtf8(outcome.plugin));
                }
                else {
                    VN_LOGI("The plugin load was cancelled, releasing the instances created by this call");
                }
                unloadLoadedPlugins(created);
                loaded = false;
            }
        }
        step = Step::Done;
    }
    catch (const Exception& e) {
        // A plugin that awaits something token-aware throws TaskCancelledException - the async library's spelling of
        // "the user asked to stop". That is a cancelled load, not a failed one: the batch is released the same way,
        // but the log does not blame the plugins for a shutdown.
        if (e.code() == Exception::CANCELLED) {
            VN_LOGI("The plugin load was cancelled, releasing the instances created by this call");
            loaded = false;
            unloadLoadedPlugins(created);
        }
        else {
            VN_LOGE("Plugin loading failed, releasing the instances created by this call: {}", e.what());
            note_unexpected_failure(String::fromUtf8(e.what()));
        }
    }
    catch (const std::exception& e) {
        VN_LOGE("Plugin loading failed, releasing the instances created by this call: {}", e.what());
        note_unexpected_failure(String::fromUtf8(e.what()));
    }
    catch (...) {
        VN_LOGE("Plugin loading failed with an unknown exception, releasing the instances created by this call");
        note_unexpected_failure(String::fromUtf8("unknown exception"));
    }

    co_return loaded;
}

bool PluginManager::unloadAll()
{
    if (d->plugins.empty()) {
        return true;
    }

    // The unload order is derived from the declared dependencies, not from the
    // position in the load list: load() appends a single plugin without
    // resolving dependencies, so a dependency can sit behind its dependent.
    std::vector<PluginEntry> entries;
    entries.reserve(d->plugins.size());
    for (const auto& lp : d->plugins) {
        // unloadOrder() only reads the metadata and the state; the remaining fields are placeholders.
        entries.push_back(PluginEntry{
            .info              = lp.plugin->info(),
            .path              = lp.path,
            .scope             = lp.scope,
            .domain            = lp.domain,
            .product_id        = lp.product_id,
            .framework_version = lp.framework_version,
            .state             = PluginState::Loaded,
        });
    }

    bool ok = true;
    for (const auto& name : unloadOrder(entries)) {
        const auto it = std::find_if(d->plugins.begin(), d->plugins.end(), [&name](const LoadedPlugin& lp) { return lp.name == name; });
        if (it == d->plugins.end()) {
            continue; // Already gone (a plugin unloaded a sibling re-entrantly).
        }

        // The entry is dropped before unload() so that a plugin calling back into
        // the manager while unloading already sees itself as unloaded, and a
        // re-entrant unloadAll() cannot invoke unload() twice on one instance.
        LoadedPlugin loaded = std::move(*it);
        d->plugins.erase(it);

        if (unloadOnePlugin(loaded)) {
            VN_LOGI("Plugin '{}' unloaded", toUtf8(loaded.name));
        }
        else {
            // A throwing plugin must not stop the others from unloading.
            ok = false;
        }
    }
    return ok;
}

std::vector<String> PluginManager::unloadOrder(const std::vector<PluginEntry>& entries)
{
    // Only loaded plugins are unloaded; keep the caller's (discovery) order as
    // the tie-breaker so the result is deterministic.
    std::vector<const PluginEntry*> remaining;
    remaining.reserve(entries.size());
    for (const auto& entry : entries) {
        if (entry.state == PluginState::Loaded) {
            remaining.push_back(&entry);
        }
    }

    std::vector<String> order;
    order.reserve(remaining.size());
    while (!remaining.empty()) {
        // The first plugin no other remaining plugin depends on: unload it now,
        // because nothing that is still loaded needs it before going away.
        const auto it = std::find_if(remaining.begin(), remaining.end(), [&remaining](const PluginEntry* candidate) {
            return std::none_of(remaining.begin(), remaining.end(), [candidate](const PluginEntry* other) {
                return other != candidate && dependsOn(*other, candidate->info.name);
            });
        });
        if (it == remaining.end()) {
            // Declared cycle: reachable only through explicit load() calls (loadAll()
            // rejects cycles), and 'dependents first' has no solution for it. Fall
            // back to the entry order so the set is still unloaded completely.
            for (const auto* entry : remaining) {
                order.push_back(entry->info.name);
            }
            break;
        }
        order.push_back((*it)->info.name);
        remaining.erase(it);
    }
    return order;
}

rptr<Plugin> PluginManager::plugin(const String& name) const
{
    for (const auto& lp : d->plugins) {
        if (lp.name == name) {
            return lp.plugin;
        }
    }
    return nullptr;
}

bool PluginManager::isLoaded(const String& name) const
{
    return plugin(name) != nullptr;
}

std::size_t PluginManager::loadedCount() const
{
    return d->plugins.size();
}

const String& PluginManager::requiredLoadFailure() const
{
    return d->required_failure;
}

std::filesystem::path PluginManager::libraryPath(const String& name) const
{
    for (const auto& lp : d->plugins) {
        if (lp.name == name) {
            return lp.path;
        }
    }
    if (const PluginEntry* entry = findDiscovered(d->discovered, name); entry != nullptr) {
        return entry->path;
    }
    return {};
}

namespace
{

/**
 * @brief Returns a stable, human-readable name of a state, for diagnostics.
 */
const char* stateName(PluginState state)
{
    switch (state) {
    case PluginState::Unavailable: return "unavailable";
    case PluginState::Shadowed: return "shadowed";
    case PluginState::Discovered: return "discovered";
    case PluginState::Loaded: return "loaded";
    case PluginState::SkippedByHost: return "skipped by the host";
    case PluginState::DeniedByPolicy: return "denied by the product's plugin policy";
    case PluginState::DisabledByPolicy: return "disabled for all users by its registration file";
    case PluginState::DisabledByUser: return "disabled by the user";
    case PluginState::BlockedByDependency: return "blocked by a dependency";
    }
    return "unknown";
}

} // namespace

String pluginStateName(PluginState state)
{
    switch (state) {
    case PluginState::Unavailable: return String(u8"unavailable");
    case PluginState::Shadowed: return String(u8"shadowed");
    case PluginState::Discovered: return String(u8"discovered");
    case PluginState::Loaded: return String(u8"loaded");
    case PluginState::SkippedByHost: return String(u8"skipped-by-host");
    case PluginState::DeniedByPolicy: return String(u8"denied-by-policy");
    case PluginState::DisabledByPolicy: return String(u8"disabled-by-policy");
    case PluginState::DisabledByUser: return String(u8"disabled-by-user");
    case PluginState::BlockedByDependency: return String(u8"blocked-by-dependency");
    }
    return String(u8"discovered");
}

String pluginDomainName(PluginDomain domain)
{
    return domain == PluginDomain::Product ? String(u8"product") : String(u8"shared");
}

String pluginScopeName(PluginScope scope)
{
    switch (scope) {
    case PluginScope::BuiltIn: return String(u8"builtin");
    case PluginScope::User: return String(u8"user");
    case PluginScope::AllUsers: return String(u8"all-users");
    }
    return String(u8"builtin");
}

std::vector<PluginEntry> PluginManager::pluginEntries() const
{
    // One snapshot for the whole list: a UI rebuilds it on every refresh and every selection change, so the
    // registration files and the preference are read once, not once per plugin - and every row is answered by the same
    // policy the next load will apply.
    const PolicySnapshot policy = readPolicy(pluginRegistrations(), d->disabled_fallback, d->product_disabled_fallback);

    std::vector<PluginEntry> entries = d->discovered;
    entries.insert(entries.end(), d->unavailable.begin(), d->unavailable.end());

    // A loaded instance is identified by the library it came from: several copies of one name can be discovered, and
    // only the copy that was really loaded is running.
    const auto isLoadedPath = [this](const std::filesystem::path& path) {
        return std::any_of(d->plugins.begin(), d->plugins.end(), [&path](const LoadedPlugin& lp) { return lp.path == path; });
    };
    const auto hasEntryPath = [&entries](const std::filesystem::path& path) {
        return std::any_of(entries.begin(), entries.end(), [&path](const PluginEntry& entry) { return entry.path == path; });
    };
    // The winner for a name: the first entry that is a valid plugin (a Shadowed copy or an Unavailable stub never
    // provides anything).
    const auto winnerOf = [&entries](const String& name) -> const PluginEntry* {
        for (const auto& entry : entries) {
            if (entry.info.name == name && entry.state != PluginState::Shadowed && entry.state != PluginState::Unavailable) {
                return &entry;
            }
        }
        return nullptr;
    };

    // A plugin loaded from an explicit path belongs to no location a scan walks, so a later scan drops it from the
    // discovery list while its instance keeps running; it is reported here as well (its location class, domain and
    // framework version travel with the loaded entry for exactly this).
    for (const auto& lp : d->plugins) {
        if (hasEntryPath(lp.path)) {
            continue;
        }
        entries.push_back(PluginEntry{
            .info              = lp.plugin->info(),
            .path              = lp.path,
            .scope             = lp.scope,
            .domain            = lp.domain,
            .product_id        = lp.product_id,
            .framework_version = lp.framework_version,
            .state             = PluginState::Loaded,
        });
    }

    // Step 1: the state the plugin's own facts decide (metadata/ABI and shadowing were recorded by the scan, skip and
    // the policy layers are applied here), in the documented order. A loaded plugin whose preference was turned off
    // reports that refusal; the instance keeps running until the application exits (isLoaded() answers that half).
    for (auto& entry : entries) {
        if (entry.state == PluginState::Unavailable) {
            continue;
        }
        if (entry.state == PluginState::Shadowed) {
            // A shadowed copy is normally not loaded; an explicit load(path) can still run it, and then it IS running.
            if (isLoadedPath(entry.path)) {
                entry.state = PluginState::Loaded;
            }
            continue;
        }
        const String&       name    = entry.info.name;
        const PluginRefusal refusal = policy.refusal(name, entry.path, isSkipped(name));
        switch (refusal) {
        case PluginRefusal::None: entry.state = isLoadedPath(entry.path) ? PluginState::Loaded : PluginState::Discovered; break;
        case PluginRefusal::SkippedByHost:
            entry.state  = PluginState::SkippedByHost;
            entry.detail = String::fromUtf8("The host's skip list refuses it for this run.");
            break;
        case PluginRefusal::DeniedByPolicy:
            entry.state  = PluginState::DeniedByPolicy;
            entry.detail = String::fromUtf8("The product's plugin policy does not select it.");
            break;
        case PluginRefusal::DisabledByPolicy:
            entry.state  = PluginState::DisabledByPolicy;
            entry.detail = String::fromUtf8("A registration file disables it for every user.");
            break;
        case PluginRefusal::DisabledByUser:
            entry.state = PluginState::DisabledByUser;
            // One state, and the detail says which scope decided it: a user who disabled a shared plugin for this
            // product must not read "disabled" and look for the switch in another product.
            entry.detail = policy.isDisabledForThisProduct(name) ? String::fromUtf8("The user's preference disables it for this product.")
                                                                : String::fromUtf8("The user's preference disables it for every product.");
            break;
        }
    }

    // Step 2: an allow list selects roots, not a closed set - a root pulls what it depends on. Everything outside
    // that closure is not selected by the product.
    if (!policy.allow.empty()) {
        std::vector<String> reachable;
        std::vector<String> pending = policy.allow;
        while (!pending.empty()) {
            const String name = pending.back();
            pending.pop_back();
            if (std::find(reachable.begin(), reachable.end(), name) != reachable.end()) {
                continue;
            }
            const PluginEntry* node = winnerOf(name);
            if (node == nullptr) {
                continue;
            }
            reachable.push_back(name);
            for (const auto& dep : node->info.dependencies) {
                pending.push_back(dep);
            }
        }
        for (auto& entry : entries) {
            if (entry.state != PluginState::Discovered) {
                continue; // loaded, or already refused for its own reason
            }
            if (std::find(reachable.begin(), reachable.end(), entry.info.name) != reachable.end()) {
                continue;
            }
            entry.state  = PluginState::DeniedByPolicy;
            entry.detail = String::fromUtf8("The product's plugin policy selects neither it nor a plugin that depends on it.");
        }
    }

    // Step 3: dependency resolution. A plugin joins the loadable set once every dependency is loadable; one whose
    // dependency is unavailable, refused or blocked is BlockedByDependency, naming the dependency. A shared plugin may
    // depend only on shared plugins (C14); a product plugin accepts either domain.
    for (bool progressed = true; progressed;) {
        progressed = false;
        for (auto& entry : entries) {
            if (entry.state != PluginState::Discovered) {
                continue;
            }
            for (const auto& dep : entry.info.dependencies) {
                const PluginEntry* provider = winnerOf(dep);
                const bool loadable = provider != nullptr && (provider->state == PluginState::Loaded || provider->state == PluginState::Discovered);
                const bool cross_domain = loadable && entry.domain == PluginDomain::Shared && provider->domain != PluginDomain::Shared;
                if (loadable && !cross_domain) {
                    continue;
                }

                entry.state      = PluginState::BlockedByDependency;
                entry.blocked_by = dep;
                if (provider == nullptr) {
                    entry.detail = String::fromUtf8("The declared dependency '" + toUtf8(dep) + "' was not found.");
                }
                else if (cross_domain) {
                    entry.detail = String::fromUtf8("The declared dependency '" + toUtf8(dep) +
                                                    "' is provided only by this product's domain; a shared plugin may depend only on shared plugins.");
                }
                else {
                    entry.detail = String::fromUtf8("The declared dependency '" + toUtf8(dep) + "' is " + stateName(provider->state) + ".");
                }
                progressed = true;
                break;
            }
        }
    }

    // The directory iteration order is unspecified; sort by name so the plugin list a UI builds from this is stable
    // across platforms. The winner of a name comes before its shadowed copy and before an unusable library.
    const auto rank = [](const PluginEntry& entry) {
        if (entry.state == PluginState::Shadowed) {
            return 1;
        }
        if (entry.state == PluginState::Unavailable) {
            return 2;
        }
        return 0;
    };
    std::sort(entries.begin(), entries.end(), [&rank](const PluginEntry& lhs, const PluginEntry& rhs) {
        if (lhs.info.name != rhs.info.name) {
            return lhs.info.name < rhs.info.name;
        }
        if (rank(lhs) != rank(rhs)) {
            return rank(lhs) < rank(rhs);
        }
        return lhs.path < rhs.path;
    });
    return entries;
}

bool PluginManager::isPluginEnabled(const String& name) const
{
    // The discovered library, when there is one: the location is part of the answer (see the overload).
    const PluginEntry* entry = findDiscovered(d->discovered, name);
    return isPluginEnabled(name, entry != nullptr ? entry->path : std::filesystem::path{});
}

bool PluginManager::isPluginEnabled(const String& name, const std::filesystem::path& library) const
{
    // The same policy pluginEntries() snapshots for a whole list; here it answers one name, so the answer is always
    // current.
    const PolicySnapshot policy = readPolicy(pluginRegistrations(), d->disabled_fallback, d->product_disabled_fallback);
    const PluginEntry*   entry  = findDiscovered(d->discovered, name);

    // The location matters: a directory registration disables its plugins without naming them, and a caller that knows
    // the library (an explicit load) can answer even when the discovery list has never seen it. "Ships with the
    // application" is asked about that same file (PolicySnapshot::locationOf()), so this answer is the one load() takes.
    const std::filesystem::path location = !library.empty() ? library : (entry != nullptr ? entry->path : std::filesystem::path{});
    return policy.allows(name, location, isSkipped(name));
}

bool PluginManager::setPluginEnabled(const String& name, bool enabled)
{
    if (name.empty()) {
        VN_LOGW("Cannot enable or disable a plugin without a name");
        return false;
    }

    const PluginEntry* entry = findDiscovered(d->discovered, name);
    if (entry != nullptr && entry->scope == PluginScope::BuiltIn) {
        VN_LOGW("Plugin '{}' is provided by the application and cannot be disabled; ask the application to stop shipping it", toUtf8(name));
        return false;
    }

    const PolicySnapshot policy   = readPolicy(pluginRegistrations(), d->disabled_fallback, d->product_disabled_fallback);
    const auto         location = entry != nullptr ? entry->path : std::filesystem::path{};
    if (policy.isPolicyDisabled(name, location) && enabled) {
        // Storing the preference is fine, but the policy keeps winning; saying so
        // avoids a UI that looks broken.
        VN_LOGW("Plugin '{}' is disabled for all users by its registration file; enabling it here has no effect", toUtf8(name));
    }

    if (isSkipped(name) && enabled) {
        // The host's skip list wins the same way; the preference is still stored,
        // so it applies as soon as the host stops skipping the plugin.
        VN_LOGW("Plugin '{}' is skipped by the host; enabling it here has no effect until the host stops skipping it", toUtf8(name));
    }

    if (ConfigManager* cfg = hostConfigManager(); cfg != nullptr) {
        std::vector<String> disabled = userDisabledFromConfig();
        const auto          it       = std::find(disabled.begin(), disabled.end(), name);
        if (enabled) {
            if (it == disabled.end()) {
                return true; // Already enabled.
            }
            disabled.erase(it);
        }
        else {
            if (it != disabled.end()) {
                return true; // Already disabled.
            }
            disabled.push_back(name);
        }
        cfg->setStringArray(disabledConfigKey(), disabled);
        VN_LOGI("Plugin '{}' is now {}; the change takes effect at the next start", toUtf8(name), enabled ? "enabled" : "disabled");
        return true;
    }

    // No config manager: the preference only lives for this process.
    const auto it = std::find(d->disabled_fallback.begin(), d->disabled_fallback.end(), name);
    if (enabled) {
        if (it != d->disabled_fallback.end()) {
            d->disabled_fallback.erase(it);
        }
    }
    else if (it == d->disabled_fallback.end()) {
        d->disabled_fallback.push_back(name);
    }
    return true;
}

bool PluginManager::setPluginEnabledForProduct(const String& name, bool enabled)
{
    if (name.empty()) {
        VN_LOGW("Cannot enable or disable a plugin without a name");
        return false;
    }

    const String& product_id = productId();
    if (product_id.empty()) {
        // No product domain means no scope to write: the preference would name nobody.
        VN_LOGW("Plugin '{}': this process names no product, so there is no per-product preference to record", toUtf8(name));
        return false;
    }

    const PluginEntry* entry = findDiscovered(d->discovered, name);
    if (entry != nullptr && entry->scope == PluginScope::BuiltIn) {
        VN_LOGW("Plugin '{}' is provided by the application and cannot be disabled; ask the application to stop shipping it", toUtf8(name));
        return false;
    }

    const PolicySnapshot policy = readPolicy(pluginRegistrations(), d->disabled_fallback, d->product_disabled_fallback);
    const auto         location = entry != nullptr ? entry->path : std::filesystem::path{};

    // The union only narrows: when the every-product key already names it, nothing this door records would load it.
    if (enabled && policy.isDisabledByUser(name) && !policy.isDisabledForThisProduct(name)) {
        VN_LOGW("Plugin '{}' is disabled for every product; enabling it for '{}' alone would need a per-product override, which is not supported",
                toUtf8(name),
                toUtf8(product_id));
        return false;
    }
    if (policy.isPolicyDisabled(name, location) && enabled) {
        VN_LOGW("Plugin '{}' is disabled for all users by its registration file; enabling it here has no effect", toUtf8(name));
    }
    if (isSkipped(name) && enabled) {
        VN_LOGW("Plugin '{}' is skipped by the host; enabling it here has no effect until the host stops skipping it", toUtf8(name));
    }

    const String key = productDisabledConfigKey(product_id);

    if (ConfigManager* cfg = hostConfigManager(); cfg != nullptr) {
        std::vector<String> disabled = cfg->getStringArray(key);
        const auto          it       = std::find(disabled.begin(), disabled.end(), name);
        if (enabled) {
            if (it == disabled.end()) {
                return true; // Nothing narrower than "load it here" was recorded.
            }
            disabled.erase(it);
        }
        else {
            if (it != disabled.end()) {
                return true; // Already disabled for this product.
            }
            disabled.push_back(name);
        }
        cfg->setStringArray(key, disabled);
        VN_LOGI("Plugin '{}' is now {} for product '{}'; the change takes effect at the next start",
                toUtf8(name),
                enabled ? "enabled" : "disabled",
                toUtf8(product_id));
        return true;
    }

    // No config manager: the per-product preference only lives for this process.
    const auto it = std::find(d->product_disabled_fallback.begin(), d->product_disabled_fallback.end(), name);
    if (enabled) {
        if (it != d->product_disabled_fallback.end()) {
            d->product_disabled_fallback.erase(it);
        }
    }
    else if (it == d->product_disabled_fallback.end()) {
        d->product_disabled_fallback.push_back(name);
    }
    return true;
}

std::vector<PluginRegistration> PluginManager::pluginRegistrations() const
{
    std::vector<PluginRegistration> registrations;
    for (const auto& root : registrationDirectories()) {
        // The roots are already in precedence order: the per-user ones first, and within a scope this product's root
        // before the shared one.
        auto found = registrationsIn(root.path, root.scope, root.domain, root.product_id);
        registrations.insert(registrations.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
    }
    return registrations;
}

PluginInstallResult PluginManager::installPlugin(const String& path, PluginScope scope, PluginDomain domain)
{
    if (path.empty()) {
        VN_LOGW("Cannot install a plugin from an empty location");
        return PluginInstallResult::refused(PluginInstallRefusal::InvalidSource, String(u8"the plugin location is empty"));
    }
    if (scope == PluginScope::BuiltIn) {
        VN_LOGW("Refusing to install '{}' as an application-provided plugin; what ships with the application is not installed by the user", toUtf8(path));
        return PluginInstallResult::refused(PluginInstallRefusal::ScopeRefused,
                                            String(u8"what ships with the application is not installed by the user"));
    }
    if (domain == PluginDomain::Product && PluginManager::productId().empty()) {
        VN_LOGW("Cannot install plugin '{}' as a product plugin: this application has no product id", toUtf8(path));
        return PluginInstallResult::refused(PluginInstallRefusal::NoProductRoot,
                                            String(u8"this application has no product id to install a product plugin into"));
    }

    // Relative paths are resolved here and now: the copy is made now, so what the user pointed at is what is
    // installed, and the registration records the bundle this call created rather than the source.
    std::error_code             ec;
    const std::filesystem::path location = std::filesystem::absolute(toPath(path), ec).lexically_normal();
    if (!std::filesystem::exists(location, ec)) {
        VN_LOGW("Cannot install plugin '{}': it does not exist", toUtf8(location));
        return PluginInstallResult::refused(PluginInstallRefusal::InvalidSource,
                                            String(u8"the plugin location does not exist"));
    }

    // One install carries exactly one plugin: the bundle and the registration are named after it, so "uninstall"
    // means "delete this one bundle". A folder holding several plugins is installed one at a time; a hand-written
    // registration may still point at a whole directory of libraries (C12).
    const auto libraries = pluginLibrariesIn(location);
    if (libraries.empty()) {
        VN_LOGW("Cannot install '{}': it holds no plugin library", toUtf8(location));
        return PluginInstallResult::refused(PluginInstallRefusal::NotOnePlugin,
                                            String(u8"the location holds no plugin library"));
    }
    if (libraries.size() > 1) {
        VN_LOGW("Cannot install '{}': it holds {} plugin libraries. Install them one at a time; a registration "
                "written by hand may point at the whole directory.",
                toUtf8(location),
                libraries.size());
        return PluginInstallResult::refused(PluginInstallRefusal::NotOnePlugin,
                                            String(u8"the location holds more than one plugin library; install them one at a time"));
    }
    const std::filesystem::path module = libraries.front();

    // Reading the metadata is also the ABI handshake: installing a library this host cannot load would only
    // produce the same warning on every later start.
    const QueriedLibrary queried = queryLibrary(module);
    if (!queried.rejection.empty()) {
        VN_LOGW("{}", toUtf8(queried.rejection));
        return PluginInstallResult::refused(PluginInstallRefusal::UnusablePlugin, queried.rejection);
    }
    if (queried.info == nullptr) {
        VN_LOGW("Cannot install '{}': it is not a Vine plugin (the library declares no plugin metadata)", toUtf8(module));
        return PluginInstallResult::refused(PluginInstallRefusal::UnusablePlugin,
                                            String(u8"the library declares no plugin metadata"));
    }

    // The bundle and the registration share the id: the plugin name when it can be a file name, the module's stem
    // otherwise. The id is only an identifier - the identity stays the library's PluginInfo (C6) - but naming the
    // bundle after the plugin makes a reinstall replace it instead of adding a second copy.
    String id = queried.info->name;
    if (!isUsableRegistrationId(id)) {
        id = String(module.stem().u8string());
    }
    if (!isUsableRegistrationId(id)) {
        VN_LOGW("Cannot install plugin '{}': '{}' cannot be used as a file name", toUtf8(module), toUtf8(id));
        return PluginInstallResult::refused(PluginInstallRefusal::InvalidId,
                                            String(u8"the plugin name cannot be used as a file name"));
    }

    // The root to install into: the one matching scope and domain, plus the bundle root beside it. A per-user
    // install needs no privilege; a system one needs write access, so a normal user has none and is offered the
    // per-user scope instead.
    std::filesystem::path directory;
    std::filesystem::path install_root;
    for (const auto& root : registrationDirectories()) {
        if (root.scope != scope || root.domain != domain) {
            continue;
        }
        if (!ensureDirectory(root.path) || !ensureDirectory(root.install)) {
            continue;
        }
        directory    = root.path;
        install_root = root.install;
        break;
    }
    if (directory.empty()) {
        VN_LOGW("Cannot install plugin '{}': the application has no writable {} plugin directory for the {} domain",
                toUtf8(location),
                scope == PluginScope::User ? "per-user" : "system",
                domain == PluginDomain::Product ? "product" : "shared");
        return PluginInstallResult::refused(PluginInstallRefusal::RootNotWritable,
                                            String(u8"no writable plugin directory exists for that scope; check permissions or install for the current user only"));
    }

    // The bundle is staged beside its destination and renamed over it: a reinstall never leaves a half-copied
    // bundle behind, and repairing an install from the bundle that is being replaced still works.
    const std::filesystem::path bundle = install_root / toPath(id);
    std::filesystem::path       staging = bundle;
    staging += kInstallingSuffix;
    std::filesystem::remove_all(staging, ec);
    if (!ensureDirectory(staging)) {
        VN_LOGW("Cannot install plugin '{}': '{}' cannot be created", toUtf8(module), toUtf8(staging));
        return PluginInstallResult::refused(PluginInstallRefusal::WriteFailed,
                                            String(u8"the staged plugin directory could not be created"));
    }

    // The module and the private directory beside it (2.6): the layout the build produced is the layout that is
    // installed, so nothing is renamed and the module's own RPATH / AddDllDirectory entry keeps resolving.
    // Each step owns its error_code: probing for the (usually absent) private directory is not a failure, and
    // is_directory() sets one for a path that does not exist.
    std::error_code             copy_ec;
    const std::filesystem::path private_dir = module.parent_path() / module.stem();
    std::filesystem::copy_file(module, staging / module.filename(), std::filesystem::copy_options::overwrite_existing, copy_ec);
    if (!copy_ec) {
        std::error_code probe_ec;
        if (std::filesystem::is_directory(private_dir, probe_ec)) {
            std::filesystem::copy(private_dir,
                                  staging / private_dir.filename(),
                                  std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing,
                                  copy_ec);
        }
    }
    if (copy_ec) {
        VN_LOGW("Cannot install plugin '{}': it could not be copied to '{}' ({})", toUtf8(module), toUtf8(staging), copy_ec.message());
        std::filesystem::remove_all(staging, ec);
        return PluginInstallResult::refused(PluginInstallRefusal::WriteFailed,
                                            String(u8"the plugin could not be copied into the plugin directory"));
    }

    // The swap: the bundle that is already there is moved aside, the staged one takes its place, and only then is the
    // previous one deleted. Deleting it first would lose the previous install when the rename then fails, which is not
    // what the header promises (@note in PluginManager.hpp); moving it aside also turns "the module is still mapped"
    // into one clear message instead of a rename over an occupied path. Each step owns its error_code, so a probe never
    // reads as a failure of the step before it.
    std::filesystem::path previous = bundle;
    previous += kPreviousSuffix;

    std::error_code swap_ec;
    const bool      had_previous = std::filesystem::exists(bundle, swap_ec);
    if (had_previous) {
        std::filesystem::remove_all(previous, swap_ec); // A leftover from an interrupted run.
        std::filesystem::rename(bundle, previous, swap_ec);
        if (swap_ec) {
            // Windows locks a mapped DLL and the directory that holds it, so a reinstall of a loaded plugin fails here.
            VN_LOGW("Cannot install plugin '{}': the bundle already installed, '{}', cannot be moved aside ({}); is the "
                    "plugin still loaded? The existing install was left in place",
                    toUtf8(module),
                    toUtf8(bundle),
                    swap_ec.message());
            std::filesystem::remove_all(staging, swap_ec);
            return PluginInstallResult::refused(PluginInstallRefusal::BundleBusy,
                                                String(u8"the installed plugin bundle is in use; restart the application and try again"));
        }
    }
    std::filesystem::rename(staging, bundle, swap_ec);
    if (swap_ec) {
        VN_LOGW("Cannot install plugin '{}': '{}' could not be put in place ({})", toUtf8(module), toUtf8(bundle), swap_ec.message());
        if (had_previous) {
            std::error_code restore_ec;
            std::filesystem::rename(previous, bundle, restore_ec);
        }
        std::filesystem::remove_all(staging, swap_ec);
        return PluginInstallResult::refused(PluginInstallRefusal::WriteFailed,
                                            String(u8"the staged plugin could not be put in place"));
    }
    std::filesystem::remove_all(previous, swap_ec);

    PluginRegistration registration;
    registration.path    = String(bundle.u8string());
    registration.name    = queried.info->name;
    registration.uuid    = queried.info->uuid;
    registration.enabled = true;

    std::filesystem::path target = directory / toPath(id);
    target += kRegistrationExtension;

    // Last, so that a failure above leaves no registration pointing at a bundle that is not there.
    if (!writeRegistrationFile(target, registration)) {
        return PluginInstallResult::refused(PluginInstallRefusal::WriteFailed,
                                            String(u8"the plugin was copied but its registration file could not be written"));
    }

    VN_LOGI("Plugin '{}' installed as '{}' in '{}'; it is loaded at the next start", toUtf8(module), toUtf8(id), toUtf8(bundle));
    return PluginInstallResult::installed(std::move(id));
}

PluginUninstallResult PluginManager::uninstallPlugin(const String& id, PluginScope scope, PluginDomain domain)
{
    // The id is a file name inside the registration directory; refuse anything that
    // could reach outside it (see installPlugin()).
    if (!isUsableRegistrationId(id)) {
        VN_LOGW("Cannot uninstall plugin registration '{}': it is not a usable registration id", toUtf8(id));
        return PluginUninstallResult::refused(PluginUninstallRefusal::InvalidId,
                                              String(u8"it is not a usable registration id"));
    }

    // The registration lives in the root matching scope and domain: an AllUsers file with the same id in another root
    // is a different registration, and so is the shared one when a product registration is meant.
    for (const auto& root : registrationDirectories()) {
        if (root.scope != scope || root.domain != domain) {
            continue;
        }
        std::filesystem::path file = root.path / toPath(id);
        file += kRegistrationExtension;

        std::error_code ec;
        if (!std::filesystem::is_regular_file(file, ec)) {
            continue;
        }

        // Read before deleting: the payload to remove is whatever the registration points at, and only while that is
        // a bundle inside this root's install directory. A registration may point at a build tree or at a library the
        // user owns; uninstalling then removes the registration and leaves those files alone (G10).
        const std::optional<PluginRegistration> registration = parseRegistration(file, root.scope, root.domain, root.product_id, id);
        if (!std::filesystem::remove(file, ec)) {
            VN_LOGW("Cannot remove plugin registration '{}': {}", toUtf8(file), ec.message());
            return PluginUninstallResult::refused(PluginUninstallRefusal::WriteFailed,
                                                  String(u8"the registration file could not be removed"));
        }

        const std::filesystem::path registered = registration.has_value() ? toPath(registration->path) : std::filesystem::path{};
        if (!registered.empty() && isWithin(root.install, registered) && std::filesystem::is_directory(registered, ec)) {
            std::filesystem::remove_all(registered, ec);
            if (ec) {
                // The registration is gone, so the plugin no longer loads; what is left is a stray directory, not a
                // registration, and reporting a failed uninstall would be wrong.
                VN_LOGW("Plugin '{}' is no longer registered, but '{}' could not be removed: {}", toUtf8(id), toUtf8(registered), ec.message());
                return PluginUninstallResult::removed();
            }
            VN_LOGI("Plugin '{}' uninstalled: '{}' and its registration were removed", toUtf8(id), toUtf8(registered));
        }
        else {
            VN_LOGI("Plugin registration '{}' removed; the files it points at were left in place", toUtf8(file));
        }
        return PluginUninstallResult::removed();
    }
    return PluginUninstallResult::refused(PluginUninstallRefusal::NotFound,
                                          String(u8"no registration with that id exists in the named scope"));
}

std::vector<String> PluginManager::loadedNames() const
{
    std::vector<String> result;
    result.reserve(d->plugins.size());
    for (const auto& lp : d->plugins) {
        result.push_back(lp.name);
    }
    return result;
}

std::vector<rptr<Plugin>> PluginManager::loadedPlugins() const
{
    std::vector<rptr<Plugin>> result;
    result.reserve(d->plugins.size());
    for (const auto& lp : d->plugins) {
        result.push_back(lp.plugin);
    }
    return result;
}

std::vector<CommandInfo> PluginManager::commandInfosForPlugin(const String& name) const
{
    auto* instance = plugin(name);
    return instance ? instance->commandInfos() : std::vector<CommandInfo>{};
}

std::vector<rptr<const ConfigItem>> PluginManager::configItemsForPlugin(const String& name) const
{
    auto* instance = plugin(name);
    return instance ? instance->configItems() : std::vector<rptr<const ConfigItem>>{};
}

VN_APPFW_NS_END
