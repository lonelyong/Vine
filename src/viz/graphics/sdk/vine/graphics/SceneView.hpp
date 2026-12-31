#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <functional>
#include <memory>

#include <vine/Ptr.hpp>
#include <vine/windowing/windowing_global.hpp>

#include "CameraSnapshot.hpp"
#include "FrameContext.hpp"
#include "InputRouter.hpp"
#include "ResizeParticipant.hpp"
#include "PassChain.hpp"
#include "ReportOnce.hpp"
#include "Tool.hpp"

VN_WINDOWING_NS_BEGIN
struct KeyEvent;
struct MouseEvent;
struct ScrollEvent;
VN_WINDOWING_NS_END

VN_GRAPHICS_NS_BEGIN

class Camera;
class CameraManipulator;
class RenderEngine;
class RenderPass;
class RenderArea;
class Scene;
class ViewNavigationChrome;

/**
 * @brief What one SceneView::setScene answered: the view names the requested scene, or it kept the previous one
 *        because its chain could not be re-bound.
 *
 * @details
 * - TWO MUTUALLY EXCLUSIVE ANSWERS (`G4`): #Status::Bound means the view and its chain name the same scene;
 *   #Status::NotBound means the chain refused the re-bind, so the view did NOT change - calling setScene again with
 *   the same scene retries it.
 * - THE NEGATIVE CARRIES THE CHAIN'S OWN ANSWER: `chain` is the rebind's `ChainOutcome`, so a caller tells a
 *   #PlanRefusal::Busy (the frame's own code asked - a hook or a diagnostic sink inside it; the rebind otherwise
 *   waits for the frame in flight) from an invalid chain shape (repair it) instead of parsing a diagnostic - the two
 *   ask for different moves (`G4`).
 * - THE VIEW NEVER NAMES A SCENE ITS CHAIN DOES NOT DRAW (`G1`): the scene is committed only after the chain took
 *   it, so `scene()` and `PassChain::draws(scene())` cannot disagree after a refused call.
 */
struct VN_GRAPHICS_API SceneBindOutcome {
    /**
     * @brief The answer (see the struct's own note for what each one means).
     */
    enum class Status : std::uint8_t
    {
        Bound,    // The view and its chain now name the requested scene.
        NotBound, // The chain kept the view on its previous scene; see `chain` for why.
    };

    /**
     * @brief Builds one explicit answer (there is no default-constructed answer).
     *
     * @param answer       Whether the view took the scene.
     * @param chain_answer The chain's answer carried when @p answer is NotBound (Applied otherwise).
     */
    SceneBindOutcome(Status answer, ChainOutcome chain_answer = ChainOutcome{ ChainOutcome::Status::Applied }) noexcept
      : status(answer)
      , chain(std::move(chain_answer))
    {}

    Status status; ///< Which answer this is.
    /// The rebind's answer when #status is #Status::NotBound (Busy = asked from inside the frame, Invalid = repair the chain); Applied otherwise.
    ChainOutcome chain{ ChainOutcome::Status::Applied };

    /**
     * @brief Gets whether the view now names the requested scene.
     *
     * @return true when @ref status is #Status::Bound.
     */
    bool bound() const noexcept
    {
        return status == Status::Bound;
    }
};

