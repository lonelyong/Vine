#pragma once

#include "appfw_global.hpp"

#include <cstdint>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>

#include <vine/appfw/HostProfile.hpp>

VN_APPFW_NS_BEGIN

class Application;
class Document;

// The "may this command run, here" contract, stated apart from the operation `Command.hpp` defines: what an
// execution acts on, the facts a candidate run is evaluated against, what the command declares about them, the
// answer, and how a surface presents a refusal.
//
// A surface asks this BEFORE it offers or starts a command, and the answer never runs it - the same separation as
// IOleCommandTarget::QueryStatus beside Exec, WPF's ICommand::CanExecute beside Execute, MFC's ON_UPDATE_COMMAND_UI
// handler beside the command handler, and Blender's Operator.poll() beside execute() (appfw-command-arguments.md
// 2.20). A command author implements the two declarations here (`requirements()`, `availability()`); a host reads the
// answer; neither needs the execution handles, which is why this header sits below `Command.hpp`.
//
// `CommandTarget` lives here rather than with the operation because it is the SUBJECT the answer is about and the
// execution acts on: a type both need must sit below both, and this is the lower header.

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

VN_APPFW_NS_END
