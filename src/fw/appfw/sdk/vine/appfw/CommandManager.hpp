#pragma once

#include "appfw_global.hpp"

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include <vine/Events.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandOutputSerializer.hpp>
#include <vine/raw_ptr.hpp>

VN_APPFW_NS_BEGIN

class Application;
class ProgressHost;

/**
 * @brief Event arguments fired when a command starts executing.
 *
 * Carries the command that is about to run.
 */
class VN_APPFW_API CommandExecutingEventArgs : public EventArgs {
    VN_OBJECT_META_DECL

  public:
    /**
     * @brief Constructs the notification for a command that is about to run.
     *
     * @param command   Command that is about to execute; must outlive the notification.
     * @param arguments Arguments the execution carries; copied into the notification.
     */
    explicit CommandExecutingEventArgs(Command* command, const CommandArguments& arguments);

  public:
    /**
     * @brief Returns the command that is about to execute.
     *
     * @return The command; valid only during the notification.
     */
    raw_ptr<Command> command() const;

    /**
     * @brief Returns the arguments the execution carries.
     *
     * @return The argument snapshot owned by the notification.
     */
    const CommandArguments& arguments() const;

  private:
    Command* command_;

    /// Copied, not referenced: a handler may keep it after the notification returns.
    CommandArguments arguments_;
};

/**
 * @brief Event arguments fired when a command finishes executing.
 *
 * Carries the command that ran and its execution result. The notification is
 * synchronous, so Handlers may inspect the command while they run; the
 * originating command is destroyed as soon as the outer execution returns, so
 * a handler must not retain the pointer. The result is referenced, not copied
 * (its payload - data() and the declared outputs - may be expensive to
 * duplicate), and stays valid for the whole notification only.
 */
class VN_APPFW_API CommandExecutedEventArgs : public EventArgs {
    VN_OBJECT_META_DECL

  public:
    /**
     * @brief Constructs the notification for a finished execution.
     *
     * @param command   Command that ran; must outlive the notification.
     * @param result    Execution outcome; referenced, not copied, and valid for the notification only.
     * @param arguments Arguments the execution carried; copied into the notification.
     */
    explicit CommandExecutedEventArgs(Command* command, const CommandResult& result, const CommandArguments& arguments);

  public:
    /**
     * @brief Returns the command that finished executing.
     *
     * @return The command; valid only during the notification.
     */
    raw_ptr<Command> command() const;

    /**
     * @brief Returns the execution result.
     *
     * @return The result; valid only during the notification.
     */
    const CommandResult& result() const;

    /**
     * @brief Returns the arguments the execution carried.
     *
     * @return The argument snapshot owned by the notification.
     */
    const CommandArguments& arguments() const;

  private:
    Command* command_;

    /// Result owned by the manager for the duration of the notification.
    const CommandResult* result_;

    /// Copied, so a handler pairing executing/executed sees the same arguments both times.
    CommandArguments arguments_;
};

/**
 * @brief Metadata of one registered command used for listing.
 */
struct CommandInfo {
    /// Canonical command name.
    String name;

    /// Group the command belongs to (may be empty).
    String group;

    /// Short human-readable description (may be empty).
    String description;

    /// Aliases resolving to this command.
    std::vector<String> aliases;

    /// Name of the plugin that registered this command; empty for host commands.
    String owner;

    /// false while the user disabled the command: it stays registered and listed,
    /// but it cannot be executed until it is enabled again.
    bool enabled = true;

    /// Effective availability requirements cached at registration (flags merged): the listing and the item's
    /// enabled state read this instead of instantiating the command.
    CommandRequirements requirements;
    /// Declared parameter sets cached at registration (empty when the command declares none).
    ///
    /// The dispatcher reads this to validate an invocation, and listing/help/completion read it
    /// without instantiating the command; it is immutable for the process lifetime.
    std::vector<CommandParameterSet> parameter_sets;

    /// Declared results cached at registration (empty when the command declares none).
    ///
    /// The listing and the machine-readable result renderer name an output's kind from here; it is the
    /// declaration fact Command::outputs() states, with the same lifetime as the parameter sets.
    std::vector<CommandOutput> outputs;
};

/**
 * @brief Metadata of one registered output format, as the listings report it.
 *
 * @details
 * - The row is read from the registered serializer (its description) and from the manager's owner tag, so a listing
 *   never instantiates a command and never keeps a borrowed serializer.
 */
struct CommandOutputSerializerInfo {
    /// Name `--format` and the configuration state select.
    String name;

    /// Name of the plugin that registered the format; empty for the framework's built-ins.
    String owner;

    /// The serializer's one-line description.
    String description;
};

/**
 * @brief One past execution, as recorded by the execution history.
 *
 * The history stores what ran by value, never a pointer: a command instance is
 * destroyed as soon as its execution returns, so a retained pointer would
 * dangle. Metadata of the command type itself is available through
 * CommandInfo / commandInfos().
 */
struct CommandHistoryEntry {
    /// Name reported by the command that ran.
    String name;

    /// Arguments the execution carried, in canonical form (CommandArguments::toString()).
    ///
    /// Empty for an execution that ran without arguments. Together with the name this is the
    /// replayable invocation: tokenizeCommandLine(args_record) reproduces the tokens the command saw.
    String args_record;

    /// Meta class of the command that ran.
    TypeId command_class = nullptr;

    /// Outcome of the execution.
    ///
    /// The payload is not retained, so data() and the declared outputs of a recorded result are
    /// always empty: the payload of the run itself was handed to the caller of the entry point that
    /// started it.
    CommandResult result{ CommandStatus::Success };
};

/**
 * @brief Shows one programmatic command run's answer to the user, when it is not a success.
 *
 * @details
 * - THE ONE PRESENTATION OF A COMMAND OUTCOME, beside `presentCloseRefusal()` for a close: a fire-and-forget
 *   dispatch (`executeDetached()`) and a caller that awaits `executeCommandAsync()` and shows the answer itself
 *   (a plugin running a sequence of commands at boot) reach the user through the same rule (`G1`, `G6`).
 * - What is shown: `Failed` and `InvalidArguments` carry the command's own sentence, with "The command failed" when
 *   it wrote none; `NotApplicable` is an explanation, not a fault, so it passes the command's sentence on and says
 *   nothing when there is none; `Cancelled` is silent - the person who asked for the stop needs no explanation;
 *   `Success` shows nothing.
 * - A message is handed to `Application::mainThreadDispatcher()`, so a run that finished on a worker thread reaches
 *   a widget-owning UserIO on the application thread; with no application, or no UserIO, nothing is shown.
 * - Every `CommandStatus` has a stated presentation here, so a status added later cannot fall into the failure
 *   sentence by default.
 *
 * @param result The run's answer; an empty message is not shown.
 */
