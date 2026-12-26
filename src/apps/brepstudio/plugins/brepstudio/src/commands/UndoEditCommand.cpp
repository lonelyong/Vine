#include "UndoEditCommand.hpp"

#include <vine/appfw/Translation.hpp>

#include "BrepCommandSupport.hpp"
#include "BrepDocument.hpp"

namespace brepstudio
{

VN_OBJECT_META_IMPL(UndoEditCommand, vn::appfw::Command)

vn::String UndoEditCommand::group() const
{
    return vn::appfw::translate("brepstudio", "Document");
}

vn::String UndoEditCommand::description() const
{
    return vn::appfw::translate("brepstudio", "Undo the last B-rep edit");
}

vn::appfw::CommandRequirements UndoEditCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(BrepDocument::kTypeId) };
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> UndoEditCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    BrepDocument* document = targetBrepDocument(context);
    if (document == nullptr) {
        co_return noBrepDocument();
    }
    if (!document->undo()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "Nothing to undo"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace brepstudio
