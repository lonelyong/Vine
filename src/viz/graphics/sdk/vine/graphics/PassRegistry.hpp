#pragma once
#include "graphics_global.hpp"

#include <cstddef>
#include <optional>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/Ptr.hpp>

#include "PassScope.hpp"
#include "Plan.hpp"

VN_GRAPHICS_NS_BEGIN

class RenderEngine;
class RenderPass;
class Scene;
struct PassDesc;
struct Plan;

/**
 * @brief What one content bind answered: the declaration changed, the pass is not in this table, or a frame refused it.
 *
 * @details
 * - THREE MUTUALLY EXCLUSIVE ANSWERS (`G4`), because the two negatives ask for DIFFERENT moves: a pass this table does
 *   not know has to be registered (or the caller holds a stale handle), while `Refused` is the pass-table rule
 *   (C20) - a frame is being built or answered, and the same call works between frames.
 * - THE SAME RULE AS A PLAN, not a cheaper door: the bind rewrites `PassDesc::content`, the one storage a plan writes
 *   and a compile reads, so it takes the same gate (`RenderEngine::beginPassTableChange`) and reports the same episode
 *   (`engine.pass.changed_during_frame`). It used to answer a plain bool without the gate, i.e. a silent no-op from a
 *   host's point of view and a race with the compile from the engine's.
 * - A refused bind still reports ONE PassProtocolViolation per episode; the return value is the programmatic half of
 *   the same fact, so a caller does not have to read a diagnostic to learn that it must retry.
 */
struct VN_GRAPHICS_API ContentBindOutcome {
    /**
     * @brief What became of the call (see the struct's own note).
     */
    enum class Status : std::uint8_t
    {
        Bound,         // The pass is registered and its declaration now states the content.
        NotRegistered, // No such pass in this table (or the handle's engine is gone): nothing changed.
        Refused,       // A frame is being built or answered: nothing changed, retry between frames.
    };

    /**
     * @brief Builds one explicit answer (there is no default-constructed answer).
     *
     * @param answer What the bind did.
     */
    explicit ContentBindOutcome(Status answer) noexcept
      : status(answer)
    {}

    Status status; ///< Which answer this is.

    /**
     * @brief Gets whether the declaration changed.
     *
     * @return true when @ref status is #Status::Bound.
     */
    bool bound() const noexcept
    {
        return status == Status::Bound;
    }

    /**
     * @brief Gets whether a frame holds the interval (the answer a caller retries, see C20).
     *
     * @return true when @ref status is #Status::Refused.
     */
    bool refused() const noexcept
    {
        return status == Status::Refused;
    }

    /**
     * @brief Gets whether this table knows no such pass.
     *
     * @return true when @ref status is #Status::NotRegistered.
     */
    bool notRegistered() const noexcept
    {
        return status == Status::NotRegistered;
    }
};

/**
 * @brief The engine's pass registry - the ONE table a frame runs from - as a narrow handle.
 *
 * @details
 * - ONE STORAGE, ONE CONTRACT: the engine owns the ordered pass table (order, scope, transient, ticket), and this
 *   handle is a view of it. Content is not in that table: it is a field of the pass' own declaration
 *   (`PassDesc::content`), which is what `bindPassContent()` writes. There is no second list here - `passCount()` and
 *   `passOrder()` walk the engine's table.
 * - THE TABLE IS EDITED BY A PLAN, HERE TOO: a pass is registered by applying a `Plan` scoped to its contributor (`applyPlan`),
 *   so the one way a table entry appears is the same plan diff a host uses (see RenderEngine::applyPlan). A `PassChain`
 *   builds its plan and hands it over through this handle, which is what lets a recipe depend on the registry instead
 *   of the whole engine.
 * - THE ENGINE MAY OUTLIVE OR PRECEDE THE HANDLE, and the handle knows it (a `wptr`): once the engine is
 *   destroyed `isValid()` answers false and every call is a no-op (a lookup answers null) instead of reaching into
 *   freed memory. That is what lets a chain outlive its engine safely.
 * - THREAD [ANY-THREAD LOCKED] (default): lookups are any-thread locked reads over the engine pass table and return
 *   borrowed nodes/values (node state is `CONTENT THREAD`); `applyPlan` / `bindPassContent` are `INTERVAL ENTRY`s following
 *   RenderEngine's phase gate; `clearOwnedBy` is an any-thread locked take-back from a destructor that never refuses
 *   and never waits, deferring while a frame records.
 */
class VN_GRAPHICS_API PassRegistry {
  public:
    /** @brief Constructs an empty handle that refers to no engine (see isValid). */
    PassRegistry() noexcept = default;

  public:
    /** @brief Gets whether the engine this handle reads is still alive.
     *
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: checks the weak lease without locking the engine.
     *
     * @return true when the engine is there and the calls below reach it.
     */
    bool isValid() const noexcept;

    /**
     * @brief Applies @p plan as @p scope's rows (see RenderEngine::applyPlan(plan, scope, mode)).
     *
     * @param plan  The rows this contributor states.
     * @param scope The contributor scope the rows belong to.
     * @param mode  What to do with this scope's rows the plan does not name (see PlanScope): a chain states its WHOLE
     *              row set, so it passes #PlanScope::Replace - a row it no longer states leaves the frame.
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: uses PlanWait::Refuse: takes the phase gate and answers Busy while a frame records, changing nothing; a gone engine
     *   answers Refused with PlanRefusal::EngineGone.
     *
     * @return What the call did (see PlanResult); a handle whose engine is gone answers
     *         `Refused` with `PlanRefusal::EngineGone`.
     */
    [[nodiscard]] PlanResult applyPlan(const Plan& plan, PassScope scope, PlanScope mode = PlanScope::Merge);