/**
 * @brief Host-agnostic interactive primary view: camera + content + navigation.
 *
 * @details
 * - The view owns WHAT is drawn (a Camera and a content Scene) and WHERE (the whole area it presents - see
 *   RenderArea); WHICH passes draw it is a PassChain it ADOPTS (setChain), built by BuiltinPipeline::build -
 *   so a shading mode or overlay change is a call on the chain (PassChain::setShadingMode /
 *   PassChain::setPassEnabled), never a view rebuild, and a view with no chain draws nothing.
 * - It borrows an engine (setEngine) rather than being one: the engine stays content- and camera-agnostic, while
 *   the view owns the primary view state - camera, content, manipulator, and the projection aspect kept in step
 *   with the surface.
 * - Navigation: a CameraManipulator (default: an orbit one bound to this view's camera and scene, created lazily)
 *   receives the window input the host pushes (pushEvent) - after the view's attached navigation chrome
 *   (`ViewNavigationChrome`, see setNavigationChrome) inside its own area and then the active interaction tool
 *   (`Tool`, see activateTool) have been offered it; with neither every event is the manipulator's, as it always was.
 *   The view owns the one chrome attachment and binds its `ViewNavigation` surface; the input router receives only
 *   the transient `ViewInputRegion` candidate and keeps no registration.
 * - The public surface is grouped by role, in this order: CAMERA AND CONTENT, NAVIGATION, GEOMETRY, INPUT, then
 *   PRESENTATION.
 * - Several views may share one engine, but each area draws ONE of them (one area, one picture). A host wanting
 *   several pictures at once owns the layout that produces them - its own passes with their own sub-viewports
 *   (PassDesc::viewport) and clear policy; the engine never manages layout.
 * - THREAD [CONTENT THREAD] (default): the view, its camera/scene/manipulator/input router and its adopted chain are
 *   content-thread state. Calls that adopt a chain or restate its layout (`setScene`, `setChain`, `resize`) may wait
 *   for the frame interval through the chain commit (`PlanWait::Wait`) and refuse from the frame thread; overlays
 *   and resize steps are `BORROWED CALLBACK`s invoked on the calling content thread.
 *
 * @note
 * - Whether a pass presents the surface is the SURFACE's declaration (RenderArea::present), never a guess: a
 *   view is not suppressed because some pass elsewhere happens to carry its camera.
 * - setSurface and applySurfaceGeometry are NOT host API - a presentation drives them, and a host calling one by
 *   hand would make the surface believe in a view nobody declared.
 */
class VN_GRAPHICS_API SceneView {
    friend class RenderArea; // binds this view to the area it presents, and hands its size back on unbind

  public:
    /** @brief Constructs a view with a default camera and an empty content scene.
     *
     * The view borrows no engine until setEngine(), and draws nothing until a chain is adopted (setChain).
     */
    SceneView();

    /** @brief Destroys the view: the adopted pipeline is dropped (its destructor unregisters its passes) and the
     * surface stops naming it. The bound engine must outlive the view.
     */
    ~SceneView();

  public:
    /** @brief Gets the view camera.
     *
     * @details
     * - The reference shares ownership with the view, so it can be bound explicitly to engine passes
     *   (a plan states it as `PassDesc::camera`).
     *
     * @return The camera (never null).
     */
    sptr<Camera> camera() const;

    /** @brief Gets the content scene drawn by this view.
     *
     * @details
     * - The reference shares ownership with the view, so it can be bound explicitly to engine passes
     *   (a plan states it as `PassDesc::content`).
     *
     * @return The content scene (never null; an empty scene draws nothing).
     */
    sptr<Scene> scene() const;

    /** @brief Sets the content scene drawn by this view (the view keeps a reference).
     *
     * @details
     * - THREAD [CONTENT THREAD]: the chain rebind is a pass-table change: its commit waits for the frame interval (PlanWait::Wait) and is refused from the
     *   frame thread; a refused or invalid rebind leaves the view on its previous scene.
     * - THE VIEW AND ITS CHAIN CHANGE TOGETHER: when an adopted chain draws the previous scene, it is re-bound
     *   FIRST, and the view commits the new scene only when the chain took it - a refused re-bind leaves the view
     *   naming the previous scene (see SceneBindOutcome::chain for why), so a retry with the same scene reaches the
     *   chain instead of being a no-op.
     * - THE REBIND WAITS FOR THE FRAME IN FLIGHT (PassChain's commits do, PlanWait::Wait): a heavy frame cannot drop
     *   a scene swap asked from the host. Only a call from the frame's own thread (a hook or a diagnostic sink) is
     *   refused, because there is no wait that could end.
     *
     * @param scene Content scene, or null to clear to a fresh empty scene (`scene()` still answers non-null, and a
     *              later setScene re-binds the chain from that empty scene).
     * @return What the call did (see SceneBindOutcome); `NotBound` means the chain refused the rebind (see
     *         SceneBindOutcome::chain) and nothing changed.
     */
    [[nodiscard]] SceneBindOutcome setScene(sptr<Scene> scene);

