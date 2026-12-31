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

#include <vine/graphics/DepthView.hpp>
#include <vine/graphics/Diagnostics.hpp>
#include <vine/graphics/FrameTable.hpp>
#include <vine/graphics/ImageInput.hpp>
#include <vine/graphics/PassScope.hpp>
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
 * @brief THE PASS TABLE: the registered passes, the plan diff, and the compile that turns declarations into a frame.
 *
 * @details
 * - WHY IT IS NOT IN `RenderEngine` (`G5` / `G12`): the engine is the COMPOSITION ROOT (graphics-architecture 2.8) -
 *   it owns the pump, the surface ledger, the publications and the diagnostics route. The pass table and everything
 *   derived from it (ordering, wiring checks, transient allocation, the compiled frame value) are MECHANISM, and they
 *   lived in the composition root: `RenderEngine.hpp` carried six nested value types and eleven working tables for
 *   them. Here they are one unit whose contract is "what does this engine run, in what order, and what is wrong with
 *   it".
 * - TABLE, NOT PLAN: `Plan` is the public VALUE a host declares; `PassTable` is the live table those declarations
 *   are applied to. `plan()` reads the table back to a `Plan`, and `applyPlan()` diffs a `Plan` into the table.
 * - WHAT IT OWNS: the registered passes (`Entry`), the compile's reused tables (`CompiledPass`, the scheduler, the
 *   wiring checks' scratch), the episode state of every compile-time report, and the transients the declarations
 *   asked for. The declarations themselves are NOT copied: a pass IS its `PassDesc` (see RenderPass), so the table
 *   stores nodes and reads one copy of every fact.
 * - WHAT IT DOES NOT OWN: the frame value it fills (the pump's), the image bookkeeping (`FrameResources`), the
 *   publication channel (`PublicationStore`), the diagnostics route or the device. Those are borrowed for a call, so
 *   the table has no lifetime of its own beyond the engine's.
 * - ONE COMPILE PER FRAME, ON THE CONTENT HALF'S THREAD: reading the declarations IS the compile (nothing tells the
 *   engine a declaration moved), and every table below is reused so a steady frame allocates nothing.
 *
 * @warning A pass-table change (applyPlan / removePass) is refused while a frame is being recorded - the ENGINE decides
 *          that (it owns the pump), which is why `applyPlan` here expects the caller to have asked.
 */
class PassTable {
  public:
    /** @brief One registered pass: the node, where it sits in the frame, and what a frame produced for it.
     *
     * @details
     * - THE DECLARATION IS NOT HERE. It is the pass' own (RenderPass::declaration()), so a descriptor-declared pass and
     *   the node it became cannot drift apart, and the compile reads one copy of every fact instead of two.
     * - What an entry adds is what only the ENGINE knows: the order the pass was registered at and the transient target
     *   the compile resolved for it. A disabled pass is skipped at run time; its declaration stays, because the wiring
     *   checks judge declarations.
     * - WHAT IT DELIBERATELY DOES NOT HOLD IS THE COST (`G13`): a record cost is a fact of one FRAME, measured by both
     *   halves on their own threads, so it lives on the frame value (`detail::PassCost`) and reaches this table only
     *   through `frameTable`'s answer. A table-level cell here would be written by two threads at two moments.
     */
    struct Entry {
        sptr<RenderPass> pass;
        int              order{ 0 };
        /// The contributor scope that registered this pass and takes it back when it dies (invalid = registered
        /// without a scope, e.g. a whole-session plan). A value identity: the engine never calls into it, only
        /// compares it.
        PassScope owner{};
        /// Monotonic ticket taken when the entry was inserted: a take-back that had to wait removes only the entries
        /// that were already here when it was asked for, so rows registered later under a reused scope keep their own
        /// entries.
        std::uint64_t ticket{ 0 };
        /// The transient the compile allocated for this pass, non-null only while its declaration is transient.
        sptr<RenderTarget> transient;
    };

  public:
    /**
     * @brief Creates an empty table (no passes).
     *
     * @param diagnostics  The engine's one diagnostic route (borrowed; every compile report goes through it).
     * @param publications The publication channel the compile binds each scene draw to (borrowed).
     * @param resources    This frame's image tables (borrowed; the transients and the host bindings live there).
     */
    PassTable(Diagnostics& diagnostics, PublicationStore& publications, FrameResources& resources) noexcept;

    ~PassTable();

    PassTable(const PassTable&)            = delete;
    PassTable& operator=(const PassTable&) = delete;

