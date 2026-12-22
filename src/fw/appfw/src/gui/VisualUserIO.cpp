#include <vine/appfw/gui/VisualUserIO.hpp>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <variant>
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
     * @brief What the read that is waiting accepts as its answer, one alternative per kind.
     *
     * @details
     * - One answer slot instead of one optional field per kind: the read's kind and its answer cannot be updated apart,
     *   and a new read kind adds an alternative here rather than another field and another template argument at every
     *   call site.
     * - std::monostate is the "nothing stored" alternative; a cancelled read leaves the slot empty anyway.
     */
    using ReadAnswer = std::variant<std::monostate,
                                    String,
                                    int,
                                    double,
                                    math::Point3d,
                                    std::filesystem::path,
                                    PathList,
                                    CommandArguments>;

    /**
     * @brief The result of checking the line a waiting read received.
     */
    struct ParsedAnswer {
        std::optional<ReadAnswer> answer;              ///< Set when the line was accepted; std::nullopt when refused.
        String                    refusal;             ///< Why the line was refused; empty when accepted.
        bool                      keeps_text{ false }; ///< True when a refusal leaves the typed line in the input.
    };

    /**
     * @brief Whether one read's queued prompt may still be put on screen.
     *
     * @details
     * - The prompt is shown by a call posted to the application thread, while the read may end before that call runs:
     *   an answer or a cancellation ends it on whatever thread resumed it. A call that runs afterwards would put the
     *   panel back into answering mode with no read waiting, and could overwrite the prompt of the read that started
     *   since.
     * - Shared between the read and the posted call, which is why it is a shared_ptr: the call may run after the read
     *   (and its I/O) is gone. `ReadSlot::release()` revokes it, so a stale call is a no-op.
     * - It is also the read's IDENTITY: an answer or a cancellation that arrives through a stored callback (a form's
     *   handler, a parsed line) names the ticket of the read that asked, so a callback that outlives its read cannot
     *   complete or cancel the read that took the slot since.
     */
    struct PromptTicket {
        std::atomic<bool> revoked{ false };
    };

    /**
     * @brief What a read shows and what the input line offers while it waits.
     *
     * Built by the askXxxAsync() entry points, because that is where the options live; the prompt text arrives already
     * woven with the requirements so the visual and the headless implementations show the same words. The slot owns a
     * copy from the moment the read is claimed, so a line answered before the queued prompt show runs is still parsed
     * against THIS read's options and re-prompted with THIS read's prompt.
     */
    struct ReadUi {
        ConsoleInputAction action;       ///< Picker the input line offers; kind == None for a plain read.
        String             prompt;       ///< Prompt text to show.
        String             initial_text; ///< Text to pre-fill the input line with (the caller's suggestion).
        /// Options a path read checks its answer against: FileReadOptions or DirectoryReadOptions for the path kinds,
        /// std::monostate for every other read.
        std::variant<std::monostate, FileReadOptions, DirectoryReadOptions> path_options{};
    };

    /**
     * @brief The single interaction slot: which read owns the user's attention, what it asks for, whether its prompt
     *   may be shown, and the answer it produced.
     *
     * @details
     * - One lock guards every field, so claiming the slot, storing an answer, taking it, revoking the prompt and
     *   releasing the slot are one protocol: a cancellation that races with an answer or with a starting read can
     *   neither lose the wakeup nor discard an answer that arrived first.
     * - `done` is armed by `claim()` and set OUTSIDE the lock: a waiter resumes on the setting thread and takes the
     *   lock again to take the answer.
     * - The slot is the single answer to "is a read waiting?": callers ask it instead of keeping a parallel flag, and
     *   `waiting()` hands kind, ticket and UI out as one snapshot, so the application-thread parser never reads a
     *   read's state apart from the read it belongs to.
     */
    struct ReadSlot {
        /**
         * @brief What releasing the slot hands back: which read ended and, when it presented a form, the widget
         *   whose close belongs to the end of that read.
         */
        struct Released {
            PendingRead                        kind{ PendingRead::None }; ///< The read that just ended.
            std::shared_ptr<QPointer<QWidget>> form_widget;               ///< Null for a read with no form.
        };

        /**
         * @brief The waiting read as one snapshot: which kind, its identity and what it asks for.
         */
        struct Waiting {
            PendingRead                   kind{ PendingRead::None }; ///< The read that is waiting, or None.
            std::shared_ptr<PromptTicket> ticket;                     ///< Identity of that read; null when kind == None.
            ReadUi                        ui{};                       ///< What that read asks for; meaningful when kind != None.
        };

        /**
         * @brief Claims the slot for one read; false (and a warning) when the I/O is closed or a read is waiting.
         *
         * @param kind    Read kind that will be parsed from the answer.
         * @param read_ui What the read shows and what its answer must satisfy; stored with the claim, because a line
         *                may be answered before the queued prompt show runs.
         * @return true when the slot now belongs to this read.
         */
        bool claim(PendingRead kind, const ReadUi& read_ui)
        {
            const std::lock_guard lock(mutex);
            if (closed) {
                VN_LOGW("A user-input read was started while the visual I/O is shutting down; refusing it");
                return false;
            }
            if (pending != PendingRead::None) {
                VN_LOGW("A user-input read is already waiting; refusing the new one");
                return false;
            }

            // Claiming, emptying, arming and issuing a fresh prompt ticket are one step: a cancel either arrives
            // before this read exists (and is meant for the previous one) or after it is claimable, and an answer that
            // a previous read left behind (a frame destroyed before it was resumed) cannot be mistaken for this one's.
            pending       = kind;
            ui            = read_ui;
            answer.reset();
            done.reset();
            prompt_ticket = std::make_shared<PromptTicket>();
            return true;
        }

        /**
         * @brief Releases the slot and revokes the read's prompt ticket; hands back what the read left for its end.
         *
         * @return Which read ended and its form widget handle (if any).
         */
        Released release() noexcept
        {
            const std::lock_guard lock(mutex);
            Released                    out;
            out.kind        = pending;
            out.form_widget = std::exchange(form_widget, nullptr);
            pending         = PendingRead::None;
            if (prompt_ticket != nullptr) {
                prompt_ticket->revoked.store(true);
                prompt_ticket.reset();
            }
            return out;
        }

        /**
         * @brief Returns the kind of read that is waiting, or None when the line is a command line.
         *
         * @return The waiting read's kind.
         */
        PendingRead pendingRead() const
        {
            // Taken under the lock so a reader cannot observe a slot that is being claimed or released.
            const std::lock_guard lock(mutex);
            return pending;
        }

        /**
         * @brief Returns the identity ticket of the read that owns the slot; non-null while a read is waiting.
         *
         * @return The waiting read's ticket.
         */
        std::shared_ptr<PromptTicket> ticket() const
        {
            const std::lock_guard lock(mutex);
            return prompt_ticket;
        }

        /**
         * @brief Returns the kind, ticket and UI of the read that owns the slot as one snapshot.
         *
         * @return The waiting read; kind == None when the line is a command line.
         */
        Waiting waiting() const
        {
            const std::lock_guard lock(mutex);
            return Waiting{ pending, prompt_ticket, ui };
        }

        /**
         * @brief Records the form widget a waiting form read owns, unless that read already ended.
         *
         * @param ticket Identity of the form read the widget belongs to.
         * @param widget Weak handle to the form's widget, closed on demand from the thread that cancels the read.
         * @return true when stored; false when the read is no longer waiting, so the form belongs to nobody.
         */
        bool setFormWidget(const std::shared_ptr<PromptTicket>& ticket, std::shared_ptr<QPointer<QWidget>> widget)
        {
            const std::lock_guard lock(mutex);
            if (prompt_ticket != ticket) {
                return false;
            }
            form_widget = std::move(widget);
            return true;
        }

        /**
         * @brief Records one answer and wakes the read that asked for it; an answer whose read is gone is dropped.
         *
         * @details
         * - The store happens under the lock, so a cancellation that races with the answer either lets the store
         *   land (the read then returns it) or has already ended the read - never both.
         * - An answer whose read is gone, or whose slot a different read already owns, belongs to nobody: handing it
         *   on would give another read a value it never asked for. The ticket is what tells the two reads apart - the
         *   kind alone would let a late answer intended for one read land in the next read of the same kind.
         *
         * @param ticket Identity of the read that asked; only its owner accepts the answer.
         * @param value  Answer to store.
         * @return true when the answer was stored; false when the read that asked is no longer the waiting one.
         */
        bool complete(const std::shared_ptr<PromptTicket>& ticket, ReadAnswer value)
        {
            {
                const std::lock_guard lock(mutex);
                if (ticket == nullptr || prompt_ticket != ticket) {
                    return false;
                }
                answer = std::move(value);
            }

            // Outside the lock: set() resumes the waiting coroutine on this thread, and that continuation takes
            // the lock again to take the answer.
            done.set();
            return true;
        }

        /**
         * @brief Wakes the read that is waiting so it takes the (still empty) slot and answers nullopt.
         *
         * @return true when a read was waiting, false when nothing was.
         */
        bool cancel()
        {
            {
                const std::lock_guard lock(mutex);
                if (pending == PendingRead::None) {
                    return false;
                }
            }

            // Outside the lock, like complete(): the read resumes here and takes the still-empty slot, which is what
            // turns a cancellation into std::nullopt.
            done.set();
            return true;
        }

        /**
         * @brief Cancels the read that owns the given ticket; a cancellation whose read is gone is dropped.
         *
         * @param ticket Identity of the read whose own form (or handler) reports the cancellation.
         * @return true when that read was still waiting and has been woken; false when it had already ended.
         */
        bool cancel(const std::shared_ptr<PromptTicket>& ticket)
        {
            {
                const std::lock_guard lock(mutex);
                if (ticket == nullptr || prompt_ticket != ticket) {
                    return false;
                }
            }
            done.set();
            return true;
        }

        /**
         * @brief Refuses every later claim; the owner's destructor calls this before it cancels.
         */
        void close()
        {
            const std::lock_guard lock(mutex);
            closed = true;
        }

        /**
         * @brief Waits for the waiting read to end and takes its answer; empty when the read was cancelled.
         *
         * @details
         * - Taken while this read still owns the slot (`release()` runs when the awaiting read returns) and emptied on
         *   the way out, so the value cannot be read twice; an empty slot at wake-up is the cancellation, which is why
         *   no separate "was it answered?" flag exists.
         *
         * @return The answer, or std::nullopt when the read was cancelled.
         */
        vn::async::Task<std::optional<ReadAnswer>> wait()
        {
            co_await done;
            const std::lock_guard lock(mutex);
            co_return std::exchange(answer, std::nullopt);
        }

        mutable std::mutex                 mutex;         ///< Guards every field below.
        PendingRead                        pending{ PendingRead::None }; ///< The read that is waiting, or None.
        bool                               closed{ false };             ///< True once the owner is being destroyed.
        ReadUi                             ui{};                      ///< What the waiting read asks for.
        std::optional<ReadAnswer>          answer;                     ///< Answer of the waiting read until taken.
        vn::async::AsyncManualResetEvent   done;                       ///< Released by an answer or a cancellation.
        std::shared_ptr<PromptTicket>      prompt_ticket;              ///< Identity of the waiting read; null when none.
        std::shared_ptr<QPointer<QWidget>> form_widget;                ///< Widget handle of the waiting form read, if any.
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
    void setCommandManager(rptr<vn::appfw::CommandManager> manager);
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
     * @brief Runs fn with the bound panel on the application thread, or does nothing while unbound or once it is gone.
     *
     * @details
     * - The one path every console touch goes through: the panel is a QWidget while the I/O entries may be called from
     *   any thread, so the call is marshalled, and a panel destroyed before the posted call runs turns it into a no-op
     *   (`onConsolePanel`).
     *
     * @param fn Callable taking the ConsolePanel to touch; copied into the posted call.
     */
    template <typename TFn>
    void postToConsole(TFn&& fn)
    {
        // One snapshot of the bound panel: the binding may change on the application thread while this thread posts.
        ConsolePanel* panel = console.load();
        if (panel == nullptr) {
            return;
        }
        onConsolePanel(panel, std::forward<TFn>(fn));
    }

    /**
     * @brief Releases the interaction slot, revokes the read's prompt ticket and takes down what the read showed.
     */
    void endRead() noexcept;

    /**
     * @brief Shows the prompt and the picker of one read on the application thread.
     *
     * @details
     * - Requires the slot to be claimed by this read (read() and the form path claim it before calling), so the
     *   ticket it reads is the one that claim issued.
     * - A posted show checks the ticket when it runs: the read may already have ended, and a prompt shown after that
     *   would leave the line answering with nobody waiting.
     *
     * @param ui What the read shows; copied into the posted call, so it may be a temporary.
     */
    void showPrompt(const ReadUi& ui);

    /**
     * @brief Builds the prompt and picker of one path read: the shape every file and directory read shares.
     *
     * @details
     * - The prompt and tooltip arrive final: the caller weaves the requirement summary in, because that is where the
     *   options live (the summary is a protected UserIO helper the Impl cannot reach).
     *
     * @param kind    Picker the line offers.
     * @param prompt  Prompt text to show.
     * @param filter  Picker name filter; empty for a directory read.
     * @param tooltip Picker tooltip and accessible name.
     * @param options What the read accepts: its suggested_path pre-fills the line and the options check the answer.
     * @return The read's UI.
     */
    template <typename TOptions>
    static ReadUi pathReadUi(ConsoleInputKind kind, const String& prompt, const String& filter, const String& tooltip,
                             const TOptions& options)
    {
        ReadUi ui;
        ui.action.kind    = kind;
        ui.action.filter  = filter;
        ui.action.tooltip = tooltip;
        ui.prompt         = prompt;
        ui.initial_text   = String(options.suggested_path.u8string());
        ui.path_options   = options;
        return ui;
    }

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
     * - The answer slot itself is the result: an empty slot at wake-up is the cancellation, which is why no
     *   separate "was it answered?" flag exists.
     *
     * @param kind Read kind, used by the console side to parse the line it hands back.
     * @param ui   What the read shows; owned by the returned task, so it outlives every suspension.
     * @return The answer, or std::nullopt when the read was cancelled.
     */
    template <typename TValue>
    vn::async::Task<std::optional<TValue>> read(PendingRead kind, ReadUi ui);

    /**
     * @brief Checks the line a waiting read received and builds its answer.
     *
     * @details
     * - Pure parsing: it reports the answer or the refusal (and whether the line should stay in the input), and the
     *   caller decides what to do with it. A parameter set is collected by the form, never by this line.
     *
     * @param kind Read kind that is waiting.
     * @param ui   What that read asks for; carries the options the answer is checked against.
     * @param text Line the user submitted.
     * @return The accepted answer or the refusal text.
     */
    ParsedAnswer parseAnswer(PendingRead kind, const ReadUi& ui, const String& text) const;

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
     * @param ticket  Identity of the read the form answers; a queued show whose read already ended is skipped.
     * @param command Canonical command name the request names; the form table is keyed by it.
     * @param title   Title the form shows.
     * @param sets    What to ask; owned by the local copy the form may keep.
     * @param target  The dispatch target a product form may read.
     */
    void showArgumentsFormNow(const std::shared_ptr<PromptTicket>& ticket, const String& command, const String& title,
                              std::vector<CommandParameterSet> sets, CommandTarget target);

    /**
     * @brief Refuses every later read and releases the one that is waiting; called by the destructor.
     */
    void close();

    void onLineEntered(const String& text);
    void onEscape();

    /**
     * @brief Runs one command line to completion and writes its outcome to the console.
     *
     * @details
     * - A named coroutine function, not an immediately invoked capturing lambda: a lambda's captures are members of
     *   the closure object, which a temporary destroys at the end of the full expression while this detached run is
     *   still suspended at its first co_await (the coroutine-lambda caveat in async_global.hpp). A parameter is copied
     *   into the coroutine frame and lives as long as the run.
     *
     * @param self     The I/O state; borrowed, outlived by the command manager's drain of the run.
     * @param declared The declaration the line was started under; the table that gives shaped outputs their headers.
     * @param task     The command execution to await.
     * @note The result is rendered on the application thread, inside the posted call: that is where the panel (and the
     *       display width it reports) lives, and the command may have finished on a worker thread.
     */
    static vn::async::DetachedTask reportCommandResult(Impl* self, std::vector<CommandOutput> declared,
                                                       vn::async::Task<CommandResult> task);

    /**
     * @brief Shows why an answer was refused and asks again.
     *
     * @param prompt  Prompt text of the read being answered, as the slot's snapshot recorded it.
     * @param message Refusal text.
     * @param text    What the user typed, put back into the input line; empty clears it - a single value
     *                starts over, while a read of several paths keeps the entries that were fine.
     */
    void reprompt(const String& prompt, const String& message, const String& text);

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

    /// The I/O this state belongs to: the command manager and the number parser are its API.
    VisualUserIO* owner{ nullptr };

    /// The one interaction slot: the waiting read, its prompt ticket, its answer and its form-widget handle.
    ReadSlot slot;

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

    /// The host's table of product-supplied forms (GuiApplication owns it); borrowed, null until bound. Read only while
    /// a form is resolved, on the application thread.
    CommandInputFormRegistry* form_registry{ nullptr };

    /// The bound panel: written on the application thread by setConsolePanel() and read by any thread that posts
    /// output to it, so the pointer is atomic; a reader takes one snapshot and guards it with the panel's lifetime.
    std::atomic<ConsolePanel*> console{ nullptr };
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
    if (this->console.load() != nullptr) {
        // Drop the handlers of the panel being left behind: binding a panel twice
        // would otherwise run every entered line through onLineEntered() twice, and
        // an idle line would start its command twice.
        line_handler.disconnect();
        escape_handler.disconnect();
    }

    // The question was asked on the panel that is being replaced, so it cannot be answered any more: withdraw it and
    // let the command see nullopt, which it can act on - re-showing the prompt would mean retaining the whole request
    // and replaying it on a panel that may itself be on its way out. Unbinding is the same situation, so one path.
    if (slot.cancel()) {
        VN_LOGW("The console panel changed while a user-input read was waiting; releasing the read");
    }

    this->console.store(console);
    if (console == nullptr) {
        return;
    }
    line_handler   = console->line_entered.connect([this](const String& text) { onLineEntered(text); });
    escape_handler = console->escape_pressed.connect([this] { onEscape(); });
    refreshCompletion();
}

