#include <vine/appfw/gui/Control.hpp>

#include <QEvent>
#include <QWidget>

#include "ControlData.hpp"

VN_APPFWGUI_NS_BEGIN

namespace
{

/**
 * @brief Hands a control that was shown while detached over to the window system once a parent gives it a place.
 *
 * @details
 * - The rule this guard ends lives in `Control::setVisible()`: while a control has no parent it is being built and has
 *   no place yet, so it must not map - a parentless `show()` makes the widget a top-level window, and Qt maps it the
 *   moment it becomes visible as one, so the frame dies as soon as the control is inserted and is never painted
 *   (`appfw-dock-panels.md` 2.9).
 * - Until then the widget carries `Qt::WA_DontShowOnScreen`, which keeps it and its children reporting themselves
 *   visible (a presenter no host has placed yet still answers for its own parts) while the window system never sees it.
 * - This guard is what ends that period: on the widget's first `ParentChange` with a parent it remembers whether the
 *   widget was shown, releases itself, clears the attribute and re-shows the widget as the ordinary child it has
 *   become. One guard serves every `setVisible()` call made while the control is detached.
 * - It is a child of the widget, so the widget's destruction takes it; `release()` also clears the data block's
 *   pointer.
 */
class DetachedShowGuard : public QObject {
  public:
    /**
     * @brief Starts guarding one widget.
     *
     * @param data   The control's data block, whose guard pointer is cleared when the guard is done.
     * @param widget The widget being built without a parent.
     */
    DetachedShowGuard(ControlData& data, QWidget& widget)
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
    /// Takes the guard off the widget and out of the data block.
    void release()
    {
        widget_.removeEventFilter(this);
        data_.show_guard = nullptr;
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

    // A CONTROL IS A CHILD WIDGET, so a parentless one is still being built (`G1`, `G10`): the ribbon wrappers read a
    // command's `shown` state, and a group shows its panel before a panel or a tab owns the widget. A plain show() there
    // makes the widget a top-level window, and Qt maps a widget the moment it becomes visible as one - the frame dies
    // when the control is inserted and is never painted, the black box a startup flashed (`appfw-dock-panels.md` 2.9).
    // The invariant is therefore "a detached control NEVER maps", not "this request does not": the attribute holds for
    // the whole detached period, so a library calling show() on the widget cannot flash it either, and only the guard
    // clears it once a parent gives the widget a place.
    w->setAttribute(Qt::WA_DontShowOnScreen, true);
    w->setVisible(on);

    auto* data = static_cast<ControlData*>(d);
    if (data->show_guard == nullptr) {
        data->show_guard = new DetachedShowGuard(*data, *w);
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
