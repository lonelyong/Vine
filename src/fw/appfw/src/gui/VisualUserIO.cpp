#include <vine/appfw/gui/VisualUserIO.hpp>

#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include <QDialog>
#include <QPointer>
#include <QWidget>

#include <vine/Signal.hpp>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/Plugin.hpp>
#include <vine/appfw/PluginManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandInputForm.hpp>
#include <vine/appfw/gui/CommandInputFormRegistry.hpp>
#include <vine/appfw/gui/CommandParameterDialog.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/ConsolePanel.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

#include <vine/async/AsyncManualResetEvent.hpp>
#include <vine/async/DetachedTask.hpp>
#include <vine/logging/Log.hpp>

#include "CommandResultText.hpp"
#include "TextTable.hpp"

VN_APPFWGUI_NS_BEGIN

namespace
{

/**
 * @brief Runs fn on the application thread.
 *
 * Every touch of the console panel in this file goes through here: the panel is a
 * QWidget, and the UserIO entry points may be called from any thread - a command
 * prints from whatever thread it resumed on, and a read may be started from one
 * too. The call runs inline when the caller already is on the application thread,
 * or when there is no event loop to marshal onto, so console ordering is unchanged
 * on the common path.
 *
 * @param fn Callable to run; captured by value into the posted call.
 */
template <typename TFn>
void onApplicationThread(TFn&& fn)
{
    // The inline path is for when there is no queue to reach the application thread through (a headless run, the
    // application going down) and for the application thread itself; both questions are answered by the marshaller's
    // statics, so this neither holds nor dereferences the marshaller object.
    if (MainThreadDispatcher::isMainThread() || !MainThreadDispatcher::hasEventLoop()) {
        fn();
        return;
    }

    // Dropped when the event loop stops before it gets to the call: during a
    // shutdown nobody is left to read the panel anyway.
    static_cast<void>(MainThreadDispatcher::postToMainThread(std::forward<TFn>(fn)));
}

/**
 * @brief Runs fn on the application thread with a live panel, or does nothing.
 *
 * Every console touch goes through here: the call may be queued behind the event
 * loop, and both the panel and the owner that bound it (a window, a test) can be
 * gone by the time it runs. The QPointer turns that into a no-op instead of a write
 * into freed memory.
 *
 * @param panel Panel to guard; must not be null.
 * @param fn    Callable taking the panel to touch.
 */
template <typename TFn>
void onConsolePanel(ConsolePanel* panel, TFn&& fn)
{
    QPointer<QWidget> alive = panel->impl<QWidget>();
    onApplicationThread([panel, alive, fn = std::forward<TFn>(fn)]() mutable {
        if (alive) {
            fn(panel);
        }
    });
}

} // namespace

VN_OBJECT_META_IMPL(VisualUserIO, UserIO)

/**
 * @brief Everything the visual I/O owns: the panel it writes to, the interaction slot, and the bookkeeping of the read that is waiting for the user.
 *
 * Nested and defined here rather than private members on the class, so that the public header stays free of the state
 * and of the helpers below - a host binds a console panel, it has no business with the rest (VisualUserIO.hpp).
 */
struct VisualUserIO::Impl {
    enum class PendingRead
    {
        None,
        String,
        Int,
        Double,
        Point,
        File,
        Files,
        Dir,
        Dirs,
        Arguments
    };

    /**
     * @brief What a read shows and what the input line offers while it waits.
     *
     * Built by the askXxxAsync() entry points, because that is where the options live; the prompt text arrives already
     * woven with the requirements so the visual and the headless implementations show the same words.
     */
    struct ReadUi {
        ConsoleInputAction action;       // Picker the input line offers; kind == None for a plain read.
        String             prompt;       // Prompt text to show.
        String             initial_text; // Text to pre-fill the input line with (the caller's suggestion).
        FileReadOptions    file_options; // What the answer has to look like; only the file kinds use it.
        DirectoryReadOptions     dir_options;  // What the answer has to look like; only the directory kinds use it.
    };

    /**
     * @brief Releases the interaction slot when the read ends - however it ends, including a coroutine frame that is destroyed before it ever resumed.
     */
    struct ReadScope {
        Impl* self;

        ~ReadScope()
        {
            self->endRead();
        }
    };

    explicit Impl(VisualUserIO* owner)
      : owner(owner)
    {}

    void setConsolePanel(ConsolePanel* console);
    void setCommandManager(raw_ptr<vn::appfw::CommandManager> manager);
    /**
     * @brief Recomputes the completion list from any thread; refreshCompletion() does the work on the application thread.
     */
    void requestCompletionRefresh();
    /**
     * @brief Recomputes the completion list; must run on the application thread.
     */
    void refreshCompletion();
    void putString(const String& str);
    void clear();
    void cancelPendingInput();

    /**
     * @brief Claims the single interaction slot and empties it; false when another read is already waiting.
     *
     * The prompt itself is shown by showPrompt(), so this never touches application-thread state: it may
     * run on the thread the reading command resumed on.
     *
     * @param kind Read kind that will be parsed from the answer.
     * @param slot Answer slot of that kind; emptied here, so an answer a previous read left behind can
     *             never be mistaken for this one's.
     * @return true when the slot now belongs to this read.
     */
    template <typename TValue>
    bool beginRead(PendingRead kind, std::optional<TValue> Impl::* slot);
    /**
     * @brief Releases the interaction slot.
     */
    void endRead() noexcept;

    /**
     * @brief Shows the prompt and the picker of one read on the application thread.
     *
     * @param ui What the read shows; copied into the posted call, so it may be a temporary.
     */
    void showPrompt(const ReadUi& ui);