VN_APPFW_API void presentCommandResult(const CommandResult& result);

/**
 * @brief Single entry point for running and managing Commands.
 *
 * The CommandManager owns the command execution chains (each chain carries its
 * own call stack and cancellation source), routes nested command execution,
 * enforces exclusive rules, records the execution history of the commands that
 * ran, and registers commands so they can be started by name.
 * Undo/Redo is snapshot-based and owned by the document layer; the manager only
 * notifies the document to snapshot its state before an Undoable command runs.
 * Commands must not start other commands as top-level entries; they run children
 * through CommandExecutionContext::executeChild().
 */
class VN_APPFW_API CommandManager {
  public:
    /**
     * @brief Returns the bounded wait for a taken-over chain to unwind before an Exclusive command starts.
     *
     * This is the bound of the drain wait: an Exclusive command whose
     * predecessor does not stop within it is rejected instead of being run next
     * to it.
     *
     * @return The drain bound.
     */
    static constexpr std::chrono::milliseconds exclusiveDrainTimeout() noexcept
    {
        return std::chrono::milliseconds{ 2000 };
    }

    /**
     * @brief Returns the upper bound of the execution history.
     *
     * The oldest entry is dropped once the history holds this many executions.
     *
     * @return The history capacity.
     */
    static constexpr std::size_t maxHistoryEntries() noexcept
    {
        return 1024;
    }

    /**
     * @brief Returns the upper bound of the nesting depth of one chain.
     *
     * CommandExecutionContext::executeChild() refuses to nest deeper.
     *
     * @return The maximum number of commands of a chain.
     */
    static constexpr int maxChainDepth() noexcept
    {
        return 64;
    }

  public:
    explicit CommandManager(Application* app);
    ~CommandManager();

  public:
    /**
     * @brief Fired when a command begins executing (before its business logic runs).
     *
     * Fired once per run, nested children included. A command refused by the
     * serialization gate, or stopped by a failing snapshot handler, never gets
     * that far, so neither this event nor the executed one is fired for it.
     *
     * The notification is synchronous and runs on the thread that started the
     * command. Handlers may call back into the manager (a nested execution, a
     * registration, adding or removing another handler) - nothing is locked while
     * they run. The event itself is thread-safe (vn::Signal publishes its handler
     * table as an immutable snapshot), so subscribing or unsubscribing from any
     * thread is safe even while commands finish elsewhere; what a handler must not
     * do is touch a widget on a thread that is not the application thread.
     */
    Event<CommandManager, CommandExecutingEventArgs> executing;

    /**
     * @brief Fired when a command finishes executing, carrying its result.
     *
     * Fired for every run that started, cancelled and failed ones included, so a
     * handler pairing this event with executing sees a matching pair for every
     * run: a nested child cancelled while it was awaited is reported here as
     * well, with a CommandStatus::Cancelled result, before the cancellation is
     * propagated to its parent. The notification is synchronous and runs on the
     * thread the command ended on (the initiating thread when the command never
     * suspended), so a handler must not assume the application thread.
     *
     * Like executing, handlers may call back into the manager, and the handler list
     * is thread-safe: subscribing from any thread is safe while a command may finish
     * elsewhere. Handlers, however, run on the thread that ended the command, so one
     * that touches UI has to marshal itself.
     */
    Event<CommandManager, CommandExecutedEventArgs> executed;

    /**
     * @brief Fired when the listed set of commands changes.
     *
     * Registration, unregistration, a change of the enabled flag and an alias
     * change all alter what commandInfos() reports, so a listing cached elsewhere
     * - the console completion popup, for instance - is stale from that moment on
     * and has to refresh itself. Fired outside every lock, from the thread that
     * made the change, which is not necessarily the application thread; a handler
     * that touches a widget must marshal itself.
     */
    Event<CommandManager, EventArgs> commandsChanged;

    /**
     * @brief Fired when a fact a command's dynamic availability depends on may have changed.
     *
     * @details
     * - This is the refresh half of the dynamic availability channel; the query half is commandAvailability(). The
     *   manager changes nothing when this fires: the owner of the fact (a document's selection, an edit mode, a device
     *   state) announces through notifyAvailabilityChanged() that it moved, and every listener re-asks.
     * - The subscription signal is separate from commandsChanged() on purpose: the registered set did not change, so a
     *   listener that only caches the listing has nothing to re-read.
     * - Fired synchronously on the caller's thread, outside every lock, so a handler may call back into the manager.
     * - One notification is priced once per listener, and a window may hold dozens of command items: announce once per
     *   change, not once per item.
     */
    Event<CommandManager, EventArgs> availabilityChanged;

  public:
    /**
     * @brief Returns the application this manager belongs to.
     *
     * @return The hosting Application.
     */
    raw_ptr<Application> application() const noexcept;

    /**
     * @brief Executes a command, blocking until it finishes.
     *
     * Top-level entry point: the command runs on a chain of its own, which becomes
     * the current chain (the one currentCommand() reports), so it is subject to the
     * serialization gate; a LongRunning one claims the foreground bar when the slot is
     * free, and runs as a background task when the slot is held and it declares no
     * document target (a declared document target is refused). To run a child as part of the
     * current execution use CommandExecutionContext::executeChild(): that is
     * what shares the chain, the cancellation source and the nesting bound, and
     * what bypasses the gate. Calling this from inside a command starts an
     * independent top-level chain instead.
     *
     * Blocks the calling thread for the whole execution (see Task::result(), which also
     * documents when that deadlocks); inside a coroutine prefer co_awaiting
     * executeCommandAsync(), which never blocks the thread the command runs on.
     *
     * The name says what the caller pays for: AndWait, like cancelAllAndWait(). The three
     * entry points differ in when the caller gets control back - executeCommandAsync()
     * returns a lazy task, executeDetached() returns at once, this one returns a finished
     * result and nothing else. Being blocking is why it has no production caller: a UI
     * trigger that blocks the application thread freezes the window until the command
     * finishes (or deadlocks outright when the command waits for UI input), so script and
     * test code, and code already off the application thread, are its callers.
     *
     * Exclusive commands first cancel the running command chain; when that
     * chain refuses to unwind within exclusiveDrainTimeout() the takeover is
     * rejected with a CommandStatus::Failed result instead of running next to
     * it, because two chains running at once would break the exclusivity the
     * caller asked for. Undoable commands notify the document snapshot handler
     * before executing.
     *
     * @warning
     * - The pointer is borrowed for the whole execution, which is this call: a temporary at the call site is destroyed
     *   before the command finishes. executeCommandAsync(std::unique_ptr<Command>) is the owning shape.
     *
     * @param command Command to execute; must not be null.
     * @param target  What the dispatch resolved for this execution; everything null when it resolved nothing.
     * @return The execution outcome; Failed when the command's name is registered
     *         and disabled, so this entry point cannot bypass setCommandEnabled().
     */
    CommandResult executeCommandAndWait(Command* command, const CommandTarget& target = {});

