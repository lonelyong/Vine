#include <vine/appfw/gui/Control.hpp>

#include <QEvent>
#include <QWidget>

#include "ControlData.hpp"

VN_APPFWGUI_NS_BEGIN

namespace
{

/**
 * @brief Takes a control off "shown without a window" when its parent arrives.
 *
 * @details
 * - A CONTROL IS A CHILD WIDGET, so a parentless one is still being built: the ribbon wrappers read a command's `shown`
 *   state, and a group shows its panel when its first entry arrives, both before a panel or a tab owns the widget. A
 *   plain `show()` there makes the widget a top-level window, and Qt maps a widget the moment it becomes visible as
 *   one - the frame dies as soon as the control is inserted and is never painted, so what a user sees is a black box
 *   (the startup flash `appfw-dock-panels.md` 2.9).
 * - The request is therefore honoured WITHOUT a window: `Control::setVisible(true)` shows the widget under
 *   `Qt::WA_DontShowOnScreen`, which keeps it and its children "visible" (a presenter no host has placed yet still
 *   answers for its own parts) while the window system never sees it. This watcher clears the attribute on
 *   `ParentChange`, so the widget becomes an ordinary child of its new parent, and drops itself.
 * - It is a child of the widget, so the widget's destruction takes it; `release()` also clears the data block's
 *   pointer.
 */
class DetachedVisibility : public QObject {
  public:
    /**
     * @brief Starts watching one widget.
     *
     * @param data   The control's data block, whose pointer is cleared when the watcher is done.
     * @param widget The widget being built without a parent.
     */
    DetachedVisibility(ControlData& data, QWidget& widget)
      : QObject(&widget)
      , data_(data)
      , widget_(widget)
    {
        widget.installEventFilter(this);
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::ParentChange && widget_.parentWidget() != nullptr) {
            const bool was_shown = !widget_.isHidden();
            release();
            widget_.setAttribute(Qt::WA_DontShowOnScreen, false);
            widget_.setVisible(was_shown);
        }
        return QObject::eventFilter(watched, event);
    }

  private:
    /// Takes the watcher off the widget and out of the data block.
    void release()
    {
        widget_.removeEventFilter(this);
        data_.deferred_visibility = nullptr;
        deleteLater();
    }

    ControlData& data_;
    QWidget&     widget_;
};

} // namespace

VN_OBJECT_META_IMPL(Control, UIElement)

Control::Control(QWidget* native, bool owns)
  : UIElement(new ControlData(), native)
{
    setOwnsImpl(owns);
}

Control::~Control()
{
    // d is deleted by UIElement
}

void Control::setEnabled(bool on)
{
    if (auto* w = impl<QWidget>())
        w->setEnabled(on);
}

bool Control::isEnabled() const
{
    auto* w = impl<QWidget>();
    return w && w->isEnabled();
}

void Control::setVisible(bool on)
{
    auto* w = impl<QWidget>();
    if (w == nullptr) {
        return;
    }

    if (w->parentWidget() != nullptr) {
        w->setVisible(on);
        return;
    }

    // A CONTROL IS A CHILD WIDGET, so a parentless one is still being built (`G1`, `G10`). A plain show() here makes it
    // a top-level window, and Qt maps a widget the moment it becomes visible as one: the frame dies when the control is
    // inserted and is never painted, which is the black box a startup flashed (`appfw-dock-panels.md` 2.9). It is shown
    // WITHOUT a window instead, and the watcher hands it back to the window system when its parent arrives.
    w->setAttribute(Qt::WA_DontShowOnScreen, on);
    w->setVisible(on);

    if (auto* data = static_cast<ControlData*>(d); data->deferred_visibility == nullptr) {
        data->deferred_visibility = new DetachedVisibility(*data, *w);
    }
}

bool Control::isVisible() const
{
    auto* w = impl<QWidget>();
    if (w == nullptr) {
        return false;
    }

    return w->isVisible();
}

void Control::setTooltip(const String& t)
{
    auto* w = impl<QWidget>();
    if (!w)
        return;
    auto utf16 = t.toUtf16();
    w->setToolTip(QString::fromStdU16String(utf16));
}

String Control::tooltip() const
{
    auto* w = impl<QWidget>();
    if (!w)
        return {};
    auto qs = w->toolTip();
    return String::fromUtf16((const char16_t*)qs.utf16(), qs.size());
}

int Control::width() const
{
    auto* w = impl<QWidget>();
    return w ? w->width() : 0;
}

int Control::height() const
{
    auto* w = impl<QWidget>();
    return w ? w->height() : 0;
}

Size Control::size() const
{
    auto* w = impl<QWidget>();
    return w ? Size(w->width(), w->height()) : Size();
}

void Control::setSize(const Size& s)
{
    auto* w = impl<QWidget>();
    if (w)
        w->resize(QSize(s.x, s.y));
}

Control::Control(UIElementData* data, QWidget* native, bool owns)
  : UIElement(data, native)
{
    setOwnsImpl(owns);
}

VN_APPFWGUI_NS_END
