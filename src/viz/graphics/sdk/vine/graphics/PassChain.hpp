#pragma once
#include "graphics_global.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/Ptr.hpp>

#include "DiagnosticsHandle.hpp"
#include "FrameContext.hpp"
#include "FrameUpdate.hpp"
#include "Node.hpp"
#include "PassDesc.hpp"
#include "PassRegistry.hpp"
#include "PassScope.hpp"
#include "PassStage.hpp"
#include "PictureStyle.hpp"
#include "Plan.hpp"
#include "ReportOnce.hpp"
#include "Scene.hpp"
#include "ShaderProgram.hpp"
#include "ShadingMode.hpp"
#include "Viewport.hpp"

VN_GRAPHICS_NS_BEGIN

class Camera;
class RenderEngine;
class RenderPass;
class RenderTarget;
class Scene;
class SceneView;

/**
 * @brief What one chain commit answered: applied, a name this chain does not state, a style it cannot express,
 *        or the engine's own problem / refusal answer.
 *
 * @details
 * - FIVE MUTUALLY EXCLUSIVE ANSWERS (`G4`), because each asks for a different move: #Status::Applied is done;
 *   #Status::NotStated means the call named a row this chain does not own (edit it through
 *   RenderEngine::applyPlan's scoped form instead); #Status::CannotExpress means the picture pass cannot mean the
 *   requested style; #Status::Invalid carries the plan's problems; #Status::Refused is a precondition that did not
 *   hold (see PlanRefusal) - the chain's commits WAIT for a frame in flight, so a refusal is the frame's own code
 *   asking (a hook or a diagnostic sink inside it, which cannot wait for itself) or an engine that is gone.
 * - THE ENGINE'S HALF IS NOT REPEATED: `problems` and `refusal` are the PlanResult fields the commit received, so
 *   a caller reads the reason the engine already answered instead of a second diagnostic parse - and the route's
 *   refusal report is the engine's one message, never translated a second time by the chain.
 */
struct VN_GRAPHICS_API ChainOutcome {
    /**
     * @brief The answer (see the struct's own note for what each one means).
     */
    enum class Status : std::uint8_t
    {
        Applied,       // The plan was valid and is now the engine's shape.
        NotStated,     // A name this call states is not a row of this chain; nothing changed.
        CannotExpress, // The chain's picture pass cannot mean the requested style; nothing changed.
        Invalid,       // The plan has problems; nothing changed (see problems).
        Refused,       // A precondition failed; nothing changed (see refusal).
    };

    /**
     * @brief Builds one explicit answer (there is no default-constructed answer).
     *
     * @param answer  What the commit did.
     * @param issues  The engine's plan problems when @p answer is Invalid.
     * @param cause   The failed precondition when @p answer is Refused.
     */
    ChainOutcome(Status answer, std::vector<PlanProblem> issues = {}, PlanRefusal cause = PlanRefusal::Busy)
      : status(answer)
      , problems(std::move(issues))
      , refusal(cause)
    {}

    Status                   status;                       ///< Which answer this is.
    std::vector<PlanProblem> problems;                     ///< The engine's problems when #status is #Status::Invalid.
    PlanRefusal              refusal{ PlanRefusal::Busy }; ///< The failed precondition when #status is #Status::Refused.

    /**
     * @brief Gets whether the shape became the engine's.
     *
     * @return true when @ref status is #Status::Applied.
     */
    bool applied() const noexcept
    {
        return status == Status::Applied;
    }

    /**
     * @brief Gets whether the call named a row this chain does not state.
     *
     * @return true when @ref status is #Status::NotStated.
     */
    bool notStated() const noexcept
    {
        return status == Status::NotStated;
    }

    /**
     * @brief Gets whether the picture pass cannot mean the requested style.
     *
     * @return true when @ref status is #Status::CannotExpress.
     */
    bool cannotExpress() const noexcept
    {
        return status == Status::CannotExpress;
    }

    /**
     * @brief Gets whether the engine found problems in the plan (see @ref problems).
     *
     * @return true when @ref status is #Status::Invalid.
     */
    bool invalid() const noexcept
    {
        return status == Status::Invalid;
    }

    /**
     * @brief Gets whether a precondition refused the commit (see @ref refusal).
     *
     * @return true when @ref status is #Status::Refused.
     */
    bool refused() const noexcept
    {
        return status == Status::Refused;
    }
};

