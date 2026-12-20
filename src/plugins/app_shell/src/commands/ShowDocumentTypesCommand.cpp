#include "ShowDocumentTypesCommand.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/DocumentManagerDialog.hpp>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/DocumentManager.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ShowDocumentTypesCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ShowDocumentTypesCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* dm  = app ? app->documentManager() : nullptr;
    if (!dm) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "The application is not ready"));
    }

    auto* dlg = new vn::appfw::gui::DocumentManagerDialog(dm);
    dlg->setWindowTitle(vn::appfw::translate("app_shell", "Document manager"));
    dlg->resize(820, 520);
    dlg->exec();
    delete dlg;
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