  public:
    /**
     * @brief Host-visible effects a pass-table change collected while the engine's phase gate was held.
     *
     * @details
     * - THE GATE PROTECTS ONLY THE TABLE, NEVER HOST CODE. A plan refusal, a depth-edge report and a removed pass'
     *   backend release all call out of the engine: a diagnostic sink may ask for another table change itself, and a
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
    /** @brief Marks every declared scene as belonging to frame @p token (the content half's per-frame token).
     *
     * @details
     * - ONE VERB INSTEAD OF RETURNING THE ENTRY LIST: the entries are guarded by the table's lock against compile
     *   writes and take-backs, so a borrowed span would escape that guard. The caller asks what it needs done to
     *   the current rows; it never holds the storage.
     *
     * @param token Frame token to pass to every declared scene (see Scene::setContentFrame).
     */
    void announceContentFrame(std::uint64_t token);

    /** @brief Gets the number of registered passes. */
    std::size_t passCount() const noexcept;

    /** @brief Finds the registered pass whose name is @p name (the first entry with that name). */
    [[nodiscard]] sptr<RenderPass> pass(const String& name) const;

    /** @brief Finds the pass @p owner stated under @p name (empty owner: any entry, as pass(name)). */
    [[nodiscard]] sptr<RenderPass> passFor(const String& name, PassScope owner) const;

    /** @brief Gets the order a registered pass runs at, or nullopt when no such pass is registered. */
    std::optional<int> passOrder(const sptr<RenderPass>& pass) const;

    /** @brief Answers the Plan this table declares, as a value (the inverse of applyPlan). */
    Plan plan() const;

    /** @brief Answers the passes one contributor stated (the scoped inverse of applyPlan(plan, scope, mode)). */
    Plan planFor(PassScope owner) const;

    /** @brief Gets what a frame of this engine consists of: the passes it runs, in order, with what each cost.
     *
     * @details
     * - THE ROWS ARE THE DECLARATIONS AS THEY STAND; THE NUMBERS ARE THE ANSWERED FRAME'S. The two are joined BY THE
     *   ENTRY'S REGISTRATION TICKET (see detail::PassCost), so a pass registered, removed or re-ordered after that
     *   frame answers 0 instead of inheriting a neighbour's cost - and a replacement pass does not inherit the removed
     *   pass' number either, because the allocator very often hands its node the removed node's address, which a join
     *   on identity cannot use.
     *
     * @param answered The last answered frame's per-pass cost (borrowed for the call; empty before the first answer).
     * @return The table, in announcement order; empty when nothing is registered.
     */
    FrameTable frameTable(std::span<const PassCost> answered) const;

    /**
     * @brief Applies @p plan to this pass table, diffing it by pass name.
     *
     * @details
     * - A name the table does not have is added, a name it has is updated IN PLACE (the node - and every backend
     *   state keyed by it - survives), and a whole-session plan also removes every name it no longer states. Every
     *   field a PassDesc states is adopted as the pass' new declaration.
     * - A pass whose KIND changed cannot become the other object: that name is remove + added.
     * - THE WHOLE PLAN IS CHECKED FIRST and a plan with ANY problem is applied entirely or not at all (see
     *   validatePlan). A SCOPED plan is also checked against the entries that will survive beside it for the
     *   session-wide transient identities (see appendSurvivingTransientConflicts), because one compile keys one
     *   transient table by identity across every owner.
     * - The caller has already asked whether a pass-table change is allowed (the engine owns that rule, because the
     *   pump knows whether a frame is recording).
     *
     * @param plan    The plan to apply.
     * @param owner   The contributor the entries belong to (invalid: the whole session, which may remove).
     * @param scope   What the scoped apply does with unstated entries of @p owner.
     * @param effects Collects reports and releases the caller runs after releasing the phase gate.
     * @return What the call did (applied, invalid with every problem).
     */
    [[nodiscard]] PlanResult applyPlan(const Plan& plan, PassScope owner, PlanScope scope, PendingEffects& effects);

    /**
     * @brief Rebinds which scene a registered pass renders (the declaration's one storage).
     *
     * @param pass    Registered pass to rebind.
     * @param content New content scene; null clears it.
     * @param effects Collects any depth-edge refusal the re-adoption produces, for the caller after the gate.
     * @return true when @p pass is registered and the binding was adopted; false when it is not registered.
     */
    bool bindPassContent(const sptr<RenderPass>& pass, sptr<Scene> content, PendingEffects& effects);

    /** @brief Gets the content scene a registered pass renders, or null. */
    rptr<Scene> contentOf(const sptr<RenderPass>& pass) const;

