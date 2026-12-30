#include "MeshUndoEditCommand.hpp"

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(MeshUndoEditCommand, vn::appfw::Command)

vn::String MeshUndoEditCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Document");
}

vn::String MeshUndoEditCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Undo the last edit");
}

vn::appfw::CommandRequirements MeshUndoEditCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    return requirements;
}

vn::appfw::CommandAvailability MeshUndoEditCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    vn::appfw::CommandAvailability answer = vn::appfw::Command::availability(context);
    if (!answer.isAvailable()) {
        return answer;
    }
    const auto* document = dynamic_cast<const MeshDocument*>(context.target.document);
    if (document == nullptr) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "No mesh document is open");
        return answer;
    }
    if (!document->canUndo()) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "Nothing to undo");
    }
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> MeshUndoEditCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    MeshDocument* document = targetMeshDocument(context);
    if (document == nullptr) {
        co_return noMeshDocument();
    }
    if (!document->undo()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "Nothing to undo"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
