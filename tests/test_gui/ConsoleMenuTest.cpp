// The console output's context menu and the shell's console log routing: the menu's built-in Clear and provider
// entries, the per-destination console level, the level submenu and the legacy boolean migration.

#include <gtest/gtest.h>

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QString>
#include <QTimer>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/ConfigItem.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/ConfigRegistry.hpp>
#include <vine/appfw/ConfigValue.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/ConsolePanel.hpp>

#include <vine/logging/Log.hpp>
#include <vine/logging/LogLevel.hpp>

#include "ConsoleLogRouter.hpp"
#include "commands/ToggleConsoleLogCommand.hpp"

namespace guifw = vn::appfw::gui;

namespace
{

/**
 * @brief Converts a framework string to the QString a Qt action displays.
 *
 * @param text Text to convert.
 * @return The same UTF-8 bytes as a QString.
 */
QString toQt(const vn::String& text)
{
    const std::string_view bytes = text.std_str_view();
    return QString::fromUtf8(bytes.data(), static_cast<int>(bytes.size()));
}

/**
 * @brief Finds a non-separator action by its displayed text.
 *
 * @param menu Menu to search.
 * @param text Exact displayed text.
 * @return The action, or nullptr.
 */
QAction* actionWithText(QMenu& menu, const QString& text)
{
    for (QAction* action : menu.actions()) {
        if (action != nullptr && !action->isSeparator() && action->text() == text) {
            return action;
        }
    }
    return nullptr;
}

/**
 * @brief Opens the output view's context menu and lets a case inspect it while it is open.
 *
 * @param output  Output view whose custom context menu signal is emitted.
 * @param inspect Callback that inspects (and optionally triggers an action in) the open menu.
 */
void openOutputMenu(QPlainTextEdit* output, const std::function<void(QMenu&)>& inspect)
{
    bool inspected = false;
    QTimer::singleShot(0, [&inspected, &inspect] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        inspected = true;
        inspect(*menu);
        menu->close();
    });
    output->customContextMenuRequested(QPoint(10, 10));
    EXPECT_TRUE(inspected) << "the output view's context menu should open";
}

/// Saves whether a configuration key existed and its previous string value, restoring both on destruction.
struct ScopedStringKey {
    vn::appfw::ConfigManager& config;
    vn::String                key;
    std::optional<vn::String> previous;

    ScopedStringKey(vn::appfw::ConfigManager& manager, const vn::String& name)
      : config(manager)
      , key(name)
    {
        if (config.contains(key)) {
            previous = config.getString(key, vn::String{});
        }
    }

    ~ScopedStringKey()
    {
        if (previous.has_value()) {
            config.setString(key, *previous);
        }
        else {
            config.remove(key);
        }
    }
};

/// Saves whether a configuration key existed and its previous boolean value, restoring both on destruction.
struct ScopedBoolKey {
    vn::appfw::ConfigManager& config;
    vn::String                key;
    std::optional<bool>       previous;

    ScopedBoolKey(vn::appfw::ConfigManager& manager, const vn::String& name)
      : config(manager)
      , key(name)
    {
        if (config.contains(key)) {
            previous = config.getBool(key, false);
        }
    }

    ~ScopedBoolKey()
    {
        if (previous.has_value()) {
            config.setBool(key, *previous);
        }
        else {
            config.remove(key);
        }
    }
};

} // namespace

