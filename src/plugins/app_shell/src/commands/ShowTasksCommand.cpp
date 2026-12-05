#include "ShowTasksCommand.hpp"

#include <vine/appfw/Application.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

#include <vine/appfw/Translation.hpp>

#include "TaskListPanel.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ShowTasksCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ShowTasksCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : vn::appfw::Application::current();
    auto* wnd = vn::appfw::gui::MainWindow::current();
    auto* docks = wnd != nullptr ? wnd->dockPanelManager() : nullptr;
    if (app == nullptr || docks == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("app_shell", "There is no window to show the tasks in"));
    }

    // The dock id is the panel's identity: a second invocation restores the one that exists rather than creating a
    // duplicate (DockPanelManager refuses a duplicate id, and a refused dock is not what the user asked for).
    if (auto* existing = docks->findById(u8"vine.dock.tasks"); existing != nullptr) {
        existing->restore();
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    auto* dock = docks->createDockPanel(u8"vine.dock.tasks", vn::appfw::translate("app_shell", "Tasks"), nullptr,
                                        vn::appfw::gui::DockAreas::Bottom);
    if (dock == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The tasks panel could not be docked"));
    }

    // The pane owns its content; the panel owns its refresh subscription and dies with the pane.
    dock->setContent(new TaskListPanel());
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
