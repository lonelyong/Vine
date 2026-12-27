#include <vine/appfw/gui/StatusBar.hpp>

#include <algorithm>
#include <utility>
#include <vector>

#include <QStatusBar>
#include <QWidget>

#include <vine/Exception.hpp>
#include <vine/logging/Log.hpp>

#include "ControlData.hpp"
#include "TextConversion.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(StatusBar, Control)

struct StatusBar::Impl : public ControlData {
    /// One registered item with the metadata snapshot read at add time.
    struct Entry {
        StatusBarItem*    item     = nullptr;
        String            id;
        StatusBarItemRole role     = StatusBarItemRole::None;
        StatusBarSide     side     = StatusBarSide::Left;
        String            provider;
        bool              visible  = true;
    };

    /// Logical order: the left block first, then the right block, each in resolved display order left to right.
    std::vector<Entry> items;

    /// @return Number of entries on the left block (the vector is always left block then right block).
    int leftCount() const noexcept
    {
        const auto it = std::find_if(items.begin(), items.end(), [](const Entry& entry) { return entry.side != StatusBarSide::Left; });
        return static_cast<int>(it - items.begin());
    }

    int indexOf(const StatusBarItem* item) const noexcept
    {
        if (item == nullptr) {
            return -1;
        }
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].item == item) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    /**
     * @brief Computes the position `append()` chooses within one side's entries.
     *
     * @details
     * - A role-less item goes to the end of the side.
     * - A role-bearing item goes before the first same-side role-bearing entry with a strictly greater role value (or
     *   the end when none is); role-less entries are skipped and never moved.
     *
     * @param entries    Current logical entries, left block first then right block.
     * @param side       Side whose entries are scanned.
     * @param left_count Number of left entries in @p entries.
     * @param role       Role of the item being appended.
     * @return Position among the side's entries.
     */
    static int appendPosition(const std::vector<Entry>& entries, const StatusBarSide side, const int left_count,
                              const StatusBarItemRole role)
    {
        const int begin = side == StatusBarSide::Left ? 0 : left_count;
        const int end   = side == StatusBarSide::Left ? left_count : static_cast<int>(entries.size());
        const int count = end - begin;

        if (role == StatusBarItemRole::None) {
            return count;
        }

        for (int offset = 0; offset < count; ++offset) {
            const Entry& entry = entries[static_cast<std::size_t>(begin + offset)];
            if (entry.role != StatusBarItemRole::None &&
                static_cast<std::uint16_t>(entry.role) > static_cast<std::uint16_t>(role)) {
                return offset;
            }
        }
        return count;
    }

    /**
     * @brief Counts visible entries on one side before a logical side offset, for the native insertion index.
     *
     * @param entries     Current logical entries, left block first then right block.
     * @param side        Side being inserted into.
     * @param left_count  Number of left entries in @p entries.
     * @param side_offset Position among the side's entries (possibly the side end).
     * @return Number of visible same-side entries before @p side_offset.
     */
    static int visibleBefore(const std::vector<Entry>& entries, const StatusBarSide side, const int left_count,
                             const int side_offset)
    {
        const int begin = side == StatusBarSide::Left ? 0 : left_count;
        int       count = 0;
        for (int offset = 0; offset < side_offset; ++offset) {
            if (entries[static_cast<std::size_t>(begin + offset)].visible) {
                ++count;
            }
        }
        return count;
    }

    /// @return Number of visible left entries, which precede every permanent widget in QStatusBar's insertion index.
    static int visibleLeftCount(const std::vector<Entry>& entries, const int left_count)
    {
        int count = 0;
        for (int index = 0; index < left_count; ++index) {
            if (entries[static_cast<std::size_t>(index)].visible) {
                ++count;
            }
        }
        return count;
    }

    /**
     * @brief Returns the QStatusBar insertion index for a side position.
     *
     * @details
     * - Left entries index the normal-widget zone by the visible same-side entries before them.
     * - Right entries index the permanent-widget zone, whose insertion index in QStatusBar counts the visible normal
     *   widgets that precede the permanent block as well.
     *
     * @param entries     Current logical entries, left block first then right block.
     * @param side        Side being inserted into.
     * @param left_count  Number of left entries in @p entries.
     * @param side_offset Position among the side's entries (possibly the side end).
     * @return Native insertion index for `insertWidget()` / `insertPermanentWidget()`.
     */
    static int nativeInsertIndex(const std::vector<Entry>& entries, const StatusBarSide side, const int left_count,
                                 const int side_offset)
    {
        int index = visibleBefore(entries, side, left_count, side_offset);
        if (side == StatusBarSide::Right) {
            index += visibleLeftCount(entries, left_count);
        }
        return index;
    }
};

