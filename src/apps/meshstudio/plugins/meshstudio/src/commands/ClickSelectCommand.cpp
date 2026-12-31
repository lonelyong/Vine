#include "ClickSelectCommand.hpp"

#include <optional>

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshRenderView.hpp"
#include "MeshViewSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(ClickSelectCommand, vn::appfw::Command)

namespace
{

/// @return Why the command cannot switch the selection tool on @p view, or nullopt when it can.
std::optional<vn::String> viewRefusal(const MeshRenderView* view)
{
    if (view == nullptr) {
        return vn::appfw::translate("meshstudio", "No 3D view to select in");
    }
    return std::nullopt;
}

} // namespace

vn::String ClickSelectCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Selection");
}

vn::String ClickSelectCommand::description() const
{
    return vn::appfw::translate("meshstudio",
                                "Click to select visible elements in the active domain; drag to orbit the camera (default selection tool)");
}

vn::appfw::CommandRequirements ClickSelectCommand::requirements() const
{
    return meshDocumentRequirements(true);
}

vn::appfw::CommandAvailability ClickSelectCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return meshViewAvailability(context, requirements(), viewRefusal);
}

vn::async::Task<vn::appfw::CommandResult> ClickSelectCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (const auto detail = viewRefusal(view)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, *detail);
    }
    view->setSelectionTool(SelectionTool::Click);
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
