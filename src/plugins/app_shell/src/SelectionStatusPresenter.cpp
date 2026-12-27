#include "SelectionStatusPresenter.hpp"

#include <span>

#include <QAction>
#include <QFontMetrics>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QStringLiteral>
#include <QToolButton>
#include <QWidget>

#include <vine/Signal.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/Control.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/SelectionDomains.hpp>
#include <vine/appfw/gui/SelectionSummary.hpp>
#include <vine/appfw/gui/StatusBar.hpp>
#include <vine/appfw/gui/StatusBarItem.hpp>
#include <vine/logging/Log.hpp>

namespace vn::app_shell
{

namespace
{

/// Square mode button kept at the status bar's compact control size.
constexpr int kModeButtonSizePx = 22;
/// Glyph size inside the mode button.
constexpr int kModeIconSizePx = 16;
/// Widest selection-summary text before it is elided; the full text stays in the tooltip.
constexpr int kSummaryMaxWidthPx = 280;

QString textOf(const vn::String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

QString baseTooltip()
{
    return textOf(vn::appfw::translate("app_shell", "What a click selects"));
}

QIcon fallbackModeIcon()
{
    return QIcon(QStringLiteral(":/icons/select_mode.svg"));
}

} // namespace

struct SelectionStatusPresenter::Impl {
    /// One registered status item together with the content wrapper that owns its native widget.
    struct Slot {
        std::unique_ptr<vn::appfw::gui::Control>       content;
        std::unique_ptr<vn::appfw::gui::StatusBarItem> item;
    };

    Impl(vn::appfw::gui::MainWindow& window, vn::appfw::gui::CentralDocumentHost* host)
      : status_bar_(window.statusBar())
    {
        if (status_bar_ == nullptr) {
            return;
        }
        status_bar_native_ = status_bar_->impl<QWidget>();

        auto  mode_content    = std::make_unique<vn::appfw::gui::Control>(new QToolButton());
        auto* button          = mode_content->impl<QToolButton>();
        auto  summary_content = std::make_unique<vn::appfw::gui::Control>(new QLabel());
        auto* label           = summary_content->impl<QLabel>();
        if (button == nullptr || label == nullptr) {
            return;
        }

        mode_button_ = button;
        mode_button_->setObjectName(QStringLiteral("selectionModeButton"));
        mode_button_->setToolButtonStyle(Qt::ToolButtonIconOnly);
        mode_button_->setPopupMode(QToolButton::InstantPopup);
        mode_button_->setCursor(Qt::PointingHandCursor);
        mode_button_->setFixedSize(kModeButtonSizePx, kModeButtonSizePx);
        mode_button_->setIconSize(QSize(kModeIconSizePx, kModeIconSizePx));
        mode_button_->setToolTip(baseTooltip());
        mode_button_->setAccessibleName(baseTooltip());

        menu_ = new QMenu(mode_button_);
        mode_button_->setMenu(menu_);
        QObject::connect(menu_, &QMenu::aboutToShow, mode_button_, [this] {
            if (isAttached()) {
                mirrorActive();
            }
        });

        summary_label_ = label;
        summary_label_->setObjectName(QStringLiteral("selectionSummary"));
        summary_label_->setTextFormat(Qt::PlainText);
        summary_label_->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
        summary_label_->setMaximumWidth(kSummaryMaxWidthPx);
        summary_label_->setVisible(false);

        // Flat status-bar chrome: the mode button is transparent until hovered/pressed/open and draws no menu-
        // indicator arrow (the indicator would be a stray white caret and would push the glyph off-centre); the
        // popup keeps the platform palette so menu entries read like every other menu in the shell.
        mode_button_->setStyleSheet(QStringLiteral(
          "QToolButton#selectionModeButton { border: 1px solid transparent; border-radius: 4px; padding: 0px;"
          " margin: 0px; background-color: transparent; }"
          "QToolButton#selectionModeButton::menu-button { border: none; width: 0px; }"
          "QToolButton#selectionModeButton::menu-indicator { image: none; width: 0px; height: 0px; }"
          "QToolButton#selectionModeButton:hover { border-color: rgba(127, 127, 127, 80);"
          " background-color: rgba(127, 127, 127, 28); }"
          "QToolButton#selectionModeButton:pressed, QToolButton#selectionModeButton:open {"
          " border-color: palette(highlight); background-color: rgba(127, 127, 127, 28); }"));
        summary_label_->setStyleSheet(QStringLiteral("QLabel#selectionSummary { color: palette(window-text); }"));

        if (!registerSlot(mode_, u8"app_shell.statusbar.selection_mode", vn::appfw::gui::StatusBarSide::Right,
                          std::move(mode_content)) ||
            !registerSlot(summary_, u8"app_shell.statusbar.selection_summary", vn::appfw::gui::StatusBarSide::Left,
                          std::move(summary_content))) {
            removeRegisteredItems();
            resetSlots();
            status_bar_ = nullptr;
            return;
        }

        updateVisibility();

        if (host == nullptr) {
            if (auto* app = dynamic_cast<vn::appfw::gui::GuiApplication*>(vn::appfw::Application::current()); app != nullptr) {
                host = app->centralDocumentHost();
            }
        }
        bindHost(host);
    }

