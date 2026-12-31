#pragma once
#include "graphics_global.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <vine/String.hpp>

#include "PassDesc.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief Why a plan was refused, as ONE stable code per cause.
 *
 * @details
 * - A CODE, not a sentence: the answer a host acts on is "which of these codes is wrong", and a
 *   sentence is what changes the day someone rewords it. The sentence accompanies the code (see
 *   PlanProblem::detail), the code is what a test and a host switch on.
 *
 * @note
 * - The set is closed on purpose (`G8`): a new failure of a plan is a new code added here, next to its
 *   check in validatePlan(), not a new string somewhere in a report.
 * - A PRECONDITION IS NOT A CODE (`G4`): "a frame is being recorded, try later" does not describe the plan, so it is
 *   a PlanRefusal and travels in PlanResult::refusal rather than here.
 */
enum class PlanProblemCode : std::uint8_t
{
    EmptyPassName,     // A pass has no name, so a plan cannot diff it against the table it replaces.
    DuplicatePassName, // Two passes answer the same name: one plan, one pass of that name.
    InvalidTarget,     // A pass' Target form is missing its payload (an explicit null target or an empty transient name).
    FieldUnusedByKind, // A pass states a field the execution its kind names never reads.
    UnknownInput,      // A named input no pass of the plan (and no host binding) publishes.
    DependencyCycle,   // The named inputs form a cycle: no execution order satisfies it.
    TooManyPasses,     // More passes than kMaxPlanPasses (the plan is refused, not truncated).
    TransientConflict, // Two passes name ONE transient identity with different shapes or extents: one identity, one target.
};

/**
 * @brief One problem a plan has, as a value (see validatePlan).
 *
 * @details
 * - `pass` names the subject when the problem is about one pass (empty when it is about the plan as a
 *   whole, or when the pass has no name to name it by).
 * - `detail` is for a human reading the report; it is NOT a contract, and a test asserts on `code`.
 */
struct VN_GRAPHICS_API PlanProblem {
    /// What is wrong (see PlanProblemCode).
    PlanProblemCode code{ PlanProblemCode::EmptyPassName };
    /// The pass the problem is about, or empty when it is about the plan.
    String pass;
    /// The sentence a report carries (human text, not a contract).
    String detail;
};

/**
 * @brief Why a VALID plan was not applied: a precondition of the engine, not a defect of the plan.
 *
 * @details
 * - These are the answers a caller retries, not the ones it edits the plan for: #Busy means a frame is being recorded
 *   against the table the plan would replace (apply the plan between frames), #EngineGone means the registry handle's
 *   engine has already been destroyed (there is nothing left to apply the plan to).
 * - The set is separate from PlanProblemCode on purpose (`G4`): a runtime precondition is not a malformed plan, and
 *   folding it into the plan vocabulary made "is my plan wrong" and "can I call this now" one question.
 */
enum class PlanRefusal : std::uint8_t
{
    Busy,        // A frame is being recorded; the pass table is edited between frames.
    EngineGone,  // The registry handle's engine no longer exists (PassRegistry::applyPlan only).
    InvalidScope, // The scoped form received an invalid PassScope (PassScope{} names no contributor).
};

/**
 * @brief What a pass-table change does when a frame is being built or answered (see RenderEngine::applyPlan).
 *
 * @details
 * - A PASS-TABLE CHANGE LANDS BETWEEN FRAMES (C20), and the caller states what it wants when a frame records:
 *   - #Refuse answers now with `PlanRefusal::Busy` and one report per episode - for a caller that is not driving
 *     frames (a content pool beside a paint loop, a benchmark) and keeps its own retry.
 *   - #Wait WAITS for the frame in flight to be answered and then applies the change, with no timeout - for a
 *     change that must land, asked by the thread that drives frames (a chain commit, a view resize, a scene swap).
 *     The wait is the one the next frame takes in `FramePump::beginFrame` (`graphics-threading.md` R8: a UI call
 *     waits for the previous frame's engine half), and no timeout can drop the change.
 * - A #Wait FROM INSIDE THE FRAME IT WOULD EDIT IS STILL REFUSED: a hook or a diagnostic sink on the frame's own
 *   thread cannot wait for itself, so it gets `PlanRefusal::Busy` and the same report #Refuse gives a recording
 *   engine. The rule holds for the frame's own code exactly as it did.
 */
enum class PlanWait : std::uint8_t
{
    Refuse, // A frame recording: answer PlanRefusal::Busy now, with one report per episode.
    Wait,   // A frame recording: wait for it to be answered, then apply (refused only from inside that frame).
};

