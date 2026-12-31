// MeshStudio's window-level command shortcuts: thin product owners over a RibbonAction command view.

#include <gtest/gtest.h>

#include <memory>

#include <QAction>
#include <QCoreApplication>
#include <QKeySequence>
#include <QStringList>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/gui/Control.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

#include "MeshShortcuts.hpp"

namespace guifw = vn::appfw::gui;

namespace
{

class ShortcutProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    static inline bool s_available = true;
    static inline int  s_runs      = 0;

    vn::String name() const override
    {
        return u8"shortcut_probe";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::String description() const override
    {
        return u8"shortcut probe command";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override
    {
        vn::appfw::CommandAvailability answer = vn::appfw::Command::availability(context);
        if (answer.isAvailable() && !s_available) {
            return { vn::appfw::CommandAvailabilityReason::NotApplicable, vn::String(u8"not ready now") };
        }
        return answer;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext*) override
    {
        ++s_runs;
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(ShortcutProbeCommand, vn::appfw::Command)

} // namespace

TEST(MeshShortcutTest, ShortcutFollowsCommandAvailabilityAndDispatches)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* cm = app->commandManager();
    ASSERT_NE(cm, nullptr);

    const vn::String probe(u8"shortcut_probe");
    cm->unregisterCommand(probe);
    cm->setCommandEnabled(probe, true);
    ShortcutProbeCommand::s_available = true;
    ShortcutProbeCommand::s_runs      = 0;
    ASSERT_TRUE(cm->registerCommand<ShortcutProbeCommand>(probe));

    auto scope = std::make_unique<guifw::Control>(new QWidget());
    meshstudio::MeshShortcut shortcut(*scope, probe, u8"H");
    ASSERT_TRUE(shortcut.isValid());
    QWidget* const widget = scope->impl<QWidget>();
    ASSERT_NE(widget, nullptr);
    ASSERT_EQ(widget->actions().size(), 1);
    QAction* const action = widget->actions().front();
    ASSERT_NE(action, nullptr);
    EXPECT_EQ(action->shortcut(), QKeySequence::fromString(QStringLiteral("H")));
    EXPECT_EQ(action->shortcutContext(), Qt::WindowShortcut);
    EXPECT_TRUE(action->isEnabled());
    EXPECT_EQ(action->toolTip(), QStringLiteral("shortcut probe command"));

    ShortcutProbeCommand::s_available = false;
    cm->notifyAvailabilityChanged();
    EXPECT_FALSE(action->isEnabled());
    ShortcutProbeCommand::s_available = true;
    cm->notifyAvailabilityChanged();
    EXPECT_TRUE(action->isEnabled());

    cm->setCommandEnabled(probe, false);
    EXPECT_FALSE(action->isEnabled());
    cm->setCommandEnabled(probe, true);

    action->trigger();
    for (int tick = 0; tick < 200 && ShortcutProbeCommand::s_runs == 0; ++tick) {
        QCoreApplication::processEvents();
    }
    EXPECT_EQ(ShortcutProbeCommand::s_runs, 1);

    cm->unregisterCommand(probe);
}

TEST(MeshShortcutTest, InvalidKeyInstallsNothingAndDestructionRemovesTheAction)
{
    auto scope = std::make_unique<guifw::Control>(new QWidget());
    {
        meshstudio::MeshShortcut shortcut(*scope, u8"shortcut_probe", u8"Shift+H");
        EXPECT_TRUE(shortcut.isValid());
        EXPECT_EQ(scope->impl<QWidget>()->actions().size(), 1);
    }
    EXPECT_TRUE(scope->impl<QWidget>()->actions().isEmpty());

    meshstudio::MeshShortcut empty(*scope, u8"shortcut_probe", u8"");
    EXPECT_FALSE(empty.isValid());
    EXPECT_TRUE(scope->impl<QWidget>()->actions().isEmpty());
}

TEST(MeshShortcutTest, ScopeDestroyedFirstLeavesTheOwnerSafeToDestroy)
{
    auto scope = std::make_unique<guifw::Control>(new QWidget());
    meshstudio::MeshShortcut shortcut(*scope, u8"shortcut_probe", u8"H");
    ASSERT_TRUE(shortcut.isValid());
    scope.reset(); // the widget goes away before the owner; destroying the owner must not touch it
    SUCCEED();
}

TEST(MeshShortcutTest, MeshStudioInstallsTheProductShortcutsOnTheWindow)
{
    auto window = std::make_unique<guifw::MainWindow>();
    auto shortcuts = meshstudio::installMeshStudioShortcuts(*window, vn::appfw::CommandPolicy{});
    ASSERT_EQ(shortcuts.size(), 5u);
    for (const auto& shortcut : shortcuts) {
        EXPECT_TRUE(shortcut->isValid());
    }

    QStringList keys;
    for (QAction* action : window->impl<QWidget>()->actions()) {
        if (action != nullptr && !action->shortcut().isEmpty()) {
            keys.push_back(action->shortcut().toString());
        }
    }
    keys.sort();
    QStringList expected{ QStringLiteral("Alt+H"), QStringLiteral("B"), QStringLiteral("F"), QStringLiteral("H"),
                          QStringLiteral("Shift+H") };
    expected.sort();
    EXPECT_EQ(keys, expected);

    shortcuts.clear();
    EXPECT_TRUE(window->impl<QWidget>()->actions().isEmpty());

    // A command the product withholds gets no shortcut, matching the generated menus and ribbon.
    auto  hidden_window = std::make_unique<guifw::MainWindow>();
    vn::appfw::CommandPolicy hidden_policy;
    hidden_policy.hidden = { vn::String(u8"hide_selected") };
    auto hidden_shortcuts = meshstudio::installMeshStudioShortcuts(*hidden_window, hidden_policy);
    EXPECT_EQ(hidden_shortcuts.size(), 4u);
    for (QAction* action : hidden_window->impl<QWidget>()->actions()) {
        EXPECT_NE(action->shortcut(), QKeySequence::fromString(QStringLiteral("H")));
    }
}