    /**
     * @brief Does the per-frame work of what this view adopted: its chain's overlays (see FrameUpdate).
     *
     * @details
     * - THREAD [CONTENT THREAD]: updates the adopted chain's overlays on the calling content thread; each overlay worker is a BORROWED CALLBACK invoked
     *   with no engine lock held.
     * - THE PER-FRAME VERB BEFORE THE FRAME: an overlay (the axis gizmo, the FPS readout) updates its own content
     *   here, and the publication it posts is what the next frame draws. Call it before `publishContent()` and
     *   before the frame that should show the result.
     * - `SurfaceWindow::renderFrame` already does this once per frame; a host driving the engine from its own loop
     *   calls this (or `PassChain::update()` for a chain it drives directly) itself, handing it
     *   `RenderEngine::frameContext()`. Skipping it means the overlays do not update that frame - nothing
     *   updates them behind the host's back.
     *
     * @param context This frame's context (see FrameContext); forwarded unchanged to every overlay.
     */
    void update(const FrameContext& context);

    /**
     * @brief Publishes the content this view draws: its scene, and the extra scene its chain owns.
     *
     * @details
     * - THREAD [CONTENT THREAD]: publishes the view's scene and its chain-owned scenes on the content thread; frames take the publication that stood at
     *   build time.
     * - THE HOST'S PER-FRAME VERB (see Scene::publish): publishing is the content writer's act, and a frame draws the
     *   publication that stood when it was built - so a host that publishes before driving a frame always draws its
     *   own content, and an edit landing while a frame is answered never changes that frame's picture.
     * - It is cheap when nothing moved (`Unchanged`) and posts nothing inside an edit batch, so calling it every frame
     *   is the ordinary shape. A host that owns OTHER scenes (a custom chain's content, an overlay of its own)
     *   publishes those itself: this call covers exactly what the view owns.
     * - A host that anchors frames otherwise - `SurfaceWindow::renderFrame` - already does this once per frame; call
     *   it yourself only when you drive the engine from your own loop.
     */
    void publishContent();

  public:
    /** @brief Gets the camera manipulator driving this view's camera.
     *
     * @details
     * - A default orbit manipulator is created on first access when none was set (setManipulator); creation is
     *   lazy so it snapshots its home view from the camera's final placement.
     *
     * @return The manipulator (never null).
     */
    rptr<CameraManipulator> manipulator();

    /** @brief Sets the camera manipulator driving this view's camera.
     *
     * @param manipulator Manipulator bound to this view's camera; the view keeps a reference.
     */
    void setManipulator(sptr<CameraManipulator> manipulator);

    /** @brief Tells this view which picture the user is LOOKING AT, so pointer queries aim with that camera.
     *
     * @details
     * - THREAD [CONTENT THREAD]: feeds the answered frame's camera snapshot into the content-thread pointer-query state.
     * - The view is where input becomes a question about content, and the camera may have moved since the frame on
     *   screen was answered (design graphics-threading.md N17). The host feeds the frame's own value here
     *   (`RenderEngine::presentedCamera()`), and it reaches the manipulator this view drives - including one set
     *   later, and including the lazy default.
     * - An empty snapshot (`present == false`) means "no picture": the manipulator goes back to the live camera, which
     *   is right for a still picture, for inline mode, and for a view nothing presents.
     *
     * @param picture The camera snapshot of the answered frame the user can see, or an empty one to clear it.
     */
    void setPresentedCamera(const CameraSnapshot& picture);

    /**
     * @brief Gets the picture this view's pointer queries aim with (empty when they use the live camera).
     *
     * @return The picture this view's pointer queries aim with (empty when they use the live camera).
     */
    const CameraSnapshot& presentedCamera() const noexcept;

    /** @brief Fits the content scene into the view, leaving the camera's orientation untouched.
     *
     * @return true when a scene with valid bounds was fitted.
     */
    bool fitToScreen();

    /** @brief Restores the view captured as home by the manipulator. */
    void home();

