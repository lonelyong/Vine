#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/Ptr.hpp>

#include <vine/graphics/Diagnostics.hpp>
#include <vine/graphics/FrameTable.hpp>
#include <vine/graphics/ImageInput.hpp>
#include <vine/graphics/Plan.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/ReportOnce.hpp>
#include <vine/graphics/graphics_global.hpp>

#include "EngineFrame.hpp"
#include "WiringReport.hpp"

VN_GRAPHICS_NS_BEGIN

class ImageRef;
class RenderBackend;
class RenderPass;
class RenderTarget;
class Scene;
class RenderEngine;

namespace detail
{

class FrameResources;
class PassScheduler;
class PublicationStore;

/**
 * @brief THE SESSION SHAPE: the pass table, the plan diff, and the compile that turns declarations into a frame.
 *
 * @details
 * - WHY IT IS NOT IN `RenderEngine` (`G5` / `G12`): the engine is the COMPOSITION ROOT (graphics-architecture §2.8) -
 *   it owns the pump, the surface ledger, the publications and the diagnostics route. The pass table and everything
 *   derived from it (ordering, wiring checks, transient allocation, the compiled frame value) are MECHANISM, and they
 *   lived in the composition root: `RenderEngine.hpp` carried six nested value types and eleven working tables for
 *   them. Here they are one unit whose contract is "what does this session run, in what order, and what is wrong with
 *   it".
 * - WHAT IT OWNS: the registered passes (`Slot`), the compile's reused tables (`PlanRow`, the scheduler, the wiring
 *   checks' scratch), the episode state of every compile-time report, and the transients the declarations asked for.
 *   The declarations themselves are NOT copied: a pass IS its `PassDesc` (see RenderPass), so the table stores nodes
 *   and reads one copy of every fact.
 * - WHAT IT DOES NOT OWN: the frame value it fills (the pump's), the image bookkeeping (`FrameResources`), the
 *   publication channel (`PublicationStore`), the diagnostics route or the device. Those are borrowed for a call, so
 *   the shape has no lifetime of its own beyond the engine's.
 * - ONE COMPILE PER FRAME, ON THE CONTENT HALF'S THREAD: reading the declarations IS the compile (nothing tells the
 *   engine a declaration moved), and every table below is reused so a steady frame allocates nothing.
 *
 * @warning A shape change (applyPlan / removePass) is refused while a frame is being recorded - the ENGINE decides
 *          that (it owns the pump), which is why `applyPlan` here expects the caller to have asked.
 */
class SessionShape {
  public:
    /** @brief One registered pass: the node, where it sits in the frame, and what a frame produced for it.
     *
     * @details
     * - THE DECLARATION IS NOT HERE. It is the pass' own (RenderPass::declaration()), so a descriptor-declared pass and
     *   the node it became cannot drift apart, and the compile reads one copy of every fact instead of two.
     * - What a slot adds is what only the ENGINE knows: the order the pass was registered at and the transient target
     *   the compile resolved for it. A disabled pass is skipped at run time; its declaration stays, because the wiring
     *   checks judge declarations.
     * - WHAT IT DELIBERATELY DOES NOT HOLD IS THE COST (`G13`): a record cost is a fact of one FRAME, measured by both
     *   halves on their own threads, so it lives on the frame value (`detail::PassCost`) and reaches this table only
     *   through `frameTable`'s answer. A session-level cell here would be written by two threads at two moments.
     */
    struct Slot {
        sptr<RenderPass> pass;
        int                       order = 0;
        /// The object that registered this pass and takes it back when it dies (null = registered without an owner,
        /// e.g. straight on the engine). Opaque on purpose: the engine never calls into it, only compares it.
        const void* owner{ nullptr };
        /// Monotonic ticket taken when the row was inserted: a take-back that had to wait removes only the rows that
        /// were already here when it was asked for, so an address a later object reuses keeps its own rows.
        std::uint64_t registration{ 0 };
        /// The transient the compile allocated for this pass (null when it declares none).
        sptr<RenderTarget> transient;
    };

  public:
    /**
     * @brief Creates an empty shape (no passes).
     *
     * @param diagnostics  The engine's one diagnostic route (borrowed; every compile report goes through it).
     * @param publications The publication channel the compile binds each scene draw to (borrowed).
     * @param resources    This frame's image tables (borrowed; the transients and the host bindings live there).
     */
    SessionShape(Diagnostics& diagnostics, PublicationStore& publications, FrameResources& resources) noexcept;

