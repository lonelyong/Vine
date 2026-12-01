#pragma once

#include "appfw_global.hpp"

#include <filesystem>

#include <vine/String.hpp>

#include "AppInfo.hpp"
#include "HostProfile.hpp"

VN_APPFW_NS_BEGIN

/**
 * @brief Whether the configuration file is read and/or written.
 *
 * @details
 * - `None` neither reads nor writes: a process that must stay out of the user's configuration (a test, a short-lived
 *   tool) uses it even when an explicit path is set.
 * - `ReadOnly` reads and never saves: a query such as `--list-plugins` must see the user's disabled plugins without
 *   rewriting the GUI's file.
 * - `ReadWrite` reads and saves, which is what a normal product run does.
 */
enum class ConfigPersistence : std::uint8_t {
    None,
    ReadOnly,
    ReadWrite,
};

/**
 * @brief Product-level plugin selection.
 *
 * @details
 * - This is the product's answer ("what this build ships and selects"), distinct from the user's `plugins.disabled`
 *   preference and from the run override (`PluginManager::setSkipList()`): three facts with three lifetimes.
 * - `allow` selects roots; a dependency of an allowed root is pulled in transitively. `deny` always wins. `load = false`
 *   selects none, which is what a tool or a test that manages its own plugin list declares.
 */
struct PluginPolicy {
    /// Whether the framework loads plugins during the boot at all.
    bool load = true;

    /// Plugin names (roots) the product selects; empty selects every discovered plugin.
    std::vector<String> allow;

    /// Plugin names the product never loads; wins over `allow` and over the user preference.
    std::vector<String> deny;
};

/**
 * @brief Startup frame ("splash screen") configuration.
 *
 * The frame belongs to the application, not to the framework: it is the application's identity that is shown, and only
 * the application knows whether a frame is wanted at all (a short-lived tool or a test harness does not). It reports the
 * boot itself - which plugins are loading, and what the application is doing around them - through StartupProgress, so
 * nothing here configures the progress display.
 *
 * An application that enables the frame has to end its startup phase (run() does it as the boot's last phase; a host
 * that drives its own boot calls Application::startupEnd() from its own class): the
 * frame stays until then, because the framework cannot know when the application is done starting up. An empty title is
 * resolved to the application name by the frame itself, which is why the name from AppConfig::name is applied before any
 * window is created.
 */
struct SplashConfig {
    /// Whether the application shows a startup frame while it boots.
    bool enabled = false;

    /// Title shown on the frame (UTF-8); empty uses the Qt application name (AppConfig::name).
    String title;

    /// Second line under the title (version, vendor, ...), UTF-8; empty hides the line.
    String subtitle;

    /// Logo image drawn next to the title (SVG or a raster format); empty hides the logo.
    std::filesystem::path logo;
};

/**
 * @brief Declarative configuration of an application.
 *
 * The application constructors apply the settings to the process-wide application: name becomes the Qt application name,
 * organization the Qt organization name, built_in_plugin_dir the application's plugin directory (through the builders),
 * and config_file the persisted configuration (defaulting to Application::defaultConfigFile() under the user's data
 * directory). The UI language is not here: it is a configuration item (`general.language`), so the user can change it the
 * same way as every other setting, and a host that ships a default language ships a configuration file.
 */
struct AppConfig {
    /// Application name (UTF-8), applied as QCoreApplication::applicationName().
    String name;

    ///
    /// Organization name (UTF-8), applied as QCoreApplication::organizationName().
    /// Empty keeps Application::defaultOrganizationName().
    String organization;

    ///
    /// Directory of the plugins that ship with the application
    /// (PluginScope::BuiltIn); empty keeps the default.
    std::filesystem::path built_in_plugin_dir;

    ///
    /// Configuration file to load and save; empty uses
    /// Application::defaultConfigFile().
    std::filesystem::path config_file;

    /// Whether the configuration file is read and/or written; `None` keeps the process out of the user's configuration
    /// (tests, short-lived tools) even when an explicit config_file is set.
    ConfigPersistence config_persistence = ConfigPersistence::ReadWrite;

    /// What this product is: host kind and the capabilities the process provides. The leaf resolves what it
    /// structurally guarantees (a GUI leaf adds Widgets); a product declares Render itself.
    AppHost host;

    /// Stable, lower-case, path-safe product id ("vntest", "meshstudio", "robotstudio", "brepstudio"): it names the product plugin domain
    /// `plugins/vine/<product_id>`. Empty uses the shared domain only.
    String product_id;

    /// Product-level plugin selection; see PluginPolicy. The framework loads the selected roots during the startup
    /// phase, so a host does not write `loadAll()` itself.
    PluginPolicy plugins;

    /// Startup frame shown while the application boots; see SplashConfig.
    SplashConfig splash;

    ///
    /// What the application is: name/version/description/copyright/licence/links/credits. Read back through
    /// Application::appInfo() by every "about" surface; an empty name falls back to name above.
    AppInfo info;
};

VN_APPFW_NS_END
