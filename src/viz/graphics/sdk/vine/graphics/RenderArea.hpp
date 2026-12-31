#pragma once
#include "graphics_global.hpp"

#include <cstdint>

#include <vine/Ptr.hpp>

#include "PassChain.hpp"
#include "RenderDiagnostic.hpp"
#include "ReportOnce.hpp"
#include "WindowPresentTarget.hpp"

VN_GRAPHICS_NS_BEGIN

class RenderEngine;
class RenderPass;
class SceneView;

namespace detail
{
class SurfaceLedger; // the ONE creator (createArea), which owns the result (see src/SurfaceLedger.hpp).
}

/**
 * @brief What one RenderArea::present() call answered: a new declaration, the same picture already declared, or a refusal.
 *
 * @details
 * - THREE MUTUALLY EXCLUSIVE ANSWERS (`G4`): #Status::Declared means this call made the requested view/pass the
 *   area's presentation; #Status::AlreadyPresented means the requested picture was already the area's presentation
 *   (the same view/pass, or a view whose window pass is the presented pass) and nothing changed; #Status::Refused
 *   means nothing changed and #refusal names the precondition that failed.
 * - `AlreadyPresented` is NOT a refusal: the requested picture presents the area after the call. A caller can treat
 *   `declared() || alreadyPresented()` as "the area now presents this picture" and branch only on `refused()` for a
 *   move (dismiss the standing presentation, register the pass, bind the view to this engine, adopt a chain, ...).
 */
struct VN_GRAPHICS_API PresentationOutcome {
    /// The answer (see the struct's own note for what each one means).
    enum class Status : std::uint8_t
    {
        Declared,         // This call made the requested picture the area's presentation.
        AlreadyPresented, // The requested picture already presented this area; nothing changed.
        Refused,          // Nothing changed; see refusal.
    };

    /// Why a presentation was refused (meaningful only when #status is #Status::Refused).
    enum class Refusal : std::uint8_t
    {
        None,                // Not refused.
        EngineGone,          // The area outlived its engine.
        ForeignArea,         // This area is not the one its engine drives.
        ForeignView,         // The view is bound to another engine.
        NoChain,             // The view adopted no chain.
        NoPresentingPass,    // The view's chain names no window pass to present.
        UnregisteredPass,    // The pass is not registered on this area's engine.
        NoPass,              // The pass handle is empty.
        AnotherPresentation, // A different view or pass already presents this area.
    };

    /**
     * @brief Builds one explicit answer (there is no default-constructed answer).
     *
     * @param answer What the call did.
     * @param why    The failed precondition when @p answer is Refused.
     */
    PresentationOutcome(Status answer, Refusal why = Refusal::None) noexcept
      : status(answer)
      , refusal(why)
    {}

    Status  status;                  ///< Which answer this is.
    Refusal refusal{ Refusal::None }; ///< The failed precondition when #status is Refused.

    /**
     * @brief Gets whether this call made the requested picture the area's presentation.
     *
     * @return true when @ref status is #Status::Declared.
     */
    bool declared() const noexcept
    {
        return status == Status::Declared;
    }

    /**
     * @brief Gets whether the requested picture already presented the area.
     *
     * @return true when @ref status is #Status::AlreadyPresented.
     */
    bool alreadyPresented() const noexcept
    {
        return status == Status::AlreadyPresented;
    }

    /**
     * @brief Gets whether the call changed nothing because a precondition failed.
     *
     * @return true when @ref status is #Status::Refused (see @ref refusal).
     */
    bool refused() const noexcept
    {
        return status == Status::Refused;
    }

    /**
     * @brief Gets whether this call newly declared the presentation.
     *
     * @return true when @ref status is #Status::Declared (the spelling the old `bool` answered true for).
     */
    explicit operator bool() const noexcept
    {
        return declared();
    }
};

