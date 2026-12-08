#include <vine/appfw/gui/Window.hpp>

#include <QChildEvent>
#include <QCloseEvent>
#include <QDialog>
#include <QEvent>
#include <QWidget>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/UserIO.hpp>

#include "Convert.hpp"
#include "WindowData.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(Window, Control)

namespace
{

/**
 * @brief Watches a window's widget tree, remembers that it painted and says so once.
 *
 * The window's own paint and the paint of anything inside it both count: which of them comes first is the layout's
 * business, and a window whose area is covered by opaque children paints none of it itself. Children that appear
 * later - a dock panel, the progress bar that goes into the status bar - are picked up through their parent's
 * ChildAdded notice, so nothing inside a window has to exist before the window is watched.
 */
class PaintWatcher : public QObject {
  public:
    /**
     * @brief Watches a tree for its first paint and reports it through \a first_paint.
     *
     * @param parent      QObject parent, or null.
     * @param first_paint Signal of the window being watched; triggered once, on the first paint.
     */
    PaintWatcher(QObject* parent, vn::Signal<>& first_paint)
      : QObject(parent)
      , first_paint_(first_paint)
    {}

    /**
     * @brief Returns whether anything in the watched tree has painted.
     *
     * @return true once a paint event has been seen.
     */
    bool painted() const noexcept
    {
        return painted_;
    }

    /**
     * @brief Starts watching a widget and everything already inside it.
     *
     * @param widget Widget whose paints are of interest; must not be null.
     */
    void watch(QWidget& widget)
    {
        watchObject(widget);
        for (QWidget* child : widget.findChildren<QWidget*>()) {
            watchObject(*child);
        }
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::Paint:
            if (!painted_) {
                painted_ = true;
                first_paint_.trigger();
            }
            break;
        case QEvent::ChildAdded:
            // Seen from the parent's side, which is why watching a widget is enough to pick up its own children: a
            // widget that appears while the window is up paints like everything else and has to be counted.
            if (auto* child = qobject_cast<QWidget*>(static_cast<QChildEvent*>(event)->child())) {
                watchObject(*child);
            }
            break;
        default: break;
        }
        return QObject::eventFilter(watched, event);
    }

  private:
    /**
     * @brief Watches one object; children it gains afterwards arrive through the notice above.
     */
    void watchObject(QObject& object)
    {
        object.installEventFilter(this);
    }

    /// Signal of the window being watched: the watcher and the window die together (see ~Window), so this stays valid.
    vn::Signal<>& first_paint_;

    bool painted_{ false };
};

/**
 * @brief Watches a window's widget tree for its first paint.
 *
 * @param native      Top-level widget of the window, or null for a window without one.
 * @param first_paint Signal to trigger on that first paint.
 * @return A watcher the caller owns, or null when there is no widget to watch.
 */
PaintWatcher* makePaintWatcher(QWidget* native, vn::Signal<>& first_paint)
{
    if (native == nullptr) {
        return nullptr;
    }

    auto* watcher = new PaintWatcher(nullptr, first_paint);
    watcher->watch(*native);
    return watcher;
}

/**
 * @brief Asks the window's close gate on every close request, before the widget acts on it.
 *
 * The filter runs before the widget's own closeEvent(), so a refusal keeps a subclass's handler from running too (a
 * floating document window, say). It ignores the event and returns true: the window stays open and nobody else may
 * decide otherwise.
 */
class CloseGateFilter : public QObject {
  public:
    /**
     * @brief Creates the filter for one window.
     *
     * @param data The window's data block, which owns the gate; must outlive the filter.
     */
    explicit CloseGateFilter(WindowData* data)
      : QObject(nullptr)
      , data_(data)
    {}

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() != QEvent::Close || !data_->close_gate) {
            return QObject::eventFilter(watched, event);
        }

        const CloseAnswer answer = data_->close_gate();
        if (answer.allowed) {
            return QObject::eventFilter(watched, event);
        }

        static_cast<QCloseEvent*>(event)->ignore();
        // The window is what an operating-system close request reaches, so it is the party that presents a refusal.
        // UserIO is the one text channel: a GUI host puts the line in its console panel, a headless host writes it.
        // A CANCELLED answer carries no reason on purpose - the person who answered the product's question knows why
        // nothing happened, so nothing is explained back to them.
        if (answer.reason.empty()) {
            return true;
        }
        if (auto* app = vn::appfw::Application::current(); app != nullptr) {
            if (auto* io = app->userIO(); io != nullptr) {
                io->putString(answer.reason);
            }
        }
        return true;
    }

  private:
    /// The window's data block; the gate is replaced through Window::setCloseGate(), so it is read live.
    WindowData* data_;
};

} // namespace