    /**
     * @brief Attaches the view's navigation chrome (for example a ViewCube), or withdraws it with null.
     *
     * @details
     * - The view is the owner of the attachment: it binds a borrowed `ViewNavigation` that forwards `orientTo()` to
     *   the current manipulator (so replacing the manipulator after attachment still reaches the new one), offers
     *   the chrome's `ViewInputRegion` half to the input router as the transient candidate of each pointer event,
     *   and detaches it on withdrawal. `InputRouter` holds no registration, context or navigation semantics.
     * - Withdrawing calls `InputRouter::withdrawRegion()` first - cancelling a running region gesture (`Deactivated`)
     *   and clearing hover while the navigation surface is still valid - and then `ViewNavigationChrome::onDetach()`.
     *   The chrome is BORROWED: the owner withdraws it before either the chrome or the view is destroyed. Replacing
     *   the adopted chain also withdraws it (navigation chrome belongs to the picture that declared its overlay); a
     *   composer that rebuilds a chain re-attaches its chrome after `setChain()`.
     *
     * @param chrome Navigation chrome to attach, or null to withdraw the current one.
     */
    void setNavigationChrome(rptr<ViewNavigationChrome> chrome);

    /**
     * @brief Gets the attached navigation chrome, or null.
     *
     * @return The borrowed navigation chrome, or null.
     */
    rptr<ViewNavigationChrome> navigationChrome() const noexcept;

    /**
     * @brief Gets whether this view currently has navigation chrome attached.
     *
     * @return true when navigation chrome is attached.
     */
    bool hasNavigationChrome() const noexcept;

  public:
    /** @brief Refreshes this view's geometry for a new surface size and device pixel ratio.
     *
     * @details
     * - THREAD [CONTENT THREAD]: a presenting view forwards to RenderArea::resize; otherwise applies the geometry here. A chain relayout is a pass-table
     *   change and takes the frame interval wait (PlanWait::Wait).
     * - The size is the whole surface the host renders into: this view's area IS that surface (one area draws one
     *   picture - see RenderArea), so there is no second rectangle to state.
     * - What the one size becomes, in order: the camera aspect and the manipulator's resize, the adopted
     *   pipeline's own resize (its off-screen targets and HUD boxes - a view drawing through a built pipeline
     *   needs no resize step at all), then every callback registered with addSurfaceResizeHandler().
     * - A view that PRESENTS a surface forwards this to RenderArea::resize (the size of the thing the picture
     *   ends up in is the SURFACE's fact - recorded there and fanned out), so this entry is the one for a view
     *   that presents nothing; a view that presents later is sized at once from what the surface remembers.
     * - The verb and the default match RenderArea::resize on purpose: the SAME announcement, addressed to
     *   whichever of the two a host holds, and a call that omits the ratio keeps the one already in force.
     *
     * @param width        New surface width in logical pixels (<= 0 is ignored).
     * @param height       New surface height in logical pixels (<= 0 is ignored).
     * @param pixel_ratio  Device pixels per logical pixel (devicePixelRatio); <= 0 keeps the current one.
     * @return What the layout commit answered (see PlanResult): `Applied` when the view has no chain or the chain
     *         applied the layout; `Invalid` carries the plan problems and `Refused` the precondition; a refusal leaves
     *         the chain's geometry unchanged.
     */
    PlanResult resize(int width, int height, double pixel_ratio = 0.0);

    /** @brief Registers a creator-managed surface-resize step.
     *
     * @details
     * - THREAD [CONTENT THREAD]: registers a BORROWED CALLBACK on the content thread; it runs synchronously from a geometry event with no engine lock held
     *   and may edit the step list for the next event.
     * - The callback receives the new surface size on every surface change and updates whatever its creator owns
     *   (an off-screen target's size, a pass's viewport - restate the declaration with `viewport` set); this keeps each
     *   pipeline's resize policy with its creator (deferred chains at native / fractional resolution, fixed
     *   shadow maps doing nothing, corner-anchored previews re-anchoring) while the engine stays a pure
     *   scheduler.
     * - A step runs only while the view is ALIVE, and only from a geometry event (a resize, the adoption of a chain,
     *   presentation on a sized area). Destroying the view runs none: a view is destroyed inside its creator's own
     *   teardown, so a step that named that creator would be called against a half-destroyed object.
     * - The size is in the space the HOST reports (for the Qt host, the logical widget size - see RenderControl),
     *   but a pass viewport wants DEVICE pixels: scale by the ratio in the callback (see the ratio overload and
     *   PassChain::resize, which takes the ratio for exactly that reason; AxisGizmo / FpsOverlay lay out
     *   logically and apply the ratio themselves).
     *
     * @param handler Callback taking the new surface width and height the host reported.
     * @return The step's token for removeSurfaceResizeHandler(), or 0 when @p handler is empty.
     */
    ResizeParticipant::StepId addSurfaceResizeHandler(std::function<void(int width, int height)> handler);

