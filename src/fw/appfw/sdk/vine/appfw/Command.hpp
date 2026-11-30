#pragma once

#include "appfw_global.hpp"

#include <any>
#include <cstdint>
#include <memory>
#include <stop_token>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/HostProfile.hpp>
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
 * Version 1 defines three flags: Undoable for commands that modify business
 * data, Exclusive for commands that take over the foreground, and LongRunning
 * for commands that may take a long time.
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
     * bypasses the serialization gate that rejects other top-level commands while
     * a LongRunning operation is busy.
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
     * @brief May run for a long time; reports progress and serializes input.
     *
     * A LongRunning top-level command creates an ambient ProgressHost so the
     * command can report progress through ProgressScope without wiring any
     * UI. While it runs, the application is considered busy: other top-level
     * commands are rejected with a "another operation is in progress" result
     * and the UI may show a progress bar with a cancel button.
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
};

/**
 * @brief Result returned by Command::execute().
 *
 * Carries the execution status, an optional message describing the outcome
 * (usually set on failure), and optional business data produced by the
 * command. succeeded() reports whether the command completed successfully.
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
     * Empty when the command produced no data. Retrieve the typed value with
     * std::any_cast<T>.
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

  private:
    CommandStatus status_ = CommandStatus::Success;
    String        message_;
    std::any      data_;
};

/**
 * @brief Why a command is not available in a context.
 *
 * @details
 * - One reason per check, in the evaluator's fixed order (document, type, view, host capability, interactive), so the
 *   refusal text a user sees is deterministic rather than "whichever check happened to run first".
 * - `None` accompanies `available = true`. The values up to `NotInteractive` are the refusals the DECLARED half can
 *   produce; `NotApplicable` is the command's own dynamic judgement and `Unavailable` is the manager failing to obtain
 *   an instance, so a listing (declared answers only) never reports either of those two.
 */
enum class CommandAvailabilityReason : std::uint8_t
{
    None,
    NotRegistered,
    Disabled,
    NeedsDocument,
    WrongDocumentType,
    NeedsView,
    MissingHostCapability,
    NotInteractive,
    NotApplicable,
    Unavailable,
};

/**
 * @brief The answer `CommandRequirements::evaluate()` gives for one context.
 */
struct CommandAvailability {
    /// Whether the command may run in the context the answer was computed for.
    bool available = true;

    /// Which check refused it; `None` when available.
    CommandAvailabilityReason reason = CommandAvailabilityReason::None;

    /// Human-readable explanation for the UI tooltip and the CLI listing; empty when available.
    String detail;
};

/**
 * @brief What an execution acts on: a document, its presentation, or neither.
 *
 * @details
 * - Both layers are nullable, and empty is a legal state: a console command, a headless run and a window with nothing
 *   open all carry an empty target. CommandFlags::NeedsDocument / NeedsView turn that state into a uniform
 *   NotApplicable result before the command body runs.
 * - The target is what the DISPATCH resolved (the initiating widget, else the current document's view), not "whatever
 *   is current at run time": the two differ as soon as a second window or a second pane exists.
 * - The view is an opaque Object here on purpose: the command layer names the target without importing GUI types.
 *   GUI code reads it typed through `gui::targetView(target)`.
 * - The target carries REFERENCES ONLY, never a summary of what they can do. A command asks the object itself:
 *   `obj_cast<T>(target.document)` for a document ability, and a capability interface implemented by the view for a
 *   presentation ability (`gui::targetView(target)` then `dynamic_cast`). An object that does not implement an
 *   interface cannot be operated through it, so the cast IS the capability answer; the framework keeps no
 *   capability taxonomy of its own.
 */
struct CommandTarget {
    /// The document the execution acts on, or nullptr.
    Document* document = nullptr;

    /// The presentation the execution acts on (a document view in the GUI layer), or nullptr.
    vn::Object* view = nullptr;

    /**
     * @brief Returns whether neither layer is present.
     *
     * @return true when the execution has nothing to act on.
     */
    bool isEmpty() const noexcept
    {
        return document == nullptr && view == nullptr;
    }
};

