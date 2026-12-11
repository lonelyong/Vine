#include "ListDocumentTypesCommand.hpp"

#include <optional>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>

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
    using vn::appfw::CommandOutput;
    using vn::appfw::CommandParameterKind;

    return { CommandOutput{ .name  = u8"rows",
                            .shape = detail::rowsShape({ { u8"type_id", CommandParameterKind::String },
                                                         { u8"display_name", CommandParameterKind::String },
                                                         { u8"can_create", CommandParameterKind::Integer },
                                                         { u8"owner", CommandParameterKind::String } }) } };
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

    const String                        filter = context->arguments().value<String>(u8"filter").value_or(String{});
    std::vector<vn::appfw::CommandValue> rows;
    for (const vn::appfw::DocumentTypeInfo& type : dm->types()) {
        if (!detail::matchesFilter(filter, { type.type_id, type.display_name, type.description })) {
            continue;
        }

        // One row per type, the flags as 1/0 facts; `can_create` is the column, not a translated marker.
        rows.push_back(detail::rowValue({ vn::appfw::CommandValue(type.type_id),
                                          vn::appfw::CommandValue(type.display_name),
                                          vn::appfw::CommandValue(type.can_create ? 1 : 0),
                                          vn::appfw::CommandValue(type.owner) }));
    }

    const String message =
        rows.empty() ? (filter.empty()
                            ? vn::appfw::translate("app_shell", "No document type is registered")
                            : vn::appfw::translate("app_shell", "No document type matches '") + filter + String(u8"'"))
                     : String{};

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success, message);
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::move(rows)));
    co_return result;
}

} // namespace vn::app_shell