    ~SessionShape();

    SessionShape(const SessionShape&)            = delete;
    SessionShape& operator=(const SessionShape&) = delete;

  public:
    /**
     * @brief Host-visible effects a shape change collected while the engine's phase gate was held.
     *
     * @details
     * - THE GATE PROTECTS ONLY THE TABLE, NEVER HOST CODE. A plan refusal, a depth-edge report and a removed pass'
     *   backend release all call out of the engine: a diagnostic sink may ask for a shape change itself, and a
     *   backend may report through the same route. Collecting them here lets the engine release the phase gate and
     *   then run them, so "the decision and the change are one critical section" stays true without holding the
     *   gate across a callback.
     * - Released passes are kept alive here until the backend has been told, so an address cannot be recycled between
     *   the removal and the release announcement.
     */
    struct PendingEffects {
        struct Release {
            sptr<RenderPass>   pass;
            rptr<RenderTarget> target;
        };
        std::vector<vn::graphics::RenderDiagnostic> reports;
        std::vector<Release>                        releases;
    };

  public:
    /** @brief Gets the registered passes, in engine order. */
    std::span<const Slot> slots() const noexcept;

    /** @brief Gets the number of registered passes. */
    std::size_t passCount() const noexcept;

    /** @brief Finds the registered pass whose name is @p name (the first row with that name). */
    [[nodiscard]] sptr<RenderPass> pass(const String& name) const;

    /** @brief Finds the pass @p owner stated under @p name (empty owner: any row, as pass(name)). */
    [[nodiscard]] sptr<RenderPass> passFor(const String& name, const void* owner) const;

    /** @brief Gets the order a registered pass runs at, or nullopt when no such pass is registered. */
    std::optional<int> passOrder(const sptr<RenderPass>& pass) const;

    /** @brief Answers the session shape this table runs, as a value (the inverse of applyPlan). */
    Plan plan() const;

    /** @brief Answers the rows one contributor stated (the scoped inverse of applyPlan(plan, owner)). */
    Plan planFor(const void* owner) const;

    /** @brief Gets what a frame of this engine consists of: the passes it runs, in order, with what each cost.
     *
     * @details
     * - THE ROWS ARE THE DECLARATIONS AS THEY STAND; THE NUMBERS ARE THE ANSWERED FRAME'S. The two are joined BY THE
     *   ROW'S REGISTRATION TICKET (see detail::PassCost), so a pass registered, removed or re-ordered after that
     *   frame answers 0 instead of inheriting a neighbour's cost - and a replacement pass does not inherit the removed
     *   pass' number either, because the allocator very often hands its node the removed node's address, which a join
     *   on identity cannot use.
     *
     * @param answered The last answered frame's per-pass cost (borrowed for the call; empty before the first answer).
     * @return The table, in announcement order; empty when nothing is registered.
     */
    FrameTable frameTable(std::span<const PassCost> answered) const;

    /**
     * @brief Applies @p plan as this session's shape, diffing it by pass name.
     *
     * @details
     * - A name the shape does not have is added, a name it has is updated IN PLACE (the node - and every backend
     *   state keyed by it - survives), and a whole-session plan also removes every name it no longer states. Every
     *   field a PassDesc states is adopted as the pass' new declaration.
     * - A pass whose KIND changed cannot become the other object: that name is remove + added.
     * - THE WHOLE PLAN IS CHECKED FIRST and a plan with ANY problem is applied entirely or not at all (see
     *   validatePlan). A SCOPED plan is also checked against the rows that will survive beside it for the
     *   session-wide transient identities (see appendSurvivingTransientConflicts), because one compile keys one
     *   transient table by identity across every owner.
     * - The caller has already asked whether a shape change is allowed (the engine owns that rule, because the pump
     *   knows whether a frame is recording).
     *
     * @param plan    The shape to apply.
     * @param owner   The contributor the rows belong to (null: the whole session, which may remove).
     * @param scope   What the scoped apply does with unstated rows of @p owner.
     * @param effects Collects reports and releases the caller runs after releasing the phase gate.
     * @return What the call did (applied, invalid with every problem).
     */
    [[nodiscard]] PlanResult applyPlan(const Plan& plan, const void* owner, PlanScope scope, PendingEffects& effects);

