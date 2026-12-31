#pragma once

#include <vector>

#include <vine/Events.hpp>
#include <vine/String.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/SelectionDomains.hpp>

#include "MeshRenderView.hpp"

namespace meshstudio
{

/**
 * @brief Keeps the ribbon's command-item availability in step with the current mesh view's live state.
 *
 * @details
 * - A command item is a view of its command (`appfw-app-hosts.md` R24): selection-, visibility- and history-dependent
 *   commands answer `Command::availability()` before the click, and the binding re-asks when the owner of the fact
 *   announces a change through `CommandManager::notifyAvailabilityChanged()`.
 * - This owner binds the window's current mesh view and announces once for every view state change the dynamic half
 *   reads: node/triangle selection, active selection domain, selection tool and visibility. It also re-binds and
 *   announces when the host installs or switches the current view, so a lazily built view never leaves the ribbon
 *   stale.
 * - The class holds connections only and owns no view or command state; destroying it disconnects both the host and
 *   the current view (the plugin owns one until unload).
 */
class MeshAvailabilityRefresh {
  public:
    /**
     * @brief Starts following @p window's current mesh view and announcing availability changes to @p commands.
     *
     * @param commands Command manager whose bound items are refreshed; borrowed and must outlive this object.
     * @param host     Central document host publishing the current view; borrowed.
     */
    MeshAvailabilityRefresh(vn::appfw::CommandManager& commands, vn::appfw::gui::CentralDocumentHost& host)
      : commands_(&commands)
    {
        host_connection_ = host.currentViewChanged.connect(
          [this](vn::appfw::gui::CentralDocumentHost&, vn::appfw::gui::CurrentViewEventArgs& args) {
              bind(dynamic_cast<MeshRenderView*>(args.view()));
              notify();
          });
        bind(dynamic_cast<MeshRenderView*>(host.currentView()));
    }

    MeshAvailabilityRefresh(const MeshAvailabilityRefresh&)            = delete;
    MeshAvailabilityRefresh& operator=(const MeshAvailabilityRefresh&) = delete;

  private:
    void bind(MeshRenderView* view)
    {
        view_connections_.clear();
        if (view == nullptr) {
            return;
        }
        view_connections_.push_back(view->selectionChanged.connect([this](MeshRenderView&) { notify(); }));
        view_connections_.push_back(view->triangleSelectionChanged.connect([this](MeshRenderView&) { notify(); }));
        view_connections_.push_back(view->activeSelectionDomainChanged.connect(
          [this](vn::appfw::gui::SelectionDomains&, vn::EventArgs&) { notify(); }));
        view_connections_.push_back(view->selectionToolChanged.connect([this](MeshRenderView&) { notify(); }));
        view_connections_.push_back(view->visibilityChanged.connect([this](MeshRenderView&) { notify(); }));
    }

    void notify()
    {
        if (commands_ != nullptr) {
            commands_->notifyAvailabilityChanged();
        }
    }

  private:
    vn::appfw::CommandManager*   commands_{ nullptr };
    vn::Connection               host_connection_;
    std::vector<vn::Connection> view_connections_;
};

} // namespace meshstudio
