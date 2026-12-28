#include "BrepDisplayStatusPresenter.hpp"

#include <QAction>
#include <QIcon>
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
#include <vine/appfw/gui/StatusBar.hpp>
#include <vine/appfw/gui/StatusBarItem.hpp>
#include <vine/logging/Log.hpp>

#include "BrepDisplayMode.hpp"
#include "BrepRenderView.hpp"

namespace brepstudio
{

namespace
{

/// Square mode button height kept at the status bar's compact control size.
constexpr int kControlHeightPx = 22;
/// Glyph size inside the mode button.
constexpr int kModeIconSizePx = 16;
/// Shell status item the product action anchors after, matching the selection-mode button placement.
constexpr const char8_t* kSelectionModeStatusItemId = u8"app_shell.statusbar.selection_mode";

/// One menu choice's presentation facts; the typed mode value lives in `BrepDisplayMode.hpp`.
struct DisplayModeChoice
{
    const char8_t*  id;   ///< Stable ASCII option id used by tests and menu actions.
    BrepDisplayMode mode; ///< Mode activated by the option.
    const char8_t*  icon; ///< Product resource icon path.
};

/// The presenter's one ordered menu table: option order, ids and icons cannot drift from the menu or mirror.
inline constexpr DisplayModeChoice kDisplayModeChoices[] = {
    { u8"edge", BrepDisplayMode::Edge, u8":/brepstudio/icons/display_edge.svg" },
    { u8"face", BrepDisplayMode::Face, u8":/brepstudio/icons/display_face.svg" },
    { u8"edge_face", BrepDisplayMode::EdgeAndFace, u8":/brepstudio/icons/display_edge_face.svg" },
};

const DisplayModeChoice* choiceFor(const BrepDisplayMode mode) noexcept
{
    for (const DisplayModeChoice& choice : kDisplayModeChoices) {
        if (choice.mode == mode) {
            return &choice;
        }
    }
    return nullptr;
}

vn::String labelFor(const BrepDisplayMode mode)
{
    switch (mode) {
    case BrepDisplayMode::Edge: return vn::appfw::translate("brepstudio", "Edge");
    case BrepDisplayMode::Face: return vn::appfw::translate("brepstudio", "TopoDS_Face");
    case BrepDisplayMode::EdgeAndFace: return vn::appfw::translate("brepstudio", "Edge + Face");
    }
    return {};
}

QString textOf(const vn::String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

QString baseTooltip()
{
    return textOf(vn::appfw::translate("brepstudio", "What the view displays"));
}

QIcon fallbackModeIcon()
{
    return QIcon(QStringLiteral(":/brepstudio/icons/display_edge_face.svg"));
}

QIcon iconOf(const DisplayModeChoice& choice)
{
    return QIcon(QString::fromUtf8(reinterpret_cast<const char*>(choice.icon)));
}

std::unique_ptr<vn::appfw::gui::StatusBarItem> makeItem(vn::appfw::gui::Control* content, const vn::String& title)
{
    using namespace vn::appfw::gui;

    auto item = std::make_unique<StatusBarItem>();
    item->setId(kBrepDisplayModeStatusItemId);
    item->setTitle(title);
    item->setRole(StatusBarItemRole::Document);
    item->setSide(StatusBarSide::Right);
    item->setProvider(kBrepStudioStatusProvider);
    item->setOverflowPriority(StatusBarItem::kOverflowPriorityAction);
    if (!item->setContent(content)) {
        return nullptr;
    }
    return item;
}

} // namespace

struct BrepDisplayStatusPresenter::Impl {
    Impl(vn::appfw::gui::MainWindow& window, vn::appfw::gui::CentralDocumentHost* host)
      : status_bar_(window.statusBar())
    {
        if (status_bar_ == nullptr) {
            return;
        }
        status_bar_native_ = status_bar_->impl<QWidget>();

        mode_button_ = new QToolButton();
        mode_button_->setObjectName(QStringLiteral("displayModeButton"));
        mode_button_->setToolButtonStyle(Qt::ToolButtonIconOnly);
        mode_button_->setPopupMode(QToolButton::InstantPopup);
        mode_button_->setCursor(Qt::PointingHandCursor);
        mode_button_->setFixedSize(kControlHeightPx, kControlHeightPx);
        mode_button_->setIconSize(QSize(kModeIconSizePx, kModeIconSizePx));
        mode_button_->setIcon(fallbackModeIcon());
        mode_button_->setToolTip(baseTooltip());
        mode_button_->setAccessibleName(baseTooltip());
        // Flat status-bar chrome matching the selection-mode button: transparent until hovered/pressed/open, with
        // no dropdown caret so the active option's icon stays centred.
        mode_button_->setStyleSheet(QStringLiteral(
          "QToolButton#displayModeButton { border: 1px solid transparent; border-radius: 4px; padding: 0px;"
          " margin: 0px; background-color: transparent; }"
          "QToolButton#displayModeButton::menu-button { border: none; width: 0px; }"
          "QToolButton#displayModeButton::menu-indicator { image: none; width: 0px; height: 0px; }"
          "QToolButton#displayModeButton:hover { border-color: rgba(127, 127, 127, 80);"
          " background-color: rgba(127, 127, 127, 28); }"
          "QToolButton#displayModeButton:pressed, QToolButton#displayModeButton:open {"
          " border-color: palette(highlight); background-color: rgba(127, 127, 127, 28); }"));

        menu_ = new QMenu(mode_button_);
        mode_button_->setMenu(menu_);
        QObject::connect(menu_, &QMenu::aboutToShow, mode_button_, [this] {
            if (isAttached()) {
                mirrorActive();
            }
        });
        content_ = std::make_unique<vn::appfw::gui::Control>(mode_button_);

        item_ = makeItem(content_.get(), vn::appfw::translate("brepstudio", "Display mode"));
        if (item_ == nullptr) {
            abandonSetup();
            return;
        }
        if (!placeItem(item_.get())) {
            abandonSetup();
            return;
        }

        attachHost(host == nullptr ? defaultHost() : host);
    }

