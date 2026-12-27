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
    return vn::appfw::translate("meshstudio", "Frame the selected node in the view");
}

vn::appfw::CommandRequirements FrameSelectionCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    // The selection lives in the view, so a document alone is not enough: the dispatch must have resolved a view.
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    requirements.needs_view     = true;
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> FrameSelectionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (view == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No 3D view to frame the selection in"));
    }

    const auto node = view->selectedNode();
    if (!node.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "Nothing is selected"));
    }

    if (!view->frameNode(*node)) {
        // The index outlived its node (the model changed between the click and the command): a refusal, not a
        // failure - the request was understood and there is simply nothing to frame any more.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "The selected node is not in the scene"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
