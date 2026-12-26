#include "RedoEditCommand.hpp"

#include <vine/appfw/Translation.hpp>

#include "BrepCommandSupport.hpp"
#include "BrepDocument.hpp"

namespace brepstudio
{

VN_OBJECT_META_IMPL(RedoEditCommand, vn::appfw::Command)

vn::String RedoEditCommand::group() const
{
    return vn::appfw::translate("brepstudio", "Document");
}

vn::String RedoEditCommand::description() const
{
    return vn::appfw::translate("brepstudio", "Redo the last undone B-rep edit");
}

vn::appfw::CommandRequirements RedoEditCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(BrepDocument::kTypeId) };
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> RedoEditCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    BrepDocument* document = targetBrepDocument(context);
    if (document == nullptr) {
        co_return noBrepDocument();
    }
    if (!document->redo()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "Nothing to redo"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace brepstudio