/**
 * @brief A group of passes registered as ONE scope, which a host can state and fill itself.
 *
 * @details
 * - The chain DECLARES its passes (addPass), COMMITS them as one plan (apply), and owns their registration: the rows
 *   it applied are filed in the engine's table with the chain (or the scope its constructor was given) as their
 *   owner, so dropping the handle takes them out of the frame instead of leaving them to run with nobody holding
 *   them.
 * - It names TWO passes, because a picture can be baked and presented by a copy: the WINDOW pass (what presents the
 *   picture to the window, see presentingPass) and the PICTURE pass (what turns geometry into the picture - the pass
 *   a shading mode overrides, see picturePass). They are the same pass unless the host states a different one.
 * - It owns what it draws and what it sizes: NAMED TARGETS (addTarget, sized by resize) and the scenes it publishes
 *   (addOwnedScene). The content object of an overlay is BORROWED, like every other object a pass draws (see
 *   addOverlay).
 * - ONE ROW TABLE: every pass this chain states is one row - its declaration, the role it is asked for by, and the
 *   overlay half (content object, per-frame worker, layout) when it has one. Declarations, roles and overlays used to
 *   be three parallel lists, which is three answers to "what does this chain have" (see the private StatedPass).
 * - A COMMIT WAITS FOR THE FRAME IN FLIGHT (PlanWait::Wait): the chain is the UI's picture object, so its verbs -
 *   adoption, resize, restyle, a switch, a rebind - are changes that must land (`graphics-threading.md` R8: a UI
 *   call waits for the previous frame's engine half). Only a commit asked from the frame's own thread (a hook or a
 *   diagnostic sink) is refused, because there is no wait that could end.
 * - THREAD [CONTENT THREAD] (default): the chain, its row table, overlay declarations, named targets and scope are
 *   content-thread state. Commit verbs (`apply` / `restate` / `resize` / `rebindContent` / style switches /
 *   `setPassEnabled`) are pass-table changes that wait for the frame interval (`PlanWait::Wait`) and refuse from the
 *   frame thread; overlay workers, layout and resize steps are `BORROWED CALLBACK`s invoked on the calling thread.
 * - The two built-in pictures are recipes on top of this type (see BuiltinPipeline); a host that wants another
 *   composition states its own declarations here, or through RenderEngine::applyPlan.
 * - CALLBACK LIFETIME (`graphics-threading.md` 2.21 / 2.23): an overlay's content, worker, layout callback and
 *   resize steps are BORROWED callables, invoked on the caller's (content) thread. `update()` and `resize()` copy
 *   the callable they are about to invoke before calling it, and the step list runs the snapshot it started with,
 *   so a callback MAY restate rows or, for a resize step, add/remove/clear steps for the next event. A callback
 *   must NOT destroy this chain, the SceneView that adopted it, the worker/content it is called for, or release
 *   the engine's last owning handle: the method continues on `this` after the callback returns, and lifetimes
 *   that outlive the object owning the call are out of contract (`G4` / `G10`).
 *
 * @note
 * - This is a PASS CHAIN and its registration, not a graphics-API pipeline state object (PSO): the GPU pipeline
 *   variants are the backend's (the backend's pipeline identity), and a host never builds or names one
 *   here. The name follows the FrameGraph / RDG sense: a compiled chain of passes (the industry term, not
 *   the retired backend type).
 */
class VN_GRAPHICS_API PassChain {
  public:
    /** @brief Constructs an empty chain that registers its passes through @p registry and reports through @p diagnostics.
     *
     * @details
     * - The handles are constructor arguments rather than setters because a chain without them could not do the ONE
     *   thing this class does with a pass (register it, and later take it back) nor say what it refused.
     * - They are leases, not owners: the chain must reach the engine, it must not keep it alive (see the class
     *   note). Handles of an engine that is already gone mint a chain that registers nothing - the caller's own bug,
     *   and a harmless one.
     *
     * @param registry    Handle over the engine's one pass table (empty is accepted; nothing is registered then).
     * @param diagnostics Handle over the engine's one diagnostic route (empty silences the chain's refusals).
     * @param scope       The contributor scope the rows belong to (see RenderEngine::applyPlan(plan, scope, mode)).
     *                    An invalid scope mints one for this chain. A rebuild states the SAME scope so the
     *                    replacement updates the rows in place instead of colliding with the rows the outgoing chain
     *                    still owns; a scope the chain does not own is left to that scope when the chain dies
     *                    (see ~PassChain).
     */
    PassChain(PassRegistry registry, DiagnosticsHandle diagnostics, PassScope scope = {});

    /** @brief Destroys the chain: it hands every pass it registered back to the engine while the engine is still
     *         there, and answers nothing once it is gone.
     *
     * @details
     * - A chain whose rows belong to ANOTHER scope (see the constructor) takes nothing back: the rows leave with
     *   that scope, which is what makes a rebuilt chain update its predecessor's rows instead of duplicating them.
     */
    ~PassChain();

    /** @brief A chain owns its rows and its scope: copying would leave two handles releasing one scope. */
    PassChain(const PassChain&) = delete;
    PassChain& operator=(const PassChain&) = delete;

  public:
    /** @brief Gets the scope this chain's rows belong to.
     *
     * @details
     * - The token is the chain's own when the constructor was given no scope; a view-owned rebuild scope is handed
     *   back unchanged so the caller can state the same scope on the replacement.
     *
     * @return The scope this chain states rows under (never invalid).
     */
    PassScope passScope() const noexcept
    {
        return scope_;
    }

  public:
    /**
     * @brief Declares one pass of this chain (see apply for the commit).
     *
     * @details
     * - THREAD [CONTENT THREAD]: edits the chain row table on the content thread; nothing reaches the engine until a commit verb (apply/restate).
     * - A DECLARATION, not a registration: the chain collects every declaration and hands them over as ONE plan
     *   (apply), because a pass may read a name another pass of the same chain publishes - the plan is validated as
     *   a whole. A host that states one row still calls apply() once, and every live edit is restate().
     * - The name is the row's identity (a plan identifies a pass by name), so a second declaration under one name
     *   replaces the first - keeping whatever overlay half (see addOverlay) that row already had. The role is this
     *   chain's own bookkeeping: what passByRole(role) finds it by, and a role names ONE pass.
     *
     * @param desc The declaration (see PassDesc).
     * @param role Name the pass is asked for by (empty for a pass nothing asks for by name).
     * @return true when the pass is now a row of this chain; false when @p role already names a DIFFERENT pass (a role
     *         that answered two rows would make passByRole(role) and setPassEnabled(role) mean "whichever is first"), or
     *         when @p desc has no name.
     */
    bool addPass(const PassDesc& desc, const String& role = String());

