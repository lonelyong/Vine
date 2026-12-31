#include "MeshUndoEditCommand.hpp"

#include <optional>

#include <vine/appfw/Translation.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(MeshUndoEditCommand, vn::appfw::Command)

namespace
{

/// @return Why the command cannot run against @p document, or nullopt when it can.
std::optional<vn::String> undoRefusal(const MeshDocument* document)
{
    if (document == nullptr) {
        return noMeshDocumentText();
    }
    if (!document->canUndo()) {
        return vn::appfw::translate("meshstudio", "Nothing to undo");
    }
    return std::nullopt;
}

} // namespace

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
    return meshDocumentRequirements();
}

vn::appfw::CommandAvailability MeshUndoEditCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return meshDocumentAvailability(context, requirements(), undoRefusal);
}

vn::async::Task<vn::appfw::CommandResult> MeshUndoEditCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    MeshDocument* document = targetMeshDocument(context);
    if (const auto detail = undoRefusal(document)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, *detail);
    }
    document->undo();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