/**
 * @brief What a SCOPED apply does with the rows of its scope that the plan does not name.
 *
 * @details
 * - #Merge is the upsert: a scoped plan states what this contributor draws, so a row it does not name is somebody
 *   else's business (or its own row from an earlier statement) and stays.
 * - #Replace is the restatement: @p scope's rows become EXACTLY the plan's rows, so a pass the new plan no longer
 *   states is removed from the frame. This is what a recipe change needs - without it a rebuild that drops an overlay
 *   leaves the old pass drawing (backlog `T95`).
 * - It has no meaning without a contributor scope: the whole-session form always replaces (a pass the plan omits is removed),
 *   which is stated once in `applyPlan`'s contract instead of being asked of the caller twice.
 */
enum class PlanScope : std::uint8_t
{
    Merge,   // Upsert this contributor's rows; every other row stays.
    Replace, // This contributor's rows become exactly the plan's rows (the rest are removed).
};

/**
 * @brief What one pass-table plan commit answered: the plan is applied, the plan is invalid, or it was refused.
 *
 * @details
 * - "Plan" is the `Plan` value (the pass declarations the call hands to `applyPlan()`); the result is the engine's
 *   answer to that commit, not a result belonging to the declaration value. A layout commit (a chain or view resize)
 *   is the same pass-table plan commit with viewport rows restated, so it answers this type too.
 * - THREE MUTUALLY EXCLUSIVE ANSWERS (`G4`), not a bool plus an empty vector:
 *   - #Status::Applied: the plan was valid and the pass table now states it. Both payloads are empty/default.
 *   - #Status::Invalid: the plan itself has problems; `problems` carries every one of them and NOTHING changed.
 *   - #Status::Refused: the plan was not examined because a precondition failed; `refusal`
 *     says which one (frame busy, engine gone, or an invalid `PassScope`). Applying the same plan later is the move.
 * - The distinction is what a host acts on: an invalid plan has to be edited, a refused one only retried (between
 *   frames, or against an engine that still exists).
 * - A refused call still reports ONE PassProtocolViolation diagnostic per episode (see RenderEngine::applyPlan); the
 *   return value is the programmatic half of the same fact.
 */
struct VN_GRAPHICS_API PlanResult {
    /**
     * @brief The answer (see the struct's own note for what each one means).
     */
    enum class Status : std::uint8_t
    {
        Applied, // The plan was valid and the pass table now states it.
        Invalid, // The plan has problems; nothing changed (see problems).
        Refused, // A precondition failed; the plan was not applied (see refusal).
    };

    /**
     * @brief Builds one explicit answer.
     *
     * @details
     * - There is no default answer: a caller cannot hold a PlanResult without stating whether the plan applied, was
     *   invalid or was refused - "nothing happened yet" is not one of the three.
     *
     * @param answer What the apply did.
     * @param issues The plan problems when @p answer is Invalid.
     * @param cause  The failed precondition when @p answer is Refused.
     */
    PlanResult(Status answer, std::vector<PlanProblem> issues = {}, PlanRefusal cause = PlanRefusal::Busy)
      : status(answer)
      , problems(std::move(issues))
      , refusal(cause)
    {}


    Status                   status;                       ///< Which of the three answers this is.
    std::vector<PlanProblem> problems;                   ///< Every problem found when #status is Invalid.
    PlanRefusal              refusal{ PlanRefusal::Busy }; ///< The failed precondition when #status is Refused.

    /**
     * @brief Gets whether the plan was applied to the pass table.
     *
     * @return true when @ref status is #Status::Applied.
     */
    bool applied() const noexcept
    {
        return status == Status::Applied;
    }

    /**
     * @brief Gets whether the plan itself has problems (see @ref problems).
     *
     * @return true when @ref status is #Status::Invalid.
     */
    bool invalid() const noexcept
    {
        return status == Status::Invalid;
    }

    /**
     * @brief Gets whether a precondition refused the plan (see @ref refusal).
     *
     * @return true when @ref status is #Status::Refused.
     */
    bool refused() const noexcept
    {
        return status == Status::Refused;
    }

    /**
     * @brief Gets the same answer as @ref applied, for a caller that tests the result directly.
     *
     * @return true when the plan was applied to the pass table.
     */
    explicit operator bool() const noexcept
    {
        return applied();
    }
};

/**
 * @brief The most passes one plan may declare.
 *
 * @details
 * - A cap rather than a growth policy: a frame with more than this many passes is a mistake (a plan built
 *   in a loop over content, an effect that registered itself per view), and refusing it keeps every table
 *   the compile builds bounded - which is what lets the plan diff be a flat, allocation-free walk.
 */
inline constexpr std::size_t kMaxPlanPasses = 64;

