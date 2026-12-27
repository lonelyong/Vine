#include "ListDocumentsCommand.hpp"

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>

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
    return { vn::appfw::CommandOutput{ .name = u8"rows", .shape = detail::documentRowsShape() } };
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
        // flags and source/path facts come from the one row helper the current-document query also uses.
        rows.push_back(detail::documentRowValue(*document, number, document == current));
    }

    const String message =
        rows.empty() ? (filter.empty()
                            ? vn::appfw::translate("app_shell", "No document is open")
                            : vn::appfw::translate("app_shell", "No document matches '") + filter + String(u8"'"))
                     : String{};

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success, message);
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::move(rows)));
    co_return result;
}

} // namespace vn::app_shell