Window::Window(QWidget* native, bool owns)
  : Control(new WindowData(), native, owns)
{
    static_cast<WindowData*>(d)->paint_watcher = makePaintWatcher(native, first_paint);
}

Window::~Window()
{
    // The watcher is not a QObject child of the widget it watches: it belongs to the window, like the widget itself,
    // and the widget can be destroyed first when the window does not own it - so its lifetime is managed here.
    // d is released by UIElement.
    auto* data = static_cast<WindowData*>(d);
    delete data->close_filter;
    data->close_filter = nullptr;
    delete data->paint_watcher;
    data->paint_watcher = nullptr;
}

void Window::setWindowTitle(const String& t)
{
    if (auto* w = impl<QWidget>())
        w->setWindowTitle(Convert::toQString(t));
}

String Window::windowTitle() const
{
    auto* w = impl<QWidget>();
    return w ? Convert::fromQString(w->windowTitle()) : String();
}

void Window::setModal(bool on)
{
    if (auto* w = impl<QWidget>())
        w->setWindowModality(on ? Qt::WindowModal : Qt::NonModal);
}

bool Window::modal() const
{
    auto* w = impl<QWidget>();
    return w && w->windowModality() != Qt::NonModal;
}

void Window::show()
{
    if (auto* w = impl<QWidget>())
        w->show();
}

void Window::close()
{
    if (auto* w = impl<QWidget>())
        w->close();
}

void Window::setCloseGate(CloseGate gate)
{
    auto* data      = static_cast<WindowData*>(d);
    data->close_gate = std::move(gate);

    if (!data->close_gate) {
        // Removing the gate removes the filter: a window with no rule must cost nothing per close.
        delete data->close_filter;
        data->close_filter = nullptr;
        return;
    }

    if (data->close_filter == nullptr) {
        if (auto* widget = impl<QWidget>()) {
            auto* filter = new CloseGateFilter(data);
            widget->installEventFilter(filter);
            data->close_filter = filter;
        }
    }
}

int Window::exec()
{
    auto* w   = impl<QWidget>();
    auto* dlg = qobject_cast<QDialog*>(w);
    return dlg ? dlg->exec() : 0;
}

void Window::resize(int w, int h)
{
    if (auto* widget = impl<QWidget>())
        widget->resize(w, h);
}

void Window::setWindowState(WindowState state)
{
    auto* w = impl<QWidget>();
    if (!w)
        return;
    Qt::WindowState qstate;
    if (state == WindowState::Minimized)
        qstate = Qt::WindowState::WindowMinimized;
    else if (state == WindowState::Maximized)
        qstate = Qt::WindowState::WindowMaximized;
    else
        qstate = Qt::WindowState::WindowNoState;
    w->setWindowState(qstate);
}

WindowState Window::windowState() const
{
    auto*       w     = impl<QWidget>();
    WindowState state = WindowState::Normal;
    if (!w)
        return state;
    const auto qstate = w->windowState();
    if (qstate & Qt::WindowState::WindowFullScreen)
        state = WindowState::Maximized;
    else if (qstate & Qt::WindowState::WindowMaximized)
        state = WindowState::Maximized;
    else if (qstate & Qt::WindowState::WindowMinimized)
        state = WindowState::Minimized;
    else
        state = WindowState::Normal;
    return state;
}

void Window::setStartupPosition(StartupPosition position)
{
    if (auto* w = impl<QWidget>())
        w->setProperty("vine.startupPosition", static_cast<int>(position));
}

StartupPosition Window::startupPosition() const
{
    auto* w = impl<QWidget>();
    if (!w)
        return StartupPosition::Manual;
    return static_cast<StartupPosition>(w->property("vine.startupPosition").toInt());
}

void Window::activate()
{
    if (auto* w = impl<QWidget>())
        w->activateWindow();
}

bool Window::isActive() const
{
    auto* w = impl<QWidget>();
    return w && w->isActiveWindow();
}

bool Window::hasPainted() const noexcept
{
    const auto* watcher = static_cast<const PaintWatcher*>(static_cast<const WindowData*>(d)->paint_watcher);
    return watcher != nullptr && watcher->painted();
}

Window::Window(UIElementData* data, QWidget* native, bool owns)
  : Control(data, native, owns)
{
    static_cast<WindowData*>(d)->paint_watcher = makePaintWatcher(native, first_paint);
}

VN_APPFWGUI_NS_END
