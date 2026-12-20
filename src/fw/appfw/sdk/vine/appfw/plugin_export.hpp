#pragma once

#include "appfw_global.hpp"

#include "Plugin.hpp"
#include "command_export.hpp"

/**
 * @brief Export visibility for plugin entry points.
 *
 * Vine plugin DLLs use this to export their entry points. The header is meant
 * for plugin authors only; it must not be included by appfw itself.
 */
#if defined(_WIN32) || defined(_WIN64)
#    define VN_PLUGIN_EXPORT __declspec(dllexport)
// The metadata blob is placed in its own read-only section: it is data, not code, and nothing references it (the host
// reads it from the FILE). `allocate` only SELECTS the section for a definition the compiler has already decided to
// emit - it does not force emission: an unreferenced internal-linkage constant is not emitted at all (no section, no
// bytes), and /GL drops an unreferenced external one. Exporting the definition is what keeps it on every MSVC link;
// it is the equivalent of `__attribute__((used))` below, and it is why the blob has external linkage.
#    pragma section(".vninfo", read)
#    define VN_PLUGIN_INFO_BLOB_ATTR __declspec(allocate(".vninfo")) __declspec(dllexport)
#else
#    define VN_PLUGIN_EXPORT __attribute__((visibility("default")))
// `used` is what stops the compiler from discarding a constant nothing refers to; no `--gc-sections` is used by the
// framework's build, and a plugin's own build that enables it must keep this section (see the blob note in Plugin.hpp).
#    define VN_PLUGIN_INFO_BLOB_ATTR __attribute__((used))
#endif

extern "C"
{
    /**
     * @brief ABI handshake: the first entry point the host calls on a plugin.
     *
     * Reports what the library was compiled with (see PluginAbi). The host calls
     * this before reading anything else the plugin declares, and refuses the library
     * when the revision differs or when the entry point is missing entirely - which
     * is what a library built before this handshake existed looks like.
     *
     * @return The library's build description; never null.
     */
    VN_PLUGIN_EXPORT const vn::appfw::PluginAbi* vinePluginAbi();

    /**
     * @brief Plugin query entry point; returns the plugin metadata.
     *
     * No side effects; doubles as the "is this a Vine plugin" detection. The host
     * only calls it after vinePluginAbi() reported a compatible revision.
     *
     * @return The plugin metadata, or nullptr.
     */
    VN_PLUGIN_EXPORT const vn::appfw::PluginInfo* vinePluginQuery();

    /**
     * @brief Plugin create entry point; returns the DLL-global plugin instance.
     *
     * The instance is owned by the DLL and returned on every call.
     *
     * @return The plugin instance.
     */
    VN_PLUGIN_EXPORT vn::appfw::Plugin* vinePluginCreate();

    /**
     * @brief Registers the plugin's commands (VN_DECLARE_COMMAND) with the host.
     *
     * Runs inside the plugin module and flushes that module's own command queue
     * (see VN_DEFINE_MODULE_COMMAND_QUEUE()), so exactly the commands this plugin
     * declared are registered. Called by the PluginManager while it loads the
     * plugin; a plugin that is only discovered - disabled, skipped or otherwise not
     * loaded - never reaches this entry point, and its commands stay in its own
     * queue instead of being registered by another plugin.
     *
     * @param manager Command manager to register into.
     */
    VN_PLUGIN_EXPORT void vinePluginRegisterCommands(vn::appfw::CommandManager* manager);
}

/**
 * @brief The metadata argument list, in the order the blob builder takes it.
 *
 * @details
 * - One spelling of the order: the blob is sized and built from the same list, so a field inserted in one call cannot
 *   be missing from the other. The arguments are passed through explicitly because a macro cannot read the parameters
 *   of the macro that calls it.
 */
#define VN_PLUGIN_METADATA_ARGS(uuid, framework_version, plugin_name, display_name, version, min_framework_version, description, vendor, email,                \
                                repo, icon, dependencies)                                                                                                      \
    uuid, framework_version, plugin_name, display_name, version, min_framework_version, description, vendor, email, repo, icon, dependencies

