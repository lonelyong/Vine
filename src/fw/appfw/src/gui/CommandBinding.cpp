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
    if (availability.isAvailable() || availability.detail.empty()) {
        return description;
    }
    return description.empty() ? availability.detail : description + u8"\n" + availability.detail;
}

///
/// @brief Whether a refusal is about WHICH document is open, rather than about the moment.
///
/// @details
/// - Only these refusals may be hidden, and the category is the document itself: no document is open, or the open one is
///   of another type. Both are settled by the user's OWN next act - New, Open, a switch - so an entry that appears after
///   one of those acts reads as the ribbon following the document the user chose.
/// - Everything else is about the moment: a busy gate, an empty selection, a view that is not there, a preference the
///   user turned off. Hiding those would make the page lose and regain entries while the user works, so they grey.
/// - A further reason joins this list only with a surface that asks for the hiding.
///
/// @param reason The availability answer's reason.
/// @return true when a `Hide` policy may take the item off its surface for this reason.
///
bool documentScopeRefusal(CommandAvailabilityReason reason)
{
    return reason == CommandAvailabilityReason::NeedsDocument
           || reason == CommandAvailabilityReason::WrongDocumentType;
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

    // Hiding is for a refusal about WHICH document is open (none, or another type): the user's next New / Open / switch
    // settles it, so the entry appears as the ribbon follows the document that was chosen. Every other refusal is about
    // the moment - busy, a selection, a view - and an entry that disappears and returns while the user works is worse
    // than a greyed one, so those stay greyed.
    const bool hidden = refusal_policy_ == CommandRefusalPolicy::Hide && !availability.isAvailable()
                        && documentScopeRefusal(availability.reason);

    const String description = manager->commandDescription(command_).value_or(String());
    apply_(!hidden, availability.isAvailable(), tooltipFor(tooltipText(description, availability)), checkedNow());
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
            commands_changed_ = manager->commands_changed.connect(
                [this](CommandManager&, EventArgs&) { requestRefresh(); });
            command_executed_ = manager->executed.connect(
                [this](CommandManager&, CommandExecutedEventArgs&) { requestRefresh(); });
            availability_changed_ = manager->availability_changed.connect(
                [this](CommandManager&, EventArgs&) { requestRefresh(); });
        }
    }

    if (documents != subscribed_documents_) {
        current_document_changed_.disconnect();
        subscribed_documents_ = documents;
        if (documents != nullptr) {
            current_document_changed_ = documents->current_changed.connect(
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
