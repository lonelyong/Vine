#pragma once

#include "appfw_global.hpp"

#include <any>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <utility>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandAvailability.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/async/Task.hpp>

VN_APPFW_NS_BEGIN

class Application;
class CommandManager;
class Command;
class Document;

/**
 * @brief Execution characteristics of a Command.
 *
 * Flags describe how the CommandManager treats a command at run time.
 * A plain command uses None. Undoable, Exclusive and LongRunning change how the manager SCHEDULES a run;
 * NeedsDocument and NeedsView declare which part of the dispatch target the body acts on (they merge into
 * CommandRequirements::needs_document / needs_view, so the UI and the CLI can see the same fact before the
 * command runs).
 */
enum class CommandFlags : std::uint32_t
{
    /**
     * @brief Default: a plain one-shot command.
     */
    None = 0,

    /**
     * @brief Modifies business data; participates in Undo/Redo.
     *
     * The CommandManager asks the document to snapshot before such a command
     * runs, through CommandManager::setSnapshotHandler().
     */
    Undoable = 1 << 0,

    /**
     * @brief Takes over the foreground, cancelling the running command chains.
     *
     * A top-level Exclusive command requests cancellation of every live command
     * chain — the foreground chain and any chain a detached command still owns —
     * and waits, bounded by CommandManager::exclusiveDrainTimeout(), for all of
     * them to unwind. Only when nothing is left running is the command started:
     * a command that ignores its token makes the takeover impossible, and the
     * request is then refused with a Failed result instead of running next to it,
     * because two chains running at once would break the exclusivity the caller
     * asked for. The cancelled chains kept their own call stacks and cancellation
     * sources throughout, so they always unwind cleanly. An Exclusive command also
     * bypasses the COMMAND HALF of the serialization gate - the half that refuses a
     * document-target command while another operation holds the foreground slot. It does
     * not bypass the boot half: while a startup (or embedder-created) foreground host is
     * current and no command chain is running, every top-level command waits, this one
     * included.
     *
     * The takeover itself is cancellable: CommandManager::cancelAll() (the
     * stop-everything request, used by application shutdown) ends the wait and the
     * command is reported as CommandStatus::Cancelled without ever running.
     *
     * Two Exclusive commands never overlap either: a second one submitted while the
     * first is still running takes it over (the first is cancelled and awaited,
     * exactly like any other predecessor), and one submitted at the same time -
     * before either had a chain to take over from - is refused by the gate.
     */
    Exclusive = 1 << 1,

    /**
     * @brief May run for a long time; gets a progress host and a place in the task view.
     *
     * A top-level LongRunning command creates an ambient ProgressHost and hands the command its progress surface
     * through CommandExecutionContext::progress(), so the command can report through ProgressScope without wiring any UI;
     * the run appears in the task list (and in the status bar while it owns the bar), identified there by
     * description().
     *
     * The flag makes the run ELIGIBLE for the one foreground slot; admission decides the role:
     * - admitted while nothing else holds the bar: it claims the slot, its host is on the foreground stack and
     *   drives the main progress bar;
     * - admitted while the bar is held and the command declares NO document target: it runs as a BACKGROUND task -
     *   its host is registered and listed, but it stays off the foreground stack, never drives the main bar, and is
     *   never promoted when the holder ends;
     * - a document target while the bar is held: refused with NotApplicable ("another operation is in progress") -
     *   the same rule every top-level command obeys, whatever its flags;
     * - nested through CommandExecutionContext::executeChild(): it joins its parent's chain and inherits the chain's
     *   role - a foreground chain's child pushes onto the foreground stack (depth: the innermost host drives the bar),
     *   while a background task's child stays off it with its parent - and it never claims the slot.
     *
     * Foreground and background are therefore not two kinds of command: they are two outcomes of one admission, and
     * a command cannot declare itself background. Cancellation is the chain's: the host shares the chain's stop
     * source, so the bar's Cancel button and the command's own token are the same request.
     */
    LongRunning = 1 << 2,

    /**
     * @brief Acts on the document the dispatch resolved, not on whatever happens to be current.
     *
     * The framework refuses the command with NotApplicable when the execution carries no document,
     * so the body does not write that guard itself (see CommandExecutionContext::target()).
     */
    NeedsDocument = 1 << 3,