    /** @brief Rebinds which scene a registered pass renders (the declaration's one storage). */
    bool bindPassContent(const sptr<RenderPass>& pass, sptr<Scene> content);

    /** @brief Gets the content scene a registered pass renders, or null. */
    rptr<Scene> contentOf(const sptr<RenderPass>& pass) const;

    /**
     * @brief Removes every pass whose slot is owned by @p owner (each one as removePass).
     *
     * @details
     * - Ownership is ONE SLOT TABLE with an owner pointer per row (see PassChain): a row is removed by its own name
     *   inside that owner's scope, and taking a whole owner back is one walk.
     * - THE CALLER HOLDS THE INTERVAL: this mutates the table a compile walks, so when it may run is the ENGINE's
     *   decision (`RenderEngine::removePassesOwnedBy`); a take-back that meets a frame is accepted through
     *   `deferTakeBack` instead of being refused (see `graphics-threading.md` 2.19).
     *
     * @param owner   Owner whose passes are taken back (null is a no-op: unowned passes belong to whoever added them).
     * @param effects Collects the removed passes' backend releases for the caller to run after releasing the gate.
     */
    void removePassesOwnedBy(const void* owner, PendingEffects& effects);

    /**
     * @brief Accepts a take-back the frame interval would not allow now, to be applied at the next frame head.
     *
     * @details
     * - A TAKE-BACK IS NEVER REFUSED (see `graphics-threading.md` 2.19): its caller is a destructor (`~PassChain`,
     *   `~SceneView`) and has no later call to retry with, so a refusal would mean silently dropping the rows - and
     *   the backend release each removal performs with them.
     * - THE REQUEST NAMES ITS ROWS BY THE TICKET OF THIS INSTANT. The owner address alone is not an identity across
     *   time (a host may destroy a view and get the same address back for the next one), so the record keeps the
     *   current ticket and `applyDeferredTakeBacks` removes only the rows registered before it.
     * - Called with the engine's phase gate held - the same gate every registration takes - so the ticket it reads
     *   cannot move under it, and no row can slip between the refusal and this record.
     * - THIS CALL MAY ALLOCATE, and its declaration says so (`G10`): the record is a list that grows with the
     *   number of owners taken back during one frame, and that number is the host's, not the table's - so it has no
     *   capacity a fixed buffer could state. The caller is a destructor (`~PassChain`, `~SceneView`) and therefore
     *   terminates if memory is exhausted, which is the stated cost of never dropping a take-back.
     *
     * @param owner The scope whose rows are taken back (null is a no-op, as removePassesOwnedBy).
     */
    void deferTakeBack(const void* owner);

    /**
     * @brief Applies every take-back `deferTakeBack` accepted, then forgets them.
     *
     * @details
     * - CALLED WHERE NOTHING RECORDS: the head of a compile (the engine holds the interval and the previous frame is
     *   answered) and `RenderEngine::shutdown` after the pump stopped. Each removal runs the same walk an immediate
     *   take-back uses, so the backend release is not skipped by the deferral.
     * - A ROW ANOTHER CONTRIBUTOR REGISTERED AFTER THE ASK IS LEFT ALONE (see deferTakeBack): the ticket decides, not
     *   the address.
     *
     * @param device Device to tell about the state the removed passes retained (may be null).
     */
    void applyDeferredTakeBacks(RenderBackend* device);

    /** @brief Runs the reports and backend releases collected by a shape change, after the phase gate is released.
     *
     * @param effects The effects a just-finished shape change collected (borrowed; keeps released passes alive).
     * @param device  Device to release removed pass / target state on (may be null).
     */
    void flushShapeChange(const PendingEffects& effects, RenderBackend* device);

    /** @brief Gets the first enabled pass that names a render target, or null (the engine's capability check). */
    rptr<const RenderPass> firstEnabledPassWithATarget() const noexcept;

    /**
     * @brief Compiles this frame's declarations into @p frame (the ONE place a frame is decided).
     *
     * @details
     * - The compile reads the declarations AS THEY STAND: which pass runs when (dependencies first, announced order as
     *   the tie-break), what each declared input resolves to, which transient targets exist, and what is wrong with
     *   the set. It ends with the frame being a complete value (see EngineFrame) and with this compile's problems
     *   reported once per episode.
     * - The tables are reused, so a steady frame allocates nothing beyond what the compile's own bookkeeping already
     *   has capacity for.
     *
     * @param frame      The frame value to fill (borrowed for the call; the pump owns the storage).
     * @param device     Device to tell about transients it should release (may be null).
     */
    void compile(EngineFrame& frame, RenderBackend* device);