    /**
     * @brief Starts a registered command by name, blocking until it finishes.
     *
     * Creates a fresh instance through the registered factory and runs it as a
     * top-level command, exactly like executeCommandAndWait(Command*): own chain,
     * subject to the serialization gate, caller blocked.
     *
     * @param name Registered command name.
     * @param target What the dispatch resolved for this execution; everything null when it resolved nothing.
     * @return The execution outcome; Failed when the name is not registered.
     */
    CommandResult executeCommandAndWait(const String& name, const CommandTarget& target = {});

    /**
     * @brief Starts a registered command by name with arguments, blocking until it finishes.
     *
     * @details
     * - Same execution path as executeCommandAndWait(const String&, CommandTarget): own chain, subject to the
     *   serialization gate, caller blocked.
     * - The manager only carries the arguments; see CommandExecutionContext::arguments() for what a command does
     *   with them.
     * - The arguments are copied into the execution before it starts, so the caller may destroy them as soon as
     *   this returns.
     *
     * @param name Registered command name, or an alias resolving to one.
     * @param args Tokens the command receives; empty for a command that takes none.
     * @param target What the dispatch resolved for this execution; everything null when it resolved nothing.
     * @return The execution outcome; Failed when the name is not registered or disabled.
     */
    CommandResult executeCommandAndWait(const String& name, const CommandArguments& args, const CommandTarget& target = {});

    /**
     * @brief Executes a command asynchronously.
     *
     * The returned task is lazy: the command starts when the task is awaited (or
     * driven by Task::result()), and abandoning the task means it never runs. It is a
     * top-level entry point, so the command gets a chain of its own, becomes the
     * current chain and is subject to the serialization gate; a nested child
     * goes through CommandExecutionContext::executeChild() instead.
     *
     * @warning
     * - The pointer is borrowed for the whole execution, not just this call: the task is lazy, so a temporary at the
     *   call site is already destroyed when it is awaited. Keep the instance alive until the task finishes, or hand
     *   it over with the overload below, which owns it.
     *
     * @param command Command to execute; must not be null.
     * @param target  What the dispatch resolved for this execution; everything null when it resolved nothing.
     * @return A task yielding the execution outcome; Failed when the command's name
     *         is registered and disabled, so this entry point cannot bypass
     *         setCommandEnabled().
     */
    vn::async::Task<CommandResult> executeCommandAsync(Command* command, const CommandTarget& target = {});

    /**
     * @brief Executes a command the caller hands over, asynchronously.
     *
     * @details
     * - The owning shape of executeCommandAsync(Command*): the task's frame owns the instance, so a caller that built
     *   the command on the spot does not have to outlive the execution - abandoning the task destroys it without
     *   running anything.
     * - Same execution path otherwise: own chain, the serialization gate, and the disabled-instance rule.
     *
     * @param command Command to execute; null is refused with `Failed` rather than run.
     * @param target  What the dispatch resolved for this execution; everything null when it resolved nothing.
     * @return A lazy task yielding the execution outcome.
     */
    vn::async::Task<CommandResult> executeCommandAsync(std::unique_ptr<Command> command, const CommandTarget& target = {});

    /**
     * @brief Executes a registered command by name asynchronously.
     *
     * Same as executeCommandAsync(Command*) with the instance created through
     * the registered factory. The returned task owns a copy of the name, so it stays
     * valid until it is awaited even when the argument was a temporary.
     *
     * @param name Registered command name.
     * @param target What the dispatch resolved for this execution; everything null when it resolved nothing.
     * @return A lazy task yielding the execution outcome; Failed when not
     *         registered.
     */
    vn::async::Task<CommandResult> executeCommandAsync(const String& name, const CommandTarget& target = {});

    /**
     * @brief Executes a registered command by name with arguments, asynchronously.
     *
     * @details
     * - Same execution path as executeCommandAsync(const String&, CommandTarget); the returned task owns copies of
     *   both the name and the arguments, so they may be temporaries at the call site.
     * - Arguments are carried, not interpreted: a command that needs typed values, defaults or validation owns
     *   that logic (see CommandExecutionContext::arguments()).
     *
     * @param name Registered command name, or an alias resolving to one.
     * @param args Tokens the command receives; empty for a command that takes none.
     * @param target What the dispatch resolved for this execution; everything null when it resolved nothing.
     * @return A lazy task yielding the execution outcome; Failed when not registered or disabled.
     */
    vn::async::Task<CommandResult> executeCommandAsync(const String& name, const CommandArguments& args, const CommandTarget& target = {});

    /**
     * @brief Executes one typed command line: splits it into tokens and dispatches the first one.
     *
     * @details
     * - This is the text entry point: the only DISPATCH entry that calls tokenizeCommandLine(), so the console, the
     *   startup arguments, a macro replay and a test share one dialect. The line's bound and its first token are
     *   splitCommandLine() (`CommandArguments.hpp`), the reading the two hosts that show a result also reach through
     *   commandOutputsForLine(), so what a line names and what it declares are answered once instead of per host.
     * - The first token is the command name (or an alias); the rest become the execution's arguments, uninterpreted.
     * - `help [command]` is a host query answered here, not a registry entry: it answers the generated usage of the
     *   named command, or the command index when no name is given, from the registration cache. A command actually
     *   registered under the name `help` keeps the name and runs instead.
     * - A line that holds no token is refused with a Failed result saying so. A host that treats Enter on an empty
     *   prompt as "nothing to do" filters the line before calling, which is what the console does.
     * - What the arguments mean - positions, `--name`, missing or extra values - is the command's answer, not a
     *   framework error, so this entry point never parses beyond splitting the line.
     *
     * @param line Text to split and dispatch.
     * @param target What the dispatch resolved for this execution; everything null when it resolved nothing.
     * @return A lazy task yielding the execution outcome; Failed when the line is empty or the name is not registered.
     */
    vn::async::Task<CommandResult> executeCommandLineAsync(const String& line, const CommandTarget& target = {});

