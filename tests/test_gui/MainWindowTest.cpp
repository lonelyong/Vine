// MainWindowTest.cpp
//
// The main window's OPENING SIZE is a STATED default, not something the layout decides.
//
// Why this is a test and not a comment: without an explicit size Qt sizes the first show from the
// layout's size hint - and what this window's hint follows is its surroundings (ribbon, docks, their
// content). Measured on 2026-09-25: six starts of the demo produced six different render areas
// (378x247, 1037x509, 491x319, 378x406, 558x247 and one gate run 3418x1110). The judged size is stated
// explicitly because of that; this window states 800x600 - the documented default, also its minimum.
// See `MainWindow`'s own default size.
//
// The process shares one GuiApplication (see test_gui.cpp's global environment); this file builds its
// own MainWindow, as the GuiTest fixture does, and never touches the shared one.

#include <gtest/gtest.h>

#include <QByteArray>
#include <QCoreApplication>
#include <QSize>
#include <QWidget>

#include <memory>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>

namespace guifw = vn::appfw::gui;

TEST(MainWindowTest, TheOpeningSizeIsStatedInsteadOfInheritedFromTheLayout)
{
    auto     wnd    = std::make_unique<guifw::MainWindow>();
    QWidget* widget = wnd->impl<QWidget>();
    ASSERT_NE(widget, nullptr);
    // The stated default, checked BEFORE any show(): without the constructor's resize() this is the
    // Qt default 640x480 and WA_Resized is unset - the exact state in which the first show falls back
    // to the layout's size hint. (The hint-following itself does not reproduce on this host's two
    // platforms today - neither offscreen nor xcb grew the window with a long console line - so what
    // this pins is the constructor's decision, which is the mechanism the app-level measurement is
    // about.)
    EXPECT_EQ(widget->minimumSize(), QSize(800, 600));
    EXPECT_EQ(widget->size(), QSize(800, 600));
    EXPECT_TRUE(widget->testAttribute(Qt::WA_Resized));
}

// The application button is the entry into the Backstage, and its label is UI text like everything else in this
// layer. It used to be the one English label left ("File"), written straight into the SARibbon button.
// The ribbon title bar draws the application mark itself (the window is frameless) from the window icon the window
// inherits from `QApplication::setWindowIcon()`, at SARibbon's own title-bar-sized slot; the framework does not set a
// separate title icon or size.
TEST(MainWindowTest, TheTitleBarMarkFollowsTheWindowIconAutomatically)
{
    auto wnd = std::make_unique<guifw::MainWindow>();
    wnd->show();
    QCoreApplication::processEvents();

    auto* native_window = wnd->impl<QWidget>();
    ASSERT_NE(native_window, nullptr);
    EXPECT_FALSE(native_window->windowIcon().isNull()) << "the main window inherits the application window icon";

    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);
    auto* native_bar = bar->impl<QWidget>();
    ASSERT_NE(native_bar, nullptr);

    // Locate the title icon through Qt's dynamic object tree and read it as a QWidget: test_gui links only appfw's
    // private SARibbon copy (two copies of the static metaobjects break qobject_cast across the DLL boundary), so this
    // test must not reference SARibbon's own class methods directly.
    QWidget* title_icon = nullptr;
    const auto children = native_bar->findChildren<QWidget*>();
    for (QWidget* child : children) {
        if (child->metaObject()->className() == QByteArrayLiteral("SARibbonTitleIconWidget")) {
            title_icon = child;
            break;
        }
    }
    ASSERT_NE(title_icon, nullptr);
    // SARibbon mirrors the window icon into its title widget and sizes it from the title bar (iconSize = bar height - 2
    // plus 1 px padding per side). There is no 16 px framework override any more.
    EXPECT_GT(title_icon->sizeHint().width(), 18);
    EXPECT_EQ(title_icon->sizeHint().width(), title_icon->sizeHint().height());
    EXPECT_TRUE(title_icon->isVisible());
}

TEST(MainWindowTest, TheApplicationButtonSpeaksTheUiLanguage)
{
    auto wnd = std::make_unique<guifw::MainWindow>();

    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    EXPECT_TRUE(bar->applicationText() == u8"文件") << "应用按钮的默认文字属于界面文案";
}

TEST(MainWindowTest, TheWindowTitleComposesTheApplicationNameAndTheDocumentTitle)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    const vn::String application_name = app->appInfo().name;

    auto wnd = std::make_unique<guifw::MainWindow>();
    EXPECT_EQ(wnd->documentTitle(), vn::String());
    EXPECT_EQ(wnd->windowTitle(), application_name);

    wnd->setDocumentTitle(u8"cube.step");
    EXPECT_EQ(wnd->documentTitle(), vn::String(u8"cube.step"));
    EXPECT_EQ(wnd->windowTitle(), vn::String(u8"cube.step — ") + application_name);

    wnd->setDocumentTitle(u8"");
    EXPECT_EQ(wnd->documentTitle(), vn::String());
    EXPECT_EQ(wnd->windowTitle(), application_name) << "清空文档标题恢复应用名";
}
