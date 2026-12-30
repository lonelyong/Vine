#include "DeleteTrianglesCommand.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(DeleteTrianglesCommand, vn::appfw::Command)

vn::String DeleteTrianglesCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String DeleteTrianglesCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Delete the selected triangles");
}

vn::appfw::CommandRequirements DeleteTrianglesCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    requirements.needs_view     = true; // the selection lives in the view
    return requirements;
}

vn::appfw::CommandAvailability DeleteTrianglesCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    vn::appfw::CommandAvailability answer = vn::appfw::Command::availability(context);
    if (!answer.isAvailable()) {
        return answer;
    }
    auto* view = targetMeshView(context.target);
    if (view == nullptr) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "No 3D view to take the triangle selection from");
        return answer;
    }
    if (view->selectedTriangles().empty()) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "No triangle is selected");
    }
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> DeleteTrianglesCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (view == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No 3D view to take the triangle selection from"));
    }

    const std::span<const kit::TriangleRef> selected = view->selectedTriangles();
    if (selected.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No triangle is selected"));
    }

    MeshDocument* document = targetMeshDocument(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return noMeshDocument();
    }

    MeshDocument::EditRequest request = document->beginEdit();
    if (request.model == nullptr) {
        co_return noMeshDocument();
    }
    // The view clears its triangle selection in the rebuild this announces: the ordinals renumbered.
    co_return commitMeshEdit(*document, request, kit::deleteTriangles(*request.model, selected));
}

} // namespace meshstudio