    /**
     * @brief Applies @p plan as @p scope's rows, doing what @p wait states when a frame is being built or answered.
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: same phase-gate entry; PlanWait::Wait waits for the frame in flight, while the interval holder is still refused Busy, and
     *   a refused or invalid plan changes nothing.
     * - THE OVERLOAD A CHAIN COMMITS THROUGH: #PlanWait::Wait is what makes a chain's live edit land between frames
     *   instead of being refused by a frame in flight (see PlanWait and RenderEngine::applyPlan).
     *
     * @param plan  The rows this contributor states.
     * @param scope The contributor scope the rows belong to.
     * @param mode  What to do with this scope's rows the plan does not name (see PlanScope).
     * @param wait  What the call does when a frame is being built or answered (see PlanWait).
     * @return What the call did (see PlanResult).
     */
    [[nodiscard]] PlanResult applyPlan(const Plan& plan, PassScope scope, PlanScope mode, PlanWait wait);

    /**
     * @brief Finds the registered pass whose name is @p name.
     *
     * @param name Pass name (a plan's identity).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock through the engine and returns a borrowed node handle; the node's own accessors are CONTENT
     *   THREAD state.
     *
     * @return The registered node, or an empty handle when no row carries that name.
     */
    sptr<RenderPass> pass(const String& name) const;

    /**
     * @brief Finds the pass @p scope stated under @p name (see RenderEngine::passFor).
     *
     * @param name  Pass name.
     * @param scope The scope that stated it.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock through the engine and returns a borrowed node handle; the node's own accessors are CONTENT
     *   THREAD state.
     *
     * @return The node, or an empty handle.
     */
    sptr<RenderPass> passFor(const String& name, PassScope scope) const;

    /** @brief Gets how many passes are registered.
     *
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock through the engine and returns a value.
     *
     * @return The number of rows in the engine's table.
     */
    std::size_t passCount() const;

    /** @brief Gets the order a registered pass runs at.
     *
     * @param pass Pass to look up (an empty handle answers nothing).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock through the engine and returns a value.
     *
     * @return The pass' order, or nullopt when it is not registered (which is also its liveness answer).
     */
    std::optional<int> passOrder(const sptr<RenderPass>& pass) const;

    /** @brief Rebinds which scene a registered pass renders.
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: uses PlanWait::Refuse: takes the phase gate and answers Refused while a frame records; an unregistered pass answers
     *   NotRegistered and nothing changes.
     * - The binding is written into the pass' declaration (`PassDesc::content`); the registry keeps no copy.
     * - A SHAPE CHANGE, so it is refused while a frame is being built or answered (see ContentBindOutcome and C20): the
     *   declaration is what a compile walks, and the same call is accepted between frames.
     *
     * @param pass    Pass registered through this handle (an empty handle answers NotRegistered).
     * @param content New content scene; null clears the binding.
     * @return Which of the three answers this call got: the declaration changed, no such pass here, or a frame
     *         refused the change.
     */
    [[nodiscard]] ContentBindOutcome bindPassContent(const sptr<RenderPass>& pass, sptr<Scene> content);

    /** @brief Gets the content scene a registered pass renders.
     *
     * @param pass Pass registered through this handle (an empty handle answers nullptr).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock through the engine and returns a borrowed scene handle from the node's declaration.
     *
     * @return The bound content, or nullptr when the pass has none or is not registered.
     */
    rptr<Scene> contentOf(const sptr<RenderPass>& pass) const;

  private:
    friend class RenderEngine;
    friend class PassChain;

    /** @brief Mints a handle over @p engine's table (only the engine does this).
     *
     * @param engine Engine whose table this handle reads.
     */
    explicit PassRegistry(wptr<RenderEngine> engine) noexcept;

  public:
    /**
     * @brief Removes every pass filed under @p scope (the scope's teardown; null is a no-op).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: a take-back from a destructor: never refuses and never waits; takes the phase gate and either removes now or defers to the
     *   next frame head, removing only the entries the scope had when it asked.
     * - A contributor's rows leave with its scope (see RenderEngine::applyPlan(plan, scope, mode)): a view drops its
     *   chain, a chain that owns its own scope drops itself.
     * - IT NEVER FAILS AND IT NEVER WAITS (see `graphics-threading.md` 2.19): a teardown runs from a destructor, which
     *   can neither retry nor block, so a take-back that meets a frame is accepted and applied at the next frame head -
     *   removing the rows the scope had when it asked, not rows a later registration under the same scope states.
     * - A frame that is already built keeps the passes it compiled; the release runs with the take-back, whenever that
     *   lands (`RenderEngine::shutdown` lands it too, so it never outlives the engine).
     *
     * @param scope The contributor scope whose rows are removed (an invalid scope is a no-op).
     */
    void clearOwnedBy(PassScope scope) noexcept;

  private:

  private:
    wptr<RenderEngine> engine_;
};

VN_GRAPHICS_NS_END
