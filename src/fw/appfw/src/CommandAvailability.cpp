#include <vine/appfw/CommandAvailability.hpp>

#include <algorithm>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>

#include "TextConversion.hpp"

VN_APPFW_NS_BEGIN

String CommandAvailabilityContext::documentTypeId() const
{
    // Read from the target, never stored: the document is the one owner of its type id, and a second copy beside it
    // could disagree after a document is replaced between listing and dispatch.
    return target.document != nullptr ? target.document->typeId() : String();
}

CommandAvailabilityContext makeCommandAvailabilityContext(raw_ptr<Application> application, const CommandTarget& target)
{
    CommandAvailabilityContext context;
    context.application = application;
    context.target      = target;
    if (application != nullptr) {
        context.host_capabilities = application->host().capabilities;
        if (UserIO* io = application->userIO(); io != nullptr) {
            context.interactive = io->isInteractive();
        }
    }
    return context;
}

CommandAvailability CommandRequirements::evaluate(const CommandAvailabilityContext& context) const
{
    // Fixed order, first failure wins: the reason a user sees must not depend on which check happened to run first (see
    // §2.7 of appfw-app-hosts.md).
    //
    // A declared document type is itself a document requirement: the two spellings are read together here, so a
    // command that sets only document_types is still refused with NeedsDocument rather than with an empty type name.
    const bool requires_document = needs_document || !document_types.empty();
    if (requires_document && context.target.document == nullptr) {
        return { CommandAvailabilityReason::NeedsDocument, translate("appfw", "This command needs an open document.") };
    }

    if (!document_types.empty()) {
        const String type = context.documentTypeId();
        if (std::find(document_types.begin(), document_types.end(), type) == document_types.end()) {
            return { CommandAvailabilityReason::WrongDocumentType,
                     formatQt(translate("appfw", "This command does not apply to a \"%1\" document."), type) };
        }
    }

    if (needs_view && context.target.view == nullptr) {
        return { CommandAvailabilityReason::NeedsView, translate("appfw", "This command needs a view.") };
    }

    if (host_capabilities != HostCapability::None && (context.host_capabilities & host_capabilities) != host_capabilities) {
        const String detail = testFlag(host_capabilities, HostCapability::Widgets)
                                  ? translate("appfw", "This command needs a graphical host.")
                                  : translate("appfw", "This command needs a render host.");
        return { CommandAvailabilityReason::MissingHostCapability, detail };
    }

    if (interactive && !context.interactive) {
        return { CommandAvailabilityReason::NotInteractive, translate("appfw", "This command needs interactive input.") };
    }

    return {};
}

VN_APPFW_NS_END
