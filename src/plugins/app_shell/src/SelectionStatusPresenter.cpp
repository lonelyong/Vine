#include "SelectionStatusPresenter.hpp"

#include <span>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonComboBox.hpp>
#include <vine/appfw/gui/SelectionDomains.hpp>
#include <vine/appfw/gui/StatusBar.hpp>
#include <vine/appfw/gui/StatusBarItem.hpp>
#include <vine/logging/Log.hpp>

namespace vn::app_shell
{

namespace
{

/// Minimum width that keeps the picker from shifting its neighbours when the selected domain label changes.
constexpr int kPickerMinWidth = 120;

} // namespace

SelectionStatusPresenter::SelectionStatusPresenter(vn::appfw::gui::MainWindow& window, vn::appfw::gui::CentralDocumentHost* host)
  : status_bar_(window.statusBar())
{
    if (status_bar_ == nullptr) {
        return;
    }

    picker_ = std::make_unique<vn::appfw::gui::RibbonComboBox>();
    picker_->setTooltip(vn::appfw::translate("app_shell", "What a click selects"));
    picker_->setMinimumWidth(kPickerMinWidth);

    item_ = std::make_unique<vn::appfw::gui::StatusBarItem>();
    item_->setId(u8"app_shell.statusbar.selection");
    item_->setRole(vn::appfw::gui::StatusBarItemRole::Document);
    item_->setSide(vn::appfw::gui::StatusBarSide::Right);
    item_->setProvider(u8"app_shell");

    if (!item_->setContent(picker_.get())) {
        item_.reset();
        picker_.reset();
        return;
    }

    const vn::appfw::gui::StatusBarPlaceResult placed =
      status_bar_->addItem(item_.get(), vn::appfw::gui::StatusBarPlacement::append());
    if (placed.status != vn::appfw::gui::StatusBarPlaceStatus::Placed &&
        placed.status != vn::appfw::gui::StatusBarPlaceStatus::PlacedByFallback) {
        VN_LOGW("app_shell: the selection status item was refused (status {})", static_cast<int>(placed.status));
        item_.reset();
        picker_.reset();
        return;
    }

    // Registered hidden: only a bound view with offered options makes it visible.
    status_bar_->setItemVisible(item_.get(), false);

    picker_connection_ = picker_->selection_changed.connect([this](vn::appfw::gui::RibbonComboBox&, vn::EventArgs&) { onUserPick(); });

    if (host == nullptr) {
        if (auto* app = dynamic_cast<vn::appfw::gui::GuiApplication*>(vn::appfw::Application::current()); app != nullptr) {
            host = app->centralDocumentHost();
        }
    }
    bindHost(host);
}

SelectionStatusPresenter::~SelectionStatusPresenter()
{
    view_connection_.disconnect();
    host_connection_.disconnect();
    picker_connection_.disconnect();
    ability_ = nullptr;

    // The window/status bar may already be gone (a host may tear its window down before unloading the plugin): the
    // item's native container dies with the bar, so only touch the bar while that container is alive.
    if (status_bar_ != nullptr && item_ != nullptr && item_->impl() != nullptr) {
        status_bar_->removeItem(item_.get());
    }
    // Member destruction releases the item wrapper before the picker wrapper (declaration order).
}

bool SelectionStatusPresenter::isAttached() const
{
    return item_ != nullptr && picker_ != nullptr && item_->impl() != nullptr && picker_->impl() != nullptr;
}

void SelectionStatusPresenter::bindHost(vn::appfw::gui::CentralDocumentHost* host)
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

void SelectionStatusPresenter::bindView(vn::appfw::gui::DocumentView* view)
{
    // Release the previous view's connection before touching the new view: a closing view is announced null before
    // it is destroyed.
    view_connection_.disconnect();
    ability_ = nullptr;

    if (status_bar_ == nullptr || !isAttached()) {
        return;
    }

    if (view == nullptr) {
        hideItem();
        return;
    }

    auto* ability = dynamic_cast<vn::appfw::gui::SelectionDomains*>(view);
    if (ability == nullptr) {
        hideItem();
        return;
    }

    const std::span<const vn::appfw::gui::SelectionDomainOption> options = ability->selectionDomains();
    if (options.empty()) {
        hideItem();
        return;
    }

    picker_->clearItems();
    for (const vn::appfw::gui::SelectionDomainOption& option : options) {
        picker_->addItem(option.label, option.id);
    }

    ability_ = ability;
    view_connection_ = ability_->activeSelectionDomainChanged.connect(
      [this](vn::appfw::gui::SelectionDomains&, vn::EventArgs&) { mirrorActive(); });

    status_bar_->setItemVisible(item_.get(), true);
    mirrorActive();
}

void SelectionStatusPresenter::hideItem()
{
    view_connection_.disconnect();
    ability_ = nullptr;
    if (status_bar_ == nullptr || !isAttached()) {
        return;
    }
    status_bar_->setItemVisible(item_.get(), false);
    picker_->clearItems();
}

void SelectionStatusPresenter::mirrorActive()
{
    if (picker_ == nullptr || picker_->impl() == nullptr) {
        return;
    }
    if (ability_ == nullptr) {
        picker_->setCurrentIndex(-1);
        return;
    }

    const vn::String active = ability_->activeSelectionDomain();
    picker_->setCurrentIndex(active.empty() ? -1 : picker_->findId(active));
}

void SelectionStatusPresenter::onUserPick()
{
    if (ability_ == nullptr || picker_ == nullptr) {
        return;
    }

    const vn::String id = picker_->currentId();
    if (id.empty() || !ability_->setActiveSelectionDomain(id)) {
        // A refused pick must not leave the control claiming a state the view did not take.
        mirrorActive();
    }
}

} // namespace vn::app_shell