/**
 * @brief One render area: the ONE pass that draws this host window, how big the window is, and which window it is.
 *
 * @details
 * - The presentation is a DECLARATION with exactly one owner (this object): a host names its own main pass
 *   (`area->present(pipeline->presentingPass())`), and with nothing declared a view's default window pass presents
 *   the area (`area->present(*view)`).
 * - ONE AREA, ONE PICTURE: a second presentation of any kind is refused and reported once - two passes cannot both
 *   be the picture. THE AREA OWNS THE ANSWER TO "WHICH PASS IS THE PICTURE", and that answer is what makes the rest
 *   unambiguous: whose picture it is, which size the view reads, and which pass presentingPass() names - the
 *   window's input follows the same answer (SurfaceWindow::routedView reads the presented view). The presentation
 *   says NOTHING about clearing: each window pass states its own policy, and the frame's first window pass clears
 *   both attachments whatever it states (see AttachmentPolicy) - the chain is what puts a clearing pass first, not
 *   this declaration (the shipped deferred chain's presenting pass is a fullscreen copy that states no clear).
 * - ONE AREA, ONE ENGINE, AND THE ENGINE OWNS IT: the only way to get an area is RenderEngine::createArea,
 *   which keeps it - so the relation has an owner rather than a convention, a second area cannot be constructed at
 *   all, and two windows never share a frame. This area's size is always the size that frame's passes lay
 *   themselves out on.
 * - THE WINDOW IS THE AREA'S TOO: bindTarget() holds the target the DEVICE made for the host's window
 *   (RenderDevice::createSurfaceTarget), resize() is the ONE size announcement for the view and the frame (the
 *   window half - the swapchain - is resized by the frame at its head; see resize), and a recreated window is
 *   re-announced ON the target, which moves the established session (device and compiled pipelines stay - see
 *   WindowPresentTarget::setWindowHandle).
 *
 * - THREAD [CONTENT THREAD] (default): the area is content-thread state, like the view and pass chain. `present` /
 *   `dismiss` / `resize` / `bindTarget` and the presentation reads belong to that thread; the engine owns the
 *   object's lifetime and the content half of a frame captures its size and target binding as values at the frame
 *   head. The engine half never reads the area, so an announcement or binding made while a frame is answered is safe
 *   and belongs to the next frame. `resize` asks a presenting view to lay its chain out, and that chain commit waits
 *   for the frame interval (`PlanWait::Wait`, R8) - the area itself still touches no device and waits on no device
 *   verb.
 *
 * @note
 * - Presentation used to be INFERRED (RenderEngine::hasWindowPass) [drift-ok]: a global, order-sensitive guess that silently
 *   dropped the second view sharing a camera and could not tell "draws HERE" from "exists". Declaring replaced it.
 * - It is not a framebuffer and holds no pixel (the target owns the window's images, a RenderTarget an off-screen
 *   picture), does not divide into panes, route input or hold a focus - one area draws one view, and layout, hit
 *   testing and focus belong to the host (multi-pane was landed, then deliberately dropped).
 */
class VN_GRAPHICS_API RenderArea {
  public:
    friend class detail::SurfaceLedger; // the ONE creator (createArea), which owns the result

    /** @brief Destroys the area: the view stops naming it; the pass stays registered and the view keeps its
     * pipeline (a declaration owns neither).
     *
     * @details
     * - Normally reached by ~RenderEngine, which owns this area: the engine releases its handle while it is still an
     * object, so nothing here can call into a destroyed engine. A host that kept its own handle after dropping the
     * control keeps an area whose lease is empty (see engine()), which reports no presentation instead of failing.
     */
    ~RenderArea();

    /** @brief An area is the engine's one surface proxy: copying would leave two handles detaching one view. */
    RenderArea(const RenderArea&) = delete;
    RenderArea& operator=(const RenderArea&) = delete;

  public:
    /** @brief Declares that @p view presents this area: the pass of the chain the view adopted.
     *
     * @details
     * - THREAD [CONTENT THREAD]: declares the presentation on the content thread; resolves the view chain and pass table under their locks but keeps all
     *   area state content-thread-owned.
     * - The declaration for a host with no main pass of its own; the area never builds the pass - it resolves it
     *   back through the view (SceneView::setChain), so a view with NO chain is refused and reported: the
     *   host would otherwise believe a window is drawn into while nothing draws.
     * - Refused and reported, each for its own reason: a view that draws through ANOTHER engine (its passes live
     *   in that engine's frame), an area that is not the one its engine drives, and a second presentation of any
     *   kind (one area draws one picture).
     * - A view presenting another area needs no rule of its own: a view can only present the area of its own
     *   engine (an engine drives one area - RenderEngine::createArea).
     *
     * @param view View to present; must have adopted a chain with a presenting pass, be bound to this area's
     *             engine, present no other area, and be the area's only presentation.
     * @return What the call did (see PresentationOutcome): `Declared`, `AlreadyPresented` for the same picture,
     *         or `Refused` with the failed precondition in `refusal`.
     */
    [[nodiscard]] PresentationOutcome present(SceneView& view);

    /** @brief Declares that @p pass presents this area (the declaration for a host-built main pass).
     *
     * @details
     * - While it stands, the view's default window pass is NOT built, so the host keeps full control; a second
     *   presentation is refused (see present(SceneView&)).
     * - The pass is NOT adopted: the pipeline that built it owns it (the engine holds it while registered), and
     *   this area keeps its own reference so what it reports cannot outlive what it describes.
     * - Refused and reported when it draws nothing here: it must be one of THIS engine's registered passes
     *   (RenderEngine::applyPlan - a pipeline registers its own when built); a pass outside the frame is the same
     *   silence present(SceneView&) refuses.
     *
     * @param pass Pass that presents this area; a pass that is not registered on this area's engine is refused and
     *             reported once, and an empty handle answers `Refused` / `NoPass` without a report.
     * @return What the call did (see PresentationOutcome): `Declared`, `AlreadyPresented` for the same picture, or
     *         `Refused` with the failed precondition in `refusal`.
     */
    [[nodiscard]] PresentationOutcome present(sptr<RenderPass> pass);

