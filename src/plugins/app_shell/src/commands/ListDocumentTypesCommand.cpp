#include "ListDocumentTypesCommand.hpp"

#include <optional>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/UserIO.hpp>

#include "ListSupport.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ListDocumentTypesCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandParameterSet> ListDocumentTypesCommand::parameterSets() const
{
    return { detail::filterParameterSet(
        vn::appfw::translate("app_shell", "Text to match in a document type id, name or description (case-insensitive)")) };
}

std::vector<vn::appfw::CommandOutput> ListDocumentTypesCommand::outputs() const
{
    return { vn::appfw::CommandOutput{ .name = u8"count", .kind = vn::appfw::CommandParameterKind::Integer } };
}

vn::async::Task<vn::appfw::CommandResult> ListDocumentTypesCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* dm  = app ? app->documentManager() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;
    if (dm == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document manager is not ready"));
    }

    const String filter  = context->arguments().value<String>(u8"filter").value_or(String{});
    int          shown   = 0;
    if (io != nullptr) {
        for (const vn::appfw::DocumentTypeInfo& type : dm->types()) {
            if (!detail::matchesFilter(filter, { type.type_id, type.display_name, type.description })) {
                continue;
            }

            String line = type.type_id;
            if (!type.display_name.empty() && type.display_name != type.type_id) {
                line += String(u8" (") + type.display_name + String(u8")");
            }
            line += type.can_create ? vn::appfw::translate("app_shell", "  [new]")
                                    : vn::appfw::translate("app_shell", "  [open-only]");
            if (!type.owner.empty()) {
                line += String(u8"  [") + type.owner + String(u8"]");
            }
            io->putString(line);
            ++shown;
        }
        if (shown == 0) {
            io->putString(filter.empty()
                            ? vn::appfw::translate("app_shell", "No document type is registered")
                            : vn::appfw::translate("app_shell", "No document type matches '") + filter + String(u8"'"));
        }
    }

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
    result.setOutput(u8"count", vn::appfw::CommandValue(shown));
    co_return result;
}

} // namespace vn::app_shell