    /**
     * @brief States every declaration this chain has added, as one plan scoped to this chain (see
     *        RenderEngine::applyPlan(plan, scope, mode)).
     *
     * @details
     * - THREAD [CONTENT THREAD]: commits the row table as a pass-table change: waits for the frame interval (PlanWait::Wait), refuses from the frame
     *   thread, and leaves the rows unchanged on a refused or invalid plan.
     * - THE CHAIN'S COMMIT VERB: addPass() and addOverlay() only collect declarations (a host names its passes and
     *   their boards, and some of those boards read names another pass of the same chain publishes - so the plan is
     *   validated as a whole, whatever order the rows were written in). This states the whole shape once; every live
     *   edit is a restate() of one declaration.
     * - Idempotent: applying twice is the same shape.
     *
     * @return What the commit did (see ChainOutcome): applied, a name this chain does not state, the engine's
     *         problems, or the precondition that refused it (also reported through this chain's diagnostic route).
     */
    [[nodiscard]] ChainOutcome apply();

    /** @brief Restates ONE of this chain's declarations (the explicit diff a live edit is).
     *
     * @details
     * - THREAD [CONTENT THREAD]: commits one restated row as a pass-table change: waits for the frame interval (PlanWait::Wait), refuses from the frame
     *   thread, and changes nothing unless the plan is applied.
     * - The ONLY way a pass this chain registered changes: read the declaration it IS
     *   (`PassDesc d = pass->declaration();`), change the fields the edit is about, hand it back. The chain applies its
     *   whole shape again, so the engine validates the diff as one plan and the node keeps its identity (and every
     *   backend state keyed by it).
     * - THE ROW IS WRITTEN ONLY WHEN THE ENGINE TOOK IT (`G4`): the candidate shape is handed over first, so a refused
     *   commit leaves this chain stating exactly the shape the engine holds - a non-applied answer means "nothing
     *   happened", and no later, unrelated `apply()` can publish the change the caller was told had not been made.
     * - A name this chain did not state answers `NotStated` and changes nothing: a host that owns its own rows edits
     *   them with `RenderEngine::applyPlan` (the scoped form) instead.
     * - The chain uses it for its own live switches (a leaf pass' enabled flag, see setPassEnabled; and the shading
     *   mode), which is why a host and the chain change a pass the same way (see E-04).
     *
     * @param desc The declaration to state (its name is the row it replaces).
     * @return What the commit did (see ChainOutcome); `NotStated` when @p desc names no row of this chain.
     */
    [[nodiscard]] ChainOutcome restate(const PassDesc& desc);

    /**
     * @brief States SEVERAL of this chain's declarations as ONE plan: either every one lands or none does.
     *
     * @details
     * - THREAD [CONTENT THREAD]: commits the restated rows all-or-nothing as a pass-table change: waits for the frame interval (PlanWait::Wait) and refuses
     *   from the frame thread.
     * - A SET OF FIELDS IS ONE SHAPE CHANGE (`G4` / `G10`): what a picture means is the picture row plus the enabled
     *   flag of each overlay row, so stating them one commit at a time would let a refusal land between two fields -
     *   a picture nobody described - and would apply this chain's whole plan once per field for nothing.
     * - ALL OR NOTHING, like the single-row form (`G4`): the rows are written only when the engine took the whole
     *   shape, so a non-applied answer means "nothing happened", never "some of it did".
     * - Every name must be a row of this chain. A set naming one it does not state answers `NotStated` and changes
     *   nothing; a host's own rows are edited through RenderEngine::applyPlan's scoped form instead.
     *
     * @param descs The declarations to state, each replacing the row of the same name (empty states nothing).
     * @return What the commit did (see ChainOutcome); `NotStated` when any name is not this chain's row.
     */
    [[nodiscard]] ChainOutcome restate(std::span<const PassDesc> descs);

    /**
     * @brief States which pass presents the picture to the window, by NAME (applied with this chain's plan).
     *
     * @details
     * - The name is resolved after every apply(), because a plan identifies a pass by name and the node is the
     *   engine's (see presentingPass). A chain that never states one has nothing presenting, and an area that
     *   declares it reports that.
     *
     * @param name Name the presenting pass was declared under (see addPass).
     */
    void setWindowPass(const String& name);

    /** @brief Gets the pass presenting the picture to the window.
     *
     * @details
     * - "Presenting" is the pass whose output is what the window shows, which is not necessarily the pass that draws
     *   the content: a chain that bakes its picture off-screen presents it through a full-screen copy, so a host that
     *   wants the pass a shading mode overrides must ask picturePass(), not this one.
     * - Resolved from the stated NAME on every call, like picturePass(): the node is the engine's, so caching the
     *   pointer here would be a second answer that a later apply() has to keep in step.
     *
     * @return The presenting pass, or an empty handle when none is stated or nothing was built.
     */
    sptr<RenderPass> presentingPass() const;

    /**
     * @brief States which pass turns geometry into the picture, by NAME (see picturePass).
     *
     * @details
     * - The default is the presenting pass, which is right for a chain that draws straight into the window. A chain
     *   whose picture is baked off-screen and presented by a copy states the pass that DRAWS it here, so a shading
     *   mode lands on the pass that has geometry to shade instead of on the copy.
     *
     * @param name Name the picture pass was declared under.
     */
    void setPicturePass(const String& name);

    /** @brief Gets the pass that turns geometry into the picture (the pass a shading mode overrides).
     *
     * @details
     * - The PICTURE is not always what presents: a chain that bakes its picture off-screen and copies it to the
     *   window has one pass that draws and one that presents, and a mode belongs to the one that draws (see
     *   setShadingMode).
     * - Unset means the presenting pass, so a chain that draws into the window answers it here.
     *
     * @return The picture pass, or an empty handle when neither it nor the presenting pass exists.
     */
    sptr<RenderPass> picturePass() const;