    ~Impl()
    {
        view_connection_.disconnect();
        host_connection_.disconnect();
        view_ = nullptr;

        // The window/status bar may already be gone: guard the borrowed status-bar wrapper against its native widget.
        if (status_bar_ != nullptr && !status_bar_native_.isNull()) {
            if (item_ != nullptr && item_->impl() != nullptr) {
                static_cast<void>(status_bar_->removeItem(item_.get()));
            }
        }
        // Member destruction releases the item wrapper before the content wrapper (declaration order).
    }

    static vn::appfw::gui::CentralDocumentHost* defaultHost()
    {
        auto* app = dynamic_cast<vn::appfw::gui::GuiApplication*>(vn::appfw::Application::current());
        return app != nullptr ? app->centralDocumentHost() : nullptr;
    }

    bool isAttached() const
    {
        return status_bar_ != nullptr && item_ != nullptr && content_ != nullptr && item_->impl() != nullptr &&
               content_->impl() != nullptr && mode_button_ != nullptr && menu_ != nullptr;
    }

    bool placeItem(vn::appfw::gui::StatusBarItem* item)
    {
        const vn::appfw::gui::StatusBarPlaceResult placed =
          status_bar_->addItem(item, vn::appfw::gui::StatusBarPlacement::after(kSelectionModeStatusItemId));
        if (placed.status == vn::appfw::gui::StatusBarPlaceStatus::Placed ||
            placed.status == vn::appfw::gui::StatusBarPlaceStatus::PlacedByFallback) {
            return true;
        }
        VN_LOGW("brepstudio: the display-mode status item was refused (status {})", static_cast<int>(placed.status));
        return false;
    }

    void abandonSetup()
    {
        item_.reset();
        content_.reset();
        mode_button_       = nullptr;
        menu_              = nullptr;
        status_bar_        = nullptr;
        status_bar_native_ = nullptr;
    }

