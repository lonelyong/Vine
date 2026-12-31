#include "HideUnselectedCommand.hpp"

#include <optional>

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshRenderView.hpp"
#include "MeshViewSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(HideUnselectedCommand, vn::appfw::Command)

namespace
{

/// @return Why the command cannot run against @p view, or nullopt when it can.
std::optional<vn::String> viewRefusal(const MeshRenderView* view)
{
    if (view == nullptr) {
        return vn::appfw::translate("meshstudio", "No 3D view to hide the unselected nodes in");
    }
    if (view->selectedNodes().empty()) {
        return vn::appfw::translate("meshstudio", "No node is selected");
    }
    return std::nullopt;
}

} // namespace

vn::String HideUnselectedCommand::group() const
{
    return vn::appfw::translate("meshstudio", "View");
}

vn::String HideUnselectedCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Hide the unselected nodes (Shift+H)");
}

vn::appfw::CommandRequirements HideUnselectedCommand::requirements() const
{
    return meshDocumentRequirements(true);
}

vn::appfw::CommandAvailability HideUnselectedCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return meshViewAvailability(context, requirements(), viewRefusal);
}

vn::async::Task<vn::appfw::CommandResult> HideUnselectedCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (const auto detail = viewRefusal(view)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, *detail);
    }
    view->hideUnselectedNodes();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
