#include "DeleteTrianglesCommand.hpp"

#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <vine/appfw/Translation.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshEditSupport.hpp"
#include "MeshRenderView.hpp"
#include "MeshViewSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(DeleteTrianglesCommand, vn::appfw::Command)

namespace
{

/// @return Why the command cannot run against @p view, or nullopt when it can.
std::optional<vn::String> viewRefusal(const MeshRenderView* view)
{
    if (view == nullptr) {
        return vn::appfw::translate("meshstudio", "No 3D view to take the triangle selection from");
    }
    if (view->selectedTriangles().empty()) {
        return vn::appfw::translate("meshstudio", "No triangle is selected");
    }
    return std::nullopt;
}

} // namespace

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
    // The triangle selection lives in the view, so dispatch must resolve one beside the document.
    return meshDocumentRequirements(true);
}

vn::appfw::CommandAvailability DeleteTrianglesCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    // The triangle selection lives in the view, so dispatch must resolve one beside the document.
    return meshViewAvailability(context, requirements(), viewRefusal);
}

vn::async::Task<vn::appfw::CommandResult> DeleteTrianglesCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (const auto detail = viewRefusal(view)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, *detail);
    }

    const std::span<const kit::TriangleRef> selected_span = view->selectedTriangles();
    // The selection is view state and may change before the worker finishes; snapshot the addresses the command was
    // asked to delete into the worker closure, which owns its own copy, before the first suspension.
    std::vector<kit::TriangleRef> selected(selected_span.begin(), selected_span.end());

    // The view clears its triangle selection in the rebuild this announces: the ordinals renumbered.
    co_return co_await runMeshWorkerEdit(
      context, vn::appfw::translate("meshstudio", "Deleting triangles"),
      vn::appfw::translate("meshstudio", "Building the scene"),
      [selected = std::move(selected)](vn::models::Model& working, vn::progress::ProgressRange range) {
          return kit::deleteTriangles(working, std::span<const kit::TriangleRef>(selected), std::move(range));
      });
}

} // namespace meshstudio