    /**
     * @brief Acts on the presentation the dispatch resolved.
     *
     * Refused with NotApplicable when the execution carries no view - a console command, a headless run
     * and a window with no document open all have none. The view is read through
     * CommandExecutionContext::target().
     *
     * This declares PRESENCE only. What the view can do - a 3D area, a render mode, an editable selection - is
     * asked of the view itself: it implements the interface that names that ability, and the command checks the
     * cast at the start of its body and refuses with NotApplicable when it fails (see CommandTarget).
     */
    NeedsView = 1 << 4
};

/**
 * Bitwise operators, so a command can describe several characteristics at once
 * (a long-running command that also modifies business data, for instance):
 *
 *     CommandFlags flags() const override
 *     {
 *         return CommandFlags::Undoable | CommandFlags::LongRunning;
 *     }
 *
 * Test one bit with vn::testFlag(flags, CommandFlags::Undoable).
 */
VN_ENABLE_ENUM_FLAGS(CommandFlags);

/**
 * @brief Outcome of executing a Command.
 */
enum class CommandStatus : std::uint8_t
{
    /**
     * @brief The command completed successfully.
     */
    Success = 0,

    /**
     * @brief The command failed to complete.
     */
    Failed,

    /**
     * @brief The command was cancelled before completing.
     */
    Cancelled,

    /**
     * @brief The command ran to its end but the request does not apply right now.
     *
     * This is an outcome, not a failure: the command understood the request and nothing
     * went wrong, but the current context has nothing for it to act on - "export the
     * selected model" with no model selected, "reload the current document" with no
     * document open. Use it instead of Failed so the host can report it as what it is
     * (see the note on succeeded()): a Failed result is logged as an error and shown to
     * the user as "the command failed", which would be a false alarm.
     *
     * Set a message explaining what the context was missing; the host shows it. An empty
     * message means "nothing to say" and is reported as silence rather than as a failure.
     *
     * A STATIC condition ("only model documents", "only with widgets") belongs in CommandRequirements,
     * where the UI and the CLI can see it before the command runs. This status is for the DYNAMIC half:
     * a condition that depends on state the declaration cannot name (a selection, an edit mode, a
     * backend that failed to come up) - including a capability interface the target does not
     * implement, which the command checks at the start of its body.
     */
    NotApplicable,

    /**
     * @brief The invocation does not match the command's declaration.
     *
     * Dispatch refused the argument grammar before the command was instantiated: an unknown or
     * duplicated parameter, a missing required one, a value of the wrong kind, a second parameter-set
     * discriminant. It is a CALLER error, not a command fault - the command body never produces it.
     * The message carries the problem and the generated usage; the CLI maps it to its usage exit code,
     * and no history entry or executing/executed event exists for the run.
     *
     * Appended after NotApplicable on purpose: the numeric values of the other enumerators are part of
     * the plugin ABI.
     */
    InvalidArguments,
};

/**
 * @brief Result returned by Command::execute().
 *
 * Carries the execution status, an optional message describing the outcome
 * (usually set on failure), the named values produced for the command's
 * declared outputs (Command::outputs()), and optional opaque business data for
 * the host. succeeded() reports whether the command completed successfully.
 *
 * The two payload channels answer different questions: a declared output is a
 * named CommandValue the framework checks against the declaration and a parent
 * reads with output<T>(); data() is a std::any a host may fill with whatever it
 * understands, and it is never an argument channel or a declared output.
 */
class VN_APPFW_API CommandResult {
  public:
    CommandResult() = default;

    /**
     * @brief Constructs a result with a status and optional message.
     *
     * @param status Execution outcome.
     * @param message Optional description, usually a failure reason.
     */
    explicit CommandResult(CommandStatus status, String message = {});

  public:
    /**
     * @brief Returns the execution outcome.
     *
     * @return The status.
     */
    CommandStatus status() const;

    /**
     * @brief Returns whether the command completed successfully.
     *
     * NotApplicable is not a success, so a caller that has to know whether the work was
     * done still sees false; a caller deciding whether to report a failure must check the
     * status itself (the host reports NotApplicable as an explanation, never as an error).
     *
     * @return true if the status is Success.
     */
    bool succeeded() const;

    /**
     * @brief Returns the optional message describing the outcome.
     *
     * @return The message.
     */
    const String& message() const;

    /**
     * @brief Returns the business data produced by the command.
     *
     * This is an opaque host payload, never an argument channel and never a declared output: a
     * command that feeds another one declares named outputs (Command::outputs()) and the parent reads
     * them with output<T>(). Empty when the command produced no data.
     *
     * @return The data.
     */
    const std::any& data() const;