    ~Impl()
    {
        view_connection_.disconnect();
        summary_connection_.disconnect();
        host_connection_.disconnect();
        ability_ = nullptr;
        summary_ability_ = nullptr;

        // The window/status bar may already be gone (a host may tear its window down before unloading the plugin,
        // and an item may have been removed earlier): the native bar guard and each item container must still be
        // alive before the borrowed status-bar wrapper is dereferenced.
        removeRegisteredItems();
        // Each Slot destroys its item wrapper before its content wrapper (member declaration order).
    }

    bool isAttached() const
    {
        return status_bar_ != nullptr && mode_.content != nullptr && mode_.item != nullptr &&
               summary_.content != nullptr && summary_.item != nullptr && mode_.item->impl() != nullptr &&
               summary_.item->impl() != nullptr && mode_.content->impl() != nullptr &&
               summary_.content->impl() != nullptr && mode_button_ != nullptr && menu_ != nullptr &&
               summary_label_ != nullptr;
    }

    bool registerSlot(Slot& slot, const char8_t* id, vn::appfw::gui::StatusBarSide side,
                      std::unique_ptr<vn::appfw::gui::Control> content)
    {
        if (status_bar_ == nullptr || content == nullptr) {
            return false;
        }
        auto item = std::make_unique<vn::appfw::gui::StatusBarItem>();
        item->setId(id);
        item->setRole(vn::appfw::gui::StatusBarItemRole::Document);
        item->setSide(side);
        item->setProvider(u8"app_shell");
        if (!item->setContent(content.get())) {
            return false;
        }
        const vn::appfw::gui::StatusBarPlaceResult placed =
          status_bar_->addItem(item.get(), vn::appfw::gui::StatusBarPlacement::append());
        if (placed.status != vn::appfw::gui::StatusBarPlaceStatus::Placed &&
            placed.status != vn::appfw::gui::StatusBarPlaceStatus::PlacedByFallback) {
            const vn::String item_id = id;
            VN_LOGW("app_shell: the selection status item '{}' was refused (status {})", item_id.std_str_view(),
                    static_cast<int>(placed.status));
            return false;
        }
        // Registered hidden until a bound view contributes a mode list or selection summary.
        status_bar_->setItemVisible(item.get(), false);
        slot.content = std::move(content);
        slot.item    = std::move(item);
        return true;
    }

    void removeRegisteredItems()
    {
        if (status_bar_ == nullptr || status_bar_native_.isNull()) {
            return;
        }
        if (mode_.item != nullptr && mode_.item->impl() != nullptr) {
            static_cast<void>(status_bar_->removeItem(mode_.item.get()));
        }
        if (summary_.item != nullptr && summary_.item->impl() != nullptr) {
            static_cast<void>(status_bar_->removeItem(summary_.item.get()));
        }
    }