    /**
     * @brief Releases the form of the previous read: the wrapper and, while it is still alive, the widget it presents.
     *
     * @details
     * - A form is an owned window of the main window, so that window can destroy the widget first - and then the
     *   wrapper deletes itself with it (`UIElement` owns what it presents). `arguments_form_alive` is the one fact that
     *   tells the two apart, so this never deletes a wrapper the framework already deleted.
     * - Called when the next read starts and when the I/O is destroyed; never from inside a form's own answer.
     */
    void dismissArgumentsForm();

    /**
     * @brief Waits for the answer of one read; std::nullopt when the read was cancelled.
     *
     * @details
     * - Claiming the slot, showing the prompt, waiting, taking the answer and releasing the slot happen
     *   here, in that order, and the answer is taken while this read still owns the slot - so the read
     *   that starts next cannot overwrite it in between.
     * - The answer is the slot itself: an empty slot at wake-up is the cancellation, which is why no
     *   separate "was it answered?" flag exists.
     *
     * @param kind Read kind, used by the console side to parse the line it hands back.
     * @param ui   What the read shows; owned by the returned task, so it outlives every suspension.
     * @param slot Answer slot of that kind, emptied when the answer is taken.
     * @return The answer, or std::nullopt when the read was cancelled.
     */
    template <typename TValue>
    vn::async::Task<std::optional<TValue>> read(PendingRead kind, ReadUi ui, std::optional<TValue> Impl::* slot);

    /**
     * @brief Collects one command's parameters through a form, preferring a registered product form over the generated one.
     *
     * The form occupies the ordinary single interaction slot: claiming it refuses a second collection, and the
     * waiter is released by the same done event a console read uses. A form that cannot be presented answers the read
     * as cancelled (std::nullopt) instead of leaving the caller waiting for an answer nobody can give - the same answer
     * `readInputAsync()` gives when it already knows there is no event loop.
     *
     * @param request What to ask, for which command, and about which target.
     * @return The answer, or std::nullopt when the read was cancelled, the slot was busy, or no form could be shown.
     */
    vn::async::Task<std::optional<CommandArguments>> readArguments(const CommandInputRequest& request);

    /**
     * @brief Shows the form here, or queues that show on the application thread with the request's declaration kept alive.
     *
     * @param request The ask; its fields are copied into the posted call, so the request may be a temporary.
     * @return true when the form was shown or the show was queued; false when there is no event loop to queue it on, so
     *         the read is answered as cancelled instead of waiting for a form nobody can present.
     */
    bool showArgumentsForm(const CommandInputRequest& request);

    /**
     * @brief Resolves, builds and shows the form of one request; application thread only.
     *
     * @param command Canonical command name the request names; the form table is keyed by it.
     * @param title   Title the form shows.
     * @param sets    What to ask; owned by the local copy the form may keep.
     * @param target  The dispatch target a product form may read.
     */
    void showArgumentsFormNow(const String& command, const String& title, std::vector<CommandParameterSet> sets,
                              CommandTarget target);

    /**
     * @brief Returns the kind of read that is waiting, or None when the line is a command line.
     */
    PendingRead pendingRead() const;

    /**
     * @brief Releases the read that is waiting, if there is one.
     *
     * @return true when a read was waiting and has been released.
     */
    bool cancelInteraction();

    /**
     * @brief Refuses every later read and releases the one that is waiting; called by the destructor.
     */
    void close();

    void onLineEntered(const String& text);
    void onEscape();
    void parseAndComplete(PendingRead kind, const String& text);

    /**
     * @brief Shows why an answer was refused and asks again.
     *
     * @param message Refusal text.
     * @param text    What the user typed, put back into the input line; empty clears it - a single value
     *                starts over, while a read of several paths keeps the entries that were fine.
     */
    void reprompt(const String& message, const String& text);

    /**
     * @brief Appends a command outcome to the console on the application thread.
     *
     * The command completion callback runs on the thread that finished the
     * command, which is not necessarily the application thread; the console panel
     * is a QWidget and may only be touched there.
     *
     * @param message Message to show; empty messages are ignored by the panel.
     * @param type    Console message type describing how loud the outcome is.
     */
    void appendOnApplicationThread(const String& message, ConsoleMessageType type);

    /**
     * @brief Renders a command's result into the console once the run finishes.
     *
     * A named coroutine function rather than a coroutine lambda: an immediately invoked lambda's
     * closure is a temporary destroyed at the end of the full-expression while the frame keeps
     * only a pointer to it (async_global.hpp's coroutine-lambda caveat).
     *
     * @param self Visual I/O to report through; must outlive the run.
     * @param declared Output declarations the command was started under.
     * @param task Command run whose result is rendered.
     * @return A detached task completing once the outcome has been queued for the console.
     */
    static vn::async::DetachedTask reportCommandResult(Impl* self, std::vector<CommandOutput> declared,
                                                       vn::async::Task<CommandResult> task);

    /**
     * @brief Records one answer and releases the read that asked for it.
     *
     * @details
     * - The store happens under read_mutex, so a cancellation that races with the answer either lets
     *   the store land (the read then returns it) or has already ended the read - never both.
     * - An answer whose read is gone, or whose slot a different read already owns, is dropped: it
     *   belongs to nobody, and handing it on would give another read a value it never asked for.
     *
     * @param kind  Read kind the answer was parsed for.
     * @param slot  Answer slot of that kind.
     * @param value Answer to store.
     */
    template <typename TValue>
    void complete(PendingRead kind, std::optional<TValue> Impl::* slot, TValue value);

    /// The I/O this state belongs to: the command manager and the number parser are its API.
    VisualUserIO* owner{ nullptr };

    /// Releases the read that is waiting: set by an answer or by a cancellation.
    vn::async::AsyncManualResetEvent done;

    /// Guards the transition into and out of one read: claiming `pending`, arming `done`, storing and
    /// taking the answer. Readers on the console's own thread ask pendingRead(); only the transitions take
    /// the lock, and none of them calls out while holding it.
    mutable std::mutex read_mutex;