    /**
     * @brief Executes a registered command by name in the background.
     *
     * Fire-and-forget: a top-level entry point, so the command gets its own chain
     * and is subject to the serialization gate. A command that runs delivers its
     * outcome through the executed event. This entry point exists for UI triggers
     * (ribbon buttons and actions), which nobody waits for, so a refusal - a name
     * that is not registered, or one the user disabled - and a failure are reported
     * through Application::userIO() as well as logged; a throwing command must not
     * terminate the process. Commands entered in the console go through
     * executeCommandAsync() instead and report themselves, so this never doubles up.
     *
     * The command may finish on any thread (a command that awaited a timer or an
     * asynchronous read resumes on the thread that completed it), so the message
     * is handed to Application::mainThreadDispatcher() and reaches userIO() on the
     * application thread; a UserIO that talks to the GUI never gets called from a
     * worker thread.
     *
     * @param name Registered command name.
     * @param target What the dispatch resolved for this execution (GUI triggers pass the view they were
     *        clicked in, or the current document's view); everything null when it resolved nothing.
     */
    void executeDetached(const String& name, const CommandTarget& target = {});

    /**
     * @brief Executes a registered command by name with arguments in the background.
     *
     * @details
     * - The fire-and-forget shape of executeDetached(const String&, CommandTarget): the arguments are copied before
     *   this returns, and a refusal or failure is reported through Application::userIO() as well as logged.
     *
     * @param name Registered command name, or an alias resolving to one.
     * @param args Tokens the command receives; empty for a command that takes none.
     * @param target What the dispatch resolved for this execution; everything null when it resolved nothing.
     */
    void executeDetached(const String& name, const CommandArguments& args, const CommandTarget& target = {});

    /**
     * @brief Returns the command at the top of the current execution chain.
     *
     * The current chain is the one started by the most recent top-level execution,
     * including executeDetached(). It is NOT necessarily the task that owns the
     * foreground bar: a background task admitted beside a running one becomes the
     * current chain while the older chain keeps the slot, so a presenter that draws
     * the bar asks ProgressHost, never this query.
     *
     * Commands that run concurrently each own a chain, so the current chain is the
     * most recently started one. The returned pointer is only valid while the command
     * runs.
     *
     * A command that awaits a top-level entry of its own (any entry point except
     * CommandExecutionContext::executeChild()) hands the current chain over to that
     * chain, which is not given back when it ends: this can therefore report
     * nothing while commands are still running.
     *
     * @return The innermost running command of the current chain, or nullptr
     *         when nothing is running.
     */
    raw_ptr<Command> currentCommand() const;

    /**
     * @brief Returns the number of nested commands running in the current chain.
     *
     * Nested children started through CommandExecutionContext::executeChild()
     * count as well; independent chains do not.
     *
     * @return Current chain depth.
     */
    int runningCount() const;

    /**
     * @brief Requests cancellation of the current command chain.
     *
     * Cancels the chain currentCommand() reports members of: the running command
     * and its nested children. The current chain is the most recently started
     * top-level execution, which may be a background task rather than the task that
     * owns the foreground bar; ask ProgressHost for that one. Commands on other
     * chains are unaffected — an earlier detached chain a later top-level execution
     * made non-current, for instance. Cooperative: the running command observes the
     * request through CommandExecutionContext::stopToken()/isCancelled().
     * Cancellable async operations throw TaskCancelledException. A nested command
     * rethrows the exception so cancellation propagates upward by default; the
     * outermost command reports it as a CommandStatus::Cancelled result. A command
     * that wants to react differently to a cancelled child catches the exception in
     * its own execute(). No-op when the current chain has already ended, even
     * when other chains are still running: use cancelAll() for those.
     */
    void cancelCurrent();

    /**
     * @brief Requests cancellation of every live command chain.
     *
     * Unlike cancelCurrent(), this also reaches chains that were pushed out of
     * the foreground by a later top-level execution — typically commands started
     * with executeDetached(). Use it for "stop everything" paths such as
     * application shutdown. Like every other request here it is cooperative:
     * a command that ignores its token keeps running.
     *
     * This is the stop-everything request, so it also aborts an Exclusive command
     * that is still waiting for the running chains to unwind: that wait gives up
     * right away and the command is cancelled instead of holding the caller for the
     * rest of the drain bound.
     */
    void cancelAll();

    /**
     * @brief Cancels every live command chain and waits for them to finish.
     *
     * This is the "we are going down" entry point: it requests cancellation like
     * cancelAll() and then blocks the calling thread until no chain has a live run
     * left, bounded by the timeout. The wait is cooperative (the chains unwind on
     * whatever thread they run on), so it must not be called from a thread whose
     * event loop is required to resume them.
     *
     * A bounded wait is the only guarantee the manager can give: a command that
     * ignores its cancellation token keeps running, and this then returns false
     * while its chain is still alive. Callers that own the manager (Application
     * shutdown) use the result to log that the teardown could not drain cleanly:
     * destroying the manager while a chain is still live leaves that command's
     * frame referencing the manager.
     *
     * Two callers it cannot help, both of which end up with false after burning the
     * whole bound: a command that calls this from inside its own execution (the chain
     * it runs on is part of the drain and only finishes after it returns - a command
     * that wants to stop the application should request Application::exit(code) and let
     * the host run the teardown), and a chain waiting for user input, which the
     * manager cannot unblock (the host cancels the read first:
     * UserIO::cancelPendingInput()).
     *
     * @param timeout Upper bound for the wait; must not be negative.
     * @return true when every chain finished within the bound, false when at least
     *         one chain is still running.
     */
    bool cancelAllAndWait(std::chrono::milliseconds timeout = exclusiveDrainTimeout());

    /**
     * @brief Answers whether a live command chain is acting on the given document.
     *
     * @details
     * - This is the object-level half of the busy policy: a chain records the document its dispatch resolved AND the
     *   declaration it was admitted under, and a child command inherits the parent's chain, so there is one document
     *   per chain. "Busy" means the chain DECLARED a document target and has a run that has not finished yet - a
     *   chain that is winding down but still executing is busy, a finished one is not.
     * - The declaration is what makes the answer true: a dispatch target carries the GUI's current document into every
     *   command, and a command that declared no document need does not share it - admission already admitted it on
     *   that basis, so a chain that declared nothing never makes a document busy.
     * - The application composes this as DocumentManager's close gate (`DocumentManager::setCloseGate()`), checked
     *   before `canClose()`, so closing the document a running command acts on is refused whatever the caller. The
     *   document cannot answer that question itself: a task in progress has not committed a change yet, so a
     *   content-defined `canClose()` sees a clean document and says yes.
     * - It never counts the asking chain as "other": a command that wants to close its own target asks for the close
     *   after that execution (`CommandExecutionContext::afterExecution()`), when its run is gone.
     * - A process-wide rule (a document-target command waits for the foreground slot, `2.3`) keeps this case rare:
     *   the gate answers for the target document of the chain that IS running.
     *
     * @param document Document to ask about; nullptr answers false.
     * @return true when some live chain that declared that document is still running.
     */
    bool isTargetBusy(const Document* document) const;