    void resetSlots()
    {
        mode_.item.reset();
        mode_.content.reset();
        summary_.item.reset();
        summary_.content.reset();
    }

    void bindHost(vn::appfw::gui::CentralDocumentHost* host)
    {
        host_ = host;
        if (host_ == nullptr) {
            bindView(nullptr);
            return;
        }

        host_connection_ = host_->currentViewChanged.connect([this](vn::appfw::gui::CentralDocumentHost&, vn::appfw::gui::CurrentViewEventArgs& args) {
            bindView(args.view());
        });

        // The event is not replayed: read the initial state once after connecting so an already-open document is shown.
        bindView(host_->currentView());
    }

    void bindView(vn::appfw::gui::DocumentView* view)
    {
        // Release the previous view's subscriptions before touching the new view: a closing view is announced null
        // before it is destroyed.
        view_connection_.disconnect();
        summary_connection_.disconnect();
        ability_ = nullptr;
        summary_ability_ = nullptr;

        if (!isAttached()) {
            return;
        }

        if (view == nullptr) {
            hideItems();
            return;
        }

        menu_->clear();
        summary_label_->clear();
        summary_label_->setToolTip(QString());

        if (auto* domains = dynamic_cast<vn::appfw::gui::SelectionDomains*>(view); domains != nullptr) {
            const std::span<const vn::appfw::gui::SelectionDomainOption> options = domains->selectionDomains();
            if (!options.empty()) {
                for (const vn::appfw::gui::SelectionDomainOption& option : options) {
                    QAction* action = menu_->addAction(option.icon.value(), textOf(option.label));
                    action->setCheckable(true);
                    action->setData(textOf(option.id));
                    const vn::String id = option.id;
                    QObject::connect(action, &QAction::triggered, mode_button_, [this, id] { onUserPick(id); });
                }
                ability_ = domains;
                view_connection_ = ability_->activeSelectionDomainChanged.connect(
                  [this](vn::appfw::gui::SelectionDomains&, vn::EventArgs&) { mirrorActive(); });
            }
        }

        if (auto* summary = dynamic_cast<vn::appfw::gui::SelectionSummary*>(view); summary != nullptr) {
            summary_ability_ = summary;
            summary_connection_ = summary_ability_->selectionSummaryChanged.connect(
              [this](vn::appfw::gui::SelectionSummary&, vn::EventArgs&) { refreshSummary(); });
        }

        if (ability_ == nullptr && summary_ability_ == nullptr) {
            hideItems();
            return;
        }

        mirrorActive();
        refreshSummary();
    }

    void clearControls()
    {
        if (menu_ != nullptr) {
            menu_->clear();
        }
        if (summary_label_ != nullptr) {
            summary_label_->clear();
            summary_label_->setVisible(false);
            summary_label_->setToolTip(QString());
        }
        if (mode_button_ != nullptr) {
            mode_button_->setVisible(false);
            mode_button_->setIcon(fallbackModeIcon());
            mode_button_->setToolTip(baseTooltip());
            mode_button_->setAccessibleName(baseTooltip());
        }
    }

    void hideItems()
    {
        view_connection_.disconnect();
        summary_connection_.disconnect();
        ability_ = nullptr;
        summary_ability_ = nullptr;
        if (!isAttached()) {
            return;
        }
        status_bar_->setItemVisible(mode_.item.get(), false);
        status_bar_->setItemVisible(summary_.item.get(), false);
        clearControls();
    }

    void updateVisibility()
    {
        if (!isAttached()) {
            return;
        }
        const bool has_mode    = !menu_->actions().isEmpty();
        const bool has_summary = !summary_label_->text().isEmpty();
        mode_button_->setVisible(has_mode);
        summary_label_->setVisible(has_summary);
        status_bar_->setItemVisible(mode_.item.get(), has_mode);
        status_bar_->setItemVisible(summary_.item.get(), has_summary);
    }

