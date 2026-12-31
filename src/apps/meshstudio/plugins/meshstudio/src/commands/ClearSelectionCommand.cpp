#include "ClearSelectionCommand.hpp"

#include <optional>

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshRenderView.hpp"
#include "MeshViewSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(ClearSelectionCommand, vn::appfw::Command)

namespace
{

/// @return Why the command cannot run against @p view, or nullopt when it can.
std::optional<vn::String> viewRefusal(const MeshRenderView* view)
{
    if (view == nullptr) {
        return vn::appfw::translate("meshstudio", "No 3D view to clear the selection in");
    }
    if (view->selectedNodes().empty() && view->selectedTriangles().empty()) {
        return vn::appfw::translate("meshstudio", "Nothing is selected");
    }
    return std::nullopt;
}

} // namespace

vn::String ClearSelectionCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Selection");
}

vn::String ClearSelectionCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Clear the current selection (Esc)");
}

vn::appfw::CommandRequirements ClearSelectionCommand::requirements() const
{
    return meshDocumentRequirements(true);
}

vn::appfw::CommandAvailability ClearSelectionCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return meshViewAvailability(context, requirements(), viewRefusal);
}

vn::async::Task<vn::appfw::CommandResult> ClearSelectionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (const auto detail = viewRefusal(view)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, *detail);
    }
    view->clearSelection();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
