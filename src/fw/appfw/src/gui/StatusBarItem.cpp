#include <vine/appfw/gui/StatusBarItem.hpp>

#include <QHBoxLayout>
#include <QSizePolicy>
#include <QWidget>

#include "ControlData.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(StatusBarItem, Control)

namespace
{

/// Horizontal breathing room each item keeps from its neighbours and the bar edge (the bar owns row height).
constexpr int kItemHorizontalPadding = 6;

} // namespace

struct StatusBarItem::Impl : public ControlData {
    String            id;
    StatusBarItemRole role              = StatusBarItemRole::None;
    StatusBarSide     side              = StatusBarSide::Left;
    String            provider;
    String            title;
    int               overflow_priority = 0;
    QHBoxLayout*      layout            = nullptr;
    Control*          content           = nullptr;
};

StatusBarItem::StatusBarItem()
  : Control(new Impl(), new QWidget())
{
    auto* container = impl<QWidget>();

    // The container is the framework's item cell around exactly one content widget: horizontal padding only (the
    // status bar owns the row height), no internal spacing, and a fixed width from the content's size hint.
    auto* layout = new QHBoxLayout(container);
    layout->setContentsMargins(kItemHorizontalPadding, 0, kItemHorizontalPadding, 0);
    layout->setSpacing(0);
    container->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);

    dptr()->layout = layout;
}

StatusBarItem::~StatusBarItem()
{
    // d is deleted by UIElement; the container deletes the installed content's native widget while the content
    // wrapper (owns-native cleared by setContent) stays caller-owned.
}

void StatusBarItem::setId(const String& id)
{
    dptr()->id = id;
}

String StatusBarItem::id() const
{
    return dptr()->id;
}

void StatusBarItem::setRole(StatusBarItemRole role)
{
    dptr()->role = role;
}

StatusBarItemRole StatusBarItem::role() const
{
    return dptr()->role;
}

void StatusBarItem::setSide(StatusBarSide side)
{
    dptr()->side = side;
}

StatusBarSide StatusBarItem::side() const
{
    return dptr()->side;
}

void StatusBarItem::setProvider(const String& provider)
{
    dptr()->provider = provider;
}

String StatusBarItem::provider() const
{
    return dptr()->provider;
}

void StatusBarItem::setTitle(const String& title)
{
    dptr()->title = title;
}

String StatusBarItem::title() const
{
    return dptr()->title;
}

void StatusBarItem::setOverflowPriority(int priority)
{
    dptr()->overflow_priority = priority;
}

int StatusBarItem::overflowPriority() const
{
    return dptr()->overflow_priority;
}

bool StatusBarItem::setContent(Control* content)
{
    if (content == nullptr || content == this) {
        return false;
    }

    auto* widget = content->impl<QWidget>();
    if (widget == nullptr) {
        return false;
    }

    auto* data = dptr();
    if (data->content == content) {
        return true;
    }

    if (data->content != nullptr) {
        // The previous content is the caller's widget again, matching BackstagePage::setBody()'s hand-back rule.
        if (auto* previous = data->content->impl<QWidget>(); previous != nullptr && data->layout != nullptr) {
            data->layout->removeWidget(previous);
            previous->setParent(nullptr);
            previous->hide();
            data->content->setOwnsImpl(true);
        }
        data->content = nullptr;
    }

    if (data->layout == nullptr) {
        return false;
    }

    data->layout->addWidget(widget);
    data->layout->setAlignment(widget, Qt::AlignVCenter);
    data->content = content;

    // The container owns the native widget from now on; the wrapper must not delete it again. Reparenting hides the
    // widget, so show it explicitly: an item already in the bar must show the new content immediately.
    content->setOwnsImpl(false);
    widget->show();
    return true;
}

Control* StatusBarItem::content() const
{
    return dptr()->content;
}

inline auto StatusBarItem::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto StatusBarItem::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END