    /** @brief Drops the presentation @p view declared: the view keeps its pipeline (that is the view's) and the
     * pass stays registered - what leaves is the statement that this area is theirs.
     *
     * @param view View whose presentation to drop (an empty handle answers false).
     * @return true when a presentation was dropped.
     */
    bool dismiss(const sptr<SceneView>& view);

    /** @brief Drops the presentation @p pass declared (see dismiss(const sptr<SceneView>&)).
     *
     * @param pass Pass whose presentation to drop.
     * @return true when a presentation was dropped.
     */
    bool dismiss(const sptr<RenderPass>& pass);

    /** @brief Whether anything PRESENTS this area (not merely "something was declared").
     *
     * @details
     * - A declaration whose pass has left the frame (a whole-session `RenderEngine::applyPlan` that no longer names it)
     *   presents nothing and answers false: the default-path host then builds its own picture instead of leaving the
     *   window to a pass that does not run.
     *
     * @return true when a presentation is in the frame.
     */
    bool hasPresentation() const noexcept;

    /** @brief Gets the pass that draws this area now, or null when nothing presents it.
     *
     * @details
     * - Resolved on every read, never remembered: a rebuilt pipeline (a recipe change) is a NEW window pass, and
     *   this is the answer a host names the engine's pass with. A declared pass no longer registered answers null
     *   as well - "declared" is not "drawn", and this is one answer the area must never invent.
     *
     * @return The presenting pass, or an empty handle (nothing presents this area, the view has no window pass yet,
     *         or the declared pass left the frame).
     */
    sptr<RenderPass> presentingPass() const;

    /** @brief Gets the view this area is presented by, or null.
     *
     * @details
     * - Null means the area's presentation is a pass a host declared itself (see present(RenderPass*)), and it is
     *   what a viewer reads to answer "has the host taken this area over".
     *
     * @return The presented view, or null.
     */
    rptr<SceneView> presentedView() const noexcept;

    /** @brief Records the size of this area and gives it to the view that presents it.
     *
     * @details
     * - THREAD [CONTENT THREAD]: records the size and asks a presenting view to lay its chain out; that chain commit waits for the frame interval
     *   (PlanWait::Wait) and refuses from the frame thread. The area touches no device.
     * - The size of the thing a picture ends up in is a fact about the SURFACE: a host reports it ONCE here (its
     *   window knows it - see SurfaceWindow), the view reads it back (SceneView::resize) rather than holding a
     *   second copy, and a view presented LATER is sized at once from what is remembered.
     * - The same ONE announcement serves the frame: the engine records it in the frame context every pass lays
     *   itself out on, and the WINDOW half (the swapchain, what hangs off the extent) is the frame's own call -
     *   the engine hands this number to the target at the frame's head, once, and only when target, binding token or
     *   extent changed (see PresentTarget::resize). The area's own recording waits on no device; a presenting view
     *   lays its chain out through `SceneView::applySurfaceGeometry`, whose chain commit is a pass-table change and
     *   takes the frame-interval wait (`PlanWait::Wait`, R8) - never a device verb called from here.
     * - A pass a host declared itself is not fed: it has no view, and such a pass states its own rectangle in
     *   device pixels (see PassDesc::viewport).
     *
     * @param width        Surface width in logical pixels (<= 0 is ignored, with the ratio).
     * @param height       Surface height in logical pixels (<= 0 is ignored, with the ratio).
     * @param pixel_ratio  Device pixels per logical pixel; <= 0 keeps the ratio this area last saw.
     * @return What the presenting view's chain layout answered (see PlanResult); `Applied` when no view presents
     *         or the size was ignored.
     */
    PlanResult resize(int width, int height, double pixel_ratio = 0.0);

    /** @brief Gets the device pixel ratio this area last saw (resize).
     *
     * @details
     * - The ratio a view laid its geometry out with, and the one a host needs to turn a mouse position (device
     *   pixels) into the logical area it reported.
     *
     * @return Device pixels per logical pixel; 1.0 until a host reports one.
     */
    double pixelRatio() const noexcept;

