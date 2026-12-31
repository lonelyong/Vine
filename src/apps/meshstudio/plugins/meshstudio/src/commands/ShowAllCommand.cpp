#include "ShowAllCommand.hpp"

#include <optional>

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshRenderView.hpp"
#include "MeshViewSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(ShowAllCommand, vn::appfw::Command)

namespace
{

/// @return Why the command cannot run against @p view, or nullopt when it can.
std::optional<vn::String> viewRefusal(const MeshRenderView* view)
{
    if (view == nullptr) {
        return vn::appfw::translate("meshstudio", "No 3D view to show nodes in");
    }
    if (!view->hasHiddenNodes()) {
        return vn::appfw::translate("meshstudio", "Nothing is hidden");
    }
    return std::nullopt;
}

} // namespace

vn::String ShowAllCommand::group() const
{
    return vn::appfw::translate("meshstudio", "View");
}

vn::String ShowAllCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Show all hidden nodes (Alt+H)");
}

vn::appfw::CommandRequirements ShowAllCommand::requirements() const
{
    return meshDocumentRequirements(true);
}

vn::appfw::CommandAvailability ShowAllCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return meshViewAvailability(context, requirements(), viewRefusal);
}

vn::async::Task<vn::appfw::CommandResult> ShowAllCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (const auto detail = viewRefusal(view)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, *detail);
    }
    view->showAll();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