    /// The read that is waiting, or None; guarded by read_mutex.
    ///
    /// Only one may wait for the user at a time, because the console shows a single prompt and two
    /// waiting reads would share done and the answer slots.
    PendingRead pending{ PendingRead::None };

    /// True once the owner is being destroyed; guarded by read_mutex.
    ///
    /// A read started by a command that the destructor's cancellation just resumed is refused instead of
    /// parking on an event that is about to die.
    bool closed{ false };

    /// Answer of the read that is waiting, one slot per kind, empty until the console side stores it;
    /// guarded by read_mutex. The slot IS the answer: an empty one at wake-up means the read was
    /// cancelled, so nothing else tracks that.
    std::optional<String>                string_result;
    std::optional<int>                   int_result;
    std::optional<double>                double_result;
    std::optional<math::Point3d>         point_result;
    std::optional<std::filesystem::path> path_result;
    std::optional<PathList>              paths_result;
    std::optional<CommandArguments>      arguments_result;

    /// The input form of the read being collected (a registered product form or the generated dialog). One per read,
    /// released when the NEXT read starts or when the IO is destroyed - a cancellation may end a read on a worker
    /// thread, where Qt must not destroy a widget, so nothing here is deleted inline. Application thread only.
    ///
    /// The generated form is an OWNED WINDOW of the main window, so that window can destroy the widget first; a form's
    /// wrapper deletes itself with the widget it presents (`UIElement`'s ownership rule), which is why this pointer is
    /// only dereferenced while `arguments_form_alive` says the pair is still there.
    CommandInputForm* arguments_form{ nullptr };

    /// Liveness of `arguments_form`: the wrapper and the widget it presents die together, so this is valid exactly
    /// while the pointer above may be used. Application thread only.
    QPointer<QWidget> arguments_form_alive;

    /// Weak handle to the form's widget for a close posted from the thread that cancelled the read. Shared so the
    /// posted call can check it after this object is gone; guarded by read_mutex.
    std::shared_ptr<QPointer<QWidget>> arguments_widget;

    /// The host's table of product-supplied forms (GuiApplication owns it); borrowed, null until bound. Read only while
    /// a form is resolved, on the application thread.
    CommandInputFormRegistry* form_registry{ nullptr };

    ConsolePanel* console{ nullptr };
    /// Handlers registered on the bound console, so a rebind can drop them again.
    vn::Connection line_handler{};
    vn::Connection escape_handler{};
    /// Connection on the command manager's commands_changed().
    vn::Connection commands_handler{};

    /**
     * @brief Token a posted completion refresh checks before it touches this object.
     *
     * The refresh is posted from whatever thread changed the command set, and the call may run after this object is
     * gone; the token turns that into a no-op. The Impl holds the only strong reference, the posted call a weak one -
     * the shape CommandBinding::requestRefresh() uses.
     */
    struct Lifetime
    {};
    std::shared_ptr<Lifetime> lifetime{ std::make_shared<Lifetime>() };

    /// The request the read that is waiting is answering: what its prompt says and what the answer must satisfy.
    ///
    /// Shared rather than a plain member so a posted UI call can write it without capturing this object, which may be
    /// gone by the time the call runs (every other posted call in this file is written the same way). It is also the
    /// only way the options can travel: the read starts on the thread the command resumed on, while the answer is
    /// parsed on the application thread.
    std::shared_ptr<ReadUi> prompt_state{ std::make_shared<ReadUi>() };

    /// Forced non-interactive answer (`--non-interactive`, an unattended run); atomic because reads may resume on
    /// another thread and ask `isInteractive()` there.
    std::atomic<bool> non_interactive{ false };
};

VisualUserIO::VisualUserIO()
  : d(std::make_unique<Impl>(this))
{}

bool VisualUserIO::isInteractive() const
{
    return !d->non_interactive.load(std::memory_order_relaxed);
}

void VisualUserIO::setNonInteractive(bool non_interactive)
{
    d->non_interactive.store(non_interactive, std::memory_order_relaxed);
}

VisualUserIO::~VisualUserIO()
{
    // A read parked on done keeps its awaiter in a coroutine frame, so destroying the event under it is
    // undefined (AsyncManualResetEvent asserts). Closing refuses reads that the cancellation below resumes, and the
    // cancellation releases the one that is waiting, so the event is destroyed with nobody parked on it.
    // Draining the command that was waiting stays the host's job (Application::shutdown() does it before
    // it destroys the IO); this only makes the destruction itself well-defined.
    d->close();

    // The form of the last read is a child of the main window, so it may already be gone with it; releasing the wrapper
    // here is the collector's half of the pair's lifetime (the widget's half is the window's).
    d->dismissArgumentsForm();
}

void VisualUserIO::setConsolePanel(ConsolePanel* console)
{
    d->setConsolePanel(console);
}

void VisualUserIO::setCommandInputFormRegistry(CommandInputFormRegistry* registry)
{
    d->form_registry = registry;
}

void VisualUserIO::Impl::setConsolePanel(ConsolePanel* console)
{
    if (this->console != nullptr) {
        // Drop the handlers of the panel being left behind: binding a panel twice
        // would otherwise run every entered line through onLineEntered() twice, and
        // an idle line would start its command twice.
        line_handler.disconnect();
        escape_handler.disconnect();
    }

    // The question was asked on the panel that is being replaced, so it cannot be answered any more: withdraw it and
    // let the command see nullopt, which it can act on - re-showing the prompt would mean retaining the whole request
    // and replaying it on a panel that may itself be on its way out. Unbinding is the same situation, so one path.
    if (cancelInteraction()) {
        VN_LOGW("The console panel changed while a user-input read was waiting; releasing the read");
    }

    this->console = console;
    if (this->console == nullptr) {
        return;
    }
    line_handler   = this->console->line_entered.connect([this](const String& text) { onLineEntered(text); });
    escape_handler = this->console->escape_pressed.connect([this] { onEscape(); });
    refreshCompletion();
}

