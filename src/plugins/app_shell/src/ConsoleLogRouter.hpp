#pragma once

#include <memory>

#include <vine/String.hpp>
#include <vine/logging/LogLevel.hpp>

namespace vn::appfw
{

class ConfigManager;
class PluginLoadContext;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class ConsolePanel;

} // namespace vn::appfw::gui

namespace vn::app_shell
{

/**
 * @brief Config key of the console log level.
 *
 * @details
 * - `logging.console_level` is a Choice item (`logging::levelName()` values) under Logging / Console.
 * - `off` stops forwarding default-logger records to the console destination while the logger's other
 *   destinations continue.
 *
 * @return The dot-separated ConfigManager path; lives as long as the process.
 */
const String& consoleLogLevelConfigKey();

/**
 * @brief Returns the translated display label for one console log level.
 *
 * @param level Log level to label.
 * @return The display text in the current language.
 */
String consoleLogLevelLabel(logging::LogLevel level);

/**
 * @brief Reads the console log level from the configuration manager.
 *
 * @param config Configuration manager; borrowed.
 * @return The stored level, or `Info` when the value is absent or unknown.
 */
logging::LogLevel consoleLogLevelFromConfig(const vn::appfw::ConfigManager& config);

/**
 * @brief Writes the console log level as its stable `levelName()` string.
 *
 * @param config Configuration manager; borrowed.
 * @param level Level to store.
 */
void setConsoleLogLevel(vn::appfw::ConfigManager& config, logging::LogLevel level);

/**
 * @brief Routes default-logger records to the console panel and owns the console log level.
 *
 * @details
 * - Installs one forwarding destination (`LogSink`) on the default logger and keeps its threshold in step with
 *   `logging.console_level`, including whole-configuration replacements.
 * - Registers the Choice config item when a load context is given, migrates the legacy `logging.console_enabled`
 *   boolean once, and contributes the `Console log level` submenu to the panel's output context menu.
 * - On destruction it clears the panel's provider while the panel is alive, silences the destination (`Off`),
 *   disconnects the configuration subscription and drops its sink handle. The forwarding destination stays attached
 *   to the default logger (sink removal is not synchronized with logging); its threshold is `Off`, so the callback
 *   is never entered after unload.
 *
 * @note The object is owned by AppShellPlugin for the loaded shell; the panel and configuration manager are borrowed.
 */
class ConsoleLogRouter final {
  public:
    /**
     * @brief Installs the console-log destination, configuration link and menu contribution.
     *
     * @param panel Console panel receiving records and the menu contribution; must not be null.
     * @param context Load context used to register the config item; may be null.
     */
    ConsoleLogRouter(vn::appfw::gui::ConsolePanel* panel, vn::appfw::PluginLoadContext* context);

    /// Clears the menu provider, silences the destination and disconnects the configuration link.
    ~ConsoleLogRouter();

    ConsoleLogRouter(const ConsoleLogRouter&)            = delete;
    ConsoleLogRouter& operator=(const ConsoleLogRouter&) = delete;
    ConsoleLogRouter(ConsoleLogRouter&&)                 = delete;
    ConsoleLogRouter& operator=(ConsoleLogRouter&&)      = delete;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace vn::app_shell