    /**
     * @brief Sets the business data produced by the command.
     *
     * @param data The data.
     */
    void setData(std::any data);

    /**
     * @brief Returns the named values the command produced for its declared outputs.
     *
     * @details
     * - Every value here was set with setOutput() and checked against Command::outputs() before the
     *   result reached this caller, the executed event or the history: the name is declared and the
     *   value holds the declared kind.
     * - A declared output may be absent from the result; absence is a legal answer and output<T>()
     *   reads it as std::nullopt.
     * - The status is the body's, not the table's: a Failed or Cancelled result keeps the values it did
     *   produce - the part a cancelled run got through - checked like any other.
     *
     * @return A borrowed view over the produced values, in first-set order (setting a name again keeps
     *         its place); valid until this result is modified or destroyed.
     */
    std::span<const std::pair<String, CommandValue>> outputs() const noexcept;

    /**
     * @brief Sets one named result value.
     *
     * @details
     * - The name must be one the command declares in Command::outputs() and the value must hold the
     *   declared kind. The framework checks both after the body returns: a result that breaks either
     *   is reported as Failed with the problem, replacing the body's own status and message, so a
     *   command that contradicts its own declaration is caught instead of reaching a parent as an
     *   untrustworthy value.
     * - Setting the same name twice replaces the earlier value.
     *
     * @param name Declared output name.
     * @param value Value to store.
     */
    void setOutput(const String& name, CommandValue value);

    /**
     * @brief Returns one declared output value.
     *
     * @details
     * - `T` must match the declared kind: `String` for a text, file or directory output; `int` for an
     *   integer; `double` for a number; `math::Point3d` for a point. A mismatch is a bug in the
     *   caller, not a user error, and answers `std::nullopt`.
     * - This is the LEAF read; a declared record or list is read with outputItems(), and asking this
     *   function for one answers `std::nullopt`.
     *
     * @param name Declared output name.
     * @return The value, or `std::nullopt` when the output is absent or holds another kind.
     */
    template <typename T>
    std::optional<T> output(const String& name) const
    {
        for (const auto& entry : outputs_) {
            if (entry.first == name) {
                return commandValueAs<T>(entry.second);
            }
        }
        return std::nullopt;
    }

    /**
     * @brief Returns the items of one declared output that carries a record or a list.
     *
     * @details
     * - The read of a SHAPED output, beside the leaf read above: a record's items are its fields in
     *   declaration order and a list's are its elements, and the command's own declaration says which,
     *   so a caller walks the items with the field table it declared (Command::outputs()).
     * - The view is borrowed from this result, like outputs(), and lives as long as it does.
     *
     * @param name Declared output name.
     * @return The items, or nullptr when the output is absent or holds a leaf.
     */
    const std::vector<CommandValue>* outputItems(const String& name) const noexcept;

  private:
    CommandStatus status_ = CommandStatus::Success;
    String        message_;
    std::any      data_;
    std::vector<std::pair<String, CommandValue>> outputs_;
};

/**
 * @brief Execution context handed to Command::execute().
 *
 * Created by the CommandManager for each execution and passed to the command.
 * The command reads application resources (services, config, ...) through
 * application(). The CommandManager provides a private implementation; user
 * code never constructs a context directly.
 */
class VN_APPFW_API CommandExecutionContext {
  public:
    virtual ~CommandExecutionContext() = default;

    /**
     * @brief Returns the application executing the command.
     *
     * @return The hosting Application.
     */
    virtual Application* application() const = 0;

    /**
     * @brief Returns the cancellation token for this execution.
     *
     * Pass it to cancellable async operations (e.g. vn::async::sleep with a
     * token); they throw TaskCancelledException once the execution is cancelled.
     *
     * @return The execution's cancellation token.
     */
    virtual std::stop_token stopToken() const = 0;

    /**
     * @brief Whether a cancellation has been requested for this execution.
     *
     * Commands doing non-cooperative work should poll this between steps.
     *
     * @return true when the execution should stop.
     */
    virtual bool isCancelled() const = 0;