/**
 * @brief Defines a plugin's entry points, and the metadata blob a host can read without loading it.
 *
 * Must be used exactly once per plugin library: besides the four entry points it
 * defines that library's command queue (VN_DEFINE_MODULE_COMMAND_QUEUE()), which is
 * what keeps the commands of one plugin from being flushed by another.
 *
 * The entry points are the ABI handshake (vinePluginAbi, reporting this SDK's
 * VN_APPFW_PLUGIN_ABI_VERSION and VN_APPFW_VERSION), the metadata query, the create
 * entry and the command registration. Adding the handshake changed no macro
 * argument, but a library built before it is refused by a current host, so plugins
 * must be rebuilt.
 *
 * It also defines `vnPluginInfoBlob`: the same metadata, encoded so a host can read it
 * from the module FILE without loading the module (see kPluginInfoBlobMagic in
 * Plugin.hpp). That is what lets a host list a plugin whose static initialization
 * assumes another host, instead of aborting on it during discovery. The blob is an
 * index only - vinePluginAbi() and vinePluginQuery() stay the authority when the
 * module is loaded, so no entry point is optional and no plugin has to be rebuilt for
 * the blob to exist.
 *
 * PluginMinFrameworkVersion is the framework release the plugin needs, checked against
 * the host's VN_APPFW_VERSION before the library is loaded. It is what lets a plugin
 * require behaviour an ABI revision cannot express - a new API or a fixed behaviour
 * under an unchanged ABI - and it must be a literal: a value that is not a
 * MAJOR.MINOR.PATCH[-PRERELEASE] version is a compile error here and a refusal at load
 * when it comes from VN_DECLARE_PLUGIN_DYNAMIC.
 *
 * The arguments are compiled into that blob, so they must be constant expressions:
 * literals, not a String built at run time. A plugin whose metadata has to be computed
 * uses VN_DECLARE_PLUGIN_DYNAMIC instead and is discovered by loading it, which is
 * what every plugin did before the blob existed.
 *
 * Usage (PluginDependencies is a braced list, empty when the plugin has no
 * dependencies):
 * @code
 * VN_DECLARE_PLUGIN(MyPlugin, u8"0b6f4f0e-2f4e-4a1e-9c6b-2f7a1d3c5e90", u8"myPlugin", u8"My Plugin", u8"1.0.0", u8"1.0.0",
 *                  u8"Demo plugin", u8"Vine", u8"dev@example.com", u8"https://example.com/myplugin", u8"<svg .../>",
 *                  { u8"base_plugin" })
 * @endcode
 *
 * @param PluginClass The plugin class (default-constructible, derives Plugin).
 * @param PluginUuid Stable plugin identity (see vn::Uuid::parse).
 * @param PluginName Unique plugin name (identifier).
 * @param PluginDisplayName Human-friendly name shown in the UI; may equal PluginName.
 * @param PluginVersion Plugin version.
 * @param PluginMinFrameworkVersion Minimum framework release version the plugin needs (MAJOR.MINOR.PATCH[-PRERELEASE]).
 * @param PluginDescription Plugin description.
 * @param PluginVendor Plugin vendor/author.
 * @param PluginEmail Vendor contact address shown in the plugin manager; may be empty.
 * @param PluginRepo Repository or issue tracker URL shown in the plugin manager; may be empty.
 * @param PluginIcon Inline SVG source used as the plugin icon; empty uses the host's default icon.
 * @param PluginDependencies Braced list of plugin names this plugin requires.
 */
#define VN_DECLARE_PLUGIN(...)                                                                                                                                 \
    VN_DETAIL_PLUGIN_METADATA_BLOB(__VA_ARGS__)                                                                                                                \
    VN_DETAIL_PLUGIN_ENTRY_POINTS(__VA_ARGS__)

/**
 * @brief Defines a plugin's entry points only, for metadata that is computed rather than declared.
 *
 * @details
 * - The arguments may be ordinary expressions, so a plugin can build its description from what it links (a fixture
 *   proving its private dependency, a build-stamped string).
 * - Such a plugin carries no metadata blob: a host discovers it by loading it, exactly as before the blob existed, so
 *   its static initializers run during discovery. `VN_DECLARE_PLUGIN` is the spelling to prefer - it is what lets a
 *   host list the plugin without running them.
 *
 * @param PluginClass The plugin class (default-constructible, derives Plugin).
 * @param PluginUuid Stable plugin identity (see vn::Uuid::parse).
 * @param PluginName Unique plugin name (identifier).
 * @param PluginDisplayName Human-friendly name shown in the UI; may equal PluginName.
 * @param PluginVersion Plugin version.
 * @param PluginMinFrameworkVersion Minimum framework release version the plugin needs; checked when the library is
 *        loaded, because these arguments need not be constant expressions.
 * @param PluginDescription Plugin description.
 * @param PluginVendor Plugin vendor/author.
 * @param PluginEmail Vendor contact address shown in the plugin manager; may be empty.
 * @param PluginRepo Repository or issue tracker URL shown in the plugin manager; may be empty.
 * @param PluginIcon Inline SVG source used as the plugin icon; empty uses the host's default icon.
 * @param PluginDependencies Braced list of plugin names this plugin requires.
 */
#define VN_DECLARE_PLUGIN_DYNAMIC(...)                                                                                                                         \
    VN_DETAIL_PLUGIN_ENTRY_POINTS(__VA_ARGS__)

