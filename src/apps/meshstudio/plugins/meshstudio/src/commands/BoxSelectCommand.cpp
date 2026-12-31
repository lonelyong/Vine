#include "BoxSelectCommand.hpp"

#include <optional>

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshRenderView.hpp"
#include "MeshViewSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(BoxSelectCommand, vn::appfw::Command)

namespace
{

/// @return Why the command cannot arm box selection on @p view, or nullopt when it can.
std::optional<vn::String> viewRefusal(const MeshRenderView* view)
{
    if (view == nullptr) {
        return vn::appfw::translate("meshstudio", "No 3D view to box select in");
    }
    if (!view->hasBoxSelectablePlacement()) {
        return vn::appfw::translate("meshstudio", "Nothing visible to select");
    }
    return std::nullopt;
}

} // namespace

vn::String BoxSelectCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Selection");
}

vn::String BoxSelectCommand::description() const
{
    return vn::appfw::translate("meshstudio",
                                "Drag to box select visible elements in the active domain (B); Shift adds, Ctrl toggles, Ctrl+Shift removes");
}

vn::appfw::CommandRequirements BoxSelectCommand::requirements() const
{
    return meshDocumentRequirements(true);
}

vn::appfw::CommandAvailability BoxSelectCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return meshViewAvailability(context, requirements(), viewRefusal);
}

vn::async::Task<vn::appfw::CommandResult> BoxSelectCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (const auto detail = viewRefusal(view)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, *detail);
    }
    view->armRegionSelection();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