namespace
{

/// Extra vertical room the status bar gives its font metrics: enough for a compact combo and the progress cluster.
constexpr int kBarVerticalPadding = 14;

/**
 * @brief Applies the bar's fixed presentation: stable row height, no size grip, and a hairline separator.
 *
 * The row height is fixed from the font metrics, not derived from the tallest current item. Adding, hiding or
 * removing a status item therefore never resizes the bar or moves the window's central area below it; the style
 * still owns the background and text colours, and a theme switch needs no second rule here. The separator is a
 * neutral translucent grey rather than a palette role: palette(midlight) is white in the default light palette (see
 * the same rule in the Backstage), so a role would draw an invisible or a loud line depending on the theme.
 *
 * @param bar Native status bar to configure.
 */
void configureNativeBar(QStatusBar* bar)
{
    // A frameless window has no resize corner to pair the grip with, so the grip would be a stray dotted triangle.
    bar->setSizeGripEnabled(false);
    bar->setFixedHeight(bar->fontMetrics().height() + kBarVerticalPadding);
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
    // d is deleted by UIElement. Wrappers stay caller-owned: containers are destroyed by the native bar, and each
    // wrapper's owns-native flag was cleared at add time.
}

void StatusBar::showMessage(const String& msg, int timeout_ms)
{
    auto* sb = impl<QStatusBar>();
    if (!sb)
        return;
    sb->showMessage(vn::appfw::detail::toQString(msg), timeout_ms);
}

StatusBarPlaceResult StatusBar::addItem(StatusBarItem* item, const StatusBarPlacement& placement)
{
    VN_CHECK_NULL_THROW(item)

    auto* data = dptr();
    auto* sb   = impl<QStatusBar>();

    // Refusals are decided before any native change, in the fixed precedence: AlreadyAdded, DuplicateId,
    // MissingContent, InvalidAnchor (appfw-status-bar.md 2.4).
    const int existing = data->indexOf(item);
    if (existing >= 0) {
        VN_LOGW("StatusBar::addItem: item already registered at logical index {}", existing);
        return { StatusBarPlaceStatus::AlreadyAdded, existing };
    }

    const String id = item->id();
    if (!id.empty()) {
        for (const Impl::Entry& entry : data->items) {
            if (!entry.id.empty() && entry.id == id) {
                VN_LOGW("StatusBar::addItem: duplicate item id '{}', item not added", id.std_str_view());
                return { StatusBarPlaceStatus::DuplicateId, -1 };
            }
        }
    }

    if (item->content() == nullptr) {
        VN_LOGW("StatusBar::addItem: item has no content, item not added");
        return { StatusBarPlaceStatus::MissingContent, -1 };
    }

    if (placement.where != StatusBarPlacement::Where::Append) {
        const bool has_id   = !placement.anchor_id.empty();
        const bool has_role = placement.anchor_role != StatusBarItemRole::None;

        // Exactly one anchor identifies the sibling; both (or neither) is a caller bug.
        if (has_id == has_role) {
            VN_LOGW("StatusBar::addItem: a relative placement needs exactly one anchor, item not added");
            return { StatusBarPlaceStatus::InvalidAnchor, -1 };
        }
    }

    auto* native = item->impl<QWidget>();
    if (sb == nullptr || native == nullptr) {
        VN_LOGW("StatusBar::addItem: the item has no native container, item not added");
        return { StatusBarPlaceStatus::MissingContent, -1 };
    }

    const StatusBarSide side     = item->side();
    const StatusBarItemRole role = item->role();
    const int left_count         = data->leftCount();
    const int begin              = side == StatusBarSide::Left ? 0 : left_count;
    const int end                = side == StatusBarSide::Left ? left_count : static_cast<int>(data->items.size());
    const int side_count         = end - begin;

    StatusBarPlaceStatus status     = StatusBarPlaceStatus::Placed;
    int                  side_offset = 0;

    if (placement.where == StatusBarPlacement::Where::Append) {
        side_offset = Impl::appendPosition(data->items, side, left_count, role);
    }
    else {
        int anchor_offset = -1;
        if (!placement.anchor_id.empty()) {
            for (int offset = 0; offset < side_count; ++offset) {
                if (data->items[static_cast<std::size_t>(begin + offset)].id == placement.anchor_id) {
                    anchor_offset = offset;
                    break;
                }
            }
        }
        else {
            for (int offset = 0; offset < side_count; ++offset) {
                if (data->items[static_cast<std::size_t>(begin + offset)].role == placement.anchor_role) {
                    anchor_offset = offset;
                    break;
                }
            }
        }

        if (anchor_offset < 0) {
            side_offset = Impl::appendPosition(data->items, side, left_count, role);
            status      = StatusBarPlaceStatus::PlacedByFallback;
        }
        else {
            side_offset = placement.where == StatusBarPlacement::Where::Before ? anchor_offset : anchor_offset + 1;
        }
    }

    const int logical_index = begin + side_offset;
    const int native_index  = Impl::nativeInsertIndex(data->items, side, left_count, side_offset);

    Impl::Entry entry;
    entry.item     = item;
    entry.id       = id;
    entry.role     = role;
    entry.side     = side;
    entry.provider = item->provider();
    entry.visible  = true;

    data->items.insert(data->items.begin() + logical_index, std::move(entry));

    // The bar owns the native container from now on; the wrapper must not delete it again.
    item->setOwnsImpl(false);
    if (side == StatusBarSide::Left) {
        sb->insertWidget(native_index, native);
    }
    else {
        sb->insertPermanentWidget(native_index, native);
    }
    native->show();

    return { status, logical_index };
}

bool StatusBar::removeItem(StatusBarItem* item)
{
    auto* data = dptr();
    const int index = data->indexOf(item);
    if (index < 0) {
        return false;
    }

    Impl::Entry entry = std::move(data->items[static_cast<std::size_t>(index)]);
    data->items.erase(data->items.begin() + index);

    if (auto* native = entry.item->impl<QWidget>(); native != nullptr) {
        if (auto* sb = impl<QStatusBar>()) {
            sb->removeWidget(native);
        }
        native->hide();
        native->setParent(nullptr);
    }

    // The wrapper owns its container again and can delete it (destroying the container and its content widget).
    entry.item->setOwnsImpl(true);
    return true;
}

int StatusBar::removeItems(const String& provider)
{
    if (provider.empty()) {
        return 0;
    }

    std::vector<StatusBarItem*> doomed;
    for (const Impl::Entry& entry : dptr()->items) {
        if (entry.provider == provider) {
            doomed.push_back(entry.item);
        }
    }

    int removed = 0;
    for (StatusBarItem* item : doomed) {
        if (removeItem(item)) {
            ++removed;
        }
    }
    return removed;
}

StatusBarItem* StatusBar::findItem(const String& id) const
{
    if (id.empty()) {
        return nullptr;
    }
    for (const Impl::Entry& entry : dptr()->items) {
        if (entry.id == id) {
            return entry.item;
        }
    }
    return nullptr;
}

StatusBarItem* StatusBar::findItem(StatusBarItemRole role) const
{
    if (role == StatusBarItemRole::None) {
        return nullptr;
    }
    for (const Impl::Entry& entry : dptr()->items) {
        if (entry.role == role) {
            return entry.item;
        }
    }
    return nullptr;
}

int StatusBar::numItems() const
{
    return static_cast<int>(dptr()->items.size());
}

StatusBarItem* StatusBar::itemAt(int index) const
{
    const auto& items = dptr()->items;
    if (index < 0 || static_cast<std::size_t>(index) >= items.size()) {
        return nullptr;
    }
    return items[static_cast<std::size_t>(index)].item;
}

void StatusBar::setItemVisible(StatusBarItem* item, bool visible)
{
    auto* data = dptr();
    const int index = data->indexOf(item);
    if (index < 0) {
        return;
    }

    auto& entry = data->items[static_cast<std::size_t>(index)];
    if (entry.visible == visible) {
        return;
    }

    auto* sb     = impl<QStatusBar>();
    auto* native = entry.item->impl<QWidget>();

    if (!visible) {
        entry.visible = false;
        if (native != nullptr) {
            if (sb != nullptr) {
                sb->removeWidget(native);
                // QStatusBar::removeWidget removes the layout item, not the widget's ownership; keep the bar the
                // container's parent when Qt did not already.
                if (native->parentWidget() != sb) {
                    native->setParent(sb);
                }
            }
            native->hide();
        }
        return;
    }

    entry.visible = true;
    if (native == nullptr) {
        return;
    }

    const int left_count   = data->leftCount();
    const int begin        = entry.side == StatusBarSide::Left ? 0 : left_count;
    const int native_index = Impl::nativeInsertIndex(data->items, entry.side, left_count, index - begin);

    if (sb != nullptr) {
        if (entry.side == StatusBarSide::Left) {
            sb->insertWidget(native_index, native);
        }
        else {
            sb->insertPermanentWidget(native_index, native);
        }
    }
    native->show();
}

bool StatusBar::isItemVisible(const StatusBarItem* item) const
{
    const int index = dptr()->indexOf(item);
    return index >= 0 && dptr()->items[static_cast<std::size_t>(index)].visible;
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