    /**
     * @brief Starts a registered child command by name as part of this
     *        execution.
     *
     * The child is created through the command registry exactly like
     * CommandManager::executeCommandAndWait(name), joins this execution's chain
     * (sharing its cancellation source, so cancelCurrent() stops parent and
     * child together), and bypasses the serialization gate so it may run
     * inside a LongRunning parent. Every LongRunning command owns its own
     * ProgressHost, reached through CommandExecutionContext::progress(). A
     * foreground chain's child pushes onto the bar for its own duration and the
     * parent's host drives it again afterwards; a background chain's child stays
     * off the bar with its parent.
     * Use this — not
     * application()->commandManager()->executeCommandAndWait() — to start a nested
     * command: the manager cannot tell a nested call from a new top-level one
     * (both enter the same entry point and commands may hop threads), so
     * nesting must be marked explicitly through the execution context, and a
     * top-level call from inside a command would take the foreground away from it.
     *
     * @param name Registered child command name.
     * @return The child's execution outcome; Failed when the name is not
     *         registered, when the factory fails, or when the chain is already
     *         maxChainDepth() commands deep.
     */
    virtual vn::async::Task<CommandResult> executeChild(const String& name) = 0;

    /**
     * @brief Starts a caller-supplied child command as part of this execution.
     *
     * The instance shape of executeChild(const String&): the child joins this execution's chain
     * (sharing its cancellation source, so cancelCurrent() stops parent and child together) and
     * bypasses the serialization gate, exactly like a child created from the registry. What
     * differs is where the instance comes from: use this overload for a child parameterised by
     * the parent's own input, which cannot be pre-registered - registering it at run time would
     * churn the global registry, fire commandsChanged() and enter the persisted disable
     * preference.
     *
     * The execution owns the instance: move it in and do not use it afterwards, because the
     * frame awaiting the returned task destroys it as soon as the child finishes.
     * The disable rule matches CommandManager::executeCommandAndWait(Command*): a name that is
     * registered and disabled refuses the child, while a name that is not registered is the
     * caller's own business. The child shows up in executing/executed and in the history under
     * the name it reports; it is not listed by commandInfos() unless it is registered.
     *
     * @param command Child command; must not be null.
     * @return The child's execution outcome; Failed when command is null, when its name is a
     *         disabled registration, or when the chain is already maxChainDepth() commands deep.
     * @note Declared after the name overload on purpose: appending a virtual keeps the slot
     *       indices of implementations compiled against an older header.
     */
    virtual vn::async::Task<CommandResult> executeChild(std::unique_ptr<Command> command) = 0;

    /**
     * @brief Returns what this execution was dispatched to act on.
     *
     * @details
     * - Every layer may be null, and that is a legal state rather than a failure: CommandFlags::NeedsDocument and
     *   NeedsView are the declaration that turns a missing layer into a uniform NotApplicable result before the body
     *   runs, so the body itself reads the target without guarding for it.
     * - The target travels with the execution instead of being looked up from a window-wide slot, so two windows or
     *   two panes each keep their own answer.
     *
     * @return The target of this execution (never null itself; its layers may be).
     */
    virtual const CommandTarget& target() const = 0;

    /**
     * @brief Returns the admission facts of this execution (a value, not the run handle).
     *
     * @details
     * - The body reads the same facts the manager evaluated: a command that asks `admission().documentTypeId()`
     *   cannot disagree with the declaration that admitted it.
     * - The CommandManager returns the value it admitted the run with; a context that does not override builds one
     *   from `application()` and `target()`.
     * - `admission()` is the VALUE the gate used; this object is the RUN handle that carries cancellation, arguments,
     *   child execution and progress.
     *
     * @return The facts this execution was admitted against.
     */
    virtual CommandAvailabilityContext admission() const;

    /**
     * @brief Returns the tokens that followed the command name.
     *
     * @details
     * - The framework carries the tokens only: splitting the line is shared (one quoting dialect),
     *   interpreting it - positions, `--name`, a private grammar - is the command's own business.
     * - An execution without arguments returns an empty instance, never a null one, so a command reads
     *   it without guarding for absence.
     * - The arguments are copied into the execution frame at dispatch, so they are immutable here and
     *   may be read from whatever thread the command resumes on.
     * - The returned reference is valid for the whole execution; a command that keeps it beyond its
     *   execute() call reads a dead frame.
     *
     * @return The arguments of this execution.
     */
    virtual const CommandArguments& arguments() const = 0;

