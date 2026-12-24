#include "ConsoleLogRouter.hpp"

#include <array>
#include <string>
#include <utility>
#include <vector>

#include <QPointer>
#include <QWidget>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/ConfigItem.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/ConfigStandard.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/ConsolePanel.hpp>
#include <vine/logging/Log.hpp>
#include <vine/logging/LogSink.hpp>

namespace vn::app_shell
{

namespace
{

/// Canonical level order shared by the configuration choices and the context-menu submenu.
constexpr std::array<logging::LogLevel, 7> kConsoleLogLevels{
    logging::LogLevel::Trace, logging::LogLevel::Debug, logging::LogLevel::Info,    logging::LogLevel::Warn,
    logging::LogLevel::Error, logging::LogLevel::Critical, logging::LogLevel::Off,
};

/**
 * @brief Config key of the removed boolean routing switch, read once for migration.
 *
 * @return The legacy key.
 */
const String& legacyConsoleLogConfigKey()
{
    static const String s_key(u8"logging.console_enabled");
    return s_key;
}

/**
 * @brief Encodes a level as the stable configuration value (`logging::levelName()`).
 *
 * @param level Level to encode.
 * @return The configuration string.
 */
String consoleLogLevelValue(logging::LogLevel level)
{
    return String::fromUtf8(logging::levelName(level));
}

/**
 * @brief Maps a log level to the console's semantic message type.
 *
 * @param level Log level.
 * @return The corresponding console message type.
 */
vn::appfw::gui::ConsoleMessageType toConsoleType(logging::LogLevel level)
{
    switch (level) {
    case logging::LogLevel::Warn: return vn::appfw::gui::ConsoleMessageType::Warning;
    case logging::LogLevel::Error:
    case logging::LogLevel::Critical: return vn::appfw::gui::ConsoleMessageType::Error;
    default: return vn::appfw::gui::ConsoleMessageType::Normal;
    }
}

/**
 * @brief Migrates `logging.console_enabled` to the level key once and removes the legacy key.
 *
 * @param config Configuration manager to migrate; a present level key wins over the legacy boolean.
 */
void migrateLegacyConsoleLogConfig(vn::appfw::ConfigManager& config)
{
    const String& legacy_key = legacyConsoleLogConfigKey();
    if (!config.contains(legacy_key)) {
        return;
    }

    if (!config.contains(consoleLogLevelConfigKey())) {
        const bool enabled = config.getBool(legacy_key, true);
        setConsoleLogLevel(config, enabled ? logging::LogLevel::Info : logging::LogLevel::Off);
    }
    config.remove(legacy_key);
}

} // namespace

const String& consoleLogLevelConfigKey()
{
    static const String s_key(u8"logging.console_level");
    return s_key;
}

String consoleLogLevelLabel(logging::LogLevel level)
{
    switch (level) {
    case logging::LogLevel::Trace: return vn::appfw::translate("app_shell", "Trace");
    case logging::LogLevel::Debug: return vn::appfw::translate("app_shell", "Debug");
    case logging::LogLevel::Info: return vn::appfw::translate("app_shell", "Info");
    case logging::LogLevel::Warn: return vn::appfw::translate("app_shell", "Warning");
    case logging::LogLevel::Error: return vn::appfw::translate("app_shell", "Error");
    case logging::LogLevel::Critical: return vn::appfw::translate("app_shell", "Critical");
    case logging::LogLevel::Off: return vn::appfw::translate("app_shell", "Off");
    }
    return vn::appfw::translate("app_shell", "Info");
}

logging::LogLevel consoleLogLevelFromConfig(const vn::appfw::ConfigManager& config)
{
    const String value = config.getString(consoleLogLevelConfigKey(), consoleLogLevelValue(logging::LogLevel::Info));
    return logging::parseLevel(value.std_str_view());
}

void setConsoleLogLevel(vn::appfw::ConfigManager& config, logging::LogLevel level)
{
    config.setString(consoleLogLevelConfigKey(), consoleLogLevelValue(level));
}

struct ConsoleLogRouter::Impl {
    vn::appfw::gui::ConsolePanel* panel = nullptr;
    QPointer<QWidget>             panel_guard;
    logging::LogSink              sink;
    vn::Connection                config_changed;

    /**
     * @brief Re-reads the configured level and applies it to the forwarding destination.
     */
    void applyLevelFromConfig()
    {
        const vn::appfw::ConfigManager* cfg = nullptr;
        if (const auto* app = vn::appfw::Application::current(); app != nullptr) {
            cfg = app->configManager();
        }
        sink.setLevel(cfg != nullptr ? consoleLogLevelFromConfig(*cfg) : logging::LogLevel::Info);
    }