void VisualUserIO::setCommandManager(raw_ptr<vn::appfw::CommandManager> manager)
{
    d->setCommandManager(manager);
}

void VisualUserIO::Impl::setCommandManager(raw_ptr<vn::appfw::CommandManager> manager)
{
    if (auto* previous = owner->commandManager(); previous != nullptr && previous != manager) {
        commands_handler.disconnect();
    }

    owner->UserIO::setCommandManager(manager);

    if (manager != nullptr && !commands_handler.isActive()) {
        // The completion list is a snapshot: follow the command set so commands of
        // plugins that register after the console was bound still show up.
        commands_handler = manager->commands_changed.connect([this](vn::appfw::CommandManager&, vn::EventArgs&) { requestCompletionRefresh(); });
    }
    refreshCompletion();
}

void VisualUserIO::Impl::requestCompletionRefresh()
{
    // commands_changed() fires on the thread that changed the command set, while the refresh reads the bound panel and
    // asks the plugin manager for display names: it belongs on the application thread.
    if (MainThreadDispatcher::isMainThread()) {
        refreshCompletion();
        return;
    }

    // Dropped when the event loop is already gone - nobody is left to read the panel - and skipped when this object did
    // not survive the queue: the handler is attached to it, the posted call is not.
    const std::weak_ptr<Lifetime> alive = lifetime;
    static_cast<void>(MainThreadDispatcher::postToMainThread([this, alive] {
        if (!alive.expired()) {
            refreshCompletion();
        }
    }));
}

void VisualUserIO::Impl::refreshCompletion()
{
    if (!console || !owner->commandManager()) {
        return;
    }

    auto* pm = Application::current() ? Application::current()->pluginManager() : nullptr;

    std::vector<ConsoleCommandEntry> entries;
    for (const auto& info : owner->commandManager()->commandInfos()) {
        // A disabled command cannot run, so offering it for completion would only
        // lead to a failed execution.
        if (!info.enabled) {
            continue;
        }

        // The popup prefix is the plugin's human-friendly display name.
        String source = info.owner;
        if (pm != nullptr && !info.owner.empty()) {
            if (auto* plugin = pm->plugin(info.owner)) {
                const auto pinfo = plugin->info();
                source           = pinfo.display_name.empty() ? pinfo.name : pinfo.display_name;
            }
        }
        entries.push_back(ConsoleCommandEntry{ info.name, info.description, info.aliases, source, info.parameter_sets });
    }

    auto* panel = console;
    onConsolePanel(panel, [entries = std::move(entries)](ConsolePanel* target) { target->setCommandEntries(entries); });
}

void VisualUserIO::putString(const String& str)
{
    d->putString(str);
}

void VisualUserIO::Impl::putString(const String& str)
{
    if (console == nullptr) {
        return;
    }

    // Commands print from whatever thread they resumed on, so the panel write is
    // marshalled: the panel is a QWidget and only the application thread may touch
    // it. Calling this from any thread is therefore safe.
    auto* panel = console;
    onConsolePanel(panel, [str](ConsolePanel* target) { target->append(ConsoleMessageType::Normal, str); });
}

void VisualUserIO::clear()
{
    d->clear();
}

void VisualUserIO::Impl::clear()
{
    if (console == nullptr) {
        return;
    }

    auto* panel = console;
    onConsolePanel(panel, [](ConsolePanel* target) { target->clear(); });
}

void VisualUserIO::cancelPendingInput()
{
    d->cancelPendingInput();
}

void VisualUserIO::Impl::cancelPendingInput()
{
    // Same path as Escape: the awaiting read is released, so a command parked on user input unwinds
    // instead of holding the shutdown drain for its whole bound. Application::shutdown() calls this
    // while the event loop is already stopped, and it may be called from another thread, so nothing
    // here may end up touching the panel.
    static_cast<void>(cancelInteraction());
}

VisualUserIO::Impl::PendingRead VisualUserIO::Impl::pendingRead() const
{
    // Taken under the lock so a reader cannot observe a slot that is being claimed or released.
    const std::lock_guard lock(read_mutex);
    return pending;
}

bool VisualUserIO::hasPendingInput() const
{
    // `d` is created by the constructor and lives as long as this object, so the slot is always askable.
    return d->pendingRead() != Impl::PendingRead::None;
}

template <typename TValue>
bool VisualUserIO::Impl::beginRead(PendingRead kind, std::optional<TValue> VisualUserIO::Impl::* slot)
{
    const std::lock_guard lock(read_mutex);
    if (closed) {
        VN_LOGW("A user-input read was started while the visual I/O is shutting down; refusing it");
        return false;
    }
    if (pending != PendingRead::None) {
        VN_LOGW("A user-input read is already waiting; refusing the new one");
        return false;
    }

    // Claiming, emptying and arming are one step: a cancel either arrives before this read exists (and
    // is meant for the previous one) or after it is claimable, and an answer that a previous read left
    // behind (a frame destroyed before it was resumed) cannot be mistaken for this one's.
    pending     = kind;
    this->*slot = std::nullopt;
    done.reset();
    return true;
}