    /**
     * @brief Returns the innermost command of the chain that is acting on the given document, or an empty name.
     *
     * @details
     * - The companion of `isTargetBusy()`: that one answers WHETHER, this one answers WHO, so a refusal can name the
     *   work instead of saying "a command". The two read the same chains and the same declaration.
     * - The name is copied under the chain's own lock; the command instance belongs to the frame that is running it.
     * - Innermost, not root: a running parent that is awaiting a child is named by the child, which is what the user
     *   sees in the task list.
     *
     * @param document Document to ask about; nullptr answers an empty name.
     * @return The running command's name, or an empty string when no live chain declared that document.
     */
    String busyCommandName(const Document* document) const;

    /**
     * @brief Returns the number of executions recorded in the history.
     *
     * The history retains at most maxHistoryEntries() executions; the oldest
     * entries are dropped once the bound is reached.
     *
     * @return History size.
     */
    int historyCount() const;

    /**
     * @brief Returns the execution recorded at the given history index.
     *
     * Index 0 is the oldest execution still retained. The entry is a value
     * snapshot (name, meta class and result), safe to keep after the manager or
     * the command is gone.
     *
     * @param index History index.
     * @return The recorded execution, or std::nullopt when out of range.
     */
    std::optional<CommandHistoryEntry> historyAt(int index) const;

    /**
     * @brief Clears the execution history.
     */
    void clearHistory();

    /**
     * @brief Registers a command so it can be started by name.
     *
     * The factory is invoked once here to cache the listing metadata reported
     * by commandInfos(); a factory that returns nullptr or throws only logs a
     * warning: the command stays registered with empty metadata, so a plugin
     * whose services are not ready yet can still register. Failures raised by
     * the factory never propagate; an allocation failure while inserting the
     * entry still can.
     *
     * A name the product excludes (`AppConfig::commands.excluded`) is refused before the factory runs, and logged at
     * info level: the product does not have that command, so the name never reaches the registry, the listing or a
     * `help` answer.
     *
     * A spelling has one meaning: a name that is already an alias is refused too, so registering a command cannot
     * silently shadow an alias (registerAlias() refuses the other direction).
     *
     * @param command_class Meta class of the command.
     * @param name Unique name used to start the command; must not be empty.
     * @param factory Factory creating a new command instance; must not be empty.
     * @return true if registered, false when the name is empty, the factory is
     *         empty, the product excludes the name, the name is already a command or an alias, or the command's
     *         declaration fails validation.
     */
    bool registerCommand(TypeId command_class, String name, std::function<Command*()> factory);

    /**
     * @brief Registers a default-constructible command type by name.
     *
     * The command type must have a no-arg constructor and Object meta
     * (VN_OBJECT_META_IMPL); both are checked at compile time.
     *
     * @tparam T Command type.
     * @param name Unique name used to start the command.
     * @return true if registered, false when the name is empty or already taken
     *         (the factory lambda is never empty here).
     */
    template <typename T>
    bool registerCommand(String name)
    {
        static_assert(std::is_base_of_v<Command, T>, "T must derive from Command");
        static_assert(std::is_default_constructible_v<T>,
                      "registerCommand<T> builds instances through the default constructor; use the factory overload otherwise");
        return registerCommand(T::desc(), std::move(name), [] { return new T; });
    }

    /**
     * @brief Unregisters a command by name.
     *
     * @param name Command name.
     * @return true if removed, false if not found.
     */
    bool unregisterCommand(const String& name);

    /**
     * @brief Unregisters all commands of the given meta class.
     *
     * @param command_class Meta class of the commands to remove.
     * @return true if at least one command was removed.
     */
    bool unregisterCommand(TypeId command_class);

    /**
     * @brief Disables or enables a command without unregistering it.
     *
     * Disabling is a flag, not a removal: the command stays registered and listed
     * (CommandInfo::enabled reports the state), it only stops being executable, and
     * enabling it restores execution right away.
     * The choice is also written to the host configuration (disabledConfigKey()), so
     * a command registered again later - plugins register theirs on every load -
     * comes back already disabled. Without a host config manager the preference
     * only lives for this process.
     *
     * An alias is resolved to the command it points at (like the execution entry
     * points do), so disabling an alias disables the command it runs, and the
     * preference is stored under the canonical name.
     *
     * @param name    Command or alias name.
     * @param enabled true to enable the command, false to disable it.
     * @return true when the preference was recorded, false when the name is empty.
     *         A name that is not registered right now still records the preference;
     *         it is applied when the command registers again.
     */
    bool setCommandEnabled(const String& name, bool enabled);

    /**
     * @brief Returns whether a name can be executed.
     *
     * True for a registered, enabled command and for an alias that resolves
     * (possibly through other aliases) to one; false for a disabled command and for
     * a name that resolves to nothing (a cycle, a stale alias, an unknown name).
     * This is the "can this be executed" predicate; isRegistered() only reports
     * existence.
     *
     * @param name Command or alias name.
     * @return true when executing name runs a registered, enabled command.
     */
    bool isCommandEnabled(const String& name) const;

    /**
     * @brief Returns the execution flags of a command, read from the registry.
     *
     * @details
     * - The flags are cached at registration time (the same probe that caches group/description), so a UI that
     *   decides "does this item need a document / a view right now" does not instantiate the command per refresh.
     * - Aliases resolve exactly like the execution entry points do; an alias of an alias answers for the command it
     *   finally reaches.
     * - A command whose factory threw or returned nothing has no metadata to read and reports CommandFlags::None;
     *   it is still registered and can still run.
     *
     * @param name Command or alias name.
     * @return The flags, or std::nullopt when the name does not resolve to a registered command.
     */
    std::optional<CommandFlags> commandFlags(const String& name) const;

    /**
     * @brief Returns the effective availability requirements of a command, read from the registry.
     *
     * @details
     * - Cached at registration time (the same probe that caches group/description/flags), with the legacy
     *   `NeedsDocument` / `NeedsView` flags merged in, so a UI or a CLI can print why a command refuses without
     *   instantiating it.
     * - Aliases resolve exactly like the execution entry points do.
     *
     * @param name Command or alias name.
     * @return The requirements, or std::nullopt when the name does not resolve to a registered command.
     */
    std::optional<CommandRequirements> commandRequirements(const String& name) const;