/// Emits the metadata blob. Internal to the two macros above; the arguments must be constant expressions.
#define VN_DETAIL_PLUGIN_METADATA_BLOB(PluginClass,                                                                                                            \
                                       PluginUuid,                                                                                                             \
                                       PluginName,                                                                                                             \
                                       PluginDisplayName,                                                                                                      \
                                       PluginVersion,                                                                                                          \
                                       PluginMinFrameworkVersion,                                                                                              \
                                       PluginDescription,                                                                                                      \
                                       PluginVendor,                                                                                                           \
                                       PluginEmail,                                                                                                            \
                                       PluginRepo,                                                                                                             \
                                       PluginIcon,                                                                                                             \
                                       PluginDependencies)                                                                                                     \
    static_assert(::vn::appfw::detail::isFrameworkVersion(PluginMinFrameworkVersion),                                                                          \
                  "VN_DECLARE_PLUGIN: PluginMinFrameworkVersion must be a MAJOR.MINOR.PATCH[-PRERELEASE] version");                                            \
    static constexpr auto vnPluginInfoFrameworkVersion =                                                                                                       \
        ::vn::appfw::detail::pluginInfoBlobText<sizeof(VN_APPFW_VERSION)>(VN_APPFW_VERSION);                                                                   \
    static constexpr auto vnPluginInfoFrameworkText =                                                                                                          \
        std::u8string_view(vnPluginInfoFrameworkVersion.data(), vnPluginInfoFrameworkVersion.size());                                                          \
    VN_PLUGIN_INFO_BLOB_ATTR extern constexpr auto vnPluginInfoBlob =                                                                                          \
        ::vn::appfw::detail::makePluginInfoBlob<::vn::appfw::detail::pluginInfoBlobSize(                                                                       \
            VN_PLUGIN_METADATA_ARGS(PluginUuid, vnPluginInfoFrameworkText, PluginName, PluginDisplayName, PluginVersion, PluginMinFrameworkVersion,           \
                                    PluginDescription, PluginVendor, PluginEmail, PluginRepo, PluginIcon, PluginDependencies))>(                           \
            VN_PLUGIN_METADATA_ARGS(PluginUuid, vnPluginInfoFrameworkText, PluginName, PluginDisplayName, PluginVersion, PluginMinFrameworkVersion,           \
                                    PluginDescription, PluginVendor, PluginEmail, PluginRepo, PluginIcon, PluginDependencies));

/// Emits the four entry points. Internal to the two macros above.
#define VN_DETAIL_PLUGIN_ENTRY_POINTS(PluginClass,                                                                                                             \
                                      PluginUuid,                                                                                                              \
                                      PluginName,                                                                                                              \
                                      PluginDisplayName,                                                                                                       \
                                      PluginVersion,                                                                                                           \
                                      PluginMinFrameworkVersion,                                                                                               \
                                      PluginDescription,                                                                                                       \
                                      PluginVendor,                                                                                                            \
                                      PluginEmail,                                                                                                             \
                                      PluginRepo,                                                                                                              \
                                      PluginIcon,                                                                                                              \
                                      PluginDependencies)                                                                                                      \
    VN_DEFINE_MODULE_COMMAND_QUEUE()                                                                                                                           \
    extern "C" VN_PLUGIN_EXPORT const vn::appfw::PluginAbi* vinePluginAbi()                                                                                    \
    {                                                                                                                                                          \
        static const vn::appfw::PluginAbi s_abi{ VN_APPFW_PLUGIN_ABI_VERSION, VN_APPFW_VERSION };                                                              \
        return &s_abi;                                                                                                                                         \
    }                                                                                                                                                          \
    extern "C" VN_PLUGIN_EXPORT const vn::appfw::PluginInfo* vinePluginQuery()                                                                                 \
    {                                                                                                                                                          \
        static const vn::appfw::PluginInfo s_info{                                                                                                             \
            vn::Uuid::parse(PluginUuid), PluginName, PluginDisplayName, PluginVersion, PluginMinFrameworkVersion, PluginDescription, PluginVendor,            \
            PluginEmail, PluginRepo, PluginIcon, PluginDependencies                                                                                            \
        };                                                                                                                                                     \
        return &s_info;                                                                                                                                        \
    }                                                                                                                                                          \
    extern "C" VN_PLUGIN_EXPORT vn::appfw::Plugin* vinePluginCreate()                                                                                          \
    {                                                                                                                                                          \
        static vn::appfw::Plugin* s_instance = nullptr;                                                                                                        \
        if (s_instance == nullptr) {                                                                                                                           \
            s_instance = new PluginClass();                                                                                                                    \
        }                                                                                                                                                      \
        return s_instance;                                                                                                                                     \
    }                                                                                                                                                          \
    extern "C" VN_PLUGIN_EXPORT void vinePluginRegisterCommands(vn::appfw::CommandManager* manager)                                                            \
    {                                                                                                                                                          \
        vn::appfw::detail::flushQueuedCommands(vn::appfw::detail::moduleCommandQueue(), manager);                                                              \
    }
