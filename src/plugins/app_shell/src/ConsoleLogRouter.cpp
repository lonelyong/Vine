#include "ConsoleLogRouter.hpp"

#include <string>
#include <utility>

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

/**
 * @brief Process-wide toggle, initialized to enabled.
 */
std::shared_ptr<std::atomic<bool>>& consoleLogState()
{
    static std::shared_ptr<std::atomic<bool>> s_state = std::make_shared<std::atomic<bool>>(true);
    return s_state;
}

/**
 * @brief Sink installed by installConsoleLogSink().
 *
 * The sink is intentionally leaked (heap-allocated, never freed): the default
 * logger owns a copy of it, and destroying a FunctionSink (which holds a user
 * callback capturing application objects) during static teardown crashes when
 * background logging threads race the logger destruction. Keeping it alive for
 * the process lifetime mirrors the previous plugin-member lifetime.
 */
logging::LogSink*& installedConsoleSink()
{
    static logging::LogSink* s_sink = nullptr;
    return s_sink;
}

/**
 * @brief ConfigManager::changed connection installed by installConsoleLogSink(); assigning to it cancels whatever was installed before.
 */
vn::Connection& installedConfigHandler()
{
    static vn::Connection s_subscription;
    return s_subscription;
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

} // namespace

std::shared_ptr<std::atomic<bool>> consoleLogEnabledState()
{
    return consoleLogState();
}

const String& consoleLogConfigKey()
{
    static const String s_key = String(u8"logging.console_enabled");
    return s_key;
}

void installConsoleLogSink(vn::appfw::gui::ConsolePanel* panel, vn::appfw::PluginLoadContext* context)
{
    if (panel == nullptr) {
        return;
    }

    // Register the routing toggle so it appears in the configuration window
    // (standard "logging" category -> "console" group).
    if (context != nullptr) {
        vn::appfw::ConfigItem item(consoleLogConfigKey(), vn::appfw::translate("app_shell", "Logging to the console"),
                                   vn::appfw::ConfigItemType::Bool);
        item.description(vn::appfw::translate("app_shell", "When on, the default log output goes to the console panel")).defaultValue(true);
        context->registerConfigItem(vn::appfw::StandardCategory::Logging, vn::appfw::StandardGroup::Console, item);
    }

    // The toggle's "source of truth" is the ConfigManager (the configuration
    // window edits it); the atomic is only the sink's lock-free cache. Initialize
    // it from config and keep it in sync on every change.
    auto* app = vn::appfw::Application::current();
    if (app != nullptr && app->configManager() != nullptr) {
        auto*        cfg = app->configManager();
        const String key = consoleLogConfigKey();
        if (!cfg->contains(key)) {
            cfg->setBool(key, true);
        }
        consoleLogEnabledState()->store(cfg->getBool(key, true), std::memory_order_relaxed);
        installedConfigHandler() =
            cfg->changed.connect([alive = consoleLogEnabledState(), key](vn::appfw::ConfigManager& mgr, vn::appfw::ConfigChangedEventArgs& args) {
                if (args.key() == key) {
                    alive->store(mgr.getBool(key, true), std::memory_order_relaxed);
                }
            });
    }

    // Records may arrive from any thread; the callback only touches the lock-free
    // toggle and marshals the actual UI update to the main thread.
    auto* sink = installedConsoleSink();
    if (sink == nullptr) {
        sink = new logging::LogSink(logging::LogSink::function([panel, alive = consoleLogEnabledState()](logging::LogLevel level, const std::string& message) {
            if (!alive->load(std::memory_order_relaxed)) {
                return;
            }
            String     text(message.begin(), message.end());
            const auto type = toConsoleType(level);
            if (vn::appfw::Application::current() == nullptr) {
                return; // the panel belongs to the application: without one there is nothing to append to
            }
            if (vn::appfw::MainThreadDispatcher::isMainThread() || !vn::appfw::MainThreadDispatcher::hasEventLoop()) {
                // Main-thread record, or no event loop to marshal onto:
                // append synchronously so it stays in order relative to
                // command output (e.g. "Executing ..." appears before the
                // command prints its result).
                panel->append(type, text);
            }
            else {
                static_cast<void>(
                    vn::appfw::MainThreadDispatcher::postToMainThread([panel, type, text = std::move(text)]() mutable { panel->append(type, text); }));
            }
        }));
        installedConsoleSink() = sink;
    }
    logging::defaultLogger().addSink(*sink);
}

void uninstallConsoleLogSink()
{
    // No need to find the application or the manager first: the handle cancels the
    // subscription itself, and is inert if either of them is already gone.
    installedConfigHandler().disconnect();
    consoleLogEnabledState()->store(false, std::memory_order_relaxed);
}

} // namespace vn::app_shell