    /**
     * @brief Removes every pass whose entry is owned by @p owner (each one as removePass).
     *
     * @details
     * - Ownership is ONE PASS TABLE with a PassScope value per entry (see PassChain): an entry is removed by its own
     *   name inside that owner's scope, and taking a whole owner back is one walk.
     * - THE CALLER HOLDS THE INTERVAL: this mutates the table a compile walks, so when it may run is the ENGINE's
     *   decision (`RenderEngine::removePassesOwnedBy`); a take-back that meets a frame is accepted through
     *   `deferTakeBack` instead of being refused (see `graphics-threading.md` 2.19).
     *
     * @param owner   Owner whose passes are taken back (an invalid scope is a no-op: unowned passes belong to whoever added them).
     * @param effects Collects the removed passes' backend releases for the caller to run after releasing the gate.
     */
    void removePassesOwnedBy(PassScope owner, PendingEffects& effects);

    /**
     * @brief Accepts a take-back the frame interval would not allow now, to be applied at the next frame head.
     *
     * @details
     * - A TAKE-BACK IS NEVER REFUSED (see `graphics-threading.md` 2.19): its caller is a destructor (`~PassChain`,
     *   `~SceneView`) and has no later call to retry with, so a refusal would mean silently dropping the entries - and
     *   the backend release each removal performs with them.
     * - THE REQUEST NAMES ITS ENTRIES BY THE TICKET OF THIS INSTANT. A scope identity is stable across time, and the
     *   time (a host may destroy a view and get the same address back for the next one), so the record keeps the
     *   current ticket and `applyDeferredTakeBacks` removes only the entries registered before it.
     * - Called with the engine's phase gate held - the same gate every registration takes - so the ticket it reads
     *   cannot move under it, and no entry can slip between the refusal and this record.
     * - THIS CALL MAY ALLOCATE, and its declaration says so (`G10`): the record is a list that grows with the
     *   number of owners taken back during one frame, and that number is the host's, not the table's - so it has no
     *   capacity a fixed buffer could state. The caller is a destructor (`~PassChain`, `~SceneView`) and therefore
     *   terminates if memory is exhausted, which is the stated cost of never dropping a take-back.
     *
     * @param owner The scope whose entries are taken back (an invalid scope is a no-op, as removePassesOwnedBy).
     */
    void deferTakeBack(PassScope owner);

    /**
     * @brief Applies every take-back `deferTakeBack` accepted, then forgets them.
     *
     * @details
     * - CALLED WHERE NOTHING RECORDS: the head of a compile (the engine holds the interval and the previous frame is
     *   answered) and `RenderEngine::shutdown` after the pump stopped. Each removal runs the same walk an immediate
     *   take-back uses, so the backend release is not skipped by the deferral.
     * - AN ENTRY ANOTHER CONTRIBUTOR REGISTERED AFTER THE ASK IS LEFT ALONE (see deferTakeBack): the ticket decides,
     *   not the address.
     *
     * @param device Device to tell about the state the removed passes retained (may be null).
     */
    void applyDeferredTakeBacks(RenderBackend* device);