    /**
     * @brief Registers a NAMED target this chain owns, sized by resize().
     *
     * @details
     * - Naming a target is what makes "the chain resizes what it draws into" a property of the chain instead of a
     *   field per recipe: an off-screen picture, a G-buffer, a composite - the host registers what it declared and
     *   resize() keeps every one of them in step with the surface.
     * - Registering a name twice replaces the target under that name.
     *
     * @param name   Name the target is looked up by (see target).
     * @param target Target to own and size (null removes the name).
     */
    void addTarget(const String& name, sptr<RenderTarget> target);

    /** @brief Gets a named target this chain registered (see addTarget).
     *
     * @param name Name it was registered under.
     * @return The target (shared with this chain), or an empty handle when it registered none under that name.
     */
    sptr<RenderTarget> target(const String& name) const noexcept;

    /**
     * @brief Makes this chain the owner (and publisher) of a scene nobody else keeps alive.
     *
     * @details
     * - ONE OWNER PER SCENE: the content the HOST owns is the host's to publish (see SceneView::publishContent), and
     *   a frame only ever draws what was published. A scene the chain built for itself (a background, a transparent
     *   layer) has no other owner, so the chain takes it and publishContent() publishes it.
     * - The same scene registered twice is one owner: it is published once per call either way.
     *
     * @param scene Scene to own (null is ignored).
     */
    void addOwnedScene(sptr<Scene> scene);

    /**
     * @brief Rebinds every PASS OF THIS CHAIN that draws @p previous to draw @p replacement instead.
     *
     * @details
     * - THREAD [CONTENT THREAD]: rebinds this chain's passes as one pass-table change: waits for the frame interval (PlanWait::Wait), refuses from the
     *   frame thread, and leaves the rows unchanged on refusal.
     * - "This chain is for that content" is a property of the whole chain, not of its presenting pass: a deferred
     *   chain draws the content in its G-buffer pass and presents a full-screen result, so rebinding only what
     *   presents leaves the picture drawing the replaced scene.
     * - ONE PLAN: every matching row is restated and committed together through the same all-or-nothing protocol as
     *   restate(), so a refusal changes nothing at all - the rows keep the declarations the engine holds.
     * - A null @p previous is refused: nothing identifies the rows, and a full-screen pass carries no content either.
     *
     * @param previous    The content the rows draw now (must be the value they were declared with).
     * @param replacement What they draw from now on (null clears the binding).
     * @return What the commit did (see ChainOutcome): `Applied` when the rows now name @p replacement - including
     *         "no row named @p previous", which is nothing to do rather than a failure; `NotStated` when @p previous
     *         is empty; otherwise the engine's answer (an invalid shape, or a refusal from inside the frame itself).
     */
    [[nodiscard]] ChainOutcome rebindContent(const sptr<Scene>& previous, sptr<Scene> replacement);

    /**
     * @brief Publishes the scenes this chain owns (see addOwnedScene).
     *
     * @details
     * - THREAD [CONTENT THREAD]: publishes the chain-owned scenes on the content thread; the next frame built draws those immutable values.
     * - Cheap when nothing moved (`Unchanged`) and inside an edit batch it posts nothing, so a host may call it every
     *   frame before driving one.
     */
    void publishContent();

    /** @brief Gets whether any pass of this chain draws @p scene.
     *
     * @details
     * - "This chain draws that content" is a property of the CHAIN, not of its window pass: a chain may draw the
     *   scene far below and present a target, so asking the window pass would answer no for every baked picture.
     * - It is what a view checks when it adopts a chain (see SceneView::setChain): a chain built for one
     *   scene and adopted by a view holding another draws nothing the view has, and nothing downstream can see it
     *   (each pass is individually legal).
     *
     * @param scene Content scene to look for (an empty handle draws nothing, so the answer is false).
     * @return true when at least one registered pass of this chain has @p scene as its content.
     */
    bool draws(const sptr<const Scene>& scene) const noexcept;
    /** @brief Gets whether the engine this chain registered on is still alive.
     *
     * @details
     * - A chain a host kept after dropping the control that owned the engine answers false: its passes went with
     *   the engine, and every query below answers nothing instead of reaching into freed memory.
     *
     * @return true while the handles still reach their engine.
     */
    bool isValid() const noexcept;

    /** @brief How an overlay lays itself out for a surface size (see addOverlay).
     *
     * @details
     * - A VALUE IN, A VALUE OUT: the callback restates whatever the overlay's own object needs (a gizmo's framing
     *   camera and box) and ANSWERS the rectangle the pass draws into. It is never handed the pass, so a layout
     *   cannot write pass state outside the one rectangle it is about - the chain states that rectangle itself
     *   (see PassChain::resize).
     */
    using OverlayPlacement = std::function<Viewport(int width, int height, double pixel_ratio)>;

