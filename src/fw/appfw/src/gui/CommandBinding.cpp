#include "CommandBinding.hpp"

#include <utility>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

#include <vine/logging/Log.hpp>

VN_APPFWGUI_NS_BEGIN

namespace detail
{

namespace
{

/**
 * @brief Puts a refusal under the command's description, so a greyed item explains itself instead of only naming itself.
 *
 * @param description The command's own description (may be empty).
 * @param availability The answer the command gave for this context.
 * @return The text the item should carry.
 */
String tooltipText(const String& description, const CommandAvailability& availability)
{
    if (availability.available || availability.detail.empty()) {
        return description;
    }
    return description.empty() ? availability.detail : description + u8"\n" + availability.detail;
}

///
/// @brief Whether a refusal is a fact the item's current target can never outlive.
///
/// @details
/// - Only these refusals may be hidden: hiding one that a click (or an Open, a selection) can remove would make the
///   ribbon lose and regain an entry while the user works.
/// - `WrongDocumentType` is the whole list today. A reason joins it only with a surface that asks for the hiding and a
///   target whose fact really cannot change (`MissingHostCapability` is the next candidate: a host does not become
///   graphical while the window lives).
///
/// @param reason The availability answer's reason.
/// @return true when a `Hide` policy may take the item off its surface for this reason.
///
bool settledRefusal(CommandAvailabilityReason reason)
{
    return reason == CommandAvailabilityReason::WrongDocumentType;
}

} // namespace

struct CommandBinding::Lifetime {
};

CommandBinding::CommandBinding()
  : alive_(std::make_shared<Lifetime>())
{
}

CommandBinding::~CommandBinding()
{
    // Posting refreshes hold the lifetime weakly: a queued one that runs after the item is gone finds it expired.
    alive_.reset();
}

void CommandBinding::attach(Apply apply, ReadTooltip read_tooltip)
{
    apply_        = std::move(apply);
    read_tooltip_ = std::move(read_tooltip);
}

void CommandBinding::setCommand(const String& command)
{
    command_ = command;
    if (command_.empty()) {
        // Unbound again: stop listening and leave the item's current state alone.
        detachSubscriptions();
        return;
    }
    refresh();
}

const String& CommandBinding::command() const noexcept
{
    return command_;
}

void CommandBinding::setCheckedProvider(CheckedProvider provider)
{
    checked_provider_ = std::move(provider);
    refresh();
}

void CommandBinding::setRefusalPolicy(CommandRefusalPolicy policy)
{
    if (refusal_policy_ == policy) {
        return;
    }
    refusal_policy_ = policy;
    // The policy is read while a state is applied, so the current answer has to be applied again to take effect: a
    // surface that switches to `Hide` while the item already carries a type refusal must not wait for an event.
    refresh();
}

void CommandBinding::refresh()
{
    if (!apply_) {
        return;
    }

    // Touching the widget is the application thread's business; an executed notification can arrive anywhere.
    if (!MainThreadDispatcher::isMainThread()) {
        requestRefresh();
        return;
    }

    subscribeIfNeeded();

    auto* manager = Application::current() != nullptr ? Application::current()->commandManager() : nullptr;
    if (manager == nullptr || command_.empty()) {
        return;
    }

    // The same question the dispatcher asks, asked on a throwaway instance: the declared requirements AND the
    // command's own judgement, so an item refused here would be refused at dispatch with the same reason. This
    // disables the ITEM only: the persisted enabled preference is a different thing and is never written from here.
    const CommandAvailabilityContext      context      = makeCommandAvailabilityContext(Application::current(), resolveCommandTarget(MainWindow::current()));
    const CommandAvailability availability = manager->commandAvailability(command_, context);

    // A surface that owns its own state gets nothing written (CommandRefusalPolicy::Ignore).
    if (refusal_policy_ == CommandRefusalPolicy::Ignore) {
        return;
    }

    // Hiding is for a refusal this target cannot outlive: a wrong document type is the one fact a click on the item can
    // never change, so the entry is absent instead of grey for the document's whole life. Every other refusal can come
    // back while the user works, and an entry that disappears and returns is worse than a greyed one - so it greys.
    const bool hidden = refusal_policy_ == CommandRefusalPolicy::Hide && !availability.available
                        && settledRefusal(availability.reason);

    const String description = manager->commandDescription(command_).value_or(String());
    apply_(!hidden, availability.available, tooltipFor(tooltipText(description, availability)), checkedNow());
}

void CommandBinding::subscribeIfNeeded()
{
    auto* app       = Application::current();
    auto* manager   = app != nullptr ? app->commandManager() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;

    if (manager != subscribed_manager_) {
        // A stale connection to a destroyed manager is inert (Connection holds the slot weakly, see Signal), so
        // dropping the handles first is enough; the new manager answers the same three questions.
        commands_changed_.disconnect();
        command_executed_.disconnect();
        availability_changed_.disconnect();
        subscribed_manager_ = manager;
        if (manager != nullptr) {
            commands_changed_ = manager->commandsChanged.connect(
                [this](CommandManager&, EventArgs&) { requestRefresh(); });
            command_executed_ = manager->executed.connect(
                [this](CommandManager&, CommandExecutedEventArgs&) { requestRefresh(); });
            availability_changed_ = manager->availabilityChanged.connect(
                [this](CommandManager&, EventArgs&) { requestRefresh(); });
        }
    }

    if (documents != subscribed_documents_) {
        current_document_changed_.disconnect();
        subscribed_documents_ = documents;
        if (documents != nullptr) {
            current_document_changed_ = documents->currentChanged.connect(
                [this](DocumentManager&, DocumentEventArgs&) { requestRefresh(); });
        }
    }
}

void CommandBinding::detachSubscriptions()
{
    commands_changed_.disconnect();
    command_executed_.disconnect();
    availability_changed_.disconnect();
    current_document_changed_.disconnect();
    subscribed_manager_   = nullptr;
    subscribed_documents_ = nullptr;
}

void CommandBinding::requestRefresh()
{
    if (MainThreadDispatcher::isMainThread()) {
        refresh();
        return;
    }

    std::weak_ptr<Lifetime> alive = alive_;
    MainThreadDispatcher::postToMainThread([this, alive] {
        if (alive.expired()) {
            return; // the item is gone
        }
        refresh();
    });
}

String CommandBinding::tooltipFor(const String& text)
{
    const String current = read_tooltip_ ? read_tooltip_() : String();

    // The caller's own tooltip wins: only text this binding wrote is updated or cleared again.
    if (current != last_tooltip_) {
        return current;
    }

    last_tooltip_ = text;
    return text;
}

std::optional<bool> CommandBinding::checkedNow()
{
    if (!checked_provider_) {
        return std::nullopt;
    }

    try {
        return checked_provider_();
    }
    catch (...) {
        VN_LOGW("A checked-state provider threw; the item keeps its previous toggle state");
        return std::nullopt;
    }
}

} // namespace detail

VN_APPFWGUI_NS_END