    /** @brief Registers a creator-managed surface-resize step that also wants the device pixel ratio.
     *
     * @details
     * - THREAD [CONTENT THREAD]: registers a BORROWED CALLBACK on the content thread; it runs synchronously from a geometry event with no engine lock held
     *   and may edit the step list for the next event.
     * - Same as the two-argument overload plus the ratio: the consumer that needs it lays out in DEVICE pixels
     *   (`desc.viewport = Viewport{...}`, an off-screen target at native resolution), and multiplying here
     *   is what keeps a layer-1 host from reaching back into appfw for RenderControl::devicePixelRatio().
     * - The size is again the AREA's size (one area draws one picture), in the host's logical space.
     *
     * @param handler Callback taking the view's width, height and the host's pixel ratio.
     * @return The step's token for removeSurfaceResizeHandler(), or 0 when @p handler is empty.
     */
    ResizeParticipant::StepId addSurfaceResizeHandler(std::function<void(int width, int height, double pixel_ratio)> handler);

    /** @brief Removes one surface-resize step by the token addSurfaceResizeHandler returned.
     *
     * @param id Token returned by addSurfaceResizeHandler (0 is ignored).
     *
     * @details
     * - THREAD [CONTENT THREAD]: edits the content-thread step list; safe from inside a resize step because iteration runs a snapshot of the list it
     *   started with.
     *
     * @return true when a step was removed.
     */
    bool removeSurfaceResizeHandler(ResizeParticipant::StepId id) noexcept;

    /** @brief Removes all registered surface-resize steps.
     *
     * @details
     * - THREAD [CONTENT THREAD]: edits the content-thread step list; safe from inside a resize step because iteration
     *   runs a snapshot it started with.
     */
    void clearSurfaceResizeHandlers();

    /** @brief The surface width (logical px) this view derives its picture from.
     *
     * @details
     * - The SURFACE's while this view presents one, this view's own announcement otherwise (see resize): the
     *   size has one owner, and a presenting view asks it rather than holding a second copy that could drift.
     *
     * @return Surface width in logical pixels, 0 when nobody has sized anything yet.
     */
    int areaWidth() const noexcept;

    /**
     * @brief The surface height (logical px) this view derives its picture from (see areaWidth).
     *
     * @return The surface height (logical px) this view derives its picture from (see areaWidth).
     */
    int areaHeight() const noexcept;

    /**
     * @brief The device pixel ratio this view derives its picture from (see areaWidth).
     *
     * @return The device pixel ratio this view derives its picture from (see areaWidth).
     */
    double surfacePixelRatio() const noexcept;

  public:
    /** @brief Pushes a mouse event to this view's input router (navigation chrome, active tool, then manipulator).
     *
     * @param event Mouse event to forward.
     */
    void pushEvent(const vn::windowing::MouseEvent& event);

    /** @brief Pushes a scroll (wheel) event to this view's input router (active tool, then manipulator).
     *
     * @param event Scroll event to forward.
     */
    void pushEvent(const vn::windowing::ScrollEvent& event);

    /** @brief Pushes a keyboard event to this view's input router (active tool, then manipulator).
     *
     * @param event Key event to forward.
     */
    void pushEvent(const vn::windowing::KeyEvent& event);

