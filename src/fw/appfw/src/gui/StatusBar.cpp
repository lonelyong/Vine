#include <vine/appfw/gui/StatusBar.hpp>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include <QAction>
#include <QContextMenuEvent>
#include <QLayout>
#include <QMargins>
#include <QMenu>
#include <QPointer>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QWidget>

#include <vine/Exception.hpp>
#include <vine/logging/Log.hpp>

#include "ControlData.hpp"
#include "TextConversion.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(StatusBar, Control)

namespace
{

/// Extra vertical room the status bar gives its font metrics: enough for a compact combo and the progress cluster.
constexpr int kBarVerticalPadding = 14;

/// Horizontal inset between each bar end and the nearest item cell.
constexpr int kBarHorizontalInset = 6;

/// QStatusBar's item row starts with its own 2 px leading spacer; reducing the outer left margin by that spacer makes
/// both bar ends show the same 6 px inset.
constexpr int kStatusBarLeadingSpacer = 2;

/// Horizontal safety reserve at each end of the bar beyond the layout margins, keeping the width budget conservative
/// for QStatusBar's inner row spacing without measuring the private layout internals.
constexpr int kBarEdgeReserve = 2;

/// Applies the bar-owned end insets to QStatusBar's outer layout, which QStatusBar resets whenever it reformats.
void applyBarInsets(QStatusBar& bar)
{
    QLayout* layout = bar.layout();
    if (layout == nullptr) {
        return;
    }
    const QMargins wanted(kBarHorizontalInset - kStatusBarLeadingSpacer, 0, kBarHorizontalInset, 0);
    if (layout->contentsMargins() != wanted) {
        layout->setContentsMargins(wanted);
    }
}

/// QStatusBar recreates and zeroes its layout inside reformat() on item or strut changes; reapplying the bar-owned
/// end insets after any layout request keeps them from being lost when Qt rebuilds the row.
class NativeStatusBar final : public QStatusBar {
  protected:
    bool event(QEvent* event) override
    {
        const bool handled = QStatusBar::event(event);
        if (event->type() == QEvent::LayoutRequest) {
            applyBarInsets(*this);
        }
        return handled;
    }
};

class StatusBarEventFilter final : public QObject {
  public:
    explicit StatusBarEventFilter(QObject* parent = nullptr)
      : QObject(parent)
    {}

    std::function<bool(QObject*, QEvent*)> handler;

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        return handler ? handler(watched, event) : false;
    }
};

} // namespace

struct StatusBar::Impl : public ControlData {
    /// One registered item with the metadata snapshot read at add time.
    struct Entry {
        StatusBarItem*    item              = nullptr;
        std::uint64_t     serial            = 0;
        String            id;
        String            title;
        StatusBarItemRole role              = StatusBarItemRole::None;
        StatusBarSide     side              = StatusBarSide::Left;
        String            provider;
        int               overflow_priority = 0;
        bool              offered           = true;
        bool              user_visible      = true;
        bool              overflow_hidden   = false;
        bool              shown_native      = false;

        bool isEligible() const noexcept
        {
            return offered && user_visible;
        }

        bool shouldShow() const noexcept
        {
            return isEligible() && !overflow_hidden;
        }

        bool isMenuListable() const noexcept
        {
            return offered && !id.empty() && !title.empty();
        }
    };

    StatusBar*                            self               = nullptr;
    QPointer<QStatusBar>                  native_bar;
    QPointer<QMenu>                       context_menu;
    std::unique_ptr<StatusBarEventFilter> event_filter;
    std::uint64_t                         next_serial        = 1;
    bool                                  relayouting        = false;
    bool                                  relayout_pending   = false;
    bool                                  relayout_scheduled = false;

    /// Logical order: the left block first, then the right block, each in resolved display order left to right.
    std::vector<Entry> items;

    ~Impl() override
    {
        if (event_filter != nullptr) {
            event_filter->handler = {};
        }
    }

    void attach(StatusBar* owner, QStatusBar* bar)
    {
        self                  = owner;
        native_bar            = bar;
        event_filter          = std::make_unique<StatusBarEventFilter>();
        event_filter->handler = [this](QObject* watched, QEvent* event) { return handleEvent(watched, event); };
        bar->installEventFilter(event_filter.get());
        // QStatusBar hides/re-shows its normal widgets around transient messages on its own schedule; re-running the
        // layout after its message handling keeps left-item visibility and overflow consistent with our state.
        QObject::connect(bar, &QStatusBar::messageChanged, event_filter.get(), [this](const QString&) { scheduleRelayout(); });
    }

