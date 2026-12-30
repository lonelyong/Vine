#include "HideSelectedCommand.hpp"

#include <cstdint>
#include <span>
#include <vector>

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(HideSelectedCommand, vn::appfw::Command)

vn::String HideSelectedCommand::group() const
{
    return vn::appfw::translate("meshstudio", "View");
}

vn::String HideSelectedCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Hide the selected nodes");
}

vn::appfw::CommandRequirements HideSelectedCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    requirements.needs_view     = true;
    return requirements;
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
    // Hiding prunes the hidden selection, so take the snapshot before the loop mutates the selected set.
    const std::vector<std::uint32_t> nodes(view->selectedNodes().begin(), view->selectedNodes().end());
    if (nodes.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "No node is selected"));
    }
    for (const std::uint32_t node : nodes) {
        view->setNodeVisible(node, false);
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
