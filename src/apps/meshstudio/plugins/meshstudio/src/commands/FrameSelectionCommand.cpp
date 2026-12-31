#include "FrameSelectionCommand.hpp"

#include <optional>

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshRenderView.hpp"
#include "MeshViewSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(FrameSelectionCommand, vn::appfw::Command)

namespace
{

/// @return Why the command cannot run against @p view, or nullopt when it can.
std::optional<vn::String> viewRefusal(const MeshRenderView* view)
{
    if (view == nullptr) {
        return vn::appfw::translate("meshstudio", "No 3D view to frame the selection in");
    }
    if (view->selectedNodes().empty() && view->selectedTriangles().empty()) {
        return vn::appfw::translate("meshstudio", "Nothing is selected");
    }
    return std::nullopt;
}

} // namespace

vn::String FrameSelectionCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String FrameSelectionCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Frame the selected node or triangles in the view (F)");
}

vn::appfw::CommandRequirements FrameSelectionCommand::requirements() const
{
    // The selection lives in the view, so the dispatch must resolve a view beside the document.
    return meshDocumentRequirements(true);
}

vn::appfw::CommandAvailability FrameSelectionCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    // The selection lives in the view, so the dispatch must resolve a view beside the document.
    return meshViewAvailability(context, requirements(), viewRefusal);
}

vn::async::Task<vn::appfw::CommandResult> FrameSelectionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (const auto detail = viewRefusal(view)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, *detail);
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