void VisualUserIO::setCommandManager(rptr<vn::appfw::CommandManager> manager)
{
    d->setCommandManager(manager);
}

void VisualUserIO::Impl::setCommandManager(rptr<vn::appfw::CommandManager> manager)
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
    if (console.load() == nullptr || !owner->commandManager()) {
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

    postToConsole([entries = std::move(entries)](ConsolePanel* target) { target->setCommandEntries(entries); });
}

void VisualUserIO::putString(const String& str)
{
    d->putString(str);
}

void VisualUserIO::Impl::putString(const String& str)
{
    // Commands print from whatever thread they resumed on, so the panel write is
    // marshalled: the panel is a QWidget and only the application thread may touch
    // it. Calling this from any thread is therefore safe.
    postToConsole([str](ConsolePanel* target) { target->append(ConsoleMessageType::Normal, str); });
}

void VisualUserIO::clear()
{
    d->clear();
}

void VisualUserIO::Impl::clear()
{
    postToConsole([](ConsolePanel* target) { target->clear(); });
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
    static_cast<void>(slot.cancel());
}

bool VisualUserIO::hasPendingInput() const
{
    // `d` is created by the constructor and lives as long as this object, so the slot is always askable.
    return d->slot.pendingRead() != Impl::PendingRead::None;
}