    void attachHost(vn::appfw::gui::CentralDocumentHost* host)
    {
        host_ = host;
        if (host_ == nullptr) {
            clearBinding();
            return;
        }

        host_connection_ = host_->currentViewChanged.connect(
          [this](vn::appfw::gui::CentralDocumentHost&, vn::appfw::gui::CurrentViewEventArgs& args) {
              bindView(args.view());
          });

        // The event is not replayed: read the initial state once after connecting so an already-open document shows.
        bindView(host_->currentView());
    }

    /// Releases the prior view and resets the button/menu/item to the hidden no-view state.
    void clearBinding()
    {
        view_connection_.disconnect();
        view_ = nullptr;
        if (!isAttached()) {
            return;
        }
        menu_->clear();
        mode_button_->setVisible(false);
        mode_button_->setIcon(fallbackModeIcon());
        mode_button_->setToolTip(baseTooltip());
        mode_button_->setAccessibleName(baseTooltip());
        status_bar_->setItemVisible(item_.get(), false);
    }

    void bindView(vn::appfw::gui::DocumentView* view)
    {
        // Release the previous view's subscription before touching the new view: a closing view is announced null
        // before it is destroyed.
        clearBinding();
        if (!isAttached() || view == nullptr) {
            return;
        }
        auto* brep_view = dynamic_cast<BrepRenderView*>(view);
        if (brep_view == nullptr) {
            return;
        }

        for (const DisplayModeChoice& choice : kDisplayModeChoices) {
            QAction* action = menu_->addAction(iconOf(choice), textOf(labelFor(choice.mode)));
            action->setCheckable(true);
            action->setData(textOf(vn::String(choice.id)));
            const BrepDisplayMode mode = choice.mode;
            QObject::connect(action, &QAction::triggered, mode_button_, [this, mode] { onUserPick(mode); });
        }
        view_ = brep_view;
        view_connection_ = view_->displayModeChanged.connect([this](BrepRenderView&) { mirrorActive(); });
        mirrorActive();
    }

    void mirrorActive()
    {
        if (!isAttached() || view_ == nullptr) {
            return;
        }
        const DisplayModeChoice* choice      = choiceFor(view_->displayMode());
        const QString            active_text = choice != nullptr ? textOf(vn::String(choice->id)) : QString();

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
        mode_button_->setVisible(true);
        status_bar_->setItemVisible(item_.get(), true);
    }

    void onUserPick(const BrepDisplayMode mode)
    {
        if (view_ == nullptr) {
            return;
        }
        // Mirroring after every pick also covers a same-value set whose view event is a no-op.
        view_->setDisplayMode(mode);
        mirrorActive();
    }

    /// The content wrapper; declared before the item so the item wrapper is destroyed first.
    std::unique_ptr<vn::appfw::gui::Control> content_;
    /// The right-side stable display-mode action item (borrowed by the bar while registered).
    std::unique_ptr<vn::appfw::gui::StatusBarItem> item_;

    /// Icon-only mode button; owned by the item's native container while installed.
    QToolButton* mode_button_ = nullptr;
    /// Popup list of offered display modes; owned by mode_button_.
    QMenu* menu_ = nullptr;

    /// The status bar the item is registered on; borrowed, null if the window has none.
    vn::appfw::gui::StatusBar* status_bar_ = nullptr;
    /// The native status bar guard, cleared with the window so teardown never dereferences a destroyed wrapper.
    QPointer<QWidget> status_bar_native_;
    /// The host this presenter follows; borrowed.
    vn::appfw::gui::CentralDocumentHost* host_ = nullptr;
    /// The currently bound B-rep view; borrowed, null when the current view is absent or not a BrepRenderView.
    BrepRenderView* view_ = nullptr;

    /// Subscription to the host's current-view announcement.
    vn::Connection host_connection_;
    /// Subscription to the bound view's display-mode event.
    vn::Connection view_connection_;
};

BrepDisplayStatusPresenter::BrepDisplayStatusPresenter(vn::appfw::gui::MainWindow& window,
                                                       vn::appfw::gui::CentralDocumentHost* host)
  : impl_(std::make_unique<Impl>(window, host))
{}

BrepDisplayStatusPresenter::~BrepDisplayStatusPresenter() = default;

} // namespace brepstudio