void VisualUserIO::Impl::endRead() noexcept
{
    PendingRead                     finished;
    std::shared_ptr<QPointer<QWidget>> form_widget;
    {
        const std::lock_guard lock(read_mutex);
        finished     = pending;
        pending      = PendingRead::None;
        form_widget  = std::exchange(arguments_widget, nullptr);
    }

    // The prompt belongs to the read that asked for it: ending it here returns the line to command entry and drops the
    // picker, so neither the button nor an answer left behind can outlive its prompt. Reads end on the thread that
    // completed them - for a console read that is the application thread, where this call runs inline - so this cannot
    // overtake the next read's own setup.
    if (console != nullptr) {
        auto* panel = console;
        onConsolePanel(panel, [](ConsolePanel* target) { target->endInput(); });
    }

    // A form has no console prompt to take down: dismiss it here instead. Cancellation may come from any thread, so the
    // widget is only touched on the application thread; the QPointer turns a form already destroyed by its owner into a
    // no-op. Taking the handle above also drops the read's reference to the form.
    if (finished == PendingRead::Arguments && form_widget != nullptr) {
        if (MainThreadDispatcher::isMainThread()) {
            if (*form_widget) {
                (*form_widget)->close();
            }
        }
        else if (MainThreadDispatcher::hasEventLoop()) {
            static_cast<void>(MainThreadDispatcher::postToMainThread([form_widget] {
                if (*form_widget) {
                    (*form_widget)->close();
                }
            }));
        }
    }
}

void VisualUserIO::Impl::showPrompt(const ReadUi& ui)
{
    if (console == nullptr) {
        return;
    }

    // The prompt is recorded inside the marshalled call, so the member it lives in is only ever touched on
    // the application thread (reprompt() reads it there when the user enters something invalid).
    auto* panel = console;
    auto  state = prompt_state;
    onConsolePanel(panel, [state, ui](ConsolePanel* target) {
        *state = ui;
        target->setInputAction(ui.action);
        target->beginInput(ui.prompt, ui.initial_text);
    });
}

template <typename TValue>
vn::async::Task<std::optional<TValue>>
VisualUserIO::Impl::read(PendingRead kind, ReadUi ui, std::optional<TValue> VisualUserIO::Impl::* slot)
{
    if (!beginRead(kind, slot)) {
        co_return std::nullopt;
    }
    const ReadScope scope{ this }; // frees the interaction slot however this ends

    showPrompt(ui);

    co_await done;

    // Taken while this read still owns the slot (endRead() runs when this returns) and emptied on the way
    // out, so the value cannot be read twice, and an empty slot is exactly "the read was cancelled".
    std::optional<TValue> answer;
    {
        const std::lock_guard lock(read_mutex);
        answer = std::exchange(this->*slot, std::nullopt);
    }
    co_return answer;
}

vn::async::Task<std::optional<CommandArguments>>
VisualUserIO::Impl::readArguments(const CommandInputRequest& request)
{
    if (!beginRead(PendingRead::Arguments, &Impl::arguments_result)) {
        co_return std::nullopt;
    }
    const ReadScope scope{ this }; // releases the slot and dismisses the form however this ends

    // A show that could not be queued is answered here, not swallowed: the caller must not wait for a form nobody can
    // present (the scope releases the slot on the way out).
    if (!showArgumentsForm(request)) {
        VN_LOGW("A command parameter form could not be posted to the application thread; answering the read as cancelled");
        co_return std::nullopt;
    }

    co_await done;

    std::optional<CommandArguments> answer;
    {
        const std::lock_guard lock(read_mutex);
        answer = std::exchange(arguments_result, std::nullopt);
    }
    co_return answer;
}

bool VisualUserIO::Impl::showArgumentsForm(const CommandInputRequest& request)
{
    // Copy what the posted call needs before anything can suspend: the request borrows its declaration, and the caller
    // is not required to keep it alive across the queue.
    std::vector<CommandParameterSet> sets(request.sets.begin(), request.sets.end());
    if (MainThreadDispatcher::isMainThread() && MainThreadDispatcher::hasEventLoop()) {
        showArgumentsFormNow(request.command, request.title, std::move(sets), request.target);
        return true;
    }

    // The lifetime token stops a queued show from touching this object after the I/O went away. readInputAsync()
    // normally takes the inline path, but the guard keeps the seam honest. A false answer means the loop stopped between
    // that check and this post: nobody can present the form, so the caller is answered as cancelled rather than left
    // waiting for a dialog that cannot appear.
    const std::weak_ptr<Lifetime> alive = lifetime;
    return MainThreadDispatcher::postToMainThread(
      [this, alive, command = request.command, title = request.title, sets = std::move(sets), target = request.target]() mutable {
          if (!alive.expired()) {
              showArgumentsFormNow(command, title, std::move(sets), target);
          }
      });
}

void VisualUserIO::Impl::dismissArgumentsForm()
{
    // The wrapper and its widget die together: while `arguments_form_alive` holds a widget the wrapper is still there,
    // and a wrapper the owner window already deleted with that widget must not be deleted a second time.
    if (arguments_form != nullptr && arguments_form_alive != nullptr) {
        delete arguments_form;
    }
    arguments_form       = nullptr;
    arguments_form_alive = nullptr;
}

