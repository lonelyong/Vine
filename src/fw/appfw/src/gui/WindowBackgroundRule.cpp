#include "WindowBackgroundRule.hpp"

#include <memory>

#include <QtGlobal>

#if defined(Q_OS_WIN)
#    include <QAbstractNativeEventFilter>
#    include <QByteArray>
#    include <QColor>
#    include <QCoreApplication>
#    include <QPalette>
#    include <QWidget>

// clang-format off
#ifndef NOMINMAX
#    define NOMINMAX // windows.h's min/max macros would otherwise capture std::min/std::max in this file.
#endif
#include <windows.h>
// clang-format on
#endif

VN_APPFWGUI_NS_BEGIN

#if defined(Q_OS_WIN)
namespace
{

/**
 * @brief The Windows implementation of @ref WindowBackgroundRule: answers WM_ERASEBKGND with the window's palette
 *   background.
 *
 * @details
 * - A window mapped for the first time has no pixels until Qt's first paint is dispatched: between ShowWindow and the
 *   first WM_PAINT the window system shows its blank surface (white on Windows), whatever the palette. Qt's Windows
 *   QPA ignores WM_ERASEBKGND (it returns 1 because its backing store repaints the whole window later), so that blank
 *   surface stays visible for the whole latency of the first paint - every dialog a user opens, not only the main
 *   window at startup.
 * - Filling the erase DC with the widget's `QPalette::Window` colour makes the window appear in its theme background
 *   from the moment it is shown; the first Qt paint then covers it with the same palette role. No colour table lives
 *   here: a light/dark theme switch changes the palette and the next erase reads the new colour.
 * - One filter on the application, not a hook per window class: plain Qt dialogs a plugin creates show the same blank
 *   surface as the framework's own windows. Only top-level QWidgets are filled; child HWNDs, translucent windows
 *   (such as the rounded `BootSplash` box) and `Qt::WA_NoSystemBackground` surfaces keep whatever they paint.
 */
class EraseBackgroundFilter final : public QAbstractNativeEventFilter {
  public:
    EraseBackgroundFilter()
    {
        QCoreApplication::instance()->installNativeEventFilter(this);
    }

    ~EraseBackgroundFilter() override
    {
        if (QCoreApplication* const application = QCoreApplication::instance()) {
            application->removeNativeEventFilter(this);
        }
    }

    bool nativeEventFilter(const QByteArray& event_type, void* message, qintptr* result) override
    {
        if (event_type != "windows_generic_MSG" || message == nullptr) {
            return false;
        }
        auto* const native_message = static_cast<MSG*>(message);
        if (native_message->message != WM_ERASEBKGND) {
            return false;
        }
        auto* const widget = QWidget::find(reinterpret_cast<WId>(native_message->hwnd));
        if (widget == nullptr || !widget->isWindow() || widget->testAttribute(Qt::WA_TranslucentBackground)
            || widget->testAttribute(Qt::WA_NoSystemBackground)) {
            return false;
        }
        HDC const dc = reinterpret_cast<HDC>(native_message->wParam);
        RECT      client{};
        if (dc == nullptr || !::GetClientRect(native_message->hwnd, &client)) {
            return false;
        }
        const QColor colour = widget->palette().color(QPalette::Window);
        const int    saved  = ::SaveDC(dc);
        ::SetDCBrushColor(dc, RGB(colour.red(), colour.green(), colour.blue()));
        ::FillRect(dc, &client, static_cast<HBRUSH>(::GetStockObject(DC_BRUSH)));
        if (saved != 0) {
            ::RestoreDC(dc, saved);
        }
        if (result != nullptr) {
            *result = 1;
        }
        return true;
    }
};

} // namespace
#endif

struct WindowBackgroundRule::Impl {
#if defined(Q_OS_WIN)
    /// The Windows filter installed on the Qt application; destroying it removes the filter.
    std::unique_ptr<QAbstractNativeEventFilter> filter;
#endif
};

WindowBackgroundRule::WindowBackgroundRule()
  : impl(std::make_unique<Impl>())
{
#if defined(Q_OS_WIN)
    impl->filter = std::make_unique<EraseBackgroundFilter>();
#endif
}

WindowBackgroundRule::~WindowBackgroundRule() = default;

VN_APPFWGUI_NS_END