    /**
     * @brief Builds the console-log-level submenu from the current configuration.
     *
     * @return One submenu entry, or empty when no configuration manager is available.
     */
    std::vector<vn::appfw::gui::ConsoleMenuEntry> buildMenuEntries() const
    {
        const vn::appfw::ConfigManager* cfg = nullptr;
        if (const auto* app = vn::appfw::Application::current(); app != nullptr) {
            cfg = app->configManager();
        }
        if (cfg == nullptr) {
            return {};
        }

        const logging::LogLevel current = consoleLogLevelFromConfig(*cfg);
        vn::appfw::gui::ConsoleMenuEntry submenu;
        submenu.text = vn::appfw::translate("app_shell", "Console log level");
        submenu.submenu.reserve(kConsoleLogLevels.size());
        for (const logging::LogLevel level : kConsoleLogLevels) {
            vn::appfw::gui::ConsoleMenuEntry entry;
            entry.text    = consoleLogLevelLabel(level);
            entry.checked = (level == current);
            entry.on_trigger = [level] {
                vn::appfw::ConfigManager* current_cfg = nullptr;
                if (auto* app = vn::appfw::Application::current(); app != nullptr) {
                    current_cfg = app->configManager();
                }
                if (current_cfg != nullptr) {
                    setConsoleLogLevel(*current_cfg, level);
                }
            };
            submenu.submenu.push_back(std::move(entry));
        }
        return { std::move(submenu) };
    }
};

ConsoleLogRouter::ConsoleLogRouter(vn::appfw::gui::ConsolePanel* panel, vn::appfw::PluginLoadContext* context)
  : impl(std::make_unique<Impl>())
{
    impl->panel       = panel;
    impl->panel_guard = panel->impl<QWidget>();

    if (context != nullptr) {
        // The choice list uses the canonical level order (the same order as the context-menu submenu).
        vn::appfw::ConfigItem item(consoleLogLevelConfigKey(), vn::appfw::translate("app_shell", "Console log level"),
                                   vn::appfw::ConfigItemType::Choice);
        item.description(vn::appfw::translate("app_shell", "Minimum level of default-logger records shown in the console panel"))
            .defaultValue(consoleLogLevelValue(logging::LogLevel::Info))
            .choices({
                { consoleLogLevelValue(logging::LogLevel::Trace), consoleLogLevelLabel(logging::LogLevel::Trace) },
                { consoleLogLevelValue(logging::LogLevel::Debug), consoleLogLevelLabel(logging::LogLevel::Debug) },
                { consoleLogLevelValue(logging::LogLevel::Info), consoleLogLevelLabel(logging::LogLevel::Info) },
                { consoleLogLevelValue(logging::LogLevel::Warn), consoleLogLevelLabel(logging::LogLevel::Warn) },
                { consoleLogLevelValue(logging::LogLevel::Error), consoleLogLevelLabel(logging::LogLevel::Error) },
                { consoleLogLevelValue(logging::LogLevel::Critical), consoleLogLevelLabel(logging::LogLevel::Critical) },
                { consoleLogLevelValue(logging::LogLevel::Off), consoleLogLevelLabel(logging::LogLevel::Off) },
            });
        static_cast<void>(context->registerConfigItem(vn::appfw::StandardCategory::Logging, vn::appfw::StandardGroup::Console, item));
    }

    if (auto* app = vn::appfw::Application::current(); app != nullptr) {
        if (auto* cfg = app->configManager(); cfg != nullptr) {
            migrateLegacyConsoleLogConfig(*cfg);
            impl->config_changed = cfg->changed.connect([this](vn::appfw::ConfigManager&, vn::appfw::ConfigChangedEventArgs& args) {
                if (args.key() == consoleLogLevelConfigKey() || args.key().empty()) {
                    impl->applyLevelFromConfig();
                }
            });
        }
    }

    // The forwarding destination marshals UI updates to the application thread; the QPointer guard turns a panel
    // already destroyed by its owner into a no-op. The sink's own threshold (not a callback-side flag) filters records
    // before this callback runs.
    impl->sink = logging::LogSink::function(
        [panel = panel, guard = impl->panel_guard](logging::LogLevel level, const std::string& message) {
            if (guard.isNull() || vn::appfw::Application::current() == nullptr) {
                return;
            }
            String     text = String::fromUtf8(std::string_view(message.data(), message.size()));
            const auto type = toConsoleType(level);
            if (vn::appfw::MainThreadDispatcher::isMainThread() || !vn::appfw::MainThreadDispatcher::hasEventLoop()) {
                // Main-thread record, or no event loop to marshal onto: append synchronously so it stays in order
                // relative to command output (e.g. "Executing ..." appears before the command prints its result).
                panel->append(type, text);
            }
            else {
                static_cast<void>(vn::appfw::MainThreadDispatcher::postToMainThread(
                    [panel, guard, type, text = std::move(text)]() mutable {
                        if (!guard.isNull()) {
                            panel->append(type, text);
                        }
                    }));
            }
        });
    logging::defaultLogger().addSink(impl->sink);
    impl->applyLevelFromConfig();

    impl->panel->setOutputContextMenuProvider([impl_ptr = impl.get()] { return impl_ptr->buildMenuEntries(); });
}

ConsoleLogRouter::~ConsoleLogRouter()
{
    if (impl->panel != nullptr && !impl->panel_guard.isNull()) {
        impl->panel->setOutputContextMenuProvider({});
    }
    // Silence the forwarding destination while the logging module still exists; spdlog checks this threshold before
    // calling the callback, so the callback code is never entered after the plugin is unloaded.
    impl->sink.setLevel(logging::LogLevel::Off);
    impl->config_changed.disconnect();
}

} // namespace vn::app_shell
