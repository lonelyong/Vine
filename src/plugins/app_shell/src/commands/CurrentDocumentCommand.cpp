#include "CurrentDocumentCommand.hpp"

#include <cstddef>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>

#include "ListSupport.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(CurrentDocumentCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandOutput> CurrentDocumentCommand::outputs() const
{
    using vn::appfw::CommandOutput;
    using vn::appfw::CommandParameterKind;

    // The SAME record shape list_documents rows use, so a caller reads the current document as one of those rows.
    return { CommandOutput{ .name  = u8"document",
                            .shape = detail::rowShape({ { u8"number", CommandParameterKind::Integer },
                                                        { u8"title", CommandParameterKind::String },
                                                        { u8"type_id", CommandParameterKind::String },
                                                        { u8"current", CommandParameterKind::Integer },
                                                        { u8"modified", CommandParameterKind::Integer } }) } };
}

vn::async::Task<vn::appfw::CommandResult> CurrentDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* dm  = app ? app->documentManager() : nullptr;
    if (dm == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document manager is not ready"));
    }

    const vn::appfw::Document* current = dm->current();
    if (current == nullptr) {
        // An empty selection is a legal state, not a failure: the words say so, the declared value stays absent, and a
        // format run carries the same sentence in its document.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success,
                                           vn::appfw::translate("app_shell", "No document is current"));
    }

    // The number is the document's position in the manager's open set, which is the number `switch_document` reads.
    std::size_t index = 0;
    for (const vn::appfw::Document* document : dm->documents()) {
        if (document == current) {
            vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
            result.setOutput(u8"document",
                             detail::rowValue({ vn::appfw::CommandValue(static_cast<int>(index + 1)),
                                                 vn::appfw::CommandValue(document->title()),
                                                 vn::appfw::CommandValue(document->typeId()),
                                                 vn::appfw::CommandValue(1),
                                                 vn::appfw::CommandValue(document->isDirty() ? 1 : 0) }));
            co_return result;
        }
        ++index;
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