/**
 * @brief The facts a command's availability is evaluated against.
 *
 * @details
 * - Built once by the dispatcher (`makeCommandContext()`), so a plugin guard, a command declaration and a listing all
 *   answer from the same host profile and target.
 * - `application` is borrowed for the call; the target's layers are borrowed the same way (they are what the dispatch
 *   resolved, not owned copies).
 * - The document type is read from the target, not stored beside it: two copies of that fact could disagree.
 */
struct CommandContext {
    /// The application whose host profile and user IO answer the host facts; may be null in a fixture.
    Application* application = nullptr;

    /// What the execution acts on.
    CommandTarget target;

    /// What the running process provides (`Application::host().capabilities`).
    HostCapability host_capabilities = HostCapability::None;

    /// Whether user input can be requested (a terminal, a window); false in a pipe or a batch run.
    bool interactive = false;

    /**
     * @brief Returns the type id of the target document, or an empty string when there is none.
     *
     * @return The document type id the availability checks and the command body both read.
     */
    String documentType() const;
};

/**
 * @brief The facts a command declares about where it can run.
 *
 * @details
 * - Every field is a fact the FRAMEWORK can evaluate without knowing a presentation or a plugin: target presence,
 *   document identity, host capability and interactive input. What an object can DO is not declared here - a command
 *   asks the object through a capability interface and refuses with a reason when it does not implement it (see
 *   CommandTarget).
 * - `needs_document` and `needs_view` are declared here as well as by the legacy `CommandFlags::NeedsDocument` /
 *   `NeedsView`; `Command::effectiveRequirements()` merges both spellings, so a command may migrate one flag at a time
 *   and the manager always evaluates the union.
 * - A non-empty `document_types` implies `needs_document`: naming the types a command accepts is already a statement
 *   that a document must be open, and `evaluate()` reads the two together instead of trusting the caller to set both.
 * - `document_types` holds `Document::typeId()` values - IDENTITY, not ability (use an interface for "anything
 *   exportable"); empty means any document.
 * - `host_capabilities` is a required subset: empty means any host, otherwise every declared bit must be provided.
 * - `interactive` means the command prompts the user; the console implementation answers it from the terminal.
 */
struct CommandRequirements {
    /// Whether the command needs an open document; implied by a non-empty `document_types`.
    bool needs_document = false;

    /// Whether the command needs a presentation target; what that view can do is the command's own check.
    bool needs_view = false;

    /// Document type ids the command accepts; empty = any type.
    std::vector<String> document_types;

    /// Host capabilities the command needs; empty = any host.
    HostCapability host_capabilities = HostCapability::None;

    /// Whether the command asks the user for input while it runs.
    bool interactive = false;

    /**
     * @brief Evaluates the declaration against one context.
     *
     * @details
     * - The checks run in a fixed order: document presence, document type, view presence, host capability,
     *   interactive input. The first failure wins, so the refusal is deterministic and the reason is the most specific
     *   fact that is missing.
     * - This is the declared half only. A dynamic condition (selection count, edit mode, backend state) belongs in
     *   `Command::availability()` or the body and is reported separately.
     *
     * @param context The facts of one dispatch or one listing row.
     * @return The answer; `available` is true when every declared fact is satisfied.
     */
    CommandAvailability evaluate(const CommandContext& context) const;
};

/**
 * @brief Builds the availability context of one dispatch or listing row.
 *
 * @details
 * - One factory, so the host capabilities, the interactive answer and the target are read the same way everywhere.
 * - The application may be null (a fixture constructing a context by hand); the result then carries no host
 *   capabilities and is non-interactive.
 *
 * @param application Application whose host profile is read; may be null.
 * @param target What the dispatch resolved (or the listing is about).
 * @return The context.
 */
VN_APPFW_API CommandContext makeCommandContext(Application* application, const CommandTarget& target);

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
     * ProgressHost, so a child takes over the progress bar for its own duration
     * and the parent's host is current again afterwards.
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
     * @brief Returns the availability context this execution was admitted with.
     *
     * @details
     * - The body reads the same facts the manager evaluated, instead of recomputing the host profile or the document
     *   type: a command that asks `context().documentType()` cannot disagree with the declaration that admitted it.
     * - The default implementation builds the value from `application()` and `target()`; a manager that already has it
     *   may override this to avoid recomputing the interactive answer.
     *
     * @return The context of this execution.
     */
    virtual CommandContext context() const;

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
    virtual CommandAvailability availability(const CommandContext& context) const;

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
};

VN_APPFW_NS_END