  private:
  struct CompileContext {
    EngineFrame&   frame;
    RenderBackend* device;
  };

    /** @brief One take-back that met a recording frame: whose rows, and the ticket that was current when it asked. */
    struct DeferredTakeBack {
        const void*   owner{ nullptr };
        std::uint64_t registration{ 0 };
    };

    /** @brief One row of the compiled frame: what a pass will do, decided before the frame runs. */
    struct PlanRow {
        rptr<RenderPass> pass{ nullptr };
        rptr<Scene>      content{ nullptr };
        int                 order{ 0 };
        /// The declared inputs, resolved for this frame: one entry per declaration, in declaration order,
        /// Kind::None where nothing produced it (exactly what the pass and the backend are handed).
        std::vector<ImageSource> inputs;
    };

    /** @brief One pass whose rectangle and camera disagreed, and whether that episode was said. */
    struct ShapeMismatchEpisode {
        rptr<const RenderPass> pass = nullptr;
        ReportOnce                reported;
    };

  private:
    /** @brief Compiles the declarations into the table the frame runs from (see compile). */
    void compileFrame(CompileContext& context);

    /** @brief Orders this frame's rows: dependencies first, announced order as the tie-break. */
    void scheduleRows();

    /** @brief Assembles the frame's value from this compile's rows (see FrameDescription). */
    void buildFrameValue(CompileContext& context);

    /** @brief Collects the problems this frame's declarations carry (each as its RenderDiagnostic). */
    void collectPlanProblems();

    /** @brief Phase 1: what each pass fills and claims, and the declaration mistakes a pass states itself. */
    void collectOutputClaims();

    /** @brief Phase 2: every declared input its consumer cannot draw from (nobody fills it, or no depth exists). */
    void collectUnproducedInputs();

    /** @brief Phase 3: a full-screen pass whose own declaration says it can never draw. */
    void collectFullscreenPassProblems();

    /** @brief Phase 4: a declared image nobody bound to a target (one report per image). */
    void collectUnboundImages();

    /** @brief Collects this frame's declared picture shapes against the cameras that project them. */
    void collectPictureShapeMismatches(CompileContext& context);

    /** @brief Makes sure the transient target a slot declares exists, at the shape it declares. */
    void resolveTransientTarget(Slot& slot, CompileContext& context);

    /** @brief Resolves one pass' declared inputs into @p out, for this frame. */
    void resolveRowInputs(rptr<RenderPass> pass, std::vector<ImageSource>& out);

    /** @brief Publishes a pass' output name for the rest of this frame. */
    void publishRowOutput(rptr<RenderPass> pass);

    /** @brief Resolves one declared input image: the target it addresses, or null when nothing produced it. */
    rptr<RenderTarget> resolveDeclaredImage(rptr<RenderPass> pass, const ImageRef& image);

    /** @brief Resolves one declared input target, or null when nothing produced it this frame. */
    rptr<RenderTarget> resolveDeclaredTarget(rptr<RenderPass> pass, rptr<RenderTarget> target);

    /** @brief Reports a declared input nothing produced this frame (once per episode). */
    void reportUnproducedInput(rptr<RenderPass> pass, const OutputIdentity& identity, const String& what);

    /** @brief Whether the structural check already spoke about this declared input. */
    bool unusableInputReported(rptr<const RenderPass> pass, const OutputIdentity& identity) const noexcept;

    /** @brief Reports the problems the compile found, once per episode, then remembers them. */
    void reportPlanProblems();

    /** @brief Records a problem the compile found, once per sentence (its message is its identity). */
    void noteProblem(const vn::graphics::RenderDiagnostic& diagnostic);

    /** @brief Inserts a slot in the pass list, keeping it ascending by order. */
    sptr<RenderPass> insertSlot(Slot slot);

    /** @brief Turns a declaration into its execution node, collecting any depth-edge refusal in @p effects. */
    [[nodiscard]] sptr<RenderPass> makePassNode(const PassDesc& desc, PendingEffects& effects);