    /** @brief Runs the reports and backend releases collected by a pass-table change, after the phase gate is released.
     *
     * @param effects The effects a just-finished table change collected (borrowed; keeps released passes alive).
     * @param device  Device to release removed pass / target state on (may be null).
     */
    void flushPendingEffects(const PendingEffects& effects, RenderBackend* device);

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
        EngineFrame&                    frame;
        RenderBackend*                  device;
        std::vector<sptr<RenderTarget>> retired_transients;
    };

    /** @brief One take-back that met a recording frame: whose entries, and the ticket that was current when it asked. */
    struct DeferredTakeBack {
        PassScope     owner{};
        std::uint64_t ticket{ 0 };
    };

    /** @brief One compiled pass of this frame: what a pass will do, decided before the frame runs. */
    struct CompiledPass {
        rptr<RenderPass> pass{ nullptr };
        rptr<Scene>      content{ nullptr };
        int              order{ 0 };
        /// The declared inputs, resolved for this frame: one entry per declaration, in declaration order,
        /// Kind::None where nothing produced it (exactly what the pass and the backend are handed).
        std::vector<ImageSource> inputs;
    };

    /** @brief One pass whose rectangle and camera picture disagreed, whether that episode was said, and the row's
     *         registration ticket (see Entry) - a replacement node at the same address is a different row. */
    struct PictureMismatchEpisode {
        std::uint64_t ticket = 0;
        ReportOnce    reported;
    };

  private:
    /** @brief Compiles the declarations into the table the frame runs from (see compile). */
    void compileFrame(CompileContext& context);

    /** @brief Orders this frame's compiled passes: dependencies first, announced order as the tie-break. */
    void schedulePasses();

    /** @brief Assembles the frame's value from this compile's compiled passes (see FrameDescription). */
    void buildFrameValue(CompileContext& context);

    /** @brief Collects the problems this frame's declarations carry (each as its RenderDiagnostic). */
    void collectWiringProblems();

    /** @brief Phase 1: what each pass fills and claims, and the declaration mistakes a pass states itself. */
    void collectOutputClaims();

    /** @brief Phase 2: every declared input its consumer cannot draw from (nobody fills it, or no depth exists). */
    void collectUnproducedInputs();

    /** @brief Phase 3: a full-screen pass whose own declaration says it can never draw. */
    void collectFullscreenPassProblems();

    /** @brief Phase 4: a declared image nobody bound to a target (one report per image). */
    void collectUnboundImages();

    /** @brief Collects this frame's declared picture aspects against the cameras that project them. */
    void collectPictureMismatches(CompileContext& context);

    /** @brief Makes sure the transient target an entry declares exists, at the shape it declares. */
    void resolveTransientTarget(Entry& entry, CompileContext& context);

    /** @brief Resolves one pass' declared inputs into @p out, for this frame. */
    void resolvePassInputs(rptr<RenderPass> pass, std::vector<ImageSource>& out);

    /** @brief Publishes a pass' output name for the rest of this frame. */
    void publishPassOutput(rptr<RenderPass> pass);

    /** @brief Resolves one declared input image: the target it addresses, or null when nothing produced it. */
    rptr<RenderTarget> resolveDeclaredImage(rptr<RenderPass> pass, const ImageRef& image);

    /** @brief Resolves one declared input target, or null when nothing produced it this frame. */
    rptr<RenderTarget> resolveDeclaredTarget(rptr<RenderPass> pass, rptr<RenderTarget> target);

    /** @brief Reports a declared input nothing produced this frame (once per episode). */
    void reportUnproducedInput(rptr<RenderPass> pass, const OutputIdentity& identity, const String& what);

    /** @brief Whether the structural check already spoke about this declared input. */
    bool unusableInputReported(rptr<const RenderPass> pass, const OutputIdentity& identity) const noexcept;

    /** @brief Reports the problems the compile found, once per episode, then remembers them. */
    void reportCompileProblems();

    /** @brief Records a problem the compile found, once per sentence (its message is its identity). */
    void noteCompileProblem(const vn::graphics::RenderDiagnostic& diagnostic);

    /** @brief Inserts an entry in the pass list, keeping it ascending by order. */
    sptr<RenderPass> insertEntry(Entry entry);

    /** @brief Turns a declaration into its execution node, collecting any depth-edge refusal in @p effects. */
    [[nodiscard]] sptr<RenderPass> makePassNode(const PassDesc& desc, PendingEffects& effects);

    /**
     * @brief Refuses transient declarations that contradict a surviving entry of the session.
     *
     * @details
     * - A `Plan` is validated on its own passes (see `validatePlan`): a scoped plan speaks for ONE owner's passes, while
     *   a transient identity is session-wide (the compile's transient table keys by the identity alone). A scoped plan
     *   that declares an identity with another shape or extent than a sibling entry would therefore replace and
     *   release the target the sibling still draws into, every frame.
     * - The check is one half of the resulting table's invariant: entries this plan removes or replaces are validated
     *   by `validatePlan`, and entries that SURVIVE beside it are compared here. A whole-session plan replaces every
     *   entry, so it has no surviving neighbour to contradict.
     *
     * @param plan    The plan about to be applied (already valid on its own entries).
     * @param owner   The contributor whose entries the plan states, or invalid for the whole session.
     * @param scope   What the scoped apply does with unstated entries of @p owner.
     * @param problems Append one `TransientConflict` per contradicting plan pass.
     */
    void appendSurvivingTransientConflicts(const Plan& plan, PassScope owner, PlanScope scope, std::vector<PlanProblem>& problems) const;

    /** @brief Applies a plan that has already been validated (update, add, remove, re-order). */
    void applyValidatedPlan(const Plan& plan, PassScope owner, PlanScope scope, PendingEffects& effects);

    /** @brief Drops one registered pass and records what the backend retained for it in @p effects. */
    void removePass(const sptr<RenderPass>& pass, PendingEffects& effects);

    /** @brief Removes every entry @p owner registered before ticket @p before_ticket (the one walk both take-back forms use). */
    void removeOwnedPasses(PassScope owner, std::uint64_t before_ticket, PendingEffects& effects);

    /** @brief Collects the plan rows while the table lock is held (invalid owner: every row). */
    Plan collectPlan(PassScope owner) const;

    /**
     * @brief Applies one declaration's depth-edge rules against its explicit target and collects a refusal.
     *
     * @details
     * - ONE PLACE FOR BOTH ENTRY POINTS (adding a node and updating one in place): a layered view is refused, and a
     *   valid view contradicting the target's existing edge is refused while the first edge stands. A refusal resets
     *   `desc.depth_view` before adoption, so a declaration the SDK cannot honour is never stored as accepted.
     * - A transient target does not exist yet; its declaration is checked at compile when the target resolves.
     *
     * @param desc    The declaration about to be adopted (its `depth_view` is cleared on refusal).
     * @param reports Receives the code/category/subject diagnostic when this is a new episode.
     */
    void admitExplicitDepthView(PassDesc& desc, std::vector<vn::graphics::RenderDiagnostic>& reports);

    /** @brief Records a (target, refused view) episode; false when this pair was already reported. */
    bool firstDepthViewConflict(rptr<const RenderTarget> target, const DepthView& view);

    /** @brief Ends depth-view episodes whose target is no longer declared by any current row (called under the lock). */
    void pruneDepthViewConflicts();

    /** @brief Ends depth-view episodes for @p target (a transient object was just replaced; called under the lock). */
    void clearDepthViewConflictsFor(rptr<const RenderTarget> target);

  private:
    Diagnostics&       diagnostics_;
    PublicationStore&  publications_;
    FrameResources&    resources_;

    /// Guards the registered entries, their declarations and the execution facts a compile writes into a node while a
    /// host may ask the table what it holds (plan / pass / passCount / frameTable / passOrder). Held only around table
    /// work and NEVER across host callbacks, a backend call or a diagnostic report: the compile releases it before
    /// releasing retired targets and before reporting its problems, and a take-back flushes its effects outside it.
    mutable std::mutex table_mutex_;

    /// Uniform ordered pass registry: one entry per registered pass, in announced order.
    std::vector<Entry> entries_;

    /// The ticket the next inserted entry takes. Monotonic, and moved only under the engine's phase gate (a
    /// registration is a pass-table change), which is why a take-back may read it there.
    std::uint64_t next_ticket_{ 1 };

    /// Take-backs that met a recording frame, in the order they were asked (see deferTakeBack).
    std::vector<DeferredTakeBack> deferred_take_backs_;
    /// The queue's own leaf lock: an asker reaches it from a destructor on any thread, and the drain runs inside a
    /// frame where the phase gate is not this thread's to take. Nothing is called while it is held beyond the vector.
    std::mutex deferred_mutex_;

    /// The wiring checks' tables and their lookups (see WiringReport), cleared every compile.
    WiringReport wiring_;

    /// This frame's compiled passes, in registration order (reused; one per entry).
    std::vector<CompiledPass> compiled_passes_;
    /// The execution order of compiled_passes_ (indices), decided by schedulePasses(); also what buildFrameValue walks.
    std::vector<std::uint32_t> run_order_;
    /// The announced sort key of each compiled pass, rebuilt by schedulePasses() (the scheduler reads a contiguous span).
    std::vector<int> order_keys_;
    /// The scheduler's working memory (see PassScheduler): one per engine, reused every frame.
    std::unique_ptr<PassScheduler> scheduler_;
    /// This frame's problems and the last compile's, swapped after each compile: the episode rule.
    std::vector<vn::graphics::RenderDiagnostic> compile_problems_;
    std::vector<vn::graphics::RenderDiagnostic> last_compile_problems_;
    /// The declared inputs the structural check spoke about in THIS compile (see unusableInputReported).
    std::set<std::pair<rptr<const RenderPass>, OutputIdentity>> unusable_inputs_this_frame_;
    /// The passes whose picture aspect was reported, and this compile's rebuild of that list (the episode rule).
    std::vector<PictureMismatchEpisode> picture_mismatches_this_frame_;
    std::vector<PictureMismatchEpisode> picture_mismatches_last_frame_;
    /// "A pass names a layered depth view" is one condition, not a per-pass event (see PassDesc::depth_view).
    ReportOnce layered_depth_reported_{};
    /// One reported depth-view conflict: the target that kept its first edge and the refused view (the view keeps
    /// its image alive so its address cannot be recycled while the episode is remembered). Pruned whenever a target
    /// leaves the table or a transient object is replaced (see pruneDepthViewConflicts).
    struct DepthViewConflict {
        rptr<const RenderTarget> target{ nullptr };
        DepthView                view{};
    };
    std::vector<DepthViewConflict> depth_view_conflicts_;
};

} // namespace detail

VN_GRAPHICS_NS_END