void VisualUserIO::Impl::showArgumentsFormNow(const String& command, const String& title,
                                              std::vector<CommandParameterSet> sets, CommandTarget target)
{
    // A show that was queued from another thread may arrive after the read was cancelled: then there is nothing to ask,
    // so nothing is built and the form the previous read left behind is released by the next read, not by this call.
    {
        const std::lock_guard lock(read_mutex);
        if (pending != PendingRead::Arguments) {
            return;
        }
    }

    // A form is per read: the one the previous read left behind is released here, on the application thread, before the
    // new one exists - so two forms are never alive at once.
    dismissArgumentsForm();

    // A product form when one is registered for the command; the generated dialog otherwise. The form is built here, on
    // the application thread.
    std::unique_ptr<CommandInputForm> form;
    if (form_registry != nullptr && !command.empty()) {
        CommandInputRequest request;
        request.command = command;
        request.title   = title;
        request.sets    = sets; // a span over this local copy; the factory copies whatever it keeps
        request.target  = target;
        form            = form_registry->createForm(request);
    }

    if (!form) {
        if (sets.empty()) {
            // Nothing to ask and no product form: answer an empty record so a command with no declaration still runs.
            complete(PendingRead::Arguments, &Impl::arguments_result, CommandArguments{});
            return;
        }
        // The generated form is an OWNED WINDOW of the main window that showed it: it stays above that window and is
        // destroyed with it - the way a dialog behaves. A parentless form would be a second PRIMARY window, so closing
        // the main window would leave the form on screen and the application would not even quit
        // (`QApplication::quitOnLastWindowClosed`). When no window is current it stays parentless, and the attribute
        // below is what keeps it from ever becoming the window that holds the process open.
        auto dialog = std::make_unique<CommandParameterDialog>(MainWindow::current());
        dialog->setDeclaration(title, sets);
        form = std::move(dialog);
    }

    // The collector owns the wrapper, one per read. The pair lives and dies together: the wrapper deletes itself with
    // its widget, so `arguments_form_alive` is what says the pointer may still be used.
    arguments_form           = form.release();
    CommandInputForm* active = arguments_form;
    QWidget*          native = active->impl<QWidget>();

    // A parameter form is a secondary window whatever its owner: closing the last PRIMARY window ends the application,
    // and the shutdown then cancels this read and releases the form (`cancelInteraction()`). Without the attribute a
    // parentless form (no current window) would keep the process alive after its window is gone.
    if (native != nullptr) {
        native->setAttribute(Qt::WA_QuitOnClose, false);
    }
    arguments_form_alive = native;

    auto widget = std::make_shared<QPointer<QWidget>>(native);
    {
        const std::lock_guard lock(read_mutex);
        if (pending != PendingRead::Arguments) {
            // Cancelled while the form was being built: no one is waiting for it any more, so it is never shown and the
            // next read releases it.
            return;
        }
        arguments_widget = widget;
    }

    const std::weak_ptr<Lifetime> alive = lifetime;
    active->askModeless([this, alive](std::optional<CommandArguments> answer) {
        if (alive.expired()) {
            return;
        }
        if (answer.has_value()) {
            complete(PendingRead::Arguments, &Impl::arguments_result, std::move(*answer));
        }
        else {
            // Closing the form is a cancellation, the same event that releases a console read on Escape.
            static_cast<void>(cancelInteraction());
        }
    });
}

void VisualUserIO::Impl::close()
{
    {
        const std::lock_guard lock(read_mutex);
        closed = true;
    }

    cancelInteraction();

    if (pendingRead() != PendingRead::None) {
        // The resumed command started another read; close() already refused it, so reaching this point
        // means a read was still waiting while the owner went away.
        VN_LOGW("VisualUserIO destroyed while a user-input read was still pending: drain the command first");
    }
}

vn::async::Task<std::optional<String>> VisualUserIO::askStringAsync(const String& prompt)
{
    return d->read(Impl::PendingRead::String, Impl::ReadUi{ .prompt = prompt }, &Impl::string_result);
}

vn::async::Task<std::optional<int>> VisualUserIO::askIntAsync(const String& prompt)
{
    return d->read(Impl::PendingRead::Int, Impl::ReadUi{ .prompt = prompt }, &Impl::int_result);
}

vn::async::Task<std::optional<double>> VisualUserIO::askDoubleAsync(const String& prompt)
{
    return d->read(Impl::PendingRead::Double, Impl::ReadUi{ .prompt = prompt }, &Impl::double_result);
}

vn::async::Task<std::optional<math::Point3d>> VisualUserIO::askPoint3dAsync(const String& prompt)
{
    return d->read(Impl::PendingRead::Point, Impl::ReadUi{ .prompt = prompt }, &Impl::point_result);
}

namespace
{

/**
 * @brief The Qt name filter for a file read: the accepted patterns under a fixed caption, plus the always-available "every file" group. The panel hands this to
 *   the dialog as it stands.
 *
 * Takes the pieces instead of the options: the pattern normalization lives in UserIO, which a free function may not
 * reach into, so the caller (a member of this class) passes the result in.
 */
String pickerFilter(const std::vector<String>& patterns)
{
    if (patterns.empty()) {
        return {};
    }

    String joined;
    for (const String& pattern : patterns) {
        if (!joined.empty()) {
            joined += u8" ";
        }
        joined += pattern;
    }

    // The framework states the title: the read request says WHICH FORMATS (extensions), and naming the picker is the
    // picker's business (from the same source as the prompt text).
    return vn::appfw::translate("appfw", "Supported formats (") + joined + vn::appfw::translate("appfw", ");;All files (*)");
}

} // namespace

vn::async::Task<std::optional<std::filesystem::path>> VisualUserIO::askFileAsync(const String& prompt, const FileReadOptions& options)
{
    const String requirements = requirementSummary(options.extensions, /*multiple=*/false);

    Impl::ReadUi ui;
    // The picker follows the same rule the answer is checked by: a path that need not exist yet is a SAVE, so the
    // dialog asks for a name instead of an existing file.
    ui.action.kind    = options.require_existing ? ConsoleInputKind::File : ConsoleInputKind::SaveFile;
    ui.action.filter  = pickerFilter(filterPatterns(options));
    ui.action.tooltip = (options.require_existing ? vn::appfw::translate("appfw", "Choose a file…")
                                                  : vn::appfw::translate("appfw", "Save file…")) + requirements;
    ui.prompt         = promptWithRequirements(prompt, requirements);
    ui.initial_text   = String(options.suggested_path.u8string());
    ui.file_options   = options;

    return d->read(Impl::PendingRead::File, std::move(ui), &Impl::path_result);
}