    /** @brief Binds the target this area is presented through (its window), or unbinds it with nullptr.
     *
     * @details
     * - THREAD [CONTENT THREAD]: the target binding and its token are the area's own facts and the next frame's
     *   content half captures them into the frame value. This call does not touch the engine's applied-size cache, so
     *   a binding announced while a frame is answered is safe and takes effect on the frame AFTER it - the frame in
     *   flight keeps the target it captured.
     * - THE WINDOW BELONGS TO THE AREA, and the TARGET names it: the object its DEVICE made for that window
     *   (RenderDevice::createSurfaceTarget, where a device that presents nothing refuses and says why).
     *   Everything the window half is told - a recreated handle, the size, the frame's present - goes to that
     *   object, and the engine reads it from here (it owns no handle of its own, see RenderEngine).
     * - RE-ANNOUNCING MOVES A WINDOW, IT DOES NOT REBIND IT: a platform-recreated window (a reparent, a screen
     *   change) is the same area on a new handle - announced ON the target (WindowPresentTarget::setWindowHandle),
     *   which moves an established session while the device, its caches and every compiled pipeline stay. Binding
     *   a DIFFERENT target is a different window: the previous one is left behind (its device owns it -
     *   RenderDevice::shutdown).
     * - nullptr unbinds: the area presents nothing while the session stays up, and a target set up before its
     *   device exists is simply kept (it is an object - nothing has to take it). The ENGINE unbinds on shutdown()
     *   before it takes the device down (RenderEngine::shutdown), so a window closing is the device's business and
     *   this pointer never dangles.
     *
     * @param target The target this area is presented through (from its device), or nullptr to unbind. BORROWED:
     *               the device that made it owns it, and it lives until that device is destroyed or this area is
     *               unbound.
     */
    void bindTarget(rptr<WindowPresentTarget> target);

    /** @brief Gets the target this area is presented through, or nullptr when it is bound to none.
     *
     * @details
     * - The question a host asks to decide whether to re-announce: the native handle the session was moved onto
     *   is the TARGET's own answer (WindowPresentTarget::nativeHandle), so comparing it with what the windowing
     *   system reports now is how "the platform recreated my window" is noticed.
     *
     * @return The bound target, or nullptr.
     */
    rptr<WindowPresentTarget> target() const noexcept;

    /** @brief Whether this area is bound to a window (see bindTarget).
     *
     * @return true when a target is bound to this area.
     */
    bool hasTarget() const noexcept;

  private:
    friend class SceneView; // reads the size it lays its geometry out with (see resize)

    /// The one factory the private constructor is reachable from (see RenderEngine::createArea).
    template <typename T, typename... Args>
    friend sptr<T> vn::make_shared(Args&&... args);

    /** @brief Creates the presentation of one area rendered through @p engine (see RenderEngine::createArea).
     *
     * @details
     * - PRIVATE, because the relation is 1:1 and has an owner: the engine creates the area it drives and keeps it,
     *   so "one area per engine" is a property of the type rather than a rule a constructor has to refuse.
     * - The engine is a BORROW through a lease: an area kept past its engine reports no presentation and lays nothing
     *   out instead of calling into freed memory.
     *
     * @param engine The caller's owning handle to the engine creating the area.
     */
    explicit RenderArea(const sptr<RenderEngine>& engine);

    /** @brief Drops @p view's presentation, the destructor's entry (~SceneView); @p view is non-null.
     *
     * @param view View whose presentation to drop.
     * @return true when a presentation was dropped.
     */
    bool dismiss(rptr<SceneView> view);

    /** @brief The pass a presented view draws this area through: the window pass of its live pipeline.
     *
     * @param view View to resolve.
     * @return The pass, or nullptr when there is none to resolve (no pipeline, no window pass).
     */
    sptr<RenderPass> passOf(rptr<SceneView> view) const;

    /** @brief Reports "this area already draws a picture" once per episode (the second-presentation refusal). */
    void reportSecondPresentation();

    /// The engine this area is registered on, BORROWED THROUGH A WEAK HANDLE: the area does not own its engine, and an
    /// area that outlives it (a host that kept one) locks an empty handle instead of a pointer into freed memory -
    /// the same rule the view and the pipeline follow (see wptr and SceneView::engine_).
    wptr<RenderEngine> engine_;
    rptr<SceneView>           view_ = nullptr;
    sptr<RenderPass>    pass_;
    rptr<WindowPresentTarget> target_      = nullptr;
    /// Content-side binding token: moves whenever `bindTarget` changes the target; the frame captures it so a new
    /// binding never inherits the applied size of a previous target at the same address (see SurfaceLedger).
    std::uint64_t             target_generation_ = 0;
    int                          width_       = 0;
    int                          height_      = 0;
    double                       pixel_ratio_ = 1.0;
    ReportOnce                   picture_declared_{};
    ReportOnce                   no_chain_{};
    ReportOnce                   no_window_pass_{};
    ReportOnce                   view_foreign_{};
    ReportOnce                   unregistered_{};
    ReportOnce                   not_the_engines_{};
};

VN_GRAPHICS_NS_END