    void mirrorActive()
    {
        if (!isAttached()) {
            return;
        }
        const vn::String active      = ability_ != nullptr ? ability_->activeSelectionDomain() : vn::String();
        const QString    active_text = textOf(active);

        QString active_label;
        QIcon   active_icon;
        for (QAction* action : menu_->actions()) {
            const bool checked = !active_text.isEmpty() && action->data().toString() == active_text;
            action->setChecked(checked);
            if (checked) {
                active_label = action->text();
                active_icon  = action->icon();
            }
        }
        if (active_icon.isNull()) {
            active_icon = fallbackModeIcon();
        }
        mode_button_->setIcon(active_icon);
        QString tooltip = baseTooltip();
        if (!active_label.isEmpty()) {
            tooltip += QStringLiteral(": ") + active_label;
        }
        mode_button_->setToolTip(tooltip);
        mode_button_->setAccessibleName(tooltip);
        updateVisibility();
    }

    void refreshSummary()
    {
        if (!isAttached()) {
            return;
        }
        vn::String summary_text;
        if (summary_ability_ != nullptr) {
            summary_text = summary_ability_->selectionSummary();
        }
        const QString full = textOf(summary_text);
        if (full.isEmpty()) {
            summary_label_->clear();
            summary_label_->setToolTip(QString());
        }
        else {
            const QFontMetrics metrics(summary_label_->font());
            const QString      shown =
              metrics.horizontalAdvance(full) > kSummaryMaxWidthPx ? metrics.elidedText(full, Qt::ElideRight, kSummaryMaxWidthPx) : full;
            summary_label_->setText(shown);
            summary_label_->setToolTip(shown == full ? QString() : full);
        }
        updateVisibility();
    }

    void onUserPick(const vn::String& id)
    {
        if (ability_ == nullptr || id.empty()) {
            return;
        }
        // A refused pick must not leave the button/menu claiming a state the view did not take; mirroring after every
        // pick also covers a successful same-value set whose view event is a no-op.
        static_cast<void>(ability_->setActiveSelectionDomain(id));
        mirrorActive();
    }

    /// The left-side summary item and its content wrapper; the item wrapper is destroyed before the content wrapper.
    Slot summary_;
    /// The right-side mode item and its content wrapper; the item wrapper is destroyed before the content wrapper.
    Slot mode_;

    /// Icon-only mode button inside the mode item content; owned by the content wrapper.
    QToolButton* mode_button_ = nullptr;
    /// Popup list of offered selection domains; owned by mode_button_.
    QMenu* menu_ = nullptr;
    /// Selection-summary label inside the summary item content; owned by the content wrapper.
    QLabel* summary_label_ = nullptr;

    /// The status bar the items are registered on; borrowed, null if the window has none.
    vn::appfw::gui::StatusBar* status_bar_ = nullptr;
    /// The native status bar guard, cleared with the window so teardown never dereferences a destroyed wrapper.
    QPointer<QWidget> status_bar_native_;
    /// The host this presenter follows; borrowed.
    vn::appfw::gui::CentralDocumentHost* host_ = nullptr;
    /// The currently bound view's selection-domain ability; borrowed, null when absent or offering no options.
    vn::appfw::gui::SelectionDomains* ability_ = nullptr;
    /// The currently bound view's selection-summary ability; borrowed, null when the view does not implement it.
    vn::appfw::gui::SelectionSummary* summary_ability_ = nullptr;

    /// Subscription to the host's current-view announcement.
    vn::Connection host_connection_;
    /// Subscription to the bound view's active-selection-domain event.
    vn::Connection view_connection_;
    /// Subscription to the bound view's selection-summary event.
    vn::Connection summary_connection_;
};

SelectionStatusPresenter::SelectionStatusPresenter(vn::appfw::gui::MainWindow& window, vn::appfw::gui::CentralDocumentHost* host)
  : impl_(std::make_unique<Impl>(window, host))
{}

SelectionStatusPresenter::~SelectionStatusPresenter() = default;

} // namespace vn::app_shell
