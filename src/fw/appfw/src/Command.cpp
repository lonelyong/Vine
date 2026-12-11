#include <vine/appfw/Command.hpp>

#include <span>
#include <utility>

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

const std::vector<CommandValue>* CommandResult::outputItems(const String& name) const noexcept
{
    // The shaped read: a sequence is the ONE storage a declared record and a declared list share, so the caller
    // walks the items and its own declaration says whether they are named fields or elements.
    for (const auto& entry : outputs_) {
        if (entry.first == name) {
            return entry.second.listValue();
        }
    }
    return nullptr;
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