    /**
     * @brief Answers whether a command would be admitted in a context right now, its own judgement included.
     *
     * @details
     * - This is the whole answer the dispatch path computes before it runs the body: the declared requirements first,
     *   then the command's `availability()` on a throwaway instance destroyed before the call returns. A UI that greys
     *   an item out with this agrees with the dispatch, which asks the same two facts.
     * - It costs one command construction per call, which is why a listing walks declaredCommandAvailability()
     *   instead: a listing visits every registered command and must not build them.
     * - A name that is not registered, or a command the user disabled, is reported as such without building anything.
     * - A factory that produces no instance, and a command whose `availability()` throws, are reported as `Unavailable`
     *   with the diagnostic in `detail` and logged; a refresh is never made to propagate a command's exception.
     *
     * @param name    Command or alias name.
     * @param context The facts to evaluate against.
     * @return The answer with the reason and a detail text.
     */
    CommandAvailability commandAvailability(const String& name, const CommandAvailabilityContext& context) const;

    /**
     * @brief Answers whether a command would be admitted in a context, from the declared requirements only.
     *
     * @details
     * - This is the same evaluator the dispatch path runs (`CommandRequirements::evaluate()`), so the binding, the CLI
     *   listing and the manager cannot disagree about a static refusal.
     * - It never instantiates the command, so it is the answer a listing uses for every registered name; the cost is
     *   that a command overriding `availability()` may still refuse, which is what commandAvailability() adds.
     * - A name that is not registered, or a command the user disabled, is reported as such rather than as `available`.
     *
     * @param name    Command or alias name.
     * @param context The facts to evaluate against.
     * @return The answer with the reason and a detail text.
     */
    CommandAvailability declaredCommandAvailability(const String& name, const CommandAvailabilityContext& context) const;

    /**
     * @brief Announces that a fact a command's dynamic availability depends on may have changed.
     *
     * @details
     * - Changes nothing: the state belongs to the caller (a document's selection, an edit mode), and this only says it
     *   moved. Every availabilityChanged() listener re-asks commandAvailability() in response.
     * - The call itself is cheap; the price is paid by the listeners, so call it once per change rather than once per
     *   bound item.
     * - Fired synchronously on the calling thread, outside every lock, so a handler may call back into the manager.
     */
    void notifyAvailabilityChanged();

    /**
     * @brief Returns the description of a command, read from the registry.
     *
     * @details
     * - This is the text CommandInfo::description carries, read for one name instead of walking commandInfos(); a
     *   command UI uses it as the tooltip of the item that runs the command.
     * - Aliases resolve like the execution entry points do. An empty description is a real answer (the command
     *   registered none), not "unregistered" - that is what std::nullopt reports.
     *
     * @param name Command or alias name.
     * @return The description, or std::nullopt when the name does not resolve to a registered command.
     */
    std::optional<String> commandDescription(const String& name) const;

    /**
     * @brief Returns the parameter sets a command declares, read from the registration cache.
     *
     * @details
     * - The declaration is cached at registration time (the same probe that caches flags and requirements), so help,
     *   completion and the listing read it without instantiating the command.
     * - Aliases resolve like the execution entry points do. A command that declares nothing answers an empty vector -
     *   that is a real answer (it declares no parameters), unlike std::nullopt, which reports a name that does not
     *   resolve to a registered command.
     *
     * @param name Command or alias name.
     * @return The declared sets, or std::nullopt when the name does not resolve to a registered command.
     */
    std::optional<std::vector<CommandParameterSet>> commandParameters(const String& name) const;

    /**
     * @brief Returns the outputs a command declares, read from the registration cache.
     *
     * @details
     * - This is the declaration half of a result: the kind a produced value must hold, read by the
     *   machine-readable result renderer without instantiating the command.
     * - Aliases resolve like the execution entry points do. A command that declares nothing answers an empty
     *   vector - a real answer, unlike std::nullopt, which reports a name that does not resolve to a
     *   registered command.
     *
     * @param name Command or alias name.
     * @return The declared outputs, or std::nullopt when the name does not resolve to a registered command.
     */
    std::optional<std::vector<CommandOutput>> commandOutputs(const String& name) const;

    /**
     * @brief Returns the outputs the command a LINE names declares.
     *
     * @details
     * - This is commandOutputs() after the reading a whole line gets (splitCommandLine(), `CommandArguments.hpp`): a
     *   host that renders a result holds the line rather than a parsed name, and the registry owns both answers, so
     *   "which command does this line run" is never answered two ways.
     * - Read it BEFORE the dispatch it describes: the declaration a run was started under is the one its result must
     *   be rendered with, and a plugin that unloads while the command runs must not change the headers.
     * - An empty or over-long line, a host query such as `help` and an unknown name answer std::nullopt; a registered
     *   command that declares nothing answers an empty vector, exactly like commandOutputs().
     *
     * @param line A command line, as the text entry receives it; borrowed for the call.
     * @return The declared outputs, or std::nullopt when the line names no registered command.
     */
    std::optional<std::vector<CommandOutput>> commandOutputsForLine(const String& line) const;

    /**
     * @brief Resolves a name (a command's or an alias's) to the canonical command name it runs.
     *
     * @details
     * - Aliases resolve like the execution entry points do, so a table keyed by "which command" - the GUI's input-form
     *   registry, above all - can be keyed by one spelling while the user may click any of them.
     * - This is a read of the registration cache, the same family as commandDescription(): it never instantiates a
     *   command. A name that resolves to nothing answers nullopt.
     *
     * @param name Command or alias name.
     * @return The canonical name, or std::nullopt when the name does not resolve to a registered command.
     */
    std::optional<String> canonicalName(const String& name) const;

    /**
     * @brief Generates the usage text of a command from its declaration, read from the registration cache.
     *
     * @details
     * - The text is generated from the cached declaration, so the usage a host prints cannot drift from the
     *   grammar dispatch validates against (C11: usage is generated, never hand-written).
     * - An undeclared command answers `usage: name`; aliases resolve like the execution entry points do.
     * - This never instantiates the command (R9): the registration probe is the only factory call a listing path
     *   pays for.
     *
     * @param name Command or alias name.
     * @return The usage text, or std::nullopt when the name does not resolve to a registered command.
     */
    std::optional<String> commandUsage(const String& name) const;

    /**
     * @brief Returns the command names the user disabled.
     *
     * This is the persisted preference, so it may also contain names that are not
     * registered right now.
     *
     * @return Disabled command names, in the order they were disabled.
     */
    std::vector<String> disabledCommands() const;

    /**
     * @brief Returns the configuration key holding the disabled command names.
     *
     * The value is a string array, mirroring PluginManager::disabledConfigKey().
     *
     * @return Key to use with the host ConfigManager.
     */
    static const String& disabledConfigKey();

