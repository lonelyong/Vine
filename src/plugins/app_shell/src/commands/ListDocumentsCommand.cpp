#include "ListDocumentsCommand.hpp"

#include <cstddef>
#include <optional>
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
    return { vn::appfw::CommandOutput{ .name = u8"count", .kind = vn::appfw::CommandParameterKind::Integer } };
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

    const String              filter  = context->arguments().value<String>(u8"filter").value_or(String{});
    const vn::appfw::Document* current = dm->current();
    int                       shown   = 0;
    if (io != nullptr) {
        std::size_t index = 0;
        for (const vn::appfw::Document* document : dm->documents()) {
            // The number is the position in the FULL open set, not in the filtered rows: `switch_document N` resolves
            // the same list, so a filtered row must still show its switchable number.
            const std::size_t number = index++;
            if (!detail::matchesFilter(filter, { document->title(), document->typeId() })) {
                continue;
            }
            io->putString(detail::documentRow(*document, number, document == current));
            ++shown;
        }
        if (shown == 0) {
            io->putString(filter.empty() ? vn::appfw::translate("app_shell", "No document is open")
                                         : vn::appfw::translate("app_shell", "No document matches '") + filter + String(u8"'"));
        }
    }

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
    result.setOutput(u8"count", vn::appfw::CommandValue(shown));
    co_return result;
}

} // namespace vn::app_shell