    /**
     * @brief Starts a registered child command by name with arguments, as part of this execution.
     *
     * @details
     * - The value shape of executeChild(const String&): the child is created through the registry, joins this
     *   execution's chain (sharing its cancellation source) and bypasses the serialization gate exactly like the
     *   name overload.
     * - **The child is a TASK of its own**: it owns its scale, so while it runs it drives the bar with its own
     *   0-100 %, and the task list and the badge count it. Use executeChild(name, args, portion) when it is a STAGE of
     *   this execution instead - one bar, continuous, and no row of its own.
     * - `args` goes through the same validator as every other dispatch: tokens are parsed against the child's
     *   declaration and typed values from CommandArguments::fromValues() are checked against it, so a parent passes
     *   what it computed instead of formatting text the child would have to parse again. The child reads the
     *   canonical record and the converted values, defaults included.
     * - Never prompts: the parent is already running, so a missing required parameter answers
     *   CommandStatus::InvalidArguments instead of asking (C7).
     * - The child appears in executing/executed and in the history under its own name, with the canonical record the
     *   validator produced.
     * - One child at a time: a call while another child of this execution has not returned is refused with `Failed`,
     *   because the chain is a stack and the bar is a breadcrumb (two live children would be recorded as one inside the
     *   other). Work that runs concurrently belongs inside ONE child, which carves its own portions.
     *
     * @param name Registered child command name.
     * @param args Arguments of the child; copied before this call returns, so a temporary is safe.
     * @return The child's execution outcome; Failed when the name is not registered, when the factory fails, when the
     *         chain is already maxChainDepth() commands deep, or when a child is already running. A child's
     *         InvalidArguments reaches the parent unchanged.
     * @note Declared after arguments() on purpose: appending a virtual keeps the slot indices of implementations
     *       compiled against an older header.
     */
    virtual vn::async::Task<CommandResult> executeChild(const String& name, const CommandArguments& args) = 0;

    /**
     * @brief Returns the progress-reporting surface of THIS execution.
     *
     * @details
     * - The CommandManager creates one ProgressHost for every LongRunning command and returns it here as the narrow
     *   surface a command may use (`range()`, `scope()`, `setLabel()`). A command never reads
     *   ProgressHost::foregroundHost(): that names the host that drives the bar, while this value names the host of
     *   this execution.
     * - The surface is inert for a command that is not LongRunning (see OperationProgress), so a command keeps one
     *   code path and cannot borrow another operation's host.
     * - The host is on the foreground stack only when this run owns the bar. A background task - a non-document
     *   LongRunning command admitted while the slot is held - gets a registered host that the bar never reads, so its
     *   progress reaches the task list and the badge only.
     *
     * @note Declared after executeChild(name, args) on purpose: appending a virtual keeps the slot indices of
     *       implementations compiled against an older header. The value borrows the host for the whole execution.
     *
     * @return This execution's progress surface; inert when the command is not LongRunning and it is not a stage.
     */
    virtual OperationProgress progress() const;

    /**
     * @brief Starts a registered child command as a STAGE of this execution's scale.
     *
     * @details
     * - Same registry, chain, target, cancellation, validation, history and refusal results as
     *   executeChild(name, args); the ONE difference is the progress surface the child receives.
     * - **The child is a stage of this operation, not a task**: it gets no host of its own, so it never drives the bar
     *   with its own 0-100 % and never appears in the task list or the badge. It reports inside @p portion - a share of
     *   THIS execution's scale - so the bar keeps one meaning ("how much of the operation is done") and never jumps
     *   back at a stage boundary.
     * - @p portion is what makes the call a stage: carve it from this execution's own scope with `next(share)`, then
     *   await the call immediately. `root.next(30)` of a 100-unit scale gives the child `30 %` of the operation.
     * - The child's title (its `description()`, else its name) names the bar while it runs, and this execution's own
     *   label is restored when it returns - whatever its outcome. A child that opens its own stages renames the bar
     *   through them.
     * - A default-constructed (empty) portion is legal and means "this child runs unobserved": an execution without a
     *   scale still runs its children, so a parent never branches on whether it is observed.
     * - The child's code does not change between the two modes: it opens stages with `progress().scope(name, max)` and
     *   reports steps; only the numbers' destination differs (`OperationProgress`).
     * - Await the returned task in this frame. The portion belongs to this execution's scale, so a task started here
     *   and awaited after this execution ends would report into a destroyed scope.
     *
     * @param name    Registered child command name.
     * @param args    Arguments of the child; copied before this call returns.
     * @param portion Share of this execution's scale the child reports into; consumed. Empty runs it unobserved.
     * @return The child's execution outcome; same refusals as executeChild(name, args).
     * @note Declared last on purpose: appending a virtual keeps the slot indices of implementations compiled against an
     *       older header.
     */
    virtual vn::async::Task<CommandResult> executeChild(const String& name, const CommandArguments& args, progress::ProgressRange portion) = 0;

