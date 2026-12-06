#include <vine/appfw/Command.hpp>

#include <algorithm>
#include <span>
#include <utility>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>

#include "Format.hpp"

VN_APPFW_NS_BEGIN

VN_OBJECT_META_IMPL(Command, Object)

CommandResult::CommandResult(CommandStatus status, String message)
  : status_(status)
  , message_(std::move(message))
{}

CommandStatus CommandResult::status() const
{
    return status_;
}

bool CommandResult::succeeded() const
{
    return status_ == CommandStatus::Success;
}

const String& CommandResult::message() const
{
    return message_;
}

const std::any& CommandResult::data() const
{
    return data_;
}

void CommandResult::setData(std::any data)
{
    data_ = std::move(data);
}

std::span<const std::pair<String, CommandValue>> CommandResult::outputs() const noexcept
{
    return outputs_;
}

void CommandResult::setOutput(const String& name, CommandValue value)
{
    // Set, not append: a name names one value, so setting it twice keeps the last one instead of
    // producing a table with two answers for one question.
    for (auto& entry : outputs_) {
        if (entry.first == name) {
            entry.second = std::move(value);
            return;
        }
    }
    outputs_.emplace_back(name, std::move(value));
}

String CommandAvailabilityContext::documentTypeId() const
{
    // Read from the target, never stored: the document is the one owner of its type id, and a second copy beside it
    // could disagree after a document is replaced between listing and dispatch.
    return target.document != nullptr ? target.document->typeId() : String();
}

CommandAvailabilityContext makeCommandAvailabilityContext(Application* application, const CommandTarget& target)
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

std::vector<CommandParameterSet> Command::parameterSets() const
{
    // No declaration: the command keeps reading raw tokens() and nothing about its invocations
    // changes (see the note in Command.hpp).
    return {};
}

std::vector<CommandOutput> Command::outputs() const
{
    // No result contract: the command may still set data() for its host, but it cannot feed another
    // command through a named value without declaring it.
    return {};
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
        return { false, CommandAvailabilityReason::NeedsDocument, translate("appfw", "This command needs an open document.") };
    }

    if (!document_types.empty()) {
        const String type = context.documentTypeId();
        if (std::find(document_types.begin(), document_types.end(), type) == document_types.end()) {
            return { false,
                     CommandAvailabilityReason::WrongDocumentType,
                     formatQt(translate("appfw", "This command does not apply to a \"%1\" document."), type) };
        }
    }

    if (needs_view && context.target.view == nullptr) {
        return { false, CommandAvailabilityReason::NeedsView, translate("appfw", "This command needs a view.") };
    }

    if (host_capabilities != HostCapability::None && (context.host_capabilities & host_capabilities) != host_capabilities) {
        const String detail = testFlag(host_capabilities, HostCapability::Widgets)
                                  ? translate("appfw", "This command needs a graphical host.")
                                  : translate("appfw", "This command needs a render host.");
        return { false, CommandAvailabilityReason::MissingHostCapability, detail };
    }

    if (interactive && !context.interactive) {
        return { false, CommandAvailabilityReason::NotInteractive, translate("appfw", "This command needs interactive input.") };
    }

    return {};
}

CommandRequirements Command::requirements() const
{
    // Nothing declared. The legacy flags still apply through effectiveRequirements(), so this default does not weaken
    // an existing command.
    return {};
}

CommandRequirements Command::effectiveRequirements() const
{
    CommandRequirements result = requirements();
    const CommandFlags  value  = flags();
    if (testFlag(value, CommandFlags::NeedsDocument)) {
        result.needs_document = true;
    }
    if (testFlag(value, CommandFlags::NeedsView)) {
        result.needs_view = true;
    }
    // Naming the document types a command accepts is already "this needs a document": one fact, one spelling the
    // caller cannot forget (a command that sets only document_types must still be refused with NeedsDocument).
    if (!result.document_types.empty()) {
        result.needs_document = true;
    }
    return result;
}

CommandAvailability Command::availability(const CommandAvailabilityContext& context) const
{
    return effectiveRequirements().evaluate(context);
}

CommandAvailabilityContext CommandExecutionContext::admission() const
{
    // The default reads the two facts every execution already exposes. A manager that built the context once for
    // admission overrides this, so the body and the declaration see the same value.
    return makeCommandAvailabilityContext(application(), target());
}

OperationProgress CommandExecutionContext::progress() const
{
    // A context that owns no progress host answers an inert surface: the command then runs without observation
    // instead of borrowing another operation's host. The CommandManager's Context overrides this with its host.
    return OperationProgress{};
}

VN_APPFW_NS_END
