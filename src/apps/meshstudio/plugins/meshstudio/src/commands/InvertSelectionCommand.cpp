#include "InvertSelectionCommand.hpp"

#include <optional>

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshRenderView.hpp"
#include "MeshViewSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(InvertSelectionCommand, vn::appfw::Command)

namespace
{

/// @return Why the command cannot run against @p view, or nullopt when it can.
std::optional<vn::String> viewRefusal(const MeshRenderView* view)
{
    if (view == nullptr) {
        return vn::appfw::translate("meshstudio", "No 3D view to invert the selection in");
    }
    if (!view->hasVisiblePopulation()) {
        return vn::appfw::translate("meshstudio", "Nothing visible to select");
    }
    return std::nullopt;
}

} // namespace

vn::String InvertSelectionCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Selection");
}

vn::String InvertSelectionCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Invert the selection in the active domain (Ctrl+I)");
}

vn::appfw::CommandRequirements InvertSelectionCommand::requirements() const
{
    return meshDocumentRequirements(true);
}

vn::appfw::CommandAvailability InvertSelectionCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return meshViewAvailability(context, requirements(), viewRefusal);
}

vn::async::Task<vn::appfw::CommandResult> InvertSelectionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (const auto detail = viewRefusal(view)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, *detail);
    }
    view->invertSelection();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
