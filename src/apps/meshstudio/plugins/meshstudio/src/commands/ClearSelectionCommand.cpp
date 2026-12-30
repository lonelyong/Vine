#include "ClearSelectionCommand.hpp"

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(ClearSelectionCommand, vn::appfw::Command)

vn::String ClearSelectionCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Selection");
}

vn::String ClearSelectionCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Clear the current selection");
}

vn::appfw::CommandRequirements ClearSelectionCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    requirements.needs_view     = true;
    return requirements;
}

vn::appfw::CommandAvailability ClearSelectionCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    vn::appfw::CommandAvailability answer = vn::appfw::Command::availability(context);
    if (!answer.isAvailable()) {
        return answer;
    }
    auto* view = targetMeshView(context.target);
    if (view == nullptr) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "No 3D view to clear the selection in");
        return answer;
    }
    if (view->selectedNodes().empty() && view->selectedTriangles().empty()) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "Nothing is selected");
    }
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> ClearSelectionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (view == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "No 3D view to clear the selection in"));
    }
    if (view->selectedNodes().empty() && view->selectedTriangles().empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "Nothing is selected"));
    }
    view->clearSelection();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