    bool handleEvent(QObject* watched, QEvent* event)
    {
        switch (event->type()) {
            case QEvent::ContextMenu: {
                auto* context = static_cast<QContextMenuEvent*>(event);
                return showContextMenu(context->globalPos());
            }
            case QEvent::Resize:
                if (watched == native_bar.data()) {
                    relayout();
                }
                return false;
            case QEvent::LayoutRequest:
                scheduleRelayout();
                return false;
            case QEvent::Show:
                if (watched == native_bar.data()) {
                    relayout();
                }
                return false;
            default:
                return false;
        }
    }

    void scheduleRelayout()
    {
        if (relayout_scheduled || event_filter == nullptr) {
            return;
        }
        relayout_scheduled = true;
        QTimer::singleShot(0, event_filter.get(), [this] {
            relayout_scheduled = false;
            relayout();
        });
    }

    /// @return Position of @p item in the logical entry list, or -1 when absent.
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

    Entry* entryById(const String& id) noexcept
    {
        if (id.empty()) {
            return nullptr;
        }
        for (Entry& entry : items) {
            if (entry.id == id) {
                return &entry;
            }
        }
        return nullptr;
    }

    const Entry* entryById(const String& id) const noexcept
    {
        if (id.empty()) {
            return nullptr;
        }
        for (const Entry& entry : items) {
            if (entry.id == id) {
                return &entry;
            }
        }
        return nullptr;
    }