    /** @brief Adds an overlay: a pass stated under @p role, plus the content object that lays itself out (see apply for
     *         the commit).
     *
     * @details
     * - An overlay is a VALUE, not a subclass: what draws it (a pass, stated under @p role - the same declaration
     *   addPass takes), what it IS (@p content, an Object - the half a pass cannot hold: a gizmo's framing camera and
     *   box, a readout's digits), and how it is laid out. A THIRD overlay is therefore a call to this method, not a
     *   field on this class.
     * - A DECLARATION, exactly like addPass: this states the pass and its overlay half, and ONE apply() commits the
     *   chain - so an overlay may read a name a pass declared AFTER it publishes, which an immediate registration
     *   could not (the name would not exist yet). The pass is reached afterwards by role (see pass).
     * - @p content is BORROWED, like every object a pass draws: whoever registers the overlay keeps it alive (a
     *   layout callback that reads the object captures it, which is how the recipe's two overlays stay alive). The
     *   chain owns the scenes it was given (addOwnedScene) and the targets it sizes (addTarget); it cannot own an
     *   arbitrary Object, because the intrusive count is a per-concrete-type mixin. Neither @p content nor a
     *   callback may be destroyed while `update()` / `resize()` is running for it (see the class note).
     * - @p layout runs from resize() with the surface size and the ratio and ANSWERS the rectangle the pass draws
     *   into; empty means the pass states its own rectangle and nothing has to be re-laid-out.
     * - A @p content that implements FrameUpdate becomes the overlay's per-frame worker (see update()); a host that
     *   wants another object to do that work states it with setOverlayUpdater.
     *
     * @param role    Role the overlay is asked for by - also the key pass()/overlayContent() look up (a role names one
     *                pass, see addPass).
     * @param content The overlay's content object, or null for an overlay with no content half.
     * @param desc    Declaration of the pass that draws it.
     * @param layout  Lays the overlay out for a surface size (see OverlayPlacement).
     * @return true when the overlay is now a row of this chain (see addPass for the two refusals).
     */
    bool addOverlay(const String& role, rptr<Object> content, const PassDesc& desc, OverlayPlacement layout = {});

    /** @brief Names the object that does an overlay's per-frame work, instead of taking it from the content.
     *
     * @details
     * - THREAD [CONTENT THREAD]: states the overlay worker on the content thread; a later update() invokes it as a BORROWED CALLBACK on that same thread.
     * - WHO DOES THE PER-FRAME WORK IS A STATEMENT, NOT ONLY A CAST. addOverlay takes the worker from the content
     *   when the content implements FrameUpdate; a host whose CONTROLLER refills content it does not own states that
     *   controller here, so the controller does not have to subclass the scene and inherit the hook.
     * - THE LAST STATEMENT WINS: this replaces whatever addOverlay discovered, and a later call replaces this one.
     *   nullptr therefore makes the overlay static - even when its content implements FrameUpdate.
     * - The worker is called by update() in the row order, once per frame, with the same FrameContext every other
     *   overlay of that call gets (see FrameUpdate).
     *
     * @warning The pointer is BORROWED: whoever states it keeps the worker alive for as long as the overlay is
     *          registered - the chain does not own it, exactly as it does not own the content. A destroyed controller
     *          leaves a dangling worker behind, and the chain cannot detect that.
     *
     * @param role    Role the overlay was stated under (see addOverlay).
     * @param updater The object that does the overlay's per-frame work, or null to make the overlay static.
     * @return true when this chain HAS that row (its worker is now @p updater); false when it has none.
     */
    bool setOverlayUpdater(const String& role, rptr<FrameUpdate> updater);

    /** @brief Does the per-frame work of this chain's overlays, in registration order.
     *
     * @details
     * - THREAD [CONTENT THREAD]: runs each overlay worker as a BORROWED CALLBACK on the content thread with no engine lock held; a worker may restate rows
     *   for the next commit.
     * - Each overlay's WORKER does the work (see FrameUpdate): its content when that implements FrameUpdate, or the
     *   object setOverlayUpdater named. A gizmo mirrors its source camera, a readout repaints its digits, and what
     *   they publish is what the next frame draws. The chain only says WHEN (once, before the frame) and in what
     *   ORDER (the order the overlays were registered).
     * - `SceneView::update()` forwards to this, and `SurfaceWindow::renderFrame` calls the view's update once per
     *   frame before publishing and building the frame - so a host on the standard path writes nothing. A host
     *   driving the engine from its own loop calls this (or the view's) before RenderEngine::frame().
     * - An overlay with no worker (a static content, or `nullptr` stated) is skipped: an overlay may be a logo, and
     *   "nothing to update" is not a defect to report.
     *
     * @param context This frame's context (see FrameContext); the SAME value reaches every overlay of this call.
     */
    void update(const FrameContext& context);

    /** @brief Gets a pass of this chain by the role it was added under.
     *
     * @details
     * - ONE LOOKUP for every role-keyed reader (an overlay's pass, the background's, a recipe's main pass): the role
     *   is bookkeeping of this chain's, the row itself is the engine's.
     *
     * @param role Role the pass was added under.
     * @return The pass, or an empty handle when this chain has no row under that role.
     */
    sptr<RenderPass> passByRole(const String& role) const noexcept;

    /** @brief Gets an overlay's CONTENT object (see addOverlay).
     *
     * @details
     * - Non-owning and untyped: a caller that registered it casts it (`obj_cast<AxisGizmo>`), which is why the
     *   recipe's roles come with their own typed accessors on the recipe (see BuiltinPipeline).
     * - The content object is NOT the pass' content (`PassDesc::content`, the scene the pass draws): a gizmo's content
     *   object holds the camera and the box, and the scene it draws is one field of it.
     *
     * @param role Role the overlay was stated under.
     * @return The content object, or null when this chain has no row under that role (or that row states no content
     *         half, which is what addPass alone leaves).
     */
    rptr<Object> overlayContent(const String& role) const noexcept;

