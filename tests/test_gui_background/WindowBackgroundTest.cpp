// WindowBackgroundTest.cpp
//
// On Windows a top-level window shows the platform's blank client surface (white) from the moment it is mapped until
// its first Qt paint is dispatched. Qt's Windows QPA ignores WM_ERASEBKGND because its backing store repaints the whole
// window later, so GuiApplication holds a WindowBackgroundRule whose Windows half is one native event filter that fills
// the erase DC with the window's QPalette::Window colour before returning 1. The window then appears in its theme
// background from the start instead of flashing white - for every dialog a user opens, not only the main window at
// startup.
// See .ai/design/appfw-window-background.md.

#include <gtest/gtest.h>

#include <QAbstractEventDispatcher>
#include <QApplication>
#include <QByteArray>
#include <QColor>
#include <QPalette>
#include <QStandardPaths>
#include <QWidget>

#if defined(Q_OS_WIN)
// clang-format off
#ifndef NOMINMAX
#    define NOMINMAX // windows.h's min/max macros would otherwise capture std::min/std::max in this file.
#endif
#include <windows.h>
// clang-format on
#endif

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>

namespace
{

#if defined(Q_OS_WIN)

struct EraseOutcome
{
    bool     handled = false;
    qintptr  result  = 0;
    COLORREF pixel   = CLR_INVALID;
};

/**
 * @brief Drives the application's native event filters with a synthetic WM_ERASEBKGND for @p widget into a memory DC.
 *
 * @param widget   Widget whose native window (`winId()`) the message names.
 * @param sentinel Colour the memory DC is pre-filled with, so the test can see whether a filter painted.
 * @return Whether a filter handled the message, its result and the DC's pixel afterwards.
 */
EraseOutcome sendEraseBackground(QWidget& widget, const QColor& sentinel)
{
    EraseOutcome outcome;

    HDC const dc = ::CreateCompatibleDC(nullptr);
    if (dc == nullptr) {
        return outcome;
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth       = 4;
    info.bmiHeader.biHeight      = -4; // top-down
    info.bmiHeader.biPlanes      = 1;
    info.bmiHeader.biBitCount    = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void*         bits           = nullptr;
    HBITMAP const bitmap         = ::CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap == nullptr) {
        ::DeleteDC(dc);
        return outcome;
    }

    HGDIOBJ const old_bitmap = ::SelectObject(dc, bitmap);
    RECT const    bounds{ 0, 0, 4, 4 };
    HBRUSH const  brush = ::CreateSolidBrush(RGB(sentinel.red(), sentinel.green(), sentinel.blue()));
    ::FillRect(dc, &bounds, brush);
    ::DeleteObject(brush);

    MSG message{};
    message.hwnd    = reinterpret_cast<HWND>(widget.winId());
    message.message = WM_ERASEBKGND;
    message.wParam  = reinterpret_cast<WPARAM>(dc);

    QAbstractEventDispatcher* const dispatcher = QAbstractEventDispatcher::instance();
    if (dispatcher != nullptr) {
        outcome.handled =
          dispatcher->filterNativeEvent(QByteArrayLiteral("windows_generic_MSG"), &message, &outcome.result);
    }

    outcome.pixel = ::GetPixel(dc, 1, 1);

    ::SelectObject(dc, old_bitmap);
    ::DeleteObject(bitmap);
    ::DeleteDC(dc);
    return outcome;
}

#endif

TEST(WindowBackgroundTest, TheInstalledFilterFillsTopLevelWidgetsWithTheirWindowColour)
{
#if !defined(Q_OS_WIN)
    GTEST_SKIP() << "the erase-background fill is the Windows WM_ERASEBKGND rule";
#else
    QStandardPaths::setTestModeEnabled(true);
    static char  arg0[] = "test_gui_background";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_gui_background";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;
    config.splash.enabled     = false;

    vn::appfw::gui::GuiApplication application(config, 1, argv);

    QWidget  widget;
    QPalette palette = widget.palette();
    const QColor expected(17, 99, 201);
    palette.setColor(QPalette::Window, expected);
    widget.setPalette(palette);
    widget.resize(64, 48);

    const QColor       sentinel(255, 0, 255);
    const EraseOutcome filled = sendEraseBackground(widget, sentinel);
    EXPECT_TRUE(filled.handled) << "the application's erase-background filter must consume WM_ERASEBKGND";
    EXPECT_EQ(filled.result, 1);
    EXPECT_EQ(filled.pixel, RGB(expected.red(), expected.green(), expected.blue()));

    QWidget translucent;
    translucent.setAttribute(Qt::WA_TranslucentBackground);
    translucent.resize(64, 48);
    const EraseOutcome skipped = sendEraseBackground(translucent, sentinel);
    EXPECT_FALSE(skipped.handled) << "a translucent window must keep its transparent background";
    EXPECT_EQ(skipped.pixel, RGB(sentinel.red(), sentinel.green(), sentinel.blue()));

    QWidget no_system_background;
    no_system_background.setAttribute(Qt::WA_NoSystemBackground);
    no_system_background.resize(64, 48);
    const EraseOutcome skipped_no_system = sendEraseBackground(no_system_background, sentinel);
    EXPECT_FALSE(skipped_no_system.handled) << "a window without a system background must not be filled";
    EXPECT_EQ(skipped_no_system.pixel, RGB(sentinel.red(), sentinel.green(), sentinel.blue()));

    QWidget parent;
    parent.resize(64, 48);
    QWidget child(&parent);
    child.setAttribute(Qt::WA_NativeWindow);
    child.resize(32, 32);
    const EraseOutcome skipped_child = sendEraseBackground(child, sentinel);
    EXPECT_FALSE(skipped_child.handled) << "a child widget's native window must not be filled";
    EXPECT_EQ(skipped_child.pixel, RGB(sentinel.red(), sentinel.green(), sentinel.blue()));
#endif
}

} // namespace