    /// @return Number of entries on the left block (the vector is always left block then right block).
    int leftCount() const noexcept
    {
        const auto it = std::find_if(items.begin(), items.end(), [](const Entry& entry) { return entry.side != StatusBarSide::Left; });
        return static_cast<int>(it - items.begin());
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
     * @brief Returns the QStatusBar insertion index for the entry at @p logical_index.
     *
     * @details
     * - Left entries index the normal-widget zone by the already-inserted left entries before them.
     * - Right entries index the permanent-widget zone, whose insertion index in QStatusBar counts the inserted
     *   normal widgets that precede the permanent block as well.
     *
     * @param logical_index Entry being inserted, with `shown_native == false`.
     * @return Native insertion index for `insertWidget()` / `insertPermanentWidget()`.
     */
    int nativeInsertIndex(const int logical_index) const noexcept
    {
        const Entry& entry      = items[static_cast<std::size_t>(logical_index)];
        const int    left_count = leftCount();
        const int    begin      = entry.side == StatusBarSide::Left ? 0 : left_count;
        const int    side_offset = logical_index - begin;
        int          index       = 0;

        for (int offset = 0; offset < side_offset; ++offset) {
            if (items[static_cast<std::size_t>(begin + offset)].shown_native) {
                ++index;
            }
        }
        if (entry.side == StatusBarSide::Right) {
            for (int i = 0; i < left_count; ++i) {
                if (items[static_cast<std::size_t>(i)].shown_native) {
                    ++index;
                }
            }
        }
        return index;
    }

    /**
     * @brief Recomputes the overflow set from the current bar width and the natural width of every candidate.
     *
     * @details
     * - Only items that are offered and user-visible compete for room. Candidates are considered in descending
     *   overflow priority and then ascending logical order; a candidate joins the visible set only when its full
     *   natural width fits in the remaining budget. Items are therefore kept whole and never squeezed.
     * - A single item wider than the bar is hidden too, so the bar can never demand more width than the window has.
     *
     * @param bar Native status bar whose current width is the budget.
     */
    void applyOverflow(const QStatusBar& bar)
    {
        std::vector<int> candidates;
        candidates.reserve(items.size());
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].isEligible() && items[i].item->impl<QWidget>() != nullptr) {
                candidates.push_back(static_cast<int>(i));
            }
        }

        std::sort(candidates.begin(), candidates.end(), [this](const int left, const int right) {
            const Entry& a = items[static_cast<std::size_t>(left)];
            const Entry& b = items[static_cast<std::size_t>(right)];
            if (a.overflow_priority != b.overflow_priority) {
                return a.overflow_priority > b.overflow_priority;
            }
            return left < right;
        });

        // QStatusBar's outer layout wraps the horizontal item layout; the item spacing is the style's horizontal layout
        // spacing (read from the style rather than from the outer layout, whose spacing is vertical on some styles).
        int spacing = 0;
        if (const QStyle* style = bar.style(); style != nullptr) {
            spacing = std::max(0, style->pixelMetric(QStyle::PM_LayoutHorizontalSpacing, nullptr, &bar));
        }
        int margins = 0;
        if (const QLayout* layout = bar.layout(); layout != nullptr) {
            const QMargins m = layout->contentsMargins();
            margins         = m.left() + m.right();
        }
        const int available = std::max(0, bar.width() - margins - 2 * kBarEdgeReserve);

        std::vector<bool> keep(items.size(), false);
        int               used  = 0;
        int               kept  = 0;
        for (const int index : candidates) {
            auto* native = items[static_cast<std::size_t>(index)].item->impl<QWidget>();
            if (native == nullptr) {
                continue;
            }
            const int natural = std::max(native->sizeHint().width(), native->minimumSizeHint().width());
            const int needed  = natural + (kept > 0 ? spacing : 0);
            if (used + needed <= available) {
                keep[static_cast<std::size_t>(index)] = true;
                used += needed;
                ++kept;
            }
        }

        for (std::size_t i = 0; i < items.size(); ++i) {
            items[i].overflow_hidden = items[i].isEligible() && !keep[i];
        }
    }

    void relayout()
    {
        if (self == nullptr) {
            return;
        }
        if (relayouting) {
            relayout_pending = true;
            return;
        }

        relayouting = true;
        do {
            relayout_pending = false;
            if (QStatusBar* bar = native_bar.data(); bar != nullptr) {
                if (bar->isVisible() && bar->width() > 0) {
                    applyOverflow(*bar);
                }
                else {
                    for (Entry& entry : items) {
                        entry.overflow_hidden = false;
                    }
                }
                syncNative(*bar);
            }
        } while (relayout_pending);
        relayouting = false;
    }

    void dismissContextMenu()
    {
        if (context_menu != nullptr) {
            context_menu->close();
        }
    }

    void syncNative(QStatusBar& bar)
    {
        // Hide first, then insert in logical order; nativeInsertIndex() uses the already-inserted state so every
        // re-entry lands at its logical position after the hide pass.
        for (Entry& entry : items) {
            if (entry.shown_native && !entry.shouldShow()) {
                if (auto* native = entry.item->impl<QWidget>(); native != nullptr) {
                    bar.removeWidget(native);
                    // QStatusBar::removeWidget removes the layout item, not the widget's ownership; keep the bar the
                    // container's parent when Qt did not already.
                    if (native->parentWidget() != &bar) {
                        native->setParent(&bar);
                    }
                    native->hide();
                }
                entry.shown_native = false;
            }
        }

        for (std::size_t i = 0; i < items.size(); ++i) {
            Entry& entry = items[i];
            if (entry.shown_native || !entry.shouldShow()) {
                continue;
            }
            auto* native = entry.item->impl<QWidget>();
            if (native == nullptr) {
                continue;
            }
            const int index = nativeInsertIndex(static_cast<int>(i));
            if (entry.side == StatusBarSide::Left) {
                bar.insertWidget(index, native);
            }
            else {
                bar.insertPermanentWidget(index, native);
            }
            entry.shown_native = true;
        }

        applyBarInsets(bar);

        // A transient message owns the left normal-widget zone and hides left items until it clears. Apply container
        // visibility explicitly after every sync so an item reinserted during the message, or hidden by Qt while the
        // message was shown, becomes visible again when the message clears.
        const bool message_active = !bar.currentMessage().isEmpty();
        for (const Entry& entry : items) {
            if (!entry.shown_native) {
                continue;
            }
            if (auto* native = entry.item->impl<QWidget>(); native != nullptr) {
                native->setVisible(!(entry.side == StatusBarSide::Left && message_active));
            }
        }
    }

    bool showContextMenu(const QPoint& global_pos)
    {
        QStatusBar* bar = native_bar.data();
        if (bar == nullptr) {
            return false;
        }

        std::vector<const Entry*> left_entries;
        std::vector<const Entry*> right_entries;
        for (const Entry& entry : items) {
            if (!entry.isMenuListable()) {
                continue;
            }
            (entry.side == StatusBarSide::Left ? left_entries : right_entries).push_back(&entry);
        }
        if (left_entries.empty() && right_entries.empty()) {
            return false;
        }

        dismissContextMenu();
        auto* menu = new QMenu(bar);
        menu->setObjectName(QStringLiteral("statusBarVisibilityMenu"));
        menu->setAttribute(Qt::WA_DeleteOnClose, true);
        context_menu = menu;

        const auto add_actions = [this, menu](const std::vector<const Entry*>& entries) {
            for (const Entry* entry : entries) {
                QAction* action = menu->addAction(vn::appfw::detail::toQString(entry->title));
                action->setCheckable(true);
                action->setChecked(entry->user_visible);
                action->setData(vn::appfw::detail::toQString(entry->id));
                const String        id     = entry->id;
                const std::uint64_t serial = entry->serial;
                // The event filter is the connection context, so a menu that outlives the bar wrapper cannot call
                // into a destroyed StatusBar. The serial rejects a stale action after the item was removed and an
                // item with the same id was registered again.
                QObject::connect(action, &QAction::triggered, event_filter.get(), [this, id, serial](const bool checked) {
                    const Entry* current = entryById(id);
                    if (self != nullptr && current != nullptr && current->serial == serial) {
                        self->setItemUserVisible(current->item, checked);
                    }
                });
            }
        };

        add_actions(left_entries);
        if (!left_entries.empty() && !right_entries.empty()) {
            menu->addSeparator();
        }
        add_actions(right_entries);

        menu->popup(global_pos);
        return true;
    }
};