vn::async::Task<std::optional<UserIO::PathList>> VisualUserIO::askFilesAsync(const String& prompt, const FileReadOptions& options)
{
    const String requirements = requirementSummary(options.extensions, /*multiple=*/true);

    Impl::ReadUi ui;
    ui.action.kind    = ConsoleInputKind::Files;
    ui.action.filter  = pickerFilter(filterPatterns(options));
    ui.action.tooltip = vn::appfw::translate("appfw", "Choose a file…") + requirements;
    ui.prompt         = promptWithRequirements(prompt, requirements);
    ui.initial_text   = String(options.suggested_path.u8string());
    ui.file_options   = options;

    return d->read(Impl::PendingRead::Files, std::move(ui), &Impl::paths_result);
}

vn::async::Task<std::optional<std::filesystem::path>> VisualUserIO::askDirectoryAsync(const String& prompt, const DirectoryReadOptions& options)
{
    const String requirements = requirementSummary({}, /*multiple=*/false);

    Impl::ReadUi ui;
    ui.action.kind    = ConsoleInputKind::Directory;
    ui.action.tooltip = vn::appfw::translate("appfw", "Choose a directory…") + requirements;
    ui.prompt         = promptWithRequirements(prompt, requirements);
    ui.initial_text   = String(options.suggested_path.u8string());
    ui.dir_options    = options;

    return d->read(Impl::PendingRead::Dir, std::move(ui), &Impl::path_result);
}

vn::async::Task<std::optional<UserIO::PathList>> VisualUserIO::askDirectoriesAsync(const String& prompt, const DirectoryReadOptions& options)
{
    const String requirements = requirementSummary({}, /*multiple=*/true);

    Impl::ReadUi ui;
    ui.action.kind    = ConsoleInputKind::Directories;
    ui.action.tooltip = vn::appfw::translate("appfw", "Choose a directory…") + requirements;
    ui.prompt         = promptWithRequirements(prompt, requirements);
    ui.initial_text   = String(options.suggested_path.u8string());
    ui.dir_options    = options;

    return d->read(Impl::PendingRead::Dirs, std::move(ui), &Impl::paths_result);
}

vn::async::Task<std::optional<vn::appfw::CommandArguments>>
VisualUserIO::readInputAsync(const String& command, const String& title, std::span<const vn::appfw::CommandParameterSet> sets)
{
    // The three-parameter form is the request form with an empty target: one collector, one code path, so the console
    // fallback and the visual form cannot drift.
    CommandInputRequest request;
    request.command = command;
    request.title   = title.empty() ? command : title;
    request.sets    = sets;
    co_return co_await readInputAsync(request);
}

vn::async::Task<std::optional<vn::appfw::CommandArguments>>
VisualUserIO::readInputAsync(const vn::appfw::CommandInputRequest& request)
{
    // The form is a widget, so it is SHOWN on the application thread - and that is the collector's answer to "how a
    // visual host asks", not a property of the caller's thread: readArguments() claims the one interaction slot, has
    // the show posted when this runs elsewhere, and resumes the caller with the answer. A host with no event loop can
    // show nothing and nobody could answer, so it refuses the read instead of waiting for an answer that cannot come;
    // the console's item-by-item prompts are the base seam's behaviour, not this host's.
    if (!MainThreadDispatcher::hasEventLoop()) {
        VN_LOGW("A command parameter collection was asked for with no event loop to show the form on; refusing it");
        co_return std::nullopt;
    }
    co_return co_await d->readArguments(request);
}

vn::async::DetachedTask VisualUserIO::Impl::reportCommandResult(Impl* self, std::vector<CommandOutput> declared,
                                                                vn::async::Task<CommandResult> task)
{
    const auto result = co_await std::move(task);

    // The console shows the SAME block the CLI prints (message, then every declared output by its
    // shape), in the panel's colours. This host's own chrome is the one sentence a script does not
    // need: a GUI must say that something failed, where a shell reads the exit code. The panel IS
    // the medium, so it states the width.
    const std::size_t columns =
        self->console != nullptr ? self->console->columns() : vn::appfw::detail::kDefaultTextColumns;
    String text = commandResultText(result, declared, columns);
    const ConsoleMessageType type = result.succeeded() ? ConsoleMessageType::Normal
                                  : result.status() == CommandStatus::NotApplicable ? ConsoleMessageType::Warning
                                                                                   : ConsoleMessageType::Error;
    if (text.empty()) {
        if (result.succeeded() || result.status() == CommandStatus::NotApplicable) {
            co_return;
        }
        text = vn::appfw::translate("appfw", "The command failed");
    }
    self->appendOnApplicationThread(text, type);
}

void VisualUserIO::Impl::onLineEntered(const String& text)
{
    // One snapshot of the slot decides what this line is: an answer to the pending read, or a command. A generated
    // form answers through its own widget, not this input line, so the line cannot be parsed as its answer. Dispatching
    // it anyway would start a command whose own read is then refused by this same slot - a failure three steps away
    // from the cause. Say so here instead, and let the user finish the form.
    const PendingRead kind = pendingRead();
    if (kind != PendingRead::None) {
        if (kind == PendingRead::Arguments) {
            appendOnApplicationThread(vn::appfw::translate("appfw", "Finish the parameter form before entering a command"),
                                      ConsoleMessageType::Warning);
            return;
        }
        parseAndComplete(kind, text);
        return;
    }

    // Enter on an empty prompt is not a command: the panel has already cleared the line, and
    // dispatching a blank line would report "the command \"\" is not registered".
    if (text.trimmed().empty()) {
        return;
    }

    if (owner->commandManager() && owner->commandManager()->runningCount() > 0) {
        appendOnApplicationThread(vn::appfw::translate("appfw", "A command is running, please wait"), ConsoleMessageType::Warning);
        return;
    }

    appendOnApplicationThread(text, ConsoleMessageType::Command);

    if (owner->commandManager()) {
        // Start the command asynchronously; a failure is written back once the command finishes.

        // The declaration is read BEFORE the run: it gives a shaped answer its headers, and it is the table the command
        // was started under. A plugin that unloads while the command runs must not change how its result is rendered.
        const std::vector<CommandOutput> declared =
            owner->commandManager()->commandOutputsForLine(text).value_or(std::vector<CommandOutput>{});

        // Named coroutine function, not an immediately invoked lambda: a coroutine lambda's closure
        // is a temporary destroyed at the end of this expression while the frame keeps only a
        // pointer to it (async_global.hpp's coroutine-lambda caveat).
        reportCommandResult(this, declared,
                            owner->commandManager()->executeCommandLineAsync(text, resolveCommandTarget(MainWindow::current())));
    }
}