TEST(ConsolePanelMenuTest, OutputMenuOffersClearAndClearsOutputOnly)
{
    guifw::ConsolePanel panel;
    auto*               root   = panel.impl<QWidget>();
    auto*               output = root->findChild<QPlainTextEdit*>();
    auto*               input  = root->findChild<QLineEdit*>();
    ASSERT_NE(output, nullptr);
    ASSERT_NE(input, nullptr);

    EXPECT_EQ(output->contextMenuPolicy(), Qt::CustomContextMenu);
    EXPECT_NE(input->contextMenuPolicy(), Qt::CustomContextMenu)
        << "the input line keeps QLineEdit's native edit menu";

    panel.append(guifw::ConsoleMessageType::Normal, vn::String(u8"menu clear me"));
    ASSERT_TRUE(output->toPlainText().contains(QStringLiteral("menu clear me")));

    const QString clear_text = toQt(vn::appfw::translate("appfw", "Clear"));
    bool          clear_found = false;
    int           action_count = 0;
    openOutputMenu(output, [&](QMenu& menu) {
        action_count = menu.actions().size();
        QAction* action = actionWithText(menu, clear_text);
        if (action != nullptr) {
            clear_found = true;
            action->trigger();
        }
    });

    EXPECT_TRUE(clear_found) << "the output menu carries the Clear item";
    EXPECT_GE(action_count, 3) << "the standard read-only actions, a separator and Clear are present";
    EXPECT_FALSE(output->toPlainText().contains(QStringLiteral("menu clear me")));
}

TEST(ConsolePanelMenuTest, ProviderEntriesRenderSubmenuAndCheckState)
{
    guifw::ConsolePanel panel;
    auto*               output = panel.impl<QWidget>()->findChild<QPlainTextEdit*>();
    ASSERT_NE(output, nullptr);

    int open_calls = 0;
    int triggers   = 0;
    panel.setOutputContextMenuProvider([&open_calls, &triggers] {
        ++open_calls;
        guifw::ConsoleMenuEntry submenu;
        submenu.text = vn::String(u8"Log level");
        guifw::ConsoleMenuEntry debug_entry;
        debug_entry.text       = vn::String(u8"Debug");
        debug_entry.checked    = true;
        debug_entry.on_trigger = [&triggers] { ++triggers; };
        submenu.submenu.push_back(std::move(debug_entry));

        guifw::ConsoleMenuEntry plain;
        plain.text       = vn::String(u8"Plain");
        plain.on_trigger = [&triggers] { triggers += 10; };
        return std::vector<guifw::ConsoleMenuEntry>{ std::move(submenu), std::move(plain) };
    });

    bool inspected = false;
    openOutputMenu(output, [&](QMenu& menu) {
        QAction* level_action = actionWithText(menu, QStringLiteral("Log level"));
        QAction* plain_action = actionWithText(menu, QStringLiteral("Plain"));
        EXPECT_NE(level_action, nullptr);
        EXPECT_NE(plain_action, nullptr);
        if (level_action == nullptr || plain_action == nullptr || level_action->menu() == nullptr) {
            return;
        }

        inspected = true;
        QMenu* submenu = level_action->menu();
        EXPECT_EQ(submenu->actions().size(), 1);
        if (submenu->actions().size() == 1) {
            QAction* debug = submenu->actions().first();
            EXPECT_EQ(debug->text(), QStringLiteral("Debug"));
            EXPECT_TRUE(debug->isCheckable());
            EXPECT_TRUE(debug->isChecked());
            debug->trigger();
        }
        plain_action->trigger();
    });

    EXPECT_TRUE(inspected);
    EXPECT_EQ(open_calls, 1) << "the provider is called once per open";
    EXPECT_EQ(triggers, 11) << "submenu and plain entries invoke their own callbacks";

    panel.setOutputContextMenuProvider({});
    bool submenu_gone = true;
    openOutputMenu(output, [&](QMenu& menu) {
        if (actionWithText(menu, QStringLiteral("Log level")) != nullptr) {
            submenu_gone = false;
        }
    });
    EXPECT_TRUE(submenu_gone) << "clearing the provider restores the built-ins only";
}

