#include "InvertSelectionCommand.hpp"

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(InvertSelectionCommand, vn::appfw::Command)

vn::String InvertSelectionCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Selection");
}

vn::String InvertSelectionCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Invert the selection in the active domain");
}

vn::appfw::CommandRequirements InvertSelectionCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    requirements.needs_view     = true;
    return requirements;
}

vn::appfw::CommandAvailability InvertSelectionCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    vn::appfw::CommandAvailability answer = vn::appfw::Command::availability(context);
    if (!answer.isAvailable()) {
        return answer;
    }
    auto* view = targetMeshView(context.target);
    if (view == nullptr) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "No 3D view to invert the selection in");
        return answer;
    }
    if (!view->hasVisiblePopulation()) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "Nothing visible to select");
    }
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> InvertSelectionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetMeshView(context);
    if (view == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "No 3D view to invert the selection in"));
    }
    if (!view->invertSelection()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "Nothing visible to select"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
