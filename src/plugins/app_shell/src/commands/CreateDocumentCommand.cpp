#include "CreateDocumentCommand.hpp"

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>

#include <vine/logging/Log.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(CreateDocumentCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandParameterSet> CreateDocumentCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    return { CommandParameterSet{ .parameters = { CommandParameter{
                  .name        = u8"type",
                  .kind        = CommandParameterKind::String,
                  .position    = 0,
                  .required    = true,
                  .description = vn::appfw::translate("app_shell", "Document type id (show_document_types lists them)"),
              } } } };
}

vn::async::Task<vn::appfw::CommandResult> CreateDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* application = context != nullptr ? context->application() : nullptr;
    auto* documents   = application != nullptr ? application->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The application is not ready"));
    }

    // The dispatcher fills a required parameter; an execution built by hand without one is reported, never guessed at.
    const std::optional<String> requested = context->arguments().value<String>(u8"type");
    if (!requested.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "No document type was given"));
    }

    // What IS registered is listed on an unknown id, so the caller can copy a name instead of guessing again.
    const std::vector<vn::appfw::DocumentTypeInfo> types = documents->types();
    const vn::appfw::DocumentTypeInfo*             type  = nullptr;
    for (const vn::appfw::DocumentTypeInfo& candidate : types) {
        if (candidate.type_id == *requested) {
            type = &candidate;
            break;
        }
    }

    if (type == nullptr) {
        String message = vn::appfw::translate("app_shell", "No document type is registered as '") + *requested + u8"'";
        if (!types.empty()) {
            message += vn::appfw::translate("app_shell", "; registered types: ");
            for (std::size_t index = 0; index < types.size(); ++index) {
                if (index != 0) {
                    message += u8", ";
                }
                message += types[index].type_id;
            }
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, message);
    }
    if (!type->can_create) {
        // A type that can only be opened from a payload has no "empty" state to start from; saying so is the answer.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "Document type '") + *requested
                                               + vn::appfw::translate("app_shell", "' can only be opened from a payload, not created"));
    }

    // The manager is the ONE caller of the type's factory and creation declaration: its answer says why nothing was
    // made (a creation value the declaration requires is missing, the factory refused, or an `opened` handler closed
    // the new document again), so the command reports that sentence instead of a generic refusal.
    const vn::appfw::CreationResult created =
      documents->create(vn::appfw::DocumentCreation{ *requested, vn::appfw::CommandArguments{} });
    if (created.document == nullptr) {
        const String reason = created.reason.empty()
                                ? vn::appfw::translate("app_shell", "The new document was closed again before it could be shown")
                                : created.reason;
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, reason);
    }
    vn::appfw::Document* const document = created.document;
    if (!documents->setCurrent(document)) {
        // Selecting is a separate decision; a document that cannot be selected must not stay open half-created. The
        // close can itself be refused (its own canClose(), or a live chain that declared it), and the Failed answer
        // below already says the selection failed - a document nobody has touched has no sentence to add, so the
        // refusal is logged rather than presented.
        if (const vn::appfw::CloseResult outcome = documents->close(document); !outcome.isClosed()) {
            // The id is echoed as bytes: it is what the user typed, not an identifier this code resolves.
            const std::string_view requested_text{ reinterpret_cast<const char*>(requested->data()), requested->size() };
            VN_LOGW("create_document: the new '{}' document could not be made current, and closing it again was refused", requested_text);
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The new document could not be made current"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
