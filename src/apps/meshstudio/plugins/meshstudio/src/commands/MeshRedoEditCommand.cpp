#include "MeshRedoEditCommand.hpp"

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(MeshRedoEditCommand, vn::appfw::Command)

vn::String MeshRedoEditCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Document");
}

vn::String MeshRedoEditCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Redo the last undone edit");
}

vn::appfw::CommandRequirements MeshRedoEditCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    return requirements;
}

vn::appfw::CommandAvailability MeshRedoEditCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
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
    if (!document->canRedo()) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "Nothing to redo");
    }
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> MeshRedoEditCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    MeshDocument* document = targetMeshDocument(context);
    if (document == nullptr) {
        co_return noMeshDocument();
    }
    if (!document->redo()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "Nothing to redo"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