    /**
     * @brief Shows or hides ONE pass of this chain by role (a switch, never a rebuild).
     *
     * @details
     * - THREAD [CONTENT THREAD]: a declaration diff committed as a pass-table change: waits for the frame interval (PlanWait::Wait) and refuses from the
     *   frame thread.
     * - THE SWITCH IS FOR A LEAF PASS: one whose output no other pass reads - a HUD overlay (a gizmo, a readout), a
     *   background. A STRUCTURAL pass (a shadow map, a G-buffer, a lighting result, the picture) is never switched:
     *   it is a declared input of a pass that still runs, and turning it off would leave that consumer bound to a
     *   producer that no longer draws. Which passes are structural is the RECIPE's answer, stated as a request value
     *   (see BuiltinPipelineDesc), not by this call (`G1` / `G10`).
     * - A row's EXISTENCE is the decision of whoever stated it (addPass / addOverlay); this is the runtime switch over
     *   that row - the pass' enabled flag, the one state a reader sees (see isPassEnabled).
     * - A role this chain has no row for answers `NotStated` and says so once per episode: a switch that silently
     *   did nothing would leave a host believing the overlay was just hidden.
     *
     * @param role Role the pass is asked for by (see addPass / addOverlay).
     * @param on   True to draw it, false to skip it.
     * @return What the commit did (see ChainOutcome); `NotStated` when this chain has no row for @p role.
     */
    [[nodiscard]] ChainOutcome setPassEnabled(const String& role, bool on);

    /** @brief Gets whether the pass a role names is currently enabled (see setPassEnabled).
     *
     * @param role Role the pass is asked for by.
     * @return true when this chain has that row and its pass is enabled.
     */
    bool isPassEnabled(const String& role) const noexcept;

    /** @brief Resizes the named targets and re-anchors the overlays for a new surface size.
     *
     * @details
     * - THREAD [CONTENT THREAD]: runs overlay layout callbacks as BORROWED CALLBACKs on the content thread, then commits the restated rows as a pass-table
     *   change (PlanWait::Wait; refused from the frame thread).
     * - Creator-maintained sizing: the host calls this on surface changes (e.g. from a SceneView::addSurfaceResizeHandler
     *   step) so every off-screen target this chain registered tracks the window (the backend rebuilds the
     *   attachments on the next frame) and an overlay stays pinned to its corner.
     * - The overlays own their box (the object computes it from the surface size and the area origin it was pointed
     *   at); the BOX the pass states is restated here, which is the one place an overlay is laid out for a new
     *   surface size.
     * - ONE call carries the surface size AND the ratio, because this handle's consumers read the same number in two
     *   different spaces: the targets are sized in DEVICE pixels, while the HUD passes are laid out on the LOGICAL
     *   surface the host has - they apply the ratio themselves (see AxisGizmo::onSurfaceResized).
     * - The host owns the surface, so it is the only party that knows the ratio. Handing both consumers the same
     *   number is what this used to do, and it laid a gizmo out on the device size (twice its box on a high-DPI
     *   display) until the host undid it with a second call.
     * - ONE COMMIT, AND A REFUSAL STATES NOTHING: every overlay's rectangle is restated as ONE plan (the protocol
     *   restate() and apply() take), so a surface change is one pass-table change instead of one per overlay - and a
     *   refused one leaves the rows stating the rectangles the engine holds, never a layout a later, unrelated
     *   apply() would publish.
     *
     * @param width       New surface width in LOGICAL pixels (<= 0 is ignored), as reported to SceneView::resize.
     * @param height      New surface height in LOGICAL pixels (<= 0 is ignored).
     * @param pixel_ratio Device pixel ratio of that surface (<= 0 is treated as 1).
     * @return What the layout commit did (see PlanResult): `Applied` when the size was ignored or no row needed
     *         restating, otherwise the plan's own `Applied` / `Invalid` + problems / `Refused` + refusal. A refusal
     *         leaves the rows and named targets unchanged.
     */
    PlanResult resize(int width, int height, double pixel_ratio);

    /** @brief Gets the mode this chain's picture is currently drawn with.
     *
     * @return The current mode (Lit until one is set - a fresh chain is the full shading).
     */
    ShadingMode shadingMode() const noexcept;

    /**
     * @brief Gets the style this chain's picture currently states (see PictureStyle, restyle).
     *
     * @details
     * - THE LIVE ANSWER: the mode is the chain's remembered statement (`shadingMode`), the background is the picture
     *   pass' attachment-0 clear colour (`RenderPass::clearColor`), and the backface-culling switch is read off the
     *   declared `state.cullMode` of the picture's geometry passes (`CullMode::Back` on each - the picture pass when
     *   it draws geometry, otherwise the chain's `PassStage::Geometry` Scene passes). The cull half is not
     *   remembered, so a host chain's picture reads correctly and a rebuild starts from nothing.
     * - A chain with no geometry pass answers `cull_backfaces = false` (nothing rasterises geometry, so there is
     *   nothing to cull).
     * - The style verbs are `setShadingMode` / `restyle`; this is the ASK a viewer diffs its style against.
     *
     * @return The picture's current style.
     */
    PictureStyle style() const;

    /** @brief Sets what the picture MEANS on a LIVE chain (see ShadingMode).
     *
     * @details
     * - THREAD [CONTENT THREAD]: a picture-style change committed as a pass-table change: waits for the frame interval (PlanWait::Wait) and refuses from
     *   the frame thread.
     * - The PICTURE pass' program override (and, for Wireframe, its rasterisation mode) - a pass property, so a mode
     *   this chain can express costs one override and NOT a rebuild: the next frame draws differently with nothing
     *   re-registered. The background colour and the cull switch are left as they are.
     * - A MODE IS A PER-GEOMETRY PROGRAM, so the picture pass has to walk geometry to mean anything: a full-screen
     *   picture (a deferred lighting pass, or a copy of a baked picture the host did not point setPicturePass at)
     *   has none to shade, and the call answers `CannotExpress` without changing anything. Such a picture states its
     *   mode when it is assembled instead.
     * - The refusal is reported once per episode, because a host that ignored it would be looking at a picture that
     *   did not change and would call that "switched".
     *
     * @param mode Mode to draw with.
     * @return What the commit did (see ChainOutcome); `CannotExpress` when the picture pass cannot mean @p mode
     *         (nothing changed).
     */
    [[nodiscard]] ChainOutcome setShadingMode(ShadingMode mode);

