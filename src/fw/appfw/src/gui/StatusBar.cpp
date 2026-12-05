#include <vine/appfw/gui/StatusBar.hpp>

#include <algorithm>
#include <vector>

#include <QStatusBar>
#include <QWidget>

#include "ControlData.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(StatusBar, Control)

struct StatusBar::Impl : public ControlData {
    /// One borrowed item and the side it was added to.
    struct Entry {
        Control*      item = nullptr;
        StatusBarSide side = StatusBarSide::Left;
    };

    std::vector<Entry> items;
};

namespace
{

/**
 * @brief Applies the bar's fixed presentation: no size grip, and a hairline separator that reads on light and dark.
 *
 * The separator is a neutral translucent grey rather than a palette role: palette(midlight) is white in the default
 * light palette (see the same rule in the Backstage), so a role would draw an invisible or a loud line depending on
 * the theme. The bar's background and text stay the style's, so a theme switch needs no second rule here.
 *
 * @param bar Native status bar to configure.
 */
void configureNativeBar(QStatusBar* bar)
{
    // A frameless window has no resize corner to pair the grip with, so the grip would be a stray dotted triangle.
    bar->setSizeGripEnabled(false);
    bar->setStyleSheet(QStringLiteral("QStatusBar { border-top: 1px solid rgba(127, 127, 127, 60); }"
                                      "QStatusBar::item { border: none; }"));
}

} // namespace

StatusBar::StatusBar()
  : Control(new Impl(), new QStatusBar())
{
    if (auto* sb = impl<QStatusBar>()) {
        configureNativeBar(sb);
    }
}

StatusBar::StatusBar(UIElement* parent)
  : Control(new Impl(), new QStatusBar())
{
    auto* sb = impl<QStatusBar>();
    if (sb != nullptr) {
        configureNativeBar(sb);
    }

    // Attach to the parent widget if provided
    if (parent) {
        auto* pw = static_cast<QWidget*>(parent->impl());
        if (pw && sb)
            sb->setParent(pw);
    }
}

StatusBar::~StatusBar()
{
    // d is deleted by UIElement
}

void StatusBar::showMessage(const String& msg, int timeout_ms)
{
    auto* sb = impl<QStatusBar>();
    if (!sb)
        return;
    auto utf16 = msg.toUtf16();
    sb->showMessage(QString::fromStdU16String(utf16), timeout_ms);
}

bool StatusBar::addItem(Control* item, StatusBarSide side)
{
    auto* sb = impl<QStatusBar>();
    if (sb == nullptr || item == nullptr) {
        return false;
    }

    auto* native = static_cast<QWidget*>(item->impl());
    if (native == nullptr) {
        return false;
    }

    // One entry per object: adding it twice would put the same widget into the layout twice.
    const auto& items = dptr()->items;
    if (std::any_of(items.begin(), items.end(), [item](const Impl::Entry& entry) { return entry.item == item; })) {
        return false;
    }

    // A non-empty name is the item's id, so it must stay unique across both sides; an anonymous item may repeat.
    if (!item->name().empty() && findItem(item->name()) != nullptr) {
        return false;
    }

    if (side == StatusBarSide::Left) {
        sb->addWidget(native);
    }
    else {
        sb->addPermanentWidget(native);
    }

    dptr()->items.push_back({ item, side });
    return true;
}

bool StatusBar::removeItem(Control* item)
{
    auto&      items = dptr()->items;
    const auto it    = std::find_if(items.begin(), items.end(), [item](const Impl::Entry& entry) { return entry.item == item; });
    if (it == items.end()) {
        return false;
    }

    if (auto* sb = impl<QStatusBar>()) {
        if (auto* native = static_cast<QWidget*>(it->item->impl())) {
            // removeWidget() leaves the native widget alive; hide it and hand it back so the caller's wrapper (which
            // still owns it) decides when it is destroyed.
            sb->removeWidget(native);
            native->hide();
            native->setParent(nullptr);
        }
    }

    items.erase(it);
    return true;
}

int StatusBar::numItems() const
{
    return static_cast<int>(dptr()->items.size());
}

Control* StatusBar::itemAt(int index) const
{
    if (index < 0) {
        return nullptr;
    }

    // Logical order: the left block first, then the right block, each in add order.
    const auto& items = dptr()->items;
    const auto  pick  = [&items](StatusBarSide side, int wanted) -> Control* {
        for (const Impl::Entry& entry : items) {
            if (entry.side != side) {
                continue;
            }
            if (wanted-- == 0) {
                return entry.item;
            }
        }
        return nullptr;
    };

    int left_count = 0;
    for (const Impl::Entry& entry : items) {
        if (entry.side == StatusBarSide::Left) {
            ++left_count;
        }
    }

    return index < left_count ? pick(StatusBarSide::Left, index) : pick(StatusBarSide::Right, index - left_count);
}

Control* StatusBar::findItem(const String& name) const
{
    if (name.empty()) {
        return nullptr;
    }
    for (const Impl::Entry& entry : dptr()->items) {
        if (entry.item != nullptr && entry.item->name() == name) {
            return entry.item;
        }
    }
    return nullptr;
}

inline auto StatusBar::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto StatusBar::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END