    /**
     * @brief Defers one step until THIS execution has ended: it runs on the application thread and is dropped on teardown.
     *
     * @details
     * - "Ended" is the run accounting, not the call stack: the frame's stack entry is popped and its run is released
     *   before the step runs, so a caller that asks the document manager anything sees this run already finished. The call
     *   itself may return before the step runs.
     * - The boundary is THIS execution's run, not the chain's: the step is queued on the application thread, so when it
     *   runs the parent that awaited a child may still be running, may have finished, or may have moved on. Only a
     *   top-level execution is ordered against its chain, because that chain is that one frame. A command whose action
     *   must observe the end of a chain declares CommandRequirements::top_level_only rather than guessing.
     * - The application thread is where steps run, queued through the main-thread dispatcher. A host without an event loop
     *   runs it at the end of the frame instead; either way it is not run inside the command body.
     * - This is what a command uses when its result destroys what its own target borrows - closing the document it acts on,
     *   for instance: `close()` refuses while a live chain targets the document, and the chain is this execution.
     * - Dropped, not deferred, when the application is tearing down: a step queued after the loop stopped never runs, which
     *   is what keeps it from touching services that are being destroyed.
     * - It runs whatever this run's outcome was - Success, Failed, Cancelled, or an exception escaping the body: the step
     *   is a decision already taken, not a compensation for one.
     * - A step that throws is logged and contained. It runs after the frame, where there is no caller left to hand the
     *   exception to, so an escaping exception would reach std::terminate instead.
     * - Every call is one step, run at most once; several calls run in registration order. Use it for one deferred step,
     *   not for periodic work.
     *
     * @warning
     * - Nothing about the target outlives the run. The document this execution acted on is borrowed, and by the time the
     *   step runs it may already be closed (by another chain, or by the user): a manager answers a document it no longer
     *   holds as "not mine" rather than acting on something else. A step that names a document must be written for "it may
     *   already be gone".
     *
     * @param continuation Callable to run; an empty callable is ignored. It must not touch this context (the frame is
     *                     gone) and must not assume the command instance still exists.
     * @note Declared last on purpose: appending a virtual keeps the slot indices of implementations compiled against an
     *       older header.
     */
    virtual void afterExecution(std::function<void()> continuation) = 0;
};

/**
 * @brief Base class of all user operations.
 *
 * A Command describes one user operation, runs the concrete business logic in
 * execute(), and accesses application services through the execution context.
 * It does not store long-lived application state and does not manage UI or
 * document lifecycles.
 *
 * Commands run through the CommandManager. A command may start nested commands
 * via context->executeChild(), which joins the calling execution: it shares its
 * chain and cancellation source (every LongRunning command still owns its own
 * ProgressHost) and is bounded by CommandManager::maxChainDepth().
 */
class VN_APPFW_API Command : public Object {
    VN_OBJECT_META_DECL;
    VN_DISABLE_COPY_MOVE(Command);

  public:
    /**
     * @brief Default-constructs a command.
     *
     * Required so commands can be created through the registered factory
     * (registerCommand<T> instantiates T with new T).
     */
    Command() = default;

  public:
    /**
     * @brief Unique command name used as identifier and for menus.
     *
     * @return The command name.
     */
    virtual String name() const = 0;

    /**
     * @brief Group the command belongs to (menu/toolbar grouping).
     *
     * May be empty when the command has no group.
     *
     * @return The group name.
     */
    virtual String group() const = 0;

    /**
     * @brief Short human-readable description of what the command does.
     *
     * @return The description, empty when not provided.
     */
    virtual String description() const
    {
        return {};
    }

    /**
     * @brief Execution characteristics of this command.
     *
     * @return The command flags.
     */
    virtual CommandFlags flags() const = 0;

    /**
     * @brief Declares the non-target facts the framework can evaluate before the body runs.
     *
     * @details
     * - This is the declaration the UI greys an item with, the CLI lists, and the manager pre-checks. A dynamic
     *   condition stays in availability() or the body.
     * - The default declares nothing; a command with the legacy `NeedsDocument` / `NeedsView` flags does NOT have to
     *   migrate: effectiveRequirements() merges the flags into this value.
     *
     * @return The declared requirements (target presence, document types, host capabilities, interactive input).
     */
    virtual CommandRequirements requirements() const;