    /**
     * @brief Refuses transient declarations that contradict a surviving row of the session.
     *
     * @details
     * - A `Plan` is validated on its own rows (see `validatePlan`): a scoped plan speaks for ONE owner's rows, while a
     *   transient identity is session-wide (the compile's transient table keys by the identity alone). A scoped plan
     *   that declares an identity with another shape or extent than a sibling row would therefore replace and release
     *   the target the sibling still draws into, every frame.
     * - The check is one half of the resulting shape's invariant: rows this plan removes or replaces are validated by
     *   `validatePlan`, and rows that SURVIVE beside it are compared here. A whole-session plan replaces every row, so
     *   it has no surviving neighbour to contradict.
     *
     * @param plan    The plan about to be applied (already valid on its own rows).
     * @param owner   The contributor whose rows the plan states, or null for the whole session.
     * @param scope   What the scoped apply does with unstated rows of @p owner.
     * @param problems Append one `TransientConflict` per contradicting plan row.
     */
    void appendSurvivingTransientConflicts(const Plan& plan, const void* owner, PlanScope scope, std::vector<PlanProblem>& problems) const;

    /** @brief Applies a plan that has already been validated (update, add, remove, re-order). */
    void applyPlanRows(const Plan& plan, const void* owner, PlanScope scope, PendingEffects& effects);

    /** @brief Drops one registered pass and records what the backend retained for it in @p effects. */
    void removePass(const sptr<RenderPass>& pass, PendingEffects& effects);

    /** @brief Removes every row @p owner registered before ticket @p before (the one walk both take-back forms use). */
    void removeOwnedRows(const void* owner, std::uint64_t before, PendingEffects& effects);

  private:
    Diagnostics&       diagnostics_;
    PublicationStore&  publications_;
    FrameResources&    resources_;

    /// Uniform ordered pass registry: one row per registered pass, in announced order.
    std::vector<Slot> slots_;

    /// The ticket the next inserted row takes. Monotonic, and moved only under the engine's phase gate (a
    /// registration is a shape change), which is why a take-back may read it there.
    std::uint64_t next_registration_{ 1 };

    /// Take-backs that met a recording frame, in the order they were asked (see deferTakeBack).
    std::vector<DeferredTakeBack> deferred_take_backs_;
    /// The queue's own leaf lock: an asker reaches it from a destructor on any thread, and the drain runs inside a
    /// frame where the phase gate is not this thread's to take. Nothing is called while it is held beyond the vector.
    std::mutex deferred_mutex_;

    /// The wiring checks' tables and their lookups (see WiringReport), cleared every compile.
    WiringReport wiring_;

    /// This frame's compiled rows, in the order they run (reused; one per slot).
    std::vector<PlanRow> plan_rows_;
    /// The execution order of plan_rows_ (indices), decided by scheduleRows(); also what buildFrameValue walks.
    std::vector<std::uint32_t> frame_order_;
    /// The announced sort key of each plan row, rebuilt by scheduleRows() (the scheduler reads a contiguous span).
    std::vector<int> frame_order_keys_;
    /// The scheduler's working memory (see PassScheduler): one per engine, reused every frame.
    std::unique_ptr<PassScheduler> scheduler_;
    /// This frame's problems and the previous frame's, swapped after each compile: the episode rule.
    std::vector<vn::graphics::RenderDiagnostic> plan_problems_;
    std::vector<vn::graphics::RenderDiagnostic> previous_problems_;
    /// The declared inputs the structural check spoke about in THIS compile (see unusableInputReported).
    std::set<std::pair<rptr<const RenderPass>, OutputIdentity>> unusable_inputs_this_frame_;
    /// The passes whose picture shape was reported, and this compile's rebuild of that list (the episode rule).
    std::vector<ShapeMismatchEpisode> shape_mismatches_this_frame_;
    std::vector<ShapeMismatchEpisode> shape_mismatches_last_frame_;
    /// "A pass names a layered depth view" is one condition, not a per-pass event (see PassDesc::depth_view).
    ReportOnce layered_depth_reported_{};
    /// The depth-view conflicts already said, keyed by (target, the image it was refused).
    std::set<std::pair<rptr<RenderTarget>, rptr<RenderTarget>>> depth_view_conflicts_{};
};

} // namespace detail

VN_GRAPHICS_NS_END