namespace
{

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
    applyBarInsets(*bar);
}

} // namespace

StatusBar::StatusBar()
  : Control(new Impl(), new NativeStatusBar())
{
    if (auto* sb = impl<QStatusBar>()) {
        configureNativeBar(sb);
        dptr()->attach(this, sb);
    }
}

StatusBar::StatusBar(UIElement* parent)
  : Control(new Impl(), new NativeStatusBar())
{
    auto* sb = impl<QStatusBar>();
    if (sb != nullptr) {
        configureNativeBar(sb);
        dptr()->attach(this, sb);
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
    if (auto* data = dptr(); data != nullptr && data->event_filter != nullptr) {
        data->event_filter->handler = {};
    }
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
    auto* sb   = data->native_bar.data();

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

    Impl::Entry entry;
    entry.item              = item;
    entry.serial            = data->next_serial++;
    entry.id                = id;
    entry.title             = item->title();
    entry.role              = role;
    entry.side              = side;
    entry.provider          = item->provider();
    entry.overflow_priority = item->overflowPriority();
    entry.offered           = true;
    entry.user_visible      = true;
    entry.overflow_hidden   = false;
    entry.shown_native      = false;

    data->dismissContextMenu();
    data->items.insert(data->items.begin() + logical_index, std::move(entry));

    // The bar owns the native container from now on; the wrapper must not delete it again. Parent it before the first
    // relayout so an item that is overflow-hidden immediately is still owned and destroyed with the bar, not leaked.
    item->setOwnsImpl(false);
    native->setParent(sb);
    native->hide();
    if (data->event_filter != nullptr) {
        native->installEventFilter(data->event_filter.get());
    }
    data->relayout();

    return { status, logical_index };
}

bool StatusBar::removeItem(StatusBarItem* item)
{
    auto*     data  = dptr();
    const int index = data->indexOf(item);
    if (index < 0) {
        return false;
    }

    data->dismissContextMenu();
    Impl::Entry entry = std::move(data->items[static_cast<std::size_t>(index)]);
    data->items.erase(data->items.begin() + index);

    if (auto* native = entry.item->impl<QWidget>(); native != nullptr) {
        if (data->event_filter != nullptr) {
            native->removeEventFilter(data->event_filter.get());
        }
        if (auto* sb = data->native_bar.data(); sb != nullptr) {
            sb->removeWidget(native);
        }
        native->hide();
        native->setParent(nullptr);
    }

    // The wrapper owns its container again and can delete it (destroying the container and its content widget).
    entry.item->setOwnsImpl(true);
    data->relayout();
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
    const Impl::Entry* entry = dptr()->entryById(id);
    return entry != nullptr ? entry->item : nullptr;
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
    auto*     data  = dptr();
    const int index = data->indexOf(item);
    if (index < 0) {
        return;
    }

    auto& entry = data->items[static_cast<std::size_t>(index)];
    if (entry.offered == visible) {
        return;
    }
    entry.offered = visible;
    data->relayout();
}

void StatusBar::setItemUserVisible(StatusBarItem* item, bool visible)
{
    auto*     data  = dptr();
    const int index = data->indexOf(item);
    if (index < 0) {
        return;
    }

    auto& entry = data->items[static_cast<std::size_t>(index)];
    if (entry.user_visible == visible) {
        return;
    }
    entry.user_visible = visible;
    data->relayout();
}

bool StatusBar::isItemUserVisible(const StatusBarItem* item) const
{
    const int index = dptr()->indexOf(item);
    return index >= 0 && dptr()->items[static_cast<std::size_t>(index)].user_visible;
}

bool StatusBar::isItemVisible(const StatusBarItem* item) const
{
    const int index = dptr()->indexOf(item);
    return index >= 0 && dptr()->items[static_cast<std::size_t>(index)].shouldShow();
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
