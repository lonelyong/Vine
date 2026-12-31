#include "MeshRedoEditCommand.hpp"

#include <optional>

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(MeshRedoEditCommand, vn::appfw::Command)

namespace
{

/// @return Why the command cannot run against @p document, or nullopt when it can.
std::optional<vn::String> redoRefusal(const MeshDocument* document)
{
    if (document == nullptr) {
        return noMeshDocumentText();
    }
    if (!document->canRedo()) {
        return vn::appfw::translate("meshstudio", "Nothing to redo");
    }
    return std::nullopt;
}

} // namespace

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
    return meshDocumentRequirements();
}

vn::appfw::CommandAvailability MeshRedoEditCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return meshDocumentAvailability(context, requirements(), redoRefusal);
}

vn::async::Task<vn::appfw::CommandResult> MeshRedoEditCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    MeshDocument* document = targetMeshDocument(context);
    if (const auto detail = redoRefusal(document)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, *detail);
    }
    document->redo();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
