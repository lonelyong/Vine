// The generic GUI menu: a presentation surface built from callbacks, submenus and optionally command-bound
// RibbonActions. It knows no command manager or product policy.

#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QMenu>
#include <QTimer>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/gui/Menu.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

namespace guifw = vn::appfw::gui;

namespace
{

class MenuProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    static inline bool s_available = true;
    static inline int  s_runs      = 0;

    vn::String name() const override
    {
        return u8"menu_probe";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::String description() const override
    {
        return u8"menu probe command";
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

VN_OBJECT_META_IMPL(MenuProbeCommand, vn::appfw::Command)

QMenu* nativeMenu(const guifw::Menu& menu)
{
    return static_cast<QMenu*>(menu.impl());
}

QStringList textsOf(const QMenu& menu)
{
    QStringList texts;
    for (const QAction* action : menu.actions()) {
        if (action == nullptr) {
            continue;
        }
        texts.push_back(action->isSeparator() ? QStringLiteral("---") : action->text());
    }
    return texts;
}

} // namespace

TEST(MenuTest, PlainActionsRunCallbacksAndReReadTheirCheckedProvider)
{
    int  runs = 0;
    bool on   = false;
    guifw::Menu menu;
    EXPECT_TRUE(menu.isEmpty()) << "an empty menu has no shown entry";
    menu.addAction(u8"Plain", [&runs] { ++runs; });
    menu.addAction(u8"Toggle", [&runs] { ++runs; }, {}, [&on] { return on; });

    QMenu* const native = nativeMenu(menu);
    ASSERT_EQ(native->actions().size(), 2);
    QAction* const plain  = native->actions()[0];
    QAction* const toggle = native->actions()[1];
    ASSERT_NE(plain, nullptr);
    ASSERT_NE(toggle, nullptr);
    EXPECT_FALSE(menu.isEmpty());
    EXPECT_TRUE(toggle->isCheckable());
    EXPECT_FALSE(toggle->isChecked());

    on = true;
    plain->trigger();
    EXPECT_EQ(runs, 1);
    toggle->trigger();
    EXPECT_EQ(runs, 2);
    EXPECT_TRUE(toggle->isChecked()) << "a click re-reads the provider instead of keeping the native toggle";
    toggle->trigger();
    EXPECT_EQ(runs, 3);
    EXPECT_TRUE(toggle->isChecked());
}

TEST(MenuTest, EmptyMenuIgnoresSeparatorsAndEmptySubmenus)
{
    guifw::Menu menu;
    menu.addSeparator();
    guifw::Menu& empty = menu.addSubmenu(u8"Empty");
    empty.addSeparator();
    EXPECT_TRUE(menu.isEmpty());
}

TEST(MenuTest, ExecPrunesDividersAndEmptySubmenusAndShowsTooltipsOnEveryLevel)
{
    guifw::Menu menu;
    menu.addAction(u8"First", [] {});
    menu.addSeparator();
    menu.addSubmenu(u8"Empty submenu");
    menu.addSeparator();
    guifw::Menu& submenu = menu.addSubmenu(u8"Submenu");
    submenu.addAction(u8"Sub action", [] {});
    menu.addSeparator();

    QStringList labels;
    bool        inspected = false;
    QTimer::singleShot(0, [&labels, &inspected] {
        auto* const popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (popup == nullptr) {
            return;
        }
        labels = textsOf(*popup);
        inspected = true;
        const bool root_tooltips = popup->toolTipsVisible();
        bool       sub_tooltips  = false;
        for (QAction* action : popup->actions()) {
            if (action != nullptr && action->menu() != nullptr) {
                sub_tooltips = action->menu()->toolTipsVisible();
            }
        }
        EXPECT_TRUE(root_tooltips) << "a greyed command's reason lives in its tooltip";
        EXPECT_TRUE(sub_tooltips) << "a submenu needs tooltips visible too";
        popup->close();
    });
    menu.exec(guifw::Point{ 100, 100 });
    EXPECT_TRUE(inspected);
    EXPECT_EQ(labels, (QStringList{ QStringLiteral("First"), QStringLiteral("---"), QStringLiteral("Submenu") }));
}

TEST(MenuTest, CommandBoundRibbonActionKeepsItsCommandStateInsideTheMenu)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* cm = app->commandManager();
    ASSERT_NE(cm, nullptr);

    const vn::String probe(u8"menu_probe");
    cm->unregisterCommand(probe);
    cm->setCommandEnabled(probe, true);
    MenuProbeCommand::s_available = true;
    MenuProbeCommand::s_runs      = 0;
    ASSERT_TRUE(cm->registerCommand<MenuProbeCommand>(probe));

    guifw::Menu      menu;
    guifw::RibbonAction& item = menu.addAction(u8"Probe");
    item.setCommand(probe);
    QMenu* const native = nativeMenu(menu);
    ASSERT_EQ(native->actions().size(), 1);
    QAction* const action = native->actions().front();
    ASSERT_NE(action, nullptr);
    EXPECT_TRUE(action->isEnabled());
    EXPECT_EQ(action->toolTip(), QStringLiteral("menu probe command"));

    MenuProbeCommand::s_available = false;
    cm->notifyAvailabilityChanged();
    EXPECT_FALSE(action->isEnabled());
    EXPECT_NE(action->toolTip().indexOf(QStringLiteral("not ready now")), -1);
    MenuProbeCommand::s_available = true;
    cm->notifyAvailabilityChanged();
    EXPECT_TRUE(action->isEnabled());

    cm->setCommandEnabled(probe, false);
    EXPECT_FALSE(action->isEnabled());
    cm->setCommandEnabled(probe, true);

    action->trigger();
    for (int tick = 0; tick < 200 && MenuProbeCommand::s_runs == 0; ++tick) {
        QCoreApplication::processEvents();
    }
    EXPECT_EQ(MenuProbeCommand::s_runs, 1) << "the item dispatches through the same command binding as a ribbon item";

    cm->unregisterCommand(probe);
}

TEST(MenuTest, ExecOpensAtTheAnchorAndCloses)
{
    bool        inspected = false;
    guifw::Menu menu;
    menu.addAction(u8"Open", [] {});
    QTimer::singleShot(0, [&inspected] {
        if (QApplication::activePopupWidget() == nullptr) {
            return;
        }
        inspected = true;
        QApplication::activePopupWidget()->close();
    });
    menu.exec(guifw::Point{ 100, 100 });
    EXPECT_TRUE(inspected) << "exec() runs the native menu modally";
}

TEST(MenuTest, DestroyingTheLifetimeGuardClosesTheOpenMenu)
{
    auto guard = std::make_unique<QWidget>();
    bool inspected = false;
    guifw::Menu menu(guard.get());
    menu.addAction(u8"Open", [] {});
    QTimer::singleShot(0, [&inspected, &guard] {
        if (QApplication::activePopupWidget() == nullptr) {
            return;
        }
        inspected = true;
        guard.reset(); // the host/panel tearing down inside the menu's nested loop closes the menu
    });
    menu.exec(guifw::Point{ 100, 100 });
    EXPECT_TRUE(inspected);
}