/**
 * @brief A pass plan, as a value: the passes a frame runs, in declaration order.
 *
 * @details
 * - WHAT IT IS. The declarations a host states - one `PassDesc` per pass, in the order the host wants
 *   equal orders resolved by. `RenderEngine::applyPlan()` applies it to the engine's pass table by
 *   diffing against what is registered: a name that appears is added, a name present in both is updated
 *   IN PLACE (the node, and therefore the backend state keyed by it, survives), a name that disappears is
 *   removed. Nothing calls add/remove, and a pass that keeps its name keeps its GPU state.
 * - A PASS' IDENTITY IS ITS NAME (`PassDesc::name`), which is why an empty name and a duplicate name are
 *   refused rather than guessed at: the diff has nothing else to compare, and a plan that cannot be diffed
 *   would be applied as "remove everything, add everything" - the churn this type exists to remove.
 * - EVERY ENTRY OF THE TABLE CAME FROM A PLAN, so every entry has a name. A name-less entry cannot exist - an empty
 *   name is refused at the door (`EmptyPassName`) rather than renamed or dropped - which is what keeps `plan()`'s
 *   read-back exactly re-appliable (see RenderEngine::plan).
 * - WHAT IT CANNOT SAY: a custom pass CLASS. The plan states the kinds `DrawKind` names (Scene / Fullscreen), and the
 *   node the engine builds from a declaration is the built-in of its kind - so a subclass with an overridden
 *   `describe()` is not registrable at all (it was the escape hatch of the old `addPass` family). What is custom
 *   about a picture is stated as data: a program override, a viewport, a depth band, a hook (see PassDesc).
 * - WHAT IT DOES NOT CARRY: measured facts (the record time of the last frame) and the engine's own
 *   bookkeeping (scope, the transient a compile resolved). Those belong to the compiled frame, which
 *   is a different value (`FrameTable`) - one describes what the frame SHOULD be, the other what the engine
 *   compiled, and neither can be mistaken for the other.
 * - It holds references (a camera, a scene, a target), so copying a plan copies handles, not pictures:
 *   cheap, and not a snapshot of the content behind them.
 *
 * @note
 * - `G12` is the whole point: with the plan stated as a value, "edit the pass table" is one
 *   assignment, and the plans a host cannot express (a pass added while its table is being walked) stop
 *   existing instead of being refused at run time.
 */
struct VN_GRAPHICS_API Plan {
    /// The passes, in declaration order; the pass' NAME is its identity within the plan (see PassDesc::name).
    std::vector<PassDesc> passes;

    /**
     * @brief Renders the plan as the table a human reads.
     *
     * @details
     * - One line per pass: its index, name, kind, effective order, target and named inputs - enough to see
     *   WHY two plans differ when a diff does something unexpected. An empty plan says so in one line.
     *
     * @note
     * - The text is for humans and is not a parsing contract; `passes` is what a machine reads.
     *
     * @return The table, UTF-8, lines separated by '\n' (no trailing newline).
     */
    String describe() const;
};

/**
 * @brief Checks a plan against itself, without a device, a frame or an engine.
 *
 * @details
 * - Pure: same plan (and same externally published names) answers the same problems, which is what makes a
 *   refused plan reproducible in a test and in a bug report.
 * - What it checks: `TooManyPasses`, `EmptyPassName`, `DuplicatePassName`, `InvalidTarget`,
 *   `FieldUnusedByKind`, `UnknownInput`, `TransientConflict` and `DependencyCycle`. It returns EVERY problem,
 *   not the first, so one call tells a host everything that has to change.
 * - Inputs are matched BY NAME: an `ImageInput::byName` entry is checked against `PassDesc::output.name()`
 *   (and against @p external_outputs); a #Kind::Image / #Kind::Target entry is an IDENTITY, and an
 *   identity is checked by the compile that resolves it (see RenderEngine::frameTable) - it is
 *   answerable only there, because whether a target was produced is a fact of the frame. Both readers
 *   walk the same `PassDesc::inputs` list, so no input exists in one and not the other. A pass that
 *   names its own output is feedback, not a cycle, and is allowed - the same rule the compile applies.
 *
 * @param plan              The plan to check.
 * @param external_outputs  Names published by someone other than the plan's passes (a host binding, see
 *                          RenderEngine::publish). An input naming one of these is served, not unknown.
 *
 * @return Every problem found, empty when the plan is applicable.
 */
VN_GRAPHICS_API std::vector<PlanProblem> validatePlan(const Plan& plan, std::span<const String> external_outputs = {});

namespace detail
{

/**
 * @brief Spells a plan problem's code as the stable token a report and a log line carry.
 *
 * @details
 * - A seam for the ENGINE's sentence, not a host API: the two callers are the engine paths that compose a refusal
 *   message (`PassTable`, `PassChain`) and the test that pins one spelling per code, so it lives in `detail`
 *   beside `validatePlan` (`G2`: only the layer that writes the sentence needs the token).
 * - One spelling per code ("duplicate-pass-name", not "duplicate"), greppable and asserted by a test, so a host
 *   that logs the code and a human reading the log agree about which failure it was.
 *
 * @param code Code to spell.
 *
 * @return The token, e.g. "unknown-input".
 */
VN_GRAPHICS_API String planCodeText(PlanProblemCode code);

} // namespace detail

VN_GRAPHICS_NS_END
