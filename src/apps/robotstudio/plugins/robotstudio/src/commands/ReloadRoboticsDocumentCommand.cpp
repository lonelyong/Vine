#include "ReloadRoboticsDocumentCommand.hpp"

#include <utility>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "RoboticsDocument.hpp"
#include "RoboticsDocumentTypes.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(ReloadRoboticsDocumentCommand, vn::appfw::Command)

vn::String ReloadRoboticsDocumentCommand::group() const
{
    return vn::appfw::translate("robotstudio", "Document");
}

vn::String ReloadRoboticsDocumentCommand::description() const
{
    return vn::appfw::translate("robotstudio", "Reload the current document from its source");
}

vn::appfw::CommandRequirements ReloadRoboticsDocumentCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    // EVERY robot document type reads its own format, so the command declares the product's one type list instead of
    // repeating it (2.27); a third type joins the list, not this command.
    for (const char8_t* type_id : kRoboticsDocumentTypeIds) {
        requirements.document_types.emplace_back(type_id);
    }
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> ReloadRoboticsDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app       = context != nullptr ? context->application() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("robotstudio", "The application is not ready"));
    }

    auto* document = context->target().document;
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("robotstudio", "No document is open"));
    }

    // The command is about the document FAMILY: whichever type it is, reading its own source is that type's rule, so
    // this function never names a type (2.27). The manager resolves the document's registered format.
    auto* robotics = dynamic_cast<RoboticsDocument*>(document);
    if (robotics == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("robotstudio", "This document type cannot be reloaded"));
    }

    const vn::appfw::DocumentSource source = robotics->source();
    if (!vn::appfw::isFileSource(source)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("robotstudio", "The document has no source to reload from"));
    }

    const robotstudio::kit::EditResult reloaded = robotics->reload(*documents);
    if (!reloaded.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, reloaded.reason);
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace robotstudio