    /**
     * @brief Answers whether this chain can express @p mode, WITHOUT changing anything.
     *
     * @details
     * - THE ASK `setShadingMode` ANSWERS BY WRITING (`G4`): a ribbon that has to grey a button and a viewer that must
     *   refuse a recipe before it replaces a picture both need the question without the change - and asking by writing
     *   also reports the refusal, which a greyed button must not do (the defect `D12` names).
     * - THE RULE IS THE ONE `setShadingMode` ENFORCES (one predicate, two doors): `Lit` is the absent override and a
     *   full-screen picture can still carry it, while any other mode needs a picture pass that walks geometry.
     *
     * @param mode Mode to test.
     * @return true when `setShadingMode(mode)` would be accepted right now.
     */
    bool canExpress(ShadingMode mode) const;

    /**
     * @brief States the picture's style (mode and backface-culling switch) and several of this chain's rows in ONE
     *        plan: a whole style, atomically.
     *
     * @details
     * - THREAD [CONTENT THREAD]: a picture-style/row change committed as a pass-table change: waits for the frame interval (PlanWait::Wait) and refuses
     *   from the frame thread.
     * - THE STYLE IS THIS CHAIN'S VOCABULARY, NOT THE CALLER'S (`G1`): which override a mode is, where the
     *   backface-culling switch lands and how the background colour maps to the picture pass' attachment policy all
     *   belong to the chain, so the caller names the style (PictureStyle) and the rows it also wants stated rather
     *   than spelling pass rows itself. A full-screen picture has no mode override to state (its declaration is left
     *   unchanged), so the cull switch alone still states cleanly on e.g. a deferred picture's geometry passes.
     * - ONE COMMIT FOR A WHOLE STYLE (`G4` / `G10`): `setShadingMode` plus one `setPassEnabled` per overlay applies
     *   this chain's plan once per field, and a refusal between two of them leaves the picture half stated. This is
     *   the one commit those fields belong to, and a refusal then changes nothing at all.
     * - THE CULL SWITCH IS THE PICTURE'S GEOMETRY STATE (`PassRenderState::cullMode`): it lands on the pass(es) that
     *   rasterise the viewed content's geometry - the picture pass itself when it draws geometry (`DrawKind::Scene`,
     *   the forward picture), otherwise the chain's `PassStage::Geometry` Scene passes (the deferred G-buffer behind a
     *   full-screen picture). A depth / shadow pass, the background and the overlays keep the content's cull state,
     *   and a full-screen pass never carries a cull override (`Plan` refuses it: its one generated triangle has no
     *   authored face). While on the override beats content-authored culling (a `StateNode` and the material's
     *   `double_sided`) - the viewport's backface-culling switch; while off the targets state NO cull override and
     *   the content's own word applies.
     * - @p rows states the OTHER rows - an overlay's enabled flag above all. A row naming a pass the style already
     *   states does not get to contradict it: the style IS the statement about that pass.
     * - Refused exactly as setShadingMode is, once per episode, and nothing is stated when it is (`G4`). If
     *   @p rows names one pass twice, the LAST row for that name is the statement for both the committed plan and the
     *   chain's row table.
     *
     * @param style What the picture is to mean (see PictureStyle): the shading mode, whether the picture's geometry
     *              passes cull BACK faces (true states `CullMode::Back` on them, false resets their cull override to
     *              the content's own word), and the linear colour the picture pass clears its background to.
     * @param rows  The other declarations to state, each replacing the row of the same name (empty: the style
     *              alone).
     * @return What the commit did (see ChainOutcome); `CannotExpress` when the picture pass cannot mean
     *         `style.mode`, `NotStated` when a row is not this chain's.
     */
    [[nodiscard]] ChainOutcome restyle(const PictureStyle& style, std::span<const PassDesc> rows = {});

  private:
    friend class SceneView; // reads scope_ to release the view-owned rows when a chain of another scope replaces it

    /**
     * @brief ONE ROW of this chain's shape: the declaration it hands over, the role it is asked for by, and the
     *        overlay half when it has one.
     *
     * @details
     * - The row is the chain's OWN bookkeeping: the node a row becomes is the engine's, found by `declaration.name`
     *   through the registry (a plan identifies a pass by name). Declarations, roles and overlays used to be three
     *   vectors keyed by the same thing, so "what does this chain have" had three answers that no call kept equal.
     * - The overlay half is optional per field: a pass stated by addPass has none, and `content` may be null even for
     *   an overlay (a HUD pass with no object behind it).
     */
    struct StatedPass {
        PassDesc             declaration;        ///< What apply() hands over; `declaration.name` is the row's identity.
        String               role;               ///< What passByRole(role) finds it by; empty for a pass nothing asks for.
        rptr<Object>      content{ nullptr }; ///< The overlay's content object, BORROWED (see addOverlay).
        rptr<FrameUpdate> worker{ nullptr };  ///< The overlay's per-frame worker, BORROWED (see update).
        OverlayPlacement     layout;             ///< Lays the overlay out on a surface change (empty: it does not).
    };

    /** @brief One named target (see addTarget). */
    struct NamedTarget {
        String                      name;
        sptr<RenderTarget> target;
    };