TEST(ConsoleLogRouterTest, ConsoleLevelRoutesOnlyToThePanelAndTeardownSilencesTheSink)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* cfg = app->configManager();
    ASSERT_NE(cfg, nullptr);

    ScopedStringKey level_guard(*cfg, vn::app_shell::consoleLogLevelConfigKey());
    ScopedBoolKey   legacy_guard(*cfg, vn::String(u8"logging.console_enabled"));
    cfg->remove(vn::String(u8"logging.console_enabled"));

    vn::app_shell::setConsoleLogLevel(*cfg, vn::logging::LogLevel::Debug);

    guifw::ConsolePanel panel;
    auto*               output = panel.impl<QWidget>()->findChild<QPlainTextEdit*>();
    ASSERT_NE(output, nullptr);

    {
        vn::app_shell::ConsoleLogRouter router(&panel, nullptr);

        VN_LOGD("console router debug line");
        EXPECT_TRUE(output->toPlainText().contains(QStringLiteral("console router debug line")))
            << "Debug reaches the console destination when the level allows it";

        vn::app_shell::setConsoleLogLevel(*cfg, vn::logging::LogLevel::Off);
        VN_LOGI("console router off line");
        EXPECT_FALSE(output->toPlainText().contains(QStringLiteral("console router off line")))
            << "Off silences the console destination";
    }

    VN_LOGI("console router after teardown");
    EXPECT_FALSE(output->toPlainText().contains(QStringLiteral("console router after teardown")))
        << "the router's teardown leaves the destination at Off";
}

TEST(ConsoleLogRouterTest, LevelSubmenuFollowsConfigAndWritesTheKey)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* cfg = app->configManager();
    ASSERT_NE(cfg, nullptr);

    ScopedStringKey level_guard(*cfg, vn::app_shell::consoleLogLevelConfigKey());
    ScopedBoolKey   legacy_guard(*cfg, vn::String(u8"logging.console_enabled"));
    cfg->remove(vn::String(u8"logging.console_enabled"));
    vn::app_shell::setConsoleLogLevel(*cfg, vn::logging::LogLevel::Warn);

    guifw::ConsolePanel panel;
    auto*               output = panel.impl<QWidget>()->findChild<QPlainTextEdit*>();
    ASSERT_NE(output, nullptr);
    const QString submenu_text = toQt(vn::appfw::translate("app_shell", "Console log level"));
    {
        vn::app_shell::ConsoleLogRouter router(&panel, nullptr);

        bool                 found = false;
        std::vector<QString> labels;
        std::vector<bool>    checked;
        openOutputMenu(output, [&](QMenu& menu) {
            QAction* level_action = actionWithText(menu, submenu_text);
            if (level_action == nullptr || level_action->menu() == nullptr) {
                return;
            }
            found = true;
            const auto actions = level_action->menu()->actions();
            labels.reserve(actions.size());
            checked.reserve(actions.size());
            for (QAction* action : actions) {
                labels.push_back(action->text());
                checked.push_back(action->isChecked());
            }
            if (actions.size() == 7) {
                actions[1]->trigger(); // Debug
            }
        });

        EXPECT_TRUE(found);
        EXPECT_EQ(labels.size(), 7u);
        EXPECT_EQ(checked.size(), 7u);
        if (labels.size() == 7u && checked.size() == 7u) {
            EXPECT_EQ(labels[0], toQt(vn::appfw::translate("app_shell", "Trace")));
            EXPECT_EQ(labels[1], toQt(vn::appfw::translate("app_shell", "Debug")));
            EXPECT_EQ(labels[2], toQt(vn::appfw::translate("app_shell", "Info")));
            EXPECT_EQ(labels[3], toQt(vn::appfw::translate("app_shell", "Warning")));
            EXPECT_EQ(labels[4], toQt(vn::appfw::translate("app_shell", "Error")));
            EXPECT_EQ(labels[5], toQt(vn::appfw::translate("app_shell", "Critical")));
            EXPECT_EQ(labels[6], toQt(vn::appfw::translate("app_shell", "Off")));
            EXPECT_TRUE(checked[3]) << "Warning was the configured level";
            EXPECT_FALSE(checked[1]);
        }
        EXPECT_EQ(vn::app_shell::consoleLogLevelFromConfig(*cfg), vn::logging::LogLevel::Debug);

        bool debug_checked = false;
        openOutputMenu(output, [&](QMenu& menu) {
            QAction* level_action = actionWithText(menu, submenu_text);
            if (level_action == nullptr || level_action->menu() == nullptr) {
                return;
            }
            const auto actions = level_action->menu()->actions();
            if (actions.size() == 7) {
                debug_checked = actions[1]->isChecked();
            }
        });
        EXPECT_TRUE(debug_checked) << "the next open shows the new configuration value";
    }

    bool submenu_after_teardown = false;
    openOutputMenu(output, [&](QMenu& menu) {
        if (actionWithText(menu, submenu_text) != nullptr) {
            submenu_after_teardown = true;
        }
    });
    EXPECT_FALSE(submenu_after_teardown) << "the router teardown clears the panel's provider";
}