    /**
     * @brief Registers an alias that resolves to an existing command name.
     *
     * Executing the alias by name runs the target command. The target does
     * not need to be registered when the alias is added, and it may itself be
     * an alias: names are resolved to the registered command in one pass at use
     * time, and a cycle (a → b → a) simply resolves to nothing.
     *
     * A spelling has one meaning, so an alias that reuses a registered command name is refused (and a command that
     * reuses an alias spelling is refused by registerCommand()). The product's vocabulary gate applies too: an alias
     * spelling the product excludes, and an alias whose target it excludes, are refused - the product does not have
     * those names, and a second spelling must not reintroduce one (`AppConfig::commands`).
     *
     * @param alias Alias name.
     * @param target Canonical command name the alias resolves to.
     * @return true if the alias was added, false when the name is empty, already taken, a registered command name, or
     *         withheld by the product's command policy.
     */
    bool registerAlias(const String& alias, const String& target);

    /**
     * @brief Unregisters an alias.
     *
     * @param alias Alias name.
     * @return true if removed, false if not found.
     */
    bool unregisterAlias(const String& alias);

    /**
     * @brief Returns the product policy names that matched no command this process registered or tried to register.
     *
     * @details
     * - A policy is textual data, so a misspelled name would otherwise do nothing at all: an `excluded` entry no plugin
     *   offers, or a `hidden` entry no plugin registers, leaves the surface exactly as if the entry were absent.
     *   Application::run() asks this once, after the startup phase, and logs one warning per name; a test or a tool asks
     *   it directly.
     * - A name counts as matched when the policy gate acted on it: an `excluded` name was refused as a command, an alias
     *   spelling or an alias target, or a `hidden` name is registered. The lists name canonical commands, so a `hidden`
     *   entry that is only an alias spelling matches nothing.
     * - The answer is a boot-time snapshot: a command registered later does not remove a name from it retroactively.
     *
     * @return The unmatched names in declaration order, `excluded` first; empty when every name matched, or when this
     *         manager has no application and therefore no policy.
     */
    std::vector<String> unmatchedCommandPolicyNames() const;

    /**
     * @brief Returns whether a name is a registered command.
     *
     * Registration is existence, not executability: a command the user disabled is
     * still registered (and still listed by names()/commandInfos()), and an alias is
     * not a registered command - it is a name that resolves to one. Ask
     * isCommandEnabled() whether a name can actually be executed.
     *
     * @param name Canonical command name.
     * @return true when name is a registered command.
     */
    bool isRegistered(const String& name) const;

    /**
     * @brief Returns the names of all registered commands.
     *
     * @return Registered command names.
     */
    std::vector<String> names() const;

    /**
     * @brief Returns the registered aliases as (alias, target) pairs.
     *
     * These are the raw registrations, so a target may itself be an alias;
     * commandInfos() reports every alias under the command it finally resolves to.
     *
     * @return Alias entries; each pair maps an alias name to the name it points at.
     */
    std::vector<std::pair<String, String>> aliases() const;

    /**
     * @brief Returns metadata of all registered commands, sorted by name.
     *
     * Each entry carries the canonical name, its group, its description, the
     * plugin that registered it and the aliases resolving (through any other
     * aliases) to it. The metadata was cached at registration, so listing does
     * not instantiate commands.
     *
     * @return Command metadata ordered by command name.
     */
    std::vector<CommandInfo> commandInfos() const;

    /**
     * @brief Returns metadata of the commands registered by one plugin.
     *
     * @param owner Plugin name; empty selects host-app commands.
     * @return The matching command metadata, ordered by command name.
     */
    std::vector<CommandInfo> commandInfosForPlugin(const String& owner) const;

    /**
     * @brief Sets the owner tag applied to subsequently registered commands.
     *
     * The PluginManager sets this to the plugin name while the plugin registers
     * its commands (vinePluginRegisterCommands and the load lifecycle), so the
     * commands it registers are attributed to it. Reset to an empty string once
     * the plugin has finished loading; commands registered outside a plugin load
     * are attributed to the host application.
     *
     * @param owner Plugin name, or empty for host commands.
     */
    void setRegistrationOwner(String owner);

    /**
     * @brief Returns the current registration owner tag.
     *
     * @return A copy of the owner set by setRegistrationOwner(); returning by
     *         value keeps the read safe against a concurrent plugin unload.
     */
    String registrationOwner() const;

    /**
     * @brief Registers the serializer of one output format, under the format name it states.
     *
     * @details
     * - The manager OWNS @p serializer and lends it out for a document render (`commandOutputSerializer()`); the key
     *   is `serializer->name()`, so a format cannot be listed under one name and selected by another (`G1`).
     * - The registration is attributed to `registrationOwner()`, exactly as a command is, so a plugin's formats are
     *   the rows it removes in `unload()`; a framework built-in is not removable.
     * - A name is a flat vocabulary shared by every host: the built-in `json` is registered by the constructor, so a
     *   re-registration of it, an empty name and a null serializer are refused.
     * - Thread-safe; the registration does not instantiate a command and fires no command event.
     *
     * @param serializer The format's serializer; ownership transfers to the manager.
     * @return true when registered, false when the name is empty or taken, or the serializer is null.
     */
    bool registerCommandOutputSerializer(std::unique_ptr<ICommandOutputSerializer> serializer);

    /**
     * @brief Removes the output format named @p name.
     *
     * @details
     * - The one way a plugin takes back what it registered; a name nobody registered is not an error, it is a
     *   `false`, the same answer `unregisterCommand()` gives.
     * - A framework built-in is refused: `json` is part of the manager's vocabulary, and a plugin removing it would
     *   break `--json` for every host.
     * - A borrowed pointer from commandOutputSerializer() must not be used after this call.
     *
     * @param name Name of the format to remove.
     * @return true when a plugin's format was removed.
     */
    bool unregisterCommandOutputSerializer(const String& name);

    /**
     * @brief Lends out the serializer of the output format registered under @p name.
     *
     * @details
     * - The host renders with the returned object and does not keep it: the manager owns it and destroys it when the
     *   format is unregistered.
     * - Thread-safe; the caller may hold the pointer for one render, not across a plugin unload.
     *
     * @param name Name the format was registered under.
     * @return The format's serializer, or nullptr when no format is registered under that name.
     */
    [[nodiscard]] raw_ptr<const ICommandOutputSerializer> commandOutputSerializer(const String& name) const;

    /**
     * @brief Returns every registered output format, sorted by name.
     *
     * @details
     * - What `list_cmd_formats` and an unknown-name refusal report; the description was cached at registration, so a
     *   listing reads data and never calls a plugin's virtual.
     *
     * @return One row per registered format, ordered by name.
     */
    std::vector<CommandOutputSerializerInfo> commandOutputSerializers() const;