    /** @brief Finds this chain's row stated under @p name (null when it states none). */
    StatedPass*       rowForName(const String& name) noexcept;
    const StatedPass* rowForName(const String& name) const noexcept;
    /** @brief Finds this chain's row asked for by @p role (null when no row carries it). */
    StatedPass*       rowForRole(const String& role) noexcept;
    const StatedPass* rowForRole(const String& role) const noexcept;
    /** @brief Reports that @p role names no row of this chain, once per episode (see setPassEnabled). */
    void reportUnknownRole(const String& role);

    /**
     * @brief The one implementation of the style verbs (see restyle): an unset field leaves that part of the picture
     *        style as it is (`setShadingMode` states the mode alone).
     *
     * @param mode           What the picture is to mean.
     * @param cull_backfaces The backface-culling switch, or `std::nullopt` to leave the cull state alone.
     * @param background     The picture pass' clear colour, or `std::nullopt` to leave the background alone.
     * @param rows           The other declarations to state.
     * @return What the commit did (see ChainOutcome).
     */
    ChainOutcome restylePicture(ShadingMode mode, std::optional<bool> cull_backfaces, std::optional<Colorf> background,
                                std::span<const PassDesc> rows);

    /**
     * @brief The passes the backface-culling switch lands on, resolved from this chain (see restyle).
     *
     * @details
     * - THE PASSES THAT RASTERISE THE VIEWED CONTENT'S GEOMETRY: the picture pass when its kind is `DrawKind::Scene`
     *   (the forward picture), otherwise this chain's own `PassStage::Geometry` Scene passes (the deferred G-buffer
     *   behind the full-screen lighting pass).
     * - A full-screen picture pass is never a target: it draws one generated triangle with no authored face, and
     *   `Plan` refuses a cull override on one. Nothing else is a target either - a depth / shadow pass, the
     *   background and the overlays keep the content's cull state.
     * - ONE ANSWER FOR BOTH READERS (`G1`): `style()` asks whether every target declares `CullMode::Back` and
     *   `restylePicture()` states the switch on them, so the two can never disagree about which passes carry it. A
     *   row whose pass does not resolve is left out instead of becoming a target with no node behind it.
     *
     * @return The target passes; empty when the chain has no geometry pass (or the engine is gone).
     */
    std::vector<sptr<RenderPass>> cullTargets() const;

    /**
     * @brief Hands this chain's shape to the engine, with the given rows replaced by candidate declarations.
     *
     * @details
     * - ONE COMMIT, THREE CALLERS (`G1`): `apply()` states the rows as they stand, `restate()` states one or more
     *   candidates, and `restyle()` states the style's rows (the picture row and the cull targets') plus the caller's
     *   - so the plan a live edit is validated against is the shape that would exist, and the rows are written
     *   AFTERWARDS, only when the engine took it.
     * - Every candidate names an existing row (checked before the plan is built); an empty set is `apply()`'s shape.
     *
     * @param replacements The candidate declarations, each replacing the row of the same name.
     * @return What the commit did (see ChainOutcome); every refusal is also reported here.
     */
    ChainOutcome commit(std::span<const PassDesc> replacements);

    /** @brief Builds the chain plan with @p replacements applied, commits it and writes the rows on success.
     *
     * @details
     * - The shared engine-facing half of every chain edit: builds the whole shape from this chain's rows with the
     *   named candidates replacing their rows, calls `PassRegistry::applyPlan(..., PlanScope::Replace, PlanWait::Wait)`,
     *   and writes the rows only when the plan applied. The caller has already established that every replacement
     *   names a row of this chain (see commit()); layout uses this directly because its candidates are built from
     *   this chain's own rows.
     *
     * @param replacements The candidate declarations, each replacing the row of the same name.
     * @return The plan result, with the problems or refusal the engine answered.
     */
    PlanResult commitShape(std::span<const PassDesc> replacements);

    // The engine the passes were registered on, held strongly (see the class
    // comment). Declared with a forward declaration and destroyed by the
    // out-of-line destructor, so this header does not pull RenderEngine.hpp in.
    // The two narrow contracts this chain depends on (see the class note). Both carry a lease, so the engine may
    // die first and the chain answers "gone" instead of reaching into freed memory.
    PassRegistry     registry_;
    DiagnosticsHandle diagnostics_;
    /// This chain's own rows, in declaration order: the ONE shape `apply()` hands over (see StatedPass). Every pass
    /// the chain registered also lives in the engine's pass table under `scope_` (see RenderEngine::applyPlan),
    /// so "a pass the chain registered is a pass the chain unregisters" needs no second list here (see the destructor).
    std::vector<StatedPass> rows_;
    /// The targets this chain owns and sizes (see addTarget). Names are the chain's own vocabulary; a recipe's names
    /// are the recipe's constants.
    std::vector<NamedTarget> named_targets_;
    /// The scenes this chain owns and publishes (see addOwnedScene), in registration order.
    std::vector<sptr<Scene>> owned_scenes_;
    /// The scope the rows belong to (see the constructor): a fresh token unless the host named one.
    PassScope scope_{};
    /// Whether this chain owns its scope (the default): only then does its destructor take the rows back.
    bool scope_owned_{ true };
    /// The pass that presents the picture, by name (resolved on read: a plan identifies a pass by name).
    String window_name_;
    /// The pass that turns geometry into the picture, by name; empty means the window pass (see picturePass).
    String picture_name_;
    // The mode its picture means: what a rebuild of a recipe would start from and what setShadingMode reports.
    ShadingMode mode_{ ShadingMode::Lit };
    // "This chain's picture cannot express that mode" is one condition, not a per-call event, and so is "this chain
    // has no row under that role".
    ReportOnce mode_refused_;
    ReportOnce role_refused_;
};

VN_GRAPHICS_NS_END
