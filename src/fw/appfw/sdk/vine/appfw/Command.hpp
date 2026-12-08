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
#include <vine/appfw/HostProfile.hpp>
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

  private:
    CommandStatus status_ = CommandStatus::Success;
    String        message_;
    std::any      data_;
    std::vector<std::pair<String, CommandValue>> outputs_;
};

/**
 * @brief Why a command is not available in a context.
 *
 * @details
 * - One reason per check, in the evaluator's fixed order (document, type, view, host capability, interactive), so the
 *   refusal text a user sees is deterministic rather than "whichever check happened to run first".
 * - `None` is the available answer, and `CommandAvailability::isAvailable()` derives from it. The values up to
 *   `NotInteractive` are the refusals the DECLARED half can produce; `NotApplicable` is the command's own dynamic
 *   judgement and `Unavailable` is the manager failing to obtain an instance, so a listing (declared answers only)
 *   never reports either of those two.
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
 *
 * @details
 * - ONE FACT, HELD ONCE: the reason is the whole answer, and `None` is "available" - `isAvailable()` derives from it,
 *   so an answer cannot say "available" and name a refusing check at the same time (`G1`, `G4`). `detail` is what a
 *   surface shows when the reason is a refusal.
 */
struct CommandAvailability {
    /// Which check refused it; `None` when the command is available.
    CommandAvailabilityReason reason = CommandAvailabilityReason::None;

    /// Human-readable explanation for the UI tooltip and the CLI listing; empty when available.
    String detail;

    /**
     * @brief Reports whether the command may run in the context the answer was computed for.
     *
     * @return true exactly when reason is `None`.
     */
    bool isAvailable() const noexcept
    {
        return reason == CommandAvailabilityReason::None;
    }
};

/**
 * @brief How a command item presents a refusal: greyed with its reason, off the surface, or none of its business.
 *
 * @details
 * - The choice belongs to the surface that shows the command (a ribbon group, a button), because how much room a
 *   refusal deserves depends on what the entry names: a verb that names an existing row is better greyed than gone,
 *   while an entry for another document type can never wake up on this page and is better absent.
 * - `Disable` is the default: the item stays, is greyed, and the refusal is appended under the command's description.
 * - `Hide` takes the item off its surface for a refusal about WHICH document is open - none, or another type. The user's
 *   next New / Open / switch settles those, so the entry appears as the ribbon follows the document that was chosen.
 *   Every refusal about the MOMENT (a busy gate, an empty selection, a missing view, the user's own preference) keeps
 *   greying, because an entry that disappears and returns while the user works is worse than a greyed one; a further
 *   reason joins the hidable pair only with the surface that needs it.
 * - `Ignore` leaves the item exactly as its owner set it: the binding writes nothing, so a surface that paints its own
 *   state keeps full control - and owns the divergence from what dispatch will answer.
 */
enum class CommandRefusalPolicy : std::uint8_t
{
    Disable,
    Hide,
    Ignore,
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
 * @brief The facts one candidate command execution is evaluated against (a VALUE, not the run handle).
 *
 * @details
 * - Built once by the dispatcher (`makeCommandAvailabilityContext()`), so a plugin guard, a command declaration and a
 *   listing all answer from the same host profile and target.
 * - This is the input to `CommandRequirements::evaluate()` and `Command::availability()`; it also exists for a listing
 *   row, where there is no execution at all. It carries no cancellation, arguments or progress - those are
 *   `CommandExecutionContext`'s, which contains the value the run was admitted with (`admission()`).
 * - `application` is borrowed for the call; the target's layers are borrowed the same way (they are what the dispatch
 *   resolved, not owned copies).
 * - The document type is read from the target, not stored beside it: two copies of that fact could disagree.
 */
struct VN_APPFW_API CommandAvailabilityContext {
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
    String documentTypeId() const;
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
 * - `top_level_only` is about the call's PLACE, not about the context: the manager refuses a nested run of such a
 *   command, because what the command destroys or replaces is what the whole chain borrows.
 */
struct VN_APPFW_API CommandRequirements {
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
     * @brief Whether the command may only be started as a top-level execution.
     *
     * @details
     * - A command that destroys or replaces what its execution borrows needs the WHOLE chain to be over, and a nested
     *   execution cannot know when that is: its own step runs once its run is released, which may be before or after the
     *   parent finishes (see CommandExecutionContext::afterExecution()). Such a command declares this and the manager
     *   refuses a nested run with NotApplicable, instead of letting it act on a chain that may still be using the target
     *   - or quietly succeed after the chain ended, so that the same call answers differently depending on whether the
     *   parent happened to suspend.
     * - This is an admission rule, not an availability one: a listing still offers the command, because starting it from
     *   the top level is exactly how it is meant to run.
     * - A command that does not declare it may be nested like any other; only a command that must observe the end of the
     *   chain pays for this.
     */
    bool top_level_only = false;

