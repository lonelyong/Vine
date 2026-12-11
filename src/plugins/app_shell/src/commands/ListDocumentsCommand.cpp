#include "ListDocumentsCommand.hpp"

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/UserIO.hpp>

#include "ListSupport.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ListDocumentsCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandParameterSet> ListDocumentsCommand::parameterSets() const
{
    return { detail::filterParameterSet(
        vn::appfw::translate("app_shell", "Text to match in a document title or type id (case-insensitive)")) };
}

std::vector<vn::appfw::CommandOutput> ListDocumentsCommand::outputs() const
{
    using vn::appfw::CommandOutput;
    using vn::appfw::CommandParameterKind;

    return { CommandOutput{ .name  = u8"rows",
                            .shape = detail::rowsShape({ { u8"number", CommandParameterKind::Integer },
                                                         { u8"title", CommandParameterKind::String },
                                                         { u8"type_id", CommandParameterKind::String },
                                                         { u8"current", CommandParameterKind::Integer },
                                                         { u8"modified", CommandParameterKind::Integer } }) } };
}

vn::async::Task<vn::appfw::CommandResult> ListDocumentsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* dm  = app ? app->documentManager() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;
    if (dm == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document manager is not ready"));
    }

    const String                        filter  = context->arguments().value<String>(u8"filter").value_or(String{});
    const vn::appfw::Document*          current = dm->current();
    std::vector<vn::appfw::CommandValue> rows;
    std::size_t                         index = 0;
    for (const vn::appfw::Document* document : dm->documents()) {
        // The number is the position in the FULL open set, not in the filtered rows: `switch_document N` resolves
        // the same list, so a filtered row must still show its switchable number.
        const std::size_t number = index++;
        if (!detail::matchesFilter(filter, { document->title(), document->typeId() })) {
            continue;
        }

        // `number` is the 1-based number switch_document accepts; the row carries it, not the row's position, and the
        // two flags are 1/0 facts rather than the marker the painted line draws.
        rows.push_back(detail::rowValue({ vn::appfw::CommandValue(static_cast<int>(number + 1)),
                                          vn::appfw::CommandValue(document->title()),
                                          vn::appfw::CommandValue(document->typeId()),
                                          vn::appfw::CommandValue(document == current ? 1 : 0),
                                          vn::appfw::CommandValue(document->isDirty() ? 1 : 0) }));

        if (io != nullptr) {
            io->putString(detail::documentRow(*document, number, document == current));
        }
    }
    if (io != nullptr && rows.empty()) {
        io->putString(filter.empty() ? vn::appfw::translate("app_shell", "No document is open")
                                     : vn::appfw::translate("app_shell", "No document matches '") + filter + String(u8"'"));
    }

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::move(rows)));
    co_return result;
}

} // namespace vn::app_shell