    /** @brief Gets the router that turns window input into the navigation-chrome, active-tool and manipulator calls.
     *
     * @details
     * - The view keeps the router fed with its manipulator (including the default orbit one it creates lazily) and
     *   with the tool it activated; a host that routes input itself may drive it directly.
     *
     * @return The router (borrowed: the view owns it).
     */
    InputRouter& inputRouter() noexcept;

    /**
     * @brief Gets the router that turns window input into the navigation-chrome, active-tool and manipulator calls (const).
     *
     * @return The router that turns window input into the active tool's and the manipulator's calls.
     */
    const InputRouter& inputRouter() const noexcept;

    /** @brief Activates @p tool on this view's router, so a press it claims is its gesture (see Tool).
     *
     * @details
     * - ONE ACTIVATION PATH (`2.4`): the router holds the slot and calls the lifecycle; this view supplies the LIVE
     *   `ToolContext` the tool reads (its camera, scene, pixel extent and picker), so the tool, the router and the
     *   view cannot disagree about which picture is being addressed.
     * - Activating another tool ends the previous one first (`Replaced`, then `onDeactivate`), and activating the tool
     *   that is already active is a no-op - so an owner may call this on every content rebuild.
     * - A null @p tool deactivates whatever is active. The tool is BORROWED: it must outlive the activation, and the
     *   owner deactivates it before either dies (`N2`).
     *
     * @param tool Tool to activate (borrowed), or null to deactivate.
     * @return true when this view now holds the activation; false when @p tool is null (nothing is active afterwards).
     */
    bool activateTool(rptr<Tool> tool);

    /** @brief Deactivates the active tool, cancelling its running gesture first (`Deactivated`). */
    void deactivateTool();

    /**
     * @brief Gets the tool this view activated, or null (see 2.9: a view that only navigates has none).
     *
     * @return The tool this view activated, or null (see 2.9: a view that only navigates has none).
     */
    rptr<Tool> tool() const noexcept;

    /** @brief Ends a running gesture for a cause the event vocabulary cannot state (`C12`).
     *
     * @details
     * - The host states focus loss here, because there is no focus event in `vn::windowing`: a surface that lost the
     *   pointer would otherwise leave the tool waiting for a release that never arrives.
     * - It ends every drag: the active tool or region gesture (with @p reason) and any navigation drag (a synthetic
     *   release at the last pointer position), because a host that lost the pointer knows none of them.
     *
     * @param reason Why the gesture ended; `FocusLost` is the host's default.
     */
    void cancelGesture(Tool::CancelReason reason = Tool::CancelReason::FocusLost);

  public:
    /** @brief Binds the engine this view renders through (borrowed through a weak handle; null detaches).
     *
     * @details
     * - THREAD [CONTENT THREAD]: host/content-thread binding update; serialize it with frames and lifecycle verbs. The engine is observed weakly and the
     *   adopted chain is dropped with the old engine.
     * - BORROWED, AND THE BORROW KNOWS WHEN IT ENDS (see wptr): the engine is the owner's to keep alive,
     *   so this view never pins it. When the owner drops the engine the weak handle empties, engine() answers an empty
     *   handle, and every use here sees "no engine" instead of a pointer into freed memory.
     * - Re-binding replaces any previous engine, and the adopted pipeline is dropped with the old one (its
     *   passes live in the old engine's frame): adopt a pipeline built on the new engine to keep drawing.
     * - The engine stays content-free; this view binds its content to the passes it registers.
     *
     * @param engine Engine to borrow, or null to detach.
     */
    void setEngine(sptr<RenderEngine> engine);

    /** @brief Gets the bound engine, or an empty handle when unset (including when its owner has destroyed it). */
    sptr<RenderEngine> engine() const;

    /** @brief Gets the chain this view adopted (setChain), or nullptr - which means this view draws
     * nothing.
     *
     * @details
     * - The handle for inspection and micro-tuning: `presentingPass()` (what presents this view), `picturePass()`
     *   (the pass a shading mode overrides), `passByRole(role)` / `overlayContent(role)` (the recipe's roles are
     *   `BuiltinPipeline::kGizmoRole` / `kStatsRole` / `kViewCubeRole`; an overlay's pass state IS its visibility), `target(name)`
     *   (the recipe's targets are `BuiltinPipeline::kGBufferTarget` / `kCompositeTarget`), `setShadingMode()`.
     * - The view shares ownership of it, so it stays alive while the view draws through it; letting it go is
     *   what removes its passes from the frame.
     *
     * @return The adopted chain (shared with this view), or an empty handle when this view has none.
     */
    sptr<PassChain> chain() const;