    /**
     * @brief Whether this declaration carries a document target.
     *
     * @details
     * - One spelling for the two facts that say it: `needs_document`, and a non-empty `document_types` (naming the
     *   accepted types already requires an open document). The busy policy and the availability evaluator both ask
     *   this question, and asking two fields in two places is how the gate and the greyed item drift apart.
     *
     * @return true when the command acts on a document.
     */
    bool declaresDocumentTarget() const noexcept
    {
        return needs_document || !document_types.empty();
    }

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
     * @return The answer; `isAvailable()` is true when every declared fact is satisfied.
     */
    CommandAvailability evaluate(const CommandAvailabilityContext& context) const;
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
VN_APPFW_API CommandAvailabilityContext makeCommandAvailabilityContext(Application* application, const CommandTarget& target);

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
 * @brief The kind of value a declared parameter or output carries.
 *
 * @details
 * - The kind is a fact of the DECLARATION, not of the token: dispatch converts and validates the
 *   text (or the caller's typed value) with it, and the command reads the converted value.
 * - `Choice` is text restricted to CommandParameter::choices, which is how a mode keyword becomes a
 *   declaration fact instead of a hand-written comparison in every command.
 * - The kind also names the UserIO call a generated prompt uses, so adding one is both a grammar and a
 *   prompt decision (see appfw-command-arguments.md F10).
 * - A declared output (CommandOutput) uses the same kind set; `Choice` is not a valid output kind
 *   because an output has no list to choose from, and a produced value must hold the declared kind
 *   exactly.
 * - The kind is the VALUE's type and nothing else: a path the command reads and a path it writes are both
 *   `File`, because both convert from the same text and validate the same way. Whether the file has to exist is
 *   CommandParameter::require_existing, which is picker policy (see that field).
 * - `std::uint8_t` under the hood: the value crosses the plugin boundary inside a parameter table.
 */
enum class CommandParameterKind : std::uint8_t
{
    /// Any text; prompted with UserIO::getStringAsync().
    String,

    /// A whole number; prompted with UserIO::getIntAsync().
    Integer,

    /// A finite number; prompted with UserIO::getDoubleAsync().
    Double,

    /// Three finite numbers written `x,y,z`; prompted with UserIO::getPoint3dAsync().
    Point3d,

    /// A file path; prompted with UserIO::getFileAsync().
    File,

    /// A directory path; prompted with UserIO::getDirAsync().
    Directory,

    /// One of `choices`, matched case-insensitively; prompted as text.
    Choice,
};

/**
 * @brief One parameter a command declares.
 *
 * @details
 * - The declaration is the grammar: dispatch parses the tokens (or validates the caller's values) by
 *   it, refuses a call that does not fit with CommandStatus::InvalidArguments, and fills defaults; the
 *   command reads the converted value through CommandArguments::value<T>().
 * - A parameter with `position >= 0` may be given positionally; every parameter may be given by
 *   `--name value` (or `--name=value`), and by `-s value` when `short_name` is set.
 * - `required` means every call must provide it; a required parameter has no default, and registration
 *   refuses the pair.
 * - For `File` / `Directory`, `extensions` and `require_existing` describe the picker a host shows; they never
 *   change validation (the command still decides whether the answer is usable).
 */
struct CommandParameter
{
    /// Name typed after `--`; non-empty, without whitespace, and must not start with '-'.
    String name;

    /// One-character option name typed after a single '-'; 0 = none.
    char8_t short_name{ 0 };

    /// What a token is converted to and validated against.
    CommandParameterKind kind{ CommandParameterKind::String };

    /// Position of a positional token (0-based, unique within the set); -1 = named only.
    int position{ -1 };

    /// Whether every call must provide the parameter; implies no default.
    bool required{ false };

    /// Value used when an optional parameter is absent; empty = none.
    std::optional<CommandValue> default_value;

    /// Human-readable text: the prompt of a generated prompt and the usage line.
    String description;

    /// Accepted spellings for CommandParameterKind::Choice, in canonical order; empty otherwise.
    std::vector<String> choices;

    /// Accepted extensions for a `File`/`Directory` picker; empty = no restriction.
    std::vector<String> extensions;

    /// Whether the file a `File` parameter names must already exist; false = the command creates it.
    ///
    /// The DIRECTION of the I/O, and only that: a host reads it to decide which picker to show (a save dialog does
    /// not demand the file be there, an open dialog does) and to name the value in the usage line. The framework
    /// never checks it, exactly like `extensions`; a path the command writes is a `File` like any other.
    bool require_existing{ true };
};

/**
 * @brief One result value a command declares.
 *
 * @details
 * - The declaration is the contract a parent command or a host reads a result with: the body sets the
 *   value by this name (CommandResult::setOutput()) and the framework checks every produced value
 *   against this kind before the result reaches a caller, the executed event or the history.
 * - An output is never required: a result may omit a declared value, and a reader then gets
 *   std::nullopt (a "find" command that found nothing produces nothing).
 * - The name is one token (no whitespace, no leading '-'), like a parameter name, and is unique within
 *   the table; `Choice` is refused as a kind because an output has no list to choose from. A registered
 *   command with an invalid table is refused at registration; an unregistered instance fails its
 *   first execution.
 */
struct CommandOutput
{
    /// Name a caller reads the value with (CommandResult::output<T>()); non-empty, one token.
    String name;

    /// The kind the produced value must hold exactly.
    CommandParameterKind kind{ CommandParameterKind::String };
};

/**
 * @brief One spelling of a command's parameters: a discriminant plus its parameter table.
 *
 * @details
 * - `name` is the discriminant token; dispatch matches it case-insensitively at the first token and
 *   consumes it. At most one set is `is_default`: its discriminant may be omitted, the canonical record
 *   omits it, and it is the set a call without a set token uses.
 * - A set that is not the default must name itself, or no call could ever select it.
 * - A command with one spelling returns one set and need not mark it default: a call with no
 *   discriminant selects it when it is the only set (registration treats a single unnamed set as the
 *   default one).
 * - A set is a COMPLETE spelling, not a delta on another one: what differs between two spellings is
 *   stated twice, once per set, so a parameter one spelling does not have is simply absent there. That is
 *   how a command expresses "these options exist only for this mode" - `meshstudio`'s `export` declares one
 *   set per writable format, and only the formats that have a binary/text variant declare `encoding`.
 * - The body reads the spelling the call selected with CommandArguments::setName(); the discriminant is
 *   also the first token of the canonical record, which is what a replay re-types.
 */
struct CommandParameterSet
{
    /// Discriminant spelling; may be empty when the set is the default and the only set.
    String name;

    /// Whether this set applies when the call names none; at most one set is default.
    bool is_default{ false };

    /// Human-readable text for the usage line.
    String description;

    /// Parameters of this set, in declaration (= canonical) order.
    std::vector<CommandParameter> parameters;
};

/**
 * @brief One typed argument set checked against one declaration: the canonical values, or what refused them.
 *
 * @details
 * - A TYPED call carries values, not a command line: unknown and duplicate names are refused, every value is
 *   converted to its parameter's kind, defaults are filled, and a required parameter that is still missing is named
 *   (`G1`, `G4`).
 * - Command dispatch and document-type creation both ask checkArguments(): a document's creation values and a
 *   command's arguments are one grammar, so the two entry points cannot answer "what fits this declaration"
 *   differently (`G6`).
 * - The token grammar of a text entry stays in the dispatch path; this checks VALUES only.
 */
struct VN_APPFW_API CheckedArguments
{
    /// Whether the call fits the declaration.
    bool ok{ false };
    /// The values with defaults filled, in declaration order; valid when ok.
    CommandArguments canonical;
    /// What refused the call; empty when ok.
    String problem;
};

/**
 * @brief Checks one typed argument set against one declared parameter set.
 *
 * @details
 * - The declared parameter set is the contract: a name it does not declare cannot be supplied, a value that does
 *   not fit its kind is refused, and a required parameter without a value is the one failure a caller cannot avoid
 *   by convention.
 * - A default is filled here, so the consumer of the canonical values (a command body, a document factory) never
 *   repeats the "what to use when it is absent" rule.
 *
 * @param declaration The set the values must fit.
 * @param input       The typed values a caller states; tokens are ignored (a typed call has none).
 * @return The canonical values with defaults, or the sentence that refused the call.
 */
VN_APPFW_API CheckedArguments checkArguments(const CommandParameterSet& declaration, const CommandArguments& input);

/**
 * @brief Generates the usage text of a command from its declaration.
 *
 * @details
 * - One line per parameter set: `usage: name [set] <parameter> ...`, where a parameter is rendered as the
 *   token the parser accepts - its kind, its choices, a `?` when optional and its default value - and the
 *   default set is marked `(default)`.
 * - The text is generated from the declaration and never hand-written, so help, the listing and the
 *   InvalidArguments message cannot drift from the grammar.
 * - An undeclared command renders `usage: name`: it declares no parameters, and the line names the one
 *   thing the framework knows about the call.
 *
 * @param command_name Name the usage starts with.
 * @param sets         Declared parameter sets; empty for a command that declares none.
 * @return The usage text, one line per set.
 */
VN_APPFW_API String commandUsageText(const String& command_name, std::span<const CommandParameterSet> sets);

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
     * - Unlike parameterSets(), this table is NOT cached: nothing reads an output before the run, so the
     *   run itself is the one reader and the one place the table is checked. A listing or JSON contract
     *   for outputs arrives with the text-pipeline backlog item that needs it.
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