void VisualUserIO::Impl::endRead() noexcept
{
    const ReadSlot::Released finished = slot.release();

    // The prompt belongs to the read that asked for it: ending it here returns the line to command entry and drops the
    // picker, so neither the button nor an answer left behind can outlive its prompt. Reads end on the thread that
    // completed them - for a console read that is the application thread, where this call runs inline - so this cannot
    // overtake the next read's own setup.
    postToConsole([](ConsolePanel* target) { target->endInput(); });

    // A form has no console prompt to take down: dismiss it here instead. Cancellation may come from any thread, so the
    // widget is only touched on the application thread; the QPointer turns a form already destroyed by its owner into a
    // no-op. release() took the handle, which also drops the read's reference to the form.
    const auto form_widget = finished.form_widget;
    if (finished.kind == PendingRead::Arguments && form_widget != nullptr) {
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
    // The posted call only displays what the slot already owns: the waiting read's UI travels with the claim, so the
    // answer parse and the re-prompt read it from the slot instead of from state this call would have to write.
    const std::shared_ptr<PromptTicket> ticket = slot.ticket();
    postToConsole([ui, ticket](ConsolePanel* target) {
        if (ticket->revoked.load()) {
            // The read ended while this call was queued: showing its prompt now would leave the line answering with
            // nobody waiting, and could overwrite the prompt of a read that started since.
            return;
        }
        target->setInputAction(ui.action);
        target->beginInput(ui.prompt, ui.initial_text);
    });
}

template <typename TValue>
vn::async::Task<std::optional<TValue>> VisualUserIO::Impl::read(PendingRead kind, ReadUi ui)
{
    if (!slot.claim(kind, ui)) {
        co_return std::nullopt;
    }
    const ReadScope scope{ this }; // frees the interaction slot however this ends

    showPrompt(ui);

    // wait() takes the answer while this read still owns the slot (release() runs when this returns), and an
    // empty slot is exactly "the read was cancelled".
    std::optional<ReadAnswer> stored = co_await slot.wait();
    if (!stored) {
        co_return std::nullopt;
    }
    co_return std::get<TValue>(std::move(*stored));
}

vn::async::Task<std::optional<CommandArguments>>
VisualUserIO::Impl::readArguments(const CommandInputRequest& request)
{
    // A form read shows no line prompt: its UI stays the empty default and the form is built on the application
    // thread; the claim still issues the ticket that identifies this read to the form's answer handler.
    if (!slot.claim(PendingRead::Arguments, ReadUi{})) {
        co_return std::nullopt;
    }
    const ReadScope scope{ this }; // releases the slot and dismisses the form however this ends

    // A show that could not be queued is answered here, not swallowed: the caller must not wait for a form nobody can
    // present (the scope releases the slot on the way out).
    if (!showArgumentsForm(request)) {
        VN_LOGW("A command parameter form could not be posted to the application thread; answering the read as cancelled");
        co_return std::nullopt;
    }

    std::optional<ReadAnswer> stored = co_await slot.wait();
    if (!stored) {
        co_return std::nullopt;
    }
    co_return std::get<CommandArguments>(std::move(*stored));
}

bool VisualUserIO::Impl::showArgumentsForm(const CommandInputRequest& request)
{
    // Copy what the posted call needs before anything can suspend: the request borrows its declaration, and the caller
    // is not required to keep it alive across the queue.
    std::vector<CommandParameterSet> sets(request.sets.begin(), request.sets.end());
    // The read claimed the slot before asking, so its identity is the ticket the show carries: a queued show that runs
    // after the read ended finds the ticket gone and skips itself instead of building a form for the next read.
    const std::shared_ptr<PromptTicket> ticket = slot.ticket();
    if (MainThreadDispatcher::isMainThread() && MainThreadDispatcher::hasEventLoop()) {
        showArgumentsFormNow(ticket, request.command, request.title, std::move(sets), request.target);
        return true;
    }

    // The lifetime token stops a queued show from touching this object after the I/O went away. readInputAsync()
    // normally takes the inline path, but the guard keeps the seam honest. A false answer means the loop stopped between
    // that check and this post: nobody can present the form, so the caller is answered as cancelled rather than left
    // waiting for a dialog that cannot appear.
    const std::weak_ptr<Lifetime> alive = lifetime;
    return MainThreadDispatcher::postToMainThread([this, alive, ticket, command = request.command, title = request.title,
                                                   sets = std::move(sets), target = request.target]() mutable {
        if (!alive.expired()) {
            showArgumentsFormNow(ticket, command, title, std::move(sets), target);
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

void VisualUserIO::Impl::showArgumentsFormNow(const std::shared_ptr<PromptTicket>& ticket, const String& command,
                                              const String& title, std::vector<CommandParameterSet> sets, CommandTarget target)
{
    // A show that was queued from another thread may arrive after its read was cancelled (or even after a newer read
    // took the slot): then there is nothing to ask, so nothing is built and the form the previous read left behind is
    // released by the next read, not by this call.
    const ReadSlot::Waiting waiting = slot.waiting();
    if (waiting.kind != PendingRead::Arguments || waiting.ticket != ticket) {
        return;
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
            static_cast<void>(slot.complete(ticket, ReadAnswer{ CommandArguments{} }));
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
    // and the shutdown then cancels this read and releases the form (cancelPendingInput()). Without the attribute a
    // parentless form (no current window) would keep the process alive after its window is gone.
    if (native != nullptr) {
        native->setAttribute(Qt::WA_QuitOnClose, false);
    }
    arguments_form_alive = native;

    auto widget = std::make_shared<QPointer<QWidget>>(native);
    if (!slot.setFormWidget(ticket, widget)) {
        // Cancelled while the form was being built: no one is waiting for it any more, so it is never shown and the
        // next read releases it.
        return;
    }

    const std::weak_ptr<Lifetime> alive = lifetime;
    active->askModeless([this, alive, ticket](std::optional<CommandArguments> answer) {
        if (alive.expired()) {
            return;
        }
        if (answer.has_value()) {
            static_cast<void>(slot.complete(ticket, ReadAnswer{ std::move(*answer) }));
        }
        else {
            // Closing the form is a cancellation, the same event that releases a console read on Escape. The ticket
            // makes it this form's cancellation: a form the read already let go of cannot cancel the next read.
            static_cast<void>(slot.cancel(ticket));
        }
    });
}

void VisualUserIO::Impl::close()
{
    slot.close();
    slot.cancel();

    if (slot.pendingRead() != PendingRead::None) {
        // The resumed command started another read; close() already refused it, so reaching this point
        // means a read was still waiting while the owner went away.
        VN_LOGW("VisualUserIO destroyed while a user-input read was still pending: drain the command first");
    }
}

vn::async::Task<std::optional<String>> VisualUserIO::askStringAsync(const String& prompt)
{
    return d->read<String>(Impl::PendingRead::String, Impl::ReadUi{ .prompt = prompt });
}

vn::async::Task<std::optional<int>> VisualUserIO::askIntAsync(const String& prompt)
{
    return d->read<int>(Impl::PendingRead::Int, Impl::ReadUi{ .prompt = prompt });
}

vn::async::Task<std::optional<double>> VisualUserIO::askDoubleAsync(const String& prompt)
{
    return d->read<double>(Impl::PendingRead::Double, Impl::ReadUi{ .prompt = prompt });
}

vn::async::Task<std::optional<math::Point3d>> VisualUserIO::askPoint3dAsync(const String& prompt)
{
    return d->read<math::Point3d>(Impl::PendingRead::Point, Impl::ReadUi{ .prompt = prompt });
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

String pickerFilterFromGroups(const std::vector<String>& groups)
{
    if (groups.empty()) {
        return {};
    }

    String joined;
    for (const String& group : groups) {
        if (!joined.empty()) {
            joined += u8";;";
        }
        joined += group;
    }
    return joined + vn::appfw::translate("appfw", ";;All files (*)");
}

} // namespace

String VisualUserIO::pickerFilterText(const FileReadOptions& options)
{
    if (options.filters.empty()) {
        return pickerFilter(filterPatterns(options));
    }

    std::vector<String> groups;
    groups.reserve(options.filters.size());
    for (const FileFilter& filter : options.filters) {
        const String group = filterGroupText(filter);
        if (!group.empty()) {
            groups.push_back(group);
        }
    }
    return pickerFilterFromGroups(groups);
}

vn::async::Task<std::optional<std::filesystem::path>> VisualUserIO::askFileAsync(const String& prompt, const FileReadOptions& options)
{
    const std::vector<String> accepted     = acceptedExtensions(options.filters, options.extensions);
    const String              requirements = requirementSummary(accepted, /*multiple=*/false);

    // The picker follows the same rule the answer is checked by: a path that need not exist yet is a SAVE, so the
    // dialog asks for a name instead of an existing file.
    const ConsoleInputKind kind    = options.require_existing ? ConsoleInputKind::File : ConsoleInputKind::SaveFile;
    const String           tooltip = (options.require_existing ? vn::appfw::translate("appfw", "Choose a file…")
                                                               : vn::appfw::translate("appfw", "Save file…")) + requirements;

    return d->read<std::filesystem::path>(
      Impl::PendingRead::File,
      Impl::pathReadUi(kind, promptWithRequirements(prompt, requirements), pickerFilterText(options), tooltip, options));
}

vn::async::Task<std::optional<UserIO::PathList>> VisualUserIO::askFilesAsync(const String& prompt, const FileReadOptions& options)
{
    const std::vector<String> accepted     = acceptedExtensions(options.filters, options.extensions);
    const String              requirements = requirementSummary(accepted, /*multiple=*/true);

    return d->read<PathList>(Impl::PendingRead::Files,
                             Impl::pathReadUi(ConsoleInputKind::Files, promptWithRequirements(prompt, requirements),
                                              pickerFilterText(options),
                                              vn::appfw::translate("appfw", "Choose a file…") + requirements, options));
}

vn::async::Task<std::optional<std::filesystem::path>> VisualUserIO::askDirectoryAsync(const String& prompt, const DirectoryReadOptions& options)
{
    const String requirements = requirementSummary({}, /*multiple=*/false);

    return d->read<std::filesystem::path>(
      Impl::PendingRead::Dir,
      Impl::pathReadUi(ConsoleInputKind::Directory, promptWithRequirements(prompt, requirements), String{},
                       vn::appfw::translate("appfw", "Choose a directory…") + requirements, options));
}

vn::async::Task<std::optional<UserIO::PathList>> VisualUserIO::askDirectoriesAsync(const String& prompt, const DirectoryReadOptions& options)
{
    const String requirements = requirementSummary({}, /*multiple=*/true);

    return d->read<PathList>(Impl::PendingRead::Dirs,
                             Impl::pathReadUi(ConsoleInputKind::Directories, promptWithRequirements(prompt, requirements),
                                              String{}, vn::appfw::translate("appfw", "Choose a directory…") + requirements,
                                              options));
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

void VisualUserIO::Impl::onLineEntered(const String& text)
{
    // One snapshot of the slot decides what this line is: an answer to the pending read, or a command. A generated
    // form answers through its own widget, not this input line, so the line cannot be parsed as its answer. Dispatching
    // it anyway would start a command whose own read is then refused by this same slot - a failure three steps away
    // from the cause. Say so here instead, and let the user finish the form.
    const ReadSlot::Waiting waiting = slot.waiting();
    if (waiting.kind != PendingRead::None) {
        if (waiting.kind == PendingRead::Arguments) {
            appendOnApplicationThread(vn::appfw::translate("appfw", "Finish the parameter form before entering a command"),
                                      ConsoleMessageType::Warning);
            return;
        }
        ParsedAnswer parsed = parseAnswer(waiting.kind, waiting.ui, text);
        if (parsed.answer) {
            static_cast<void>(slot.complete(waiting.ticket, std::move(*parsed.answer)));
        }
        else {
            reprompt(waiting.ui.prompt, parsed.refusal, parsed.keeps_text ? text : String{});
        }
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

vn::async::DetachedTask VisualUserIO::Impl::reportCommandResult(Impl* self, std::vector<CommandOutput> declared,
                                                                 vn::async::Task<CommandResult> task)
{
    auto result = co_await std::move(task);

    // The console shows the SAME block the CLI prints (message, then every declared output by its shape), in the
    // panel's colours. This host's own chrome is the one sentence a script does not need: a GUI must say that
    // something failed, where a shell reads the exit code. The panel IS the medium, so it states the width - and the
    // whole render happens inside the posted call, on the application thread the panel (its font and viewport) belongs
    // to: this coroutine may have resumed on a worker thread.
    self->postToConsole([declared = std::move(declared), result = std::move(result)](ConsolePanel* target) {
        String text = commandResultText(result, declared, target->columns());
        const ConsoleMessageType type = result.succeeded() ? ConsoleMessageType::Normal
                                      : result.status() == CommandStatus::NotApplicable ? ConsoleMessageType::Warning
                                                                                        : ConsoleMessageType::Error;
        if (text.empty()) {
            if (result.succeeded() || result.status() == CommandStatus::NotApplicable) {
                return;
            }
            text = vn::appfw::translate("appfw", "The command failed");
        }
        target->append(type, text);
    });
}

void VisualUserIO::Impl::appendOnApplicationThread(const String& message, ConsoleMessageType type)
{
    postToConsole([message, type](ConsolePanel* target) { target->append(type, message); });
}

void VisualUserIO::Impl::onEscape()
{
    if (slot.cancel()) {
        return;
    }

    if (owner->commandManager() && owner->commandManager()->runningCount() > 0) {
        // Cancel the foreground command chain (the one the console just showed as
        // running). Chains pushed out of the foreground are only reachable through
        // cancelAll().
        owner->commandManager()->cancelCurrent();
    }
    else if (ConsolePanel* const panel = console.load()) {
        panel->clearInput();
    }
}

VisualUserIO::Impl::ParsedAnswer VisualUserIO::Impl::parseAnswer(PendingRead kind, const ReadUi& ui, const String& text) const
{
    switch (kind) {
    case PendingRead::String: return ParsedAnswer{ ReadAnswer{ text }, {}, false };

    case PendingRead::Int:
    {
        int value = 0;
        if (VisualUserIO::parseInt(text, value)) {
            return ParsedAnswer{ ReadAnswer{ value }, {}, false };
        }
        return ParsedAnswer{ std::nullopt, vn::appfw::translate("appfw", "Enter an integer"), false };
    }

    case PendingRead::Double:
    {
        double value = 0.0;
        if (VisualUserIO::parseDouble(text, value)) {
            return ParsedAnswer{ ReadAnswer{ value }, {}, false };
        }
        return ParsedAnswer{ std::nullopt, vn::appfw::translate("appfw", "Enter a number"), false };
    }

    case PendingRead::Point:
    {
        math::Point3d point;
        if (VisualUserIO::parsePoint3d(text, point)) {
            return ParsedAnswer{ ReadAnswer{ point }, {}, false };
        }
        return ParsedAnswer{ std::nullopt, vn::appfw::translate("appfw", "Enter a point as x,y,z"), false };
    }

    case PendingRead::File:
    {
        const PathCheckResult check = checkPath(text, std::get<FileReadOptions>(ui.path_options));
        if (check.path) {
            return ParsedAnswer{ ReadAnswer{ *check.path }, {}, false };
        }
        return ParsedAnswer{ std::nullopt, check.message, true };
    }

    case PendingRead::Files:
    {
        const PathLineCheckResult check = checkPathLine(text, std::get<FileReadOptions>(ui.path_options));
        if (check.paths) {
            return ParsedAnswer{ ReadAnswer{ *check.paths }, {}, false };
        }
        return ParsedAnswer{ std::nullopt, check.message, true };
    }

    case PendingRead::Dir:
    {
        const PathCheckResult check = checkPath(text, std::get<DirectoryReadOptions>(ui.path_options));
        if (check.path) {
            return ParsedAnswer{ ReadAnswer{ *check.path }, {}, false };
        }
        return ParsedAnswer{ std::nullopt, check.message, true };
    }

    case PendingRead::Dirs:
    {
        const PathLineCheckResult check = checkPathLine(text, std::get<DirectoryReadOptions>(ui.path_options));
        if (check.paths) {
            return ParsedAnswer{ ReadAnswer{ *check.paths }, {}, false };
        }
        return ParsedAnswer{ std::nullopt, check.message, true };
    }

    case PendingRead::Arguments:
        // A parameter set is collected by the generated FORM, never by this line: onLineEntered() refuses an
        // `Arguments` read before calling here, and the widget answers through readArguments(). The case is stated
        // rather than defaulted so a new read kind cannot be added without deciding what its console answer is.
        break;

    case PendingRead::None: break;
    }
    return ParsedAnswer{ std::nullopt, {}, false };
}

void VisualUserIO::Impl::reprompt(const String& prompt, const String& message, const String& text)
{
    postToConsole([message, prompt, text](ConsolePanel* target) {
        target->append(ConsoleMessageType::Error, message);
        target->beginInput(prompt, text);
    });
}

VN_APPFWGUI_NS_END
