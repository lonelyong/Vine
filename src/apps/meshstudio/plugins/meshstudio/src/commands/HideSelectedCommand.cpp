#include "HideSelectedCommand.hpp"

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"
#include "MeshViewSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(HideSelectedCommand, vn::appfw::Command)

vn::String HideSelectedCommand::group() const
{
    return vn::appfw::translate("meshstudio", "View");
}

vn::String HideSelectedCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Hide the selected nodes (H)");
}

vn::appfw::CommandRequirements HideSelectedCommand::requirements() const
{
    return meshDocumentRequirements(true);
}

vn::appfw::CommandAvailability HideSelectedCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    vn::appfw::CommandAvailability answer = vn::appfw::Command::availability(context);
    if (!answer.isAvailable()) {
        return answer;
    }
    auto* view = targetMeshView(context.target);
    if (view == nullptr) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "No 3D view to hide the selected node in");
        return answer;
    }
    if (view->selectedNodes().empty()) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "No node is selected");
    }
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> HideSelectedCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (view == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "No 3D view to hide the selected node in"));
    }
    if (!view->hideSelectedNodes()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "No node is selected"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
