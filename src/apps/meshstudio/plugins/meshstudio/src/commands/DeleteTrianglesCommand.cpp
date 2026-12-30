#include "DeleteTrianglesCommand.hpp"

#include <memory>
#include <utility>
#include <vector>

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

    const std::span<const kit::TriangleRef> selected_span = view->selectedTriangles();
    if (selected_span.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No triangle is selected"));
    }
    // The selection is view state and may change before the worker finishes; snapshot the addresses the command was
    // asked to delete, then let the worker read only its own vector.
    std::shared_ptr<const std::vector<kit::TriangleRef>> selected =
      std::make_shared<const std::vector<kit::TriangleRef>>(selected_span.begin(), selected_span.end());

    MeshDocument* document = targetMeshDocument(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return noMeshDocument();
    }

    // The view clears its triangle selection in the rebuild this announces: the ordinals renumbered.
    co_return co_await runMeshWorkerEdit(
      context, vn::appfw::translate("meshstudio", "Deleting triangles"),
      vn::appfw::translate("meshstudio", "Building the scene"),
      [selected](vn::models::Model& working, vn::progress::ProgressRange range) {
          return kit::deleteTriangles(working, *selected, std::move(range));
      });
}

} // namespace meshstudio