    /**
     * @brief Sets the handler invoked before an Undoable command executes.
     *
     * The document registers this handler to snapshot its state so the command can
     * be undone later. Undo/Redo themselves are owned by the document layer, not by
     * the CommandManager. A handler that throws stops the command: it does not run,
     * no executed event is fired for it and nothing is recorded in the history
     * (running it without a snapshot would make the later undo restore a state the
     * document never had). The handler is called outside every lock and may be
     * replaced at any time, including while commands are running.
     *
     * @param handler Snapshot callback; empty disables the notification.
     */
    void setSnapshotHandler(std::function<void()> handler);

  private:
    class Context;

    /**
     * @brief One command chain: its running commands and the source that cancels them.
     */
    struct Chain;

    struct Impl;

    /**
     * @brief Whether an execution starts a chain of its own or joins its parent's.
     */
    enum class ChainScope
    {
        /// Fresh chain: becomes the current chain and is subject to the gate.
        TopLevel,

        /// The parent's chain, reached through CommandExecutionContext::executeChild().
        Nested,
    };

    /// Shared execution path.
    ///
    /// A top-level scope creates a fresh chain, which becomes the current chain and
    /// faces the serialization gate; a nested scope joins the chain the context passes
    /// in, which also skips the gate.
    ///
    /// `portion` decides whether the execution OWNS its progress scale or reports into a share of an ancestor's: a
    /// value means it is a STAGE (no host of its own, `progress_owner` supplies the label line), and `std::nullopt`
    /// means a task - which gets a host when it is LongRunning.
    ///
    /// @param command         Command to run; not null.
    /// @param chain           Parent chain for a nested run, or an empty pointer for a top-level one.
    /// @param scope           Whether the run starts a chain or joins its parent's.
    /// @param target          What the dispatch resolved.
    /// @param args            Arguments of the run.
    /// @param portion         Share of an ancestor's scale a stage reports into; `std::nullopt` for a task.
    /// @param progress_owner  Host whose label names a stage; ignored for a task.
    /// @return A lazy task yielding the execution outcome.
    vn::async::Task<CommandResult> executeCommandAsyncImpl(Command*                 command,
                                                          std::shared_ptr<Chain>   chain,
                                                          ChainScope               scope,
                                                          const CommandTarget&     target,
                                                          CommandArguments         args,
                                                          std::optional<progress::ProgressRange> portion = std::nullopt,
                                                          ProgressHost*            progress_owner = nullptr);

    /**
     * @brief Runs a registered command by name on a task that owns its own copy of the name and the arguments.
     *
     * A coroutine parameter is copied into the frame when the coroutine is called, so
     * this is what makes the lazy task of executeCommandAsync(const String&) safe to
     * await after the caller's arguments are gone.
     *
     * @param name Command or alias name, owned by the returned task.
     * @param args Arguments to carry, owned by the returned task.
     * @param target What the dispatch resolved for this execution.
     * @param prompt_missing Whether a missing required parameter may be asked for (text entry only).
     * @return A lazy task yielding the execution outcome.
     */
    vn::async::Task<CommandResult> executeNamedCommand(String name, CommandArguments args, const CommandTarget& target, bool prompt_missing);

    /**
     * @brief Returns a strong reference to the current chain, or an empty pointer when nothing ran yet. Taken under the manager mutex and handed out by
     *   value, so the caller works on it without holding the lock.
     */
    std::shared_ptr<Chain> currentChain() const;

    /**
     * @brief One registered command, copied out under the registry lock.
     *
     * The declaration is copied with it: validating an invocation happens BEFORE the command is
     * instantiated (C8), so the dispatcher must be able to read the grammar without holding the
     * lock across the factory call.
     */
    struct RegisteredCommandSnapshot
    {
        /// Factory creating a fresh instance; never empty.
        std::function<Command*()> factory;

        /// false while the user disabled the command.
        bool enabled = false;

        /// Canonical name (the registry key), even when the caller typed an alias.
        String canonical_name;

        /// Group the command reports; empty when it declares none.
        String group;

        /// Description the command reports; empty when it declares none.
        String description;

        /// Declaration cached at registration; empty when the command declares none.
        std::vector<CommandParameterSet> parameter_sets;

        /// Result declaration cached at registration; empty when the command declares none.
        std::vector<CommandOutput> outputs;
    };

    /**
     * @brief Copies one registered command out of the registry, resolving aliases.
     *
     * @param name Command or alias name.
     * @return The snapshot, or `std::nullopt` when the name does not resolve to a registered command.
     */
    [[nodiscard]] std::optional<RegisteredCommandSnapshot> lookupRegisteredCommand(const String& name) const;

    /**
     * @brief Answers the `help [command]` host query from the registration cache.
     *
     * @details
     * - `tokens` is what follows `help`; empty answers the index, one token answers that command's generated help.
     * - The help is the declaration rendered for a reader, answered without instantiating the command (R9).
     * - An unknown name is InvalidArguments, like a call to any other name that does not resolve.
     *
     * @param tokens Tokens after `help`; borrowed for the call.
     * @return A Success result carrying the text, or an InvalidArguments result naming the unknown command.
     */
    [[nodiscard]] CommandResult helpResult(std::span<const String> tokens) const;

    /**
     * @brief Runs a registered command by name: validates its arguments and may ask for missing ones.
     *
     * @details
     * - The declaration is validated before the factory runs, so a malformed invocation answers
     *   CommandStatus::InvalidArguments with no instance, no history entry and no event.
     * - `prompt_missing` is true only for the text entry: an interactive host is asked for the
     *   values a declared command is missing, and only a cancellation stops the dispatch.
     *
     * @param name           Command or alias name; owned by the returned task.
     * @param args           Arguments to validate; owned by the returned task.
     * @param chain          Parent chain for a nested run, or an empty pointer for a top-level one.
     * @param scope          Whether the run starts a chain or joins its parent's.
     * @param target         What the dispatch resolved.
     * @param prompt_missing Whether a missing required parameter may be asked for (text entry only).
     * @param portion        Share of an ancestor's scale a STAGE child reports into; `std::nullopt` for a task.
     * @param progress_owner Host whose label names a stage; ignored for a task.
     * @return A lazy task yielding the execution outcome.
     */
    vn::async::Task<CommandResult> executeRegisteredCommand(String            name,
                                                           CommandArguments  args,
                                                           std::shared_ptr<Chain> chain,
                                                           ChainScope        scope,
                                                           CommandTarget     target,
                                                           bool              prompt_missing,
                                                           std::optional<progress::ProgressRange> portion = std::nullopt,
                                                           ProgressHost*     progress_owner = nullptr);

    std::unique_ptr<Impl> d;
};

VN_APPFW_NS_END