TEST(ConsoleLogRouterTest, RegistersTheConsoleLevelChoiceItem)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* registry = app->configRegistry();
    ASSERT_NE(registry, nullptr);

    const vn::String key       = vn::app_shell::consoleLogLevelConfigKey();
    const bool       had_item  = registry->item(key) != nullptr;
    guifw::ConsolePanel panel;
    {
        vn::appfw::PluginLoadContext           context(app, vn::String(u8"test_console_router"));
        vn::app_shell::ConsoleLogRouter        router(&panel, &context);

        const vn::rptr<const vn::appfw::ConfigItem> item = registry->item(key);
        ASSERT_NE(item, nullptr);
        EXPECT_EQ(item->type(), vn::appfw::ConfigItemType::Choice);
        ASSERT_TRUE(item->hasDefault());
        EXPECT_EQ(item->defaultString(), vn::String(u8"info"));

        const auto& choices = item->choices();
        ASSERT_EQ(choices.size(), 7u);
        const std::array<const char8_t*, 7> expected{ u8"trace", u8"debug", u8"info", u8"warn", u8"error", u8"critical", u8"off" };
        for (std::size_t index = 0; index < choices.size(); ++index) {
            ASSERT_TRUE(std::holds_alternative<vn::String>(choices[index].value));
            EXPECT_EQ(std::get<vn::String>(choices[index].value), vn::String(expected[index]));
        }
    }

    if (!had_item) {
        EXPECT_TRUE(registry->removeItem(key));
    }
}

TEST(ConsoleLogRouterTest, LegacyBooleanConfigMigratesToOffAndInfo)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* cfg = app->configManager();
    ASSERT_NE(cfg, nullptr);

    ScopedStringKey level_guard(*cfg, vn::app_shell::consoleLogLevelConfigKey());
    ScopedBoolKey   legacy_guard(*cfg, vn::String(u8"logging.console_enabled"));
    cfg->remove(vn::app_shell::consoleLogLevelConfigKey());
    cfg->setBool(vn::String(u8"logging.console_enabled"), false);

    guifw::ConsolePanel panel;
    {
        vn::app_shell::ConsoleLogRouter router(&panel, nullptr);
        EXPECT_EQ(vn::app_shell::consoleLogLevelFromConfig(*cfg), vn::logging::LogLevel::Off);
        EXPECT_FALSE(cfg->contains(vn::String(u8"logging.console_enabled"))) << "the legacy key is removed";
        EXPECT_EQ(cfg->getString(vn::app_shell::consoleLogLevelConfigKey(), vn::String{}), vn::String(u8"off"));
    }
}

TEST(ConsoleLogRouterTest, ToggleCommandWritesOffAndInfoToTheLevelKey)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* cfg = app->configManager();
    ASSERT_NE(cfg, nullptr);

    ScopedStringKey level_guard(*cfg, vn::app_shell::consoleLogLevelConfigKey());
    ScopedBoolKey   legacy_guard(*cfg, vn::String(u8"logging.console_enabled"));
    cfg->remove(vn::String(u8"logging.console_enabled"));
    vn::app_shell::setConsoleLogLevel(*cfg, vn::logging::LogLevel::Info);

    vn::appfw::CommandManager commands(app);
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::ToggleConsoleLogCommand>(vn::String(u8"log_to_console")));

    const auto off = commands.executeCommandAndWait(vn::String(u8"log_to_console"));
    EXPECT_EQ(off.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(vn::app_shell::consoleLogLevelFromConfig(*cfg), vn::logging::LogLevel::Off);

    const auto on = commands.executeCommandAndWait(vn::String(u8"log_to_console"));
    EXPECT_EQ(on.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(vn::app_shell::consoleLogLevelFromConfig(*cfg), vn::logging::LogLevel::Info);
}
