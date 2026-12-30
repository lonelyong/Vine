#include "FrameSelectionCommand.hpp"

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(FrameSelectionCommand, vn::appfw::Command)

vn::String FrameSelectionCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String FrameSelectionCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Frame the selected node or triangles in the view");
}

vn::appfw::CommandRequirements FrameSelectionCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    // The selection lives in the view, so a document alone is not enough: the dispatch must have resolved a view.
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    requirements.needs_view     = true;
    return requirements;
}

vn::appfw::CommandAvailability FrameSelectionCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    vn::appfw::CommandAvailability answer = vn::appfw::Command::availability(context);
    if (!answer.isAvailable()) {
        return answer;
    }
    auto* view = targetMeshView(context.target);
    if (view == nullptr) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "No 3D view to frame the selection in");
        return answer;
    }
    if (view->selectedNodes().empty() && view->selectedTriangles().empty()) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "Nothing is selected");
    }
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> FrameSelectionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (view == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No 3D view to frame the selection in"));
    }

    const bool has_nodes     = !view->selectedNodes().empty();
    const bool has_triangles = !view->selectedTriangles().empty();
    if (!has_nodes && !has_triangles) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "Nothing is selected"));
    }

    if (!view->frameSelection()) {
        // The selection outlived its model (the model changed between the click and the command): a refusal, not a
        // failure - the request was understood and there is simply nothing to frame any more.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "The selection is not in the scene"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
