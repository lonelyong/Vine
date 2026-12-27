#include "SelectionStatusPresenter.hpp"

#include <span>

#include <QAction>
#include <QFontMetrics>
#include <QHBoxLayout>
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
/// Horizontal gap between the summary label and the mode button inside the cluster.
constexpr int kSummarySpacingPx = 4;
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
    Impl(vn::appfw::gui::MainWindow& window, vn::appfw::gui::CentralDocumentHost* host)
      : status_bar_(window.statusBar())
    {
        if (status_bar_ == nullptr) {
            return;
        }
        status_bar_native_ = status_bar_->impl<QWidget>();

        content_ = std::make_unique<vn::appfw::gui::Control>(new QWidget());
        auto* widget = content_->impl<QWidget>();
        if (widget == nullptr) {
            content_.reset();
            status_bar_ = nullptr;
            return;
        }

        // One content widget holds the whole cluster: the summary label and the mode button share one item cell,
        // so placement, visibility and removal are atomic and other items can never be inserted between them.
        auto* layout = new QHBoxLayout(widget);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(kSummarySpacingPx);
        layout->setAlignment(Qt::AlignVCenter);

        mode_button_ = new QToolButton(widget);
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

        summary_label_ = new QLabel(widget);
        summary_label_->setObjectName(QStringLiteral("selectionSummary"));
        summary_label_->setTextFormat(Qt::PlainText);
        summary_label_->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
        summary_label_->setFixedHeight(kModeButtonSizePx);
        summary_label_->setMaximumWidth(kSummaryMaxWidthPx);
        summary_label_->setVisible(false);
        // Readout on the left, mode button on the right: the summary text sits immediately to the left of the
        // click target that changes what a click selects.
        layout->addWidget(summary_label_, 0, Qt::AlignVCenter);
        layout->addWidget(mode_button_, 0, Qt::AlignVCenter);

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

        // The composite content wrapper is declared before the item wrapper so the item wrapper is destroyed first.
        item_ = std::make_unique<vn::appfw::gui::StatusBarItem>();
        item_->setId(u8"app_shell.statusbar.selection");
        item_->setTitle(vn::appfw::translate("app_shell", "Selection"));
        item_->setRole(vn::appfw::gui::StatusBarItemRole::Document);
        item_->setSide(vn::appfw::gui::StatusBarSide::Left);
        item_->setProvider(u8"app_shell");

        if (!item_->setContent(content_.get())) {
            item_.reset();
            content_.reset();
            status_bar_ = nullptr;
            return;
        }

        const vn::appfw::gui::StatusBarPlaceResult placed =
          status_bar_->addItem(item_.get(), vn::appfw::gui::StatusBarPlacement::append());
        if (placed.status != vn::appfw::gui::StatusBarPlaceStatus::Placed &&
            placed.status != vn::appfw::gui::StatusBarPlaceStatus::PlacedByFallback) {
            VN_LOGW("app_shell: the selection status item was refused (status {})", static_cast<int>(placed.status));
            item_.reset();
            content_.reset();
            status_bar_ = nullptr;
            return;
        }

        // Registered hidden until a bound view contributes a mode list or selection summary.
        status_bar_->setItemVisible(item_.get(), false);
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
        // and the item may have been removed earlier): both the native bar guard and the item container must still
        // be alive before the borrowed status-bar wrapper is dereferenced.
        if (status_bar_ != nullptr && !status_bar_native_.isNull() && item_ != nullptr && item_->impl() != nullptr) {
            static_cast<void>(status_bar_->removeItem(item_.get()));
        }
        // Member destruction releases the item wrapper before the content wrapper (declaration order).
    }

    bool isAttached() const
    {
        return status_bar_ != nullptr && item_ != nullptr && content_ != nullptr && item_->impl() != nullptr &&
               content_->impl() != nullptr && mode_button_ != nullptr && menu_ != nullptr && summary_label_ != nullptr;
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
            hideItem();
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
            hideItem();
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

    void hideItem()
    {
        view_connection_.disconnect();
        summary_connection_.disconnect();
        ability_ = nullptr;
        summary_ability_ = nullptr;
        if (!isAttached()) {
            return;
        }
        status_bar_->setItemVisible(item_.get(), false);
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
        status_bar_->setItemVisible(item_.get(), has_mode || has_summary);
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

    /// The composite content wrapper; declared before the item so the item wrapper is destroyed first.
    std::unique_ptr<vn::appfw::gui::Control> content_;
    /// The one status-bar item holding the whole selection cluster (borrowed by the bar while registered).
    std::unique_ptr<vn::appfw::gui::StatusBarItem> item_;

    /// Icon-only mode button inside the composite content; owned by the native content widget.
    QToolButton* mode_button_ = nullptr;
    /// Popup list of offered selection domains; owned by mode_button_.
    QMenu* menu_ = nullptr;
    /// Selection-summary label beside the mode button; owned by the native content widget.
    QLabel* summary_label_ = nullptr;

    /// The status bar the item is registered on; borrowed, null if the window has none.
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