    /** @brief Gets the scope this view's pass rows belong to (see BuiltinPipeline::build).
     *
     * @details
     * - A rebuild hands this scope to the builder so the replacement updates the view's rows in place; a chain built
     *   with it does not clear them itself, because the view owns the scope and clears it when the chain is dropped.
     *
     * @return The view's valid pass scope.
     */
    PassScope passScope() const noexcept;

    /** @brief Adopts @p pipeline as what draws this view (build one with BuiltinPipeline::build).
     *
     * @details
     * - THREAD [CONTENT THREAD]: adopts/replaces the chain and lays geometry out on the content thread; the relayout commit may wait for the frame interval
     *   (PlanWait::Wait).
     * - THE one step connecting a view to a drawing: the view brings what a chain cannot know (its camera and
     *   content are the builder's inputs; the area's size and this view's layout steps are applied here), and
     *   the chain brings what a view must not own (which passes exist, the shading mode, the overlays).
     * - Adopting replaces any previous chain; null drops the current one, which takes the view out of the
     *   frame (the chain unregisters its passes when its last handle goes away). A presenting view keeps
     *   being one across a change: the area resolves the view's pass afresh, so a REBUILT chain (a recipe
     *   change) is followed without re-declaring anything.
     * - The view is drawn where its area is - the whole of it. It is the CALLER's business to have built a
     *   chain for this view: one built for another camera draws that camera's picture into this view's area
     *   (the engine reports the shape mismatch when the two disagree).
     * - Replacing the chain withdraws any attached navigation chrome (`setNavigationChrome(nullptr)`), because that
     *   chrome belongs to the picture that declared its overlay; a composer that rebuilds a chain re-attaches its
     *   chrome after adopting the new one.
     *
     * @param pipeline Pipeline that draws this view; null drops the current one.
     * @return What laying the chain out answered (see PlanResult); a refused layout still adopted the chain handle
     *         (call `resize` or restate the declarations to try again) and leaves the engine's rows unchanged.
     */
    PlanResult setChain(sptr<PassChain> pipeline);

    /** @brief Gets whether this view presents a surface (RenderArea::present bound it to one).
     *
     * @details
     * - The question a host with its own surface and view asks: the surface feeds every view that presents it
     *   (RenderArea::resize), so a presenting view needs nothing else - a view that is not one of its
     *   presentations is the only one left to feed by hand.
     *
     * @return true when this view presents a surface.
     */
    bool hasSurface() const noexcept;

  private:
    /** @brief Binds this view to the surface it presents, or unbinds it (RenderArea::present / dismiss).
     *
     * @details
     * - Not host API: the door is RenderArea::present, and this pointer is what that table uses to find this
     *   view's window pass again - a host setting it by hand would make the surface believe in a presentation
     *   nobody declared.
     * - The pair is bound both ways (the surface names the view, the view names the surface) and both borrowed:
     *   either one going away unbinds both.
     *
     * @param surface Surface this view presents (borrowed), or null when it presents none.
     */
    void setSurface(rptr<RenderArea> surface) noexcept;

    /** @brief Records the surface size (and ratio) a view with NO surface derives from.
     *
     * @details
     * - The step resize() takes when this view presents nothing; a presenting view reads the surface's numbers
     *   instead (see areaWidth - the size has ONE owner and that is the surface, RenderArea::resize).
     *
     * @param width        Surface width in logical pixels.
     * @param height       Surface height in logical pixels.
     * @param pixel_ratio  Device pixels per logical pixel; <= 0 keeps the current one.
     */
    PlanResult setOwnSurfaceSize(int width, int height, double pixel_ratio);