void VisualUserIO::Impl::appendOnApplicationThread(const String& message, ConsoleMessageType type)
{
    if (!console) {
        return;
    }

    auto* panel = console;
    onConsolePanel(panel, [message, type](ConsolePanel* target) { target->append(type, message); });
}

void VisualUserIO::Impl::onEscape()
{
    if (cancelInteraction()) {
        return;
    }

    if (owner->commandManager() && owner->commandManager()->runningCount() > 0) {
        // Cancel the foreground command chain (the one the console just showed as
        // running). Chains pushed out of the foreground are only reachable through
        // cancelAll().
        owner->commandManager()->cancelCurrent();
    }
    else if (console) {
        console->clearInput();
    }
}

void VisualUserIO::Impl::parseAndComplete(PendingRead kind, const String& text)
{
    switch (kind) {
    case PendingRead::String: complete(kind, &Impl::string_result, text); break;

    case PendingRead::Int:
    {
        int value = 0;
        if (VisualUserIO::parseInt(text, value)) {
            complete(kind, &Impl::int_result, value);
        }
        else {
            reprompt(vn::appfw::translate("appfw", "Enter an integer"), {});
        }
        break;
    }

    case PendingRead::Double:
    {
        bool         ok    = false;
        const double value = text.trimmed().toDouble(&ok);
        if (ok && std::isfinite(value)) {
            complete(kind, &Impl::double_result, value);
        }
        else {
            reprompt(vn::appfw::translate("appfw", "Enter a number"), {});
        }
        break;
    }

    case PendingRead::Point:
    {
        const auto parts = text.split(u8',');
        if (parts.size() == 3) {
            bool   x_ok = false;
            bool   y_ok = false;
            bool   z_ok = false;
            double x    = parts[0].trimmed().toDouble(&x_ok);
            double y    = parts[1].trimmed().toDouble(&y_ok);
            double z    = parts[2].trimmed().toDouble(&z_ok);
            if (x_ok && y_ok && z_ok && std::isfinite(x) && std::isfinite(y) && std::isfinite(z)) {
                math::Point3d point;
                point.x = x;
                point.y = y;
                point.z = z;
                complete(kind, &Impl::point_result, point);
                break;
            }
        }
        reprompt(vn::appfw::translate("appfw", "Enter a point as x,y,z"), {});
        break;
    }

    case PendingRead::File:
    {
        const PathCheckResult check = checkPath(text, prompt_state->file_options);
        if (check.path) {
            complete(kind, &Impl::path_result, *check.path);
        }
        else {
            reprompt(check.message, text);
        }
        break;
    }

    case PendingRead::Files:
    {
        const PathLineCheckResult check = checkPathLine(text, prompt_state->file_options);
        if (check.paths) {
            complete(kind, &Impl::paths_result, *check.paths);
        }
        else {
            reprompt(check.message, text);
        }
        break;
    }

    case PendingRead::Dir:
    {
        const PathCheckResult check = checkPath(text, prompt_state->dir_options);
        if (check.path) {
            complete(kind, &Impl::path_result, *check.path);
        }
        else {
            reprompt(check.message, text);
        }
        break;
    }

    case PendingRead::Dirs:
    {
        const PathLineCheckResult check = checkPathLine(text, prompt_state->dir_options);
        if (check.paths) {
            complete(kind, &Impl::paths_result, *check.paths);
        }
        else {
            reprompt(check.message, text);
        }
        break;
    }

    case PendingRead::Arguments:
        // A parameter set is collected by the generated FORM, never by this line: onLineEntered() refuses an
        // `Arguments` read before calling here, and the widget answers through readArguments(). The case is stated
        // rather than defaulted so a new read kind cannot be added without deciding what its console answer is.
        break;

    case PendingRead::None: break;
    }
}

void VisualUserIO::Impl::reprompt(const String& message, const String& text)
{
    if (!console) {
        return;
    }

    auto*        panel  = console;
    const String prompt = prompt_state->prompt;
    onConsolePanel(panel, [message, prompt, text](ConsolePanel* target) {
        target->append(ConsoleMessageType::Error, message);
        target->beginInput(prompt, text);
    });
}

template <typename TValue>
void VisualUserIO::Impl::complete(PendingRead kind, std::optional<TValue> VisualUserIO::Impl::* slot, TValue value)
{
    {
        const std::lock_guard lock(read_mutex);
        if (pending != kind) {
            // The read that asked is gone (cancelled), or a different one already owns the slot: the
            // answer belongs to nobody.
            return;
        }
        this->*slot = std::move(value);
    }

    // Outside the lock: set() resumes the waiting coroutine on this thread, and that continuation takes
    // read_mutex again to take the answer.
    done.set();
}

bool VisualUserIO::Impl::cancelInteraction()
{
    {
        const std::lock_guard lock(read_mutex);
        if (pending == PendingRead::None) {
            return false;
        }
    }

    // Outside the lock, like complete(): the read resumes here and takes the (still empty) slot, which is
    // what turns a cancellation into std::nullopt.
    done.set();
    return true;
}

VN_APPFWGUI_NS_END