    /**
     * @brief Returns the requirements with the legacy target flags merged in.
     *
     * @details
     * - One place merges the spellings: `NeedsDocument` sets `needs_document`, `NeedsView` sets `needs_view`, and a
     *   non-empty `document_types` sets `needs_document` too (naming the accepted types already requires a document).
     *   The manager, the listing cache and the default availability() all read this value, so a command that only
     *   declares flags keeps working unchanged.
     *
     * @return The effective requirements of this command.
     */
    CommandRequirements effectiveRequirements() const;

    /**
     * @brief Answers whether the command can run in the given context.
     *
     * @details
     * - The default evaluates effectiveRequirements(), which is the same answer the listing shows.
     * - A command with a dynamic condition overrides this, typically calls the base first, then adds its own check and
     *   answers `CommandAvailabilityReason::NotApplicable` with a `detail` that names what the context is missing. A
     *   refusal here reaches the caller as `CommandStatus::NotApplicable`, not as a failure.
     * - The manager asks this on a throwaway instance before it runs the body, and so does the command UI before it
     *   lets the user click: keep the answer cheap (count what is there, read a mode), and leave IO to execute().
     *
     * @param context The facts of the dispatch being admitted.
     * @return The answer; a refusal carries the reason and a detail text.
     */
    virtual CommandAvailability availability(const CommandAvailabilityContext& context) const;

    /**
     * @brief Runs the command business logic.
     *
     * The command may suspend on asynchronous operations (for example user
     * input or an asynchronous delay) by co_awaiting them.
     *
     * @param context Execution context providing application access and
     *                nested command execution.
     * @return A task yielding the execution outcome.
     */
    virtual vn::async::Task<CommandResult> execute(CommandExecutionContext* context) = 0;

    /**
     * @brief Declares the parameters this command accepts, one or more spellings.
     *
     * @details
     * - This is the grammar every invocation entry validates against: dispatch converts tokens (or
     *   the caller's typed values) with it, fills the defaults, refuses a call that does not fit
     *   with CommandStatus::InvalidArguments and hands the canonical form to the body.
     * - The table is registration data: it is read once by the registration probe and cached, so
     *   listing, help and completion never instantiate a command. Keep it cheap and constant.
     * - The default declares nothing: the command keeps reading raw tokens() itself, exactly as
     *   before declarations existed. A declaration adds meaning; it never removes the old reading.
     * - An invalid declaration (duplicate names, a required parameter with a default, a default of
     *   the wrong kind, a reserved `--help` / `-h`) is refused at registration.
     *
     * @return The parameter sets; empty when the command declares none.
     * @note Declared after execute() on purpose: appending a virtual keeps the slot indices of
     *       implementations compiled against an older header (the plugin ABI still moves, because
     *       the manager CACHES this table in CommandInfo).
     */
    virtual std::vector<CommandParameterSet> parameterSets() const;

    /**
     * @brief Declares the result values this command produces.
     *
     * @details
     * - This is the contract a parent command or a host reads a result with: the body sets each value by
     *   name (CommandResult::setOutput()) and the framework checks every produced value against this
     *   table before the result reaches a caller, the executed event or the history. An undeclared name,
     *   a value of another kind, a value with no content, and an invalid table are defects of the
     *   COMMAND - its own two halves disagreeing - so the result is reported as Failed with the problem
     *   instead of being handed on half-trusted (appfw-command-arguments.md C15, R13).
     * - A declared value may be absent from a result: absence is a legal answer and reads as
     *   std::nullopt (unlike a parameter, an output has no `required`).
     * - The table IS cached beside the parameter sets (`CommandInfo::outputs`): the generated help and the machine
     *   listing name an output's shape before a run, and the run-time check still reads the instance's own table.
     * - The declaration is data: keep it cheap and constant. A registered command whose table is invalid
     *   is refused at registration; an unregistered instance fails its first execution.
     *
     * @return The declared outputs; empty when the command declares none.
     * @note Declared after parameterSets() on purpose: appending a virtual keeps the slot indices of
     *       implementations compiled against an older header.
     */
    virtual std::vector<CommandOutput> outputs() const;
};

VN_APPFW_NS_END