    /** @brief Turns {surface size, pixel ratio} into this view's picture, in one place.
     *
     * @details
     * - The step RenderArea::resize fans out to the presenting view (the view is what a size is FOR), and the
     *   step this view runs on its own when it presents nothing; not host API either way - the announcement
     *   that leads here is resize() / RenderArea::resize.
     */
    PlanResult applySurfaceGeometry();

    /** @brief Reports once per episode when the adopted chain draws none of this view's content.
     *
     * @details
     * - "The view has content but the surface stays empty" is a WIRING mistake nothing downstream can see: every
     *   pass of the chain is individually valid, and the engine compiles what it was handed (see
     *   PassChain::draws). A chain may draw several scenes on purpose, so this only speaks when NONE of its
     *   passes draws this view's scene.
     * - Run whenever the pair can change (setChain / setScene); the answer being right re-arms the report, so a
     *   later break is a new episode.
     */
    void checkChainContent();

    // The bound engine is borrowed (the host owns it and keeps it alive).
    wptr<RenderEngine> engine_;

    // The surface this view presents, while one says so (RenderArea::present). Borrowed, and unbound from
    // either side: the surface must not be reached once it is gone, and it must stop naming this view when the
    // view goes (see ~SceneView and ~RenderArea).
    rptr<RenderArea> surface_ = nullptr;

    // The size this view lays its picture out with while it presents NO surface (the host's announcement). A view
    // that presents one reads the SURFACE's numbers instead (see areaWidth / RenderArea::resize): the size of
    // the thing the picture ends up in has one owner, and it is not the view. The steps registered against it live
    // there too (see ResizeParticipant).
    ResizeParticipant resize_;

    /**
     * @brief Pushes `presented_camera_` into the manipulator this view drives, if it has one (never creates one).
     */
    void applyPresentedCamera();

    /// The camera of the last answered frame the user can see (see setPresentedCamera): what pointer queries aim with
    /// when it is not the live camera. Empty when it is.
    CameraSnapshot presented_camera_{};
    // Window input routed to the manipulator and the active tool (see InputRouter). Kept fed with manipulator_
    // wherever that changes.
    InputRouter input_router_;

    /**
     * @brief The live ToolContext this view hands an activated tool (its four queries, answered from this view).
     *
     * @details
     * - Defined in the .cpp so no public header learns how a view answers a tool; created on the first activation and
     *   owned by this view, which is what makes it live for the whole activation (`N7`).
     */
    class ToolAdapter;
    /// The adapter an activated tool reads (see activateTool); null until a tool is activated.
    std::unique_ptr<ToolAdapter> tool_adapter_;

    /**
     * @brief The live navigation surface attached navigation chrome receives (its one `orientTo()` query).
     *
     * @details
     * - Defined in the .cpp so no public header learns how a view answers navigation chrome; created on the first
     *   attachment and owned by this view, which keeps the pointer valid while the chrome is attached.
     */
    class ViewNavigationAdapter;
    /// The adapter attached navigation chrome reads; null until navigation chrome is attached.
    std::unique_ptr<ViewNavigationAdapter> navigation_adapter_;
    /// The view's one attached navigation chrome; borrowed, null when none. Attachment belongs to the view, not the router.
    rptr<ViewNavigationChrome> navigation_chrome_ = nullptr;

    sptr<Camera>            camera_;
    sptr<Scene>             scene_;
    sptr<CameraManipulator> manipulator_;

    // The chain this view adopted, if any (setChain): what draws this view's camera and content into the
    // area. The handles in it are the chain's own - this one only keeps it alive, and dropping it is what
    // takes the passes out of the frame.
    sptr<PassChain> pipeline_;
    // The contributor scope the view's rebuilt chains state their rows under. A chain built with it does not clear
    // the rows itself (the view owns the scope); dropping/replacing such a chain clears this scope.
    PassScope scope_{ PassScope::create() };

    // "The adopted chain draws none of this view's content" is one condition, not a per-call event (see
    // checkChainContent).
    ReportOnce content_mismatch_;

    // "The presenting pass could not be rebound to this view's scene because a frame kept the interval" is one
    // condition too: reported once per episode, after the remedy (a bounded wait) has been tried (see setScene).
    ReportOnce content_bind_;
};

VN_GRAPHICS_NS_END
