#pragma once

#include <cstdint>
#include <functional>

#include <vine/Ptr.hpp>
#include <vine/Signal.hpp>
#include <vine/String.hpp>

#include <vine/async/Task.hpp>

#include <vine/graphics/PassScope.hpp>
#include <vine/graphics/RenderEngine.hpp>

#include "Control.hpp"
#include "ViewerOptions.hpp"

namespace vn::graphics
{

class RenderEngine;
class RenderArea;
class SceneView;

} // namespace vn::graphics

VN_APPFWGUI_NS_BEGIN

class Menu;
class Viewer;

/**
 * @brief Render view control: hosts a native QWindow render surface inside a
 * QWidget container and drives a RenderEngine.
 *
 * The actual render surface is a QWindow (the layer a render backend binds
 * to). It is nested inside a QWidget via QWidget::createWindowContainer so it
 * can be hosted by the QWidget-based Control — this keeps Control unchanged
 * (it holds a QWidget) while the render layer gets the native QWindow it
 * needs.
 *
 * This class is the widget-side wrapper: it embeds the surface in its widget
 * tree and forwards the public interface below. The surface itself - the native
 * QWindow a backend binds to, the RenderEngine, the SceneView (the interactive
 * primary view holding the camera, content scene and orbit manipulator) and the
 * Viewer that owns the area's request - lives in the private
 * SurfaceWindow (src/gui/SurfaceWindow.hpp), together with the attach rules, the
 * deferred resize path and the translation of Qt events into view input. A backend attached
 * via engine()->setDevice() is the one used; otherwise the attach takes the backend the
 * application named (setDefaultBackendName), or the ONLY registered one, and refuses
 * with a reason when several are registered and none was named - it never guesses one.
 *
 * CONSTRUCTION ONLY COMPOSES. The control builds its engine, its view and its viewer and installs the diagnostics
 * route; it does not pick a backend and does not attach. The first attach happens on the first turn of the event loop
 * (a fallback), which is exactly what makes "configure right after new" work: engine()->setDevice(),
 * viewer()->setRecipe() (or a host's own view()->setChain()) and content assembly are synchronous code and
 * therefore always run BEFORE it. A host that wants the attach inside its
 * own ordering calls init()/initAsync() itself (synchronous, idempotent) - that call IS the attach, and the fallback
 * then finds the session already bound. Window events (show, resize, a recreated platform window) keep the session
 * going afterwards. What the control keeps for itself is an ESTABLISHED session: when Qt destroys and recreates the
 * native platform window (a dock drag, a screen change, a reparent), the new handle is picked up and re-announced to
 * the backend without the host having to notice.
 *
 * The area this control occupies shows render output exactly when a frame is in the surface: the widget that holds the
 * surface stays HIDDEN until then, and a hidden widget is not painted at all. That is what makes the window hosting
 * this control safe to uncover at any moment - an unpresented native window is a hole (and Qt's window container
 * punches its own rectangle transparent for the native window it holds, so a VISIBLE container without a frame in it
 * is a hole the desktop shows through, whatever a widget would paint there). What is in its place until the first
 * frame is the window's own background, painted by the widgets around this control. Attaching does not need the
 * surface to be visible (a window system that disagrees fails the attach, and the control falls back to showing the
 * area first - see state()), and the first frame of a session is rendered by the attach itself, before the host has
 * laid its widgets out: it pays the one-time build (pass graphs, program slots, compiled pipelines) at whatever
 * size the platform window has at that moment, and the size change that follows is served in place. The whole path
 * is observable through state() / state_changed.
 *
 * The picture's empty colour follows the palette it sits in: at construction the control states the application
 * palette's `QPalette::Window` colour on its viewer's `ViewStyle::background`, and it follows
 * `GuiApplication::theme_changed` on the same chain, asking for a redraw when the colour changes. A host that states
 * its own background through setStyle() keeps it across theme changes; a host chain or host main pass owns its clear
 * policy and is never rewritten.
 */
class VN_APPFW_API RenderControl : public Control {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Lifecycle of the render surface, reported by state().
     *
     * The order is the order the states are reached in a healthy session: Pending -> Presenting, and Warming
     * whenever the surface moves under the picture it already has (a resize, a scale-factor change) until the frame
     * that serves it presents. Failed replaces the tail when the backend cannot come up at all. A recreated platform
     * window walks the sequence again from Pending: what changed is the surface, not the session.
     */
    enum class SurfaceState : std::uint8_t
    {
        /// No usable native surface (not laid out yet, or a platform window that is being replaced), or nothing
        /// rendered into one yet: the area stays hidden. The first attach starts here, and a recreation returns
        /// here.
        Pending,
        /// A picture is in the surface, but NOT at the size the surface has now: a resize (or a scale-factor change)
        /// has been noticed and the frame that serves it has not presented yet. The area keeps showing the last
        /// picture, because that is what there is - but the surface is moving under it, so a picture that fails to
        /// reach it here is expected rather than alarming (see SurfaceWindow::observePresentRecord). The frame that
        /// serves the change promotes it back to Presenting.
        Warming,
        /// A picture is in the surface at the size the surface has now: it is showing what it will keep showing. A
        /// picture lost from here on is a fact worth reporting.
        Presenting,
        /// The backend cannot come up at all (no render backend is registered); see failureReason().
        Failed,
    };

  public:
    RenderControl();
    ~RenderControl() override;

  public:
    /** @brief Gets the render engine created by this control.
     *
     * The caller attaches a render backend to it (engine()->setDevice(...))
     * before calling init().
     *
     * @return The engine, or an empty handle when creation failed.
     */
    vn::sptr<vn::graphics::RenderEngine> engine() const;

    /** @brief Gets the backend name an attach brings up when its engine has no device of its own.
     *
     * @details
     * - PROCESS-WIDE, not per control: a view creates its own control (one document, one surface), so "this
     *   application renders with X" has to be one statement instead of one per window - which is why this pair is
     *   static and why every attach reads it.
     * - Empty means "nothing was named": an attach then takes the ONLY registered backend and refuses, naming the
     *   candidates, when several are registered. Which backend comes up is therefore never decided by the order the
     *   registry's names happen to sort in.
     *
     * @return The backend name the application stated; empty when it stated none.
     */
    static String defaultBackendName();

    /** @brief Names the render backend every attach brings up, unless its engine was given a device.
     *
     * @details
     * - THE APPLICATION DECIDES, ONCE: a host states the backend it runs on here instead of relying on which plugin
     *   is first in `RenderBackendRegistry` (that entry is chosen by the backend's NAME, so adding a plugin would
     *   switch the renderer without a line of the host changing).
     * - The attach then creates that backend BY NAME (`RenderBackendRegistry::create`), so a name that is not
     *   registered fails the attach with a reason naming it and listing what is registered - a misspelt name is
     *   reported, never turned into another renderer.
     * - The engine's own device always wins (see `RenderEngine::setDevice`): this is the default an attach falls back
     *   to, not an override of a host that installed one.
     *
     * @warning
     * - Not synchronized: call it on the application thread before the first attach (host startup is that point), not
     *   while another thread is attaching.
     *
     * @param name Registered backend name, e.g. "vk"; empty to state none again.
     */
    static void setDefaultBackendName(const String& name);

    /** @brief Chooses where the engine half of each frame runs (see vn::graphics::FrameThreading).
     *
     * @details
     * - Inline (the default) keeps the whole frame on the GUI thread, which is what every existing host does and what
     *   needs no thread at all. EngineThread moves the expansion and the execute/present call to a thread this
     *   control's engine owns, so a frame's O(drawables) work and the device wait stop costing GUI-thread time - and
     *   the picture follows the content one frame later (a frame is submitted, not answered, when frame() returns).
     * - THIS CONTROL'S OWN PATHS ALREADY HONOUR EITHER MODE: an attach waits for the frame in flight before it
     *   touches the device or the surface (the device's verbs need it quiet), and a picture the window refused is
     *   acted on at the head of the next frame (the surface goes back to Pending and re-attaches).
     * - A lifetime decision, made once: switching starts or joins the engine's thread, so call it between frames (an
     *   event handler is fine; a FrameUpdate::onFrame() call is not).
     *
     * @param mode Where to run the engine half of each frame.
     */
    void setFrameThreading(vn::graphics::FrameThreading mode);

    /**
     * @brief Gets where the engine half of each frame runs (inline until setFrameThreading says otherwise).
     *
     * @return Where the engine half of each frame runs (inline until setFrameThreading says otherwise).
     */
    vn::graphics::FrameThreading frameThreading() const;

    /** @brief Gets the interactive primary view created by this control.
     *
     * The view owns this control's camera, content scene and orbit
     * manipulator. Application code fills the content scene via
     * view()->scene() and reads the camera via view()->camera() when it
     * assembles an explicit chain.
     *
     * What the view DRAWS is the chain it has adopted, and by default that is this control's viewer chain: the
     * control's Viewer builds it (see ViewerOptions) and adopts it on the view before the first attach, so a host
     * that never touches chains nevertheless gets a picture. A host that assembles its own adopts it instead
     * (view()->setChain(...)) and from then on owns that view's drawing - including rebuilding it (see PassChain).
     *
     * One control holds one session and one view: a document that renders brings its OWN control (and with it
     * its own surface, device and pipelines - see appfw-document-model.md §9).
     *
     * @return The view (shared with this control), or an empty handle when there is none.
     */
    vn::sptr<vn::graphics::SceneView> view() const;

    /** @brief Gets the viewer that draws this control's render area (see Viewer).
     *
     * ONE control hosts ONE area, and one area draws ONE picture: this is the object that turns "how the host wants
     * it drawn" (ViewerOptions) into the chain that draws it, builds it, adopts it on this control's view and
     * declares the picture on the area. release() gives the view back to a host that draws it itself. The three
     * calls below (viewerOptions / setRecipe / setStyle / setShadingMode) are that same request, addressed to this
     * control's view.
     *
     * A host that never reconfigures its picture never has to touch it.
     *
     * @return The viewer (never null while the control is alive).
     */
    Viewer* viewer() const;

    /** @brief Gets how this control's view draws (see ViewerOptions).
     *
     * @return The request that view's chain is built from (the defaults until a host changes them).
     */
    ViewerOptions viewerOptions() const;

    /** @brief Re-assembles this control's view chain from @p recipe: one restatement, in the view's scope.
     *
     * The allocating verb: a chain, an overlay's existence, the shadow pass and the picture's sample count are build
     * decisions, so this is one chain restatement - and stating the recipe the picture already is does nothing. It is
     * also what configures the picture before the first attach (the attach's first frame then already draws it).
     *
     * @param recipe What the chain is to be made of.
     * @return true when the chain now is @p recipe; false when it was refused (the previous chain then stays in place).
     */
    bool setRecipe(const PipelineRecipe& recipe);

    /** @brief States @p style on this control's live chain: only the fields that differ, as one plan, no rebuild.
     *
     * @param style What the picture is to mean and which declared overlays show.
     * @return true when the live chain now states @p style; false when it was refused (nothing changed).
     */
    bool setStyle(const ViewStyle& style);

    /** @brief Switches the shading mode of this control's view.
     *
     * The cheap switch: a mode the live chain can express is one override on the picture pass, taking effect on the
     * next frame with no rebuild. When the chain cannot express it, the call is REFUSED - the picture is not rebuilt
     * into a different one (state a Forward recipe first, see setRecipe). It is the shortcut to
     * Viewer::setShadingMode.
     *
     * @note The next frame is the CALLER's: a control renders on demand, so a host that wants the switch on screen
     *       asks for one with requestFrame() after this call returns true. Before the first attach that request
     *       draws nothing - the attach's own frame draws the mode.
     *
     * @param mode The viewing mode to switch to.
     * @return true when the view now shades in @p mode; false when the live chain refuses it (nothing changed - a
     *         Deferred picture has no geometry pass to shade, state a Forward recipe first). With no chain yet the
     *         style is stored for the first build, so it is also the way to state a mode before the first attach.
     */
    bool setShadingMode(vn::graphics::ShadingMode mode);

    /** @brief Gets the surface this control renders into (see RenderArea).
     *
     * The pass that draws this surface, and the window it is presented through: the ONE place that answers "who
     * presents this surface". By default the control's viewer does (the control's own view draws it), and a host
     * that builds its own main pass declares THAT pass instead - which is what keeps the default chain from being
     * built beside it:
     *
     * @code
     * auto pipeline = builder.build(options);
     * control->area()->present(pipeline->presentingPass());   // before the first attach (install is synchronous)
     * @endcode
     *
     * The control keeps the same fallback it always had: with nothing declared, the viewer's view presents the
     * surface.
     *
     * @return The control's render surface (shared with this control), or an empty handle when there is none.
     */
    vn::sptr<vn::graphics::RenderArea> area() const;

    /** @brief Gets the pass scope this control owns for host-contributed pass rows.
     *
     * @details
     * - A host that states its own passes beside a view's chain (for example a demo's diagnostic slots) applies
     *   them with this scope; the rows belong to the control and are updated in place when a layout step restates
     *   them. The token is stable for the life of the control and is not the control's address (see PassScope).
     *
     * @return The control's valid pass scope.
     */
    vn::graphics::PassScope passScope() const noexcept;

    /** @brief Attaches the backend to the native surface and initializes it.
     *
     * The explicit attach: the session comes up HERE, in this call, and a host that wants its own timing (before the
     * window goes on screen, for an off-screen warm-up frame, or after configuring the view) uses this instead of
     * waiting for the event-loop fallback. This is the entry point promised by the SDK order
     * (construct -> engine()->setDevice() -> init()): idempotent while the session is bound to the live surface,
     * and the retry when an earlier call landed before the native window had been laid out (which reports false
     * rather than guessing a delay). With no backend set through engine()->setDevice(), the attach brings up the one
     * the application named (setDefaultBackendName), or the only registered backend, and fails with a reason
     * when several are registered and none was named - it never picks one by the registry's name order. That, too, is
     * a fallback: a backend registered later is still picked up by the next attach.
     *
     * A session that is already established maintains itself: when Qt later destroys and recreates the native
     * platform window, the control re-announces the new handle to the backend on its own (the backend moves,
     * keeping its device and pipelines, or rebuilds when it cannot serve the new window). Resize and
     * surface-created handling is deferred until after Qt's layout pass, so the native window is at its final size
     * when the swapchain is rebuilt - and the resize presents one frame at that final size.
     *
     * @return true once the engine initialized successfully, false when the surface was not ready
     *         yet, no render backend is registered, or the backend refused the attach (the
     *         surface stays hidden in that case).
     */
    bool init();

    /** @brief Same attach as init(), in an awaitable shape.
     *
     * The attach itself is synchronous: the native window is the one thing the backend's initialize() needs, and it
     * exists as soon as the surface does, so the device, the session and every pipeline are built where the surface
     * is built. This spelling exists for a caller that is already a coroutine, and it completes without suspending.
     *
     * @return A task that completes with the same answer as init().
     */
    vn::async::Task<bool> initAsync();

    /** @brief Drives frames on a timer instead of on demand.
     *
     * A control (like every appfw surface) renders ON DEMAND: a frame is produced when something changed - an
     * attach, a resize, an input event, a requestFrame() / renderFrame() call. That is what keeps an idle window
     * free, and it is why the frame-rate readout only moves while the pointer does.
     *
     * Continuous rendering is the other mode, for the hosts that need it: an animation, a simulation, a live
     * camera feed, or simply a frame-rate readout that is worth reading. The control then renders one frame per
     * tick, for as long as it is enabled:
     *
     * @code
     * control->setContinuousRendering(true, 16);   // ~60 Hz
     * control->setContinuousRendering(false);      // back to on demand
     * @endcode
     *
     * It is a FRAME DRIVE, not a frame rate guarantee: a tick asks for a frame, and a frame takes as long as it
     * takes (the interval is a period, not a deadline - use RenderControl::renderFrame() plus the engine's frame
     * counters if a host needs to measure real cost). Two conditions make a tick free instead of an invisible
     * cost, both stated rather than silent: no session yet (there is no device to draw with - the attach's own
     * frame brings the first picture), and a native surface that is not exposed (a hidden dock tab or a minimized
     * window). A host that wants frames for a hidden surface drives renderFrame() itself.
     *
     * @param on          True to render one frame per tick, false to stop (the timer is kept, not destroyed).
     * @param interval_ms Tick period in milliseconds, at least 1; <= 0 means the default (16 ms, ~60 Hz).
     */
    void setContinuousRendering(bool on, int interval_ms = 16);

    /** @brief Renders one frame through the engine, inside this call. */
    void renderFrame();

    /** @brief Requests one frame: it is drawn on the next display-sync update, not inside this call.
     *
     * @details
     * - The coalesced spelling of renderFrame(): requests made before that update arrives produce one frame, and a
     *   surface that is not on screen draws none until it is (a hidden dock tab costs nothing).
     * - This is what a caller uses after changing something the picture shows - a shading mode, an overlay, content
     *   that arrived late: the change is already recorded, and there is nothing to wait for inside the call.
     *
     * @note Before the first attach the request draws nothing (there is no session); the attach's own frame is the
     *       first picture.
     */
    void requestFrame();

    /** @brief Fits the whole scene into the view and renders a frame.
     *
     * @details
     * - FRAMING ONLY: the camera's direction and up are left exactly where the user put them - the fit moves the
     *   orbit centre and the eye distance.
     * - A fit that cannot frame anything (no scene, or a scene with no valid bounds) is a NO-OP: the view is not
     *   reset to its home view (a host that wants that calls the view's `home()`).
     */
    void fitToScreen();

    /// Provider of product entries for the area's right-click context menu.
    /// Receives the menu to populate and the right-click position in logical pixels from the area's top-left corner.
    using ContextMenuProvider = std::function<void(Menu& menu, const Point& viewport_point)>;

    /**
     * @brief Installs the product's entries for the area's right-click context menu.
     *
     * @details
     * - A right-click in the area builds one generic `Menu`: the provider populates it with product actions or
     *   command-bound `RibbonAction`s, then the framework appends a divider and its own `Fit to window` action.
     *   Empty groups and dividers are trimmed by `Menu`; the menu is not opened when it has no entry.
     * - The provider is called on the application thread each time the menu opens, with the click position in the
     *   area; an empty function leaves the framework action alone.
     * - A right-drag is navigation's (pan); only a release within the click slop opens the menu.
     *
     * @param provider Populates the menu for one open; may be empty.
     */
    void setContextMenuProvider(ContextMenuProvider provider);

    /** @brief Gets the render surface device pixel ratio.
     *
     * Qt reports widget sizes in logical pixels; a render backend draws into
     * the native surface in device pixels, so HUD / sub-viewport positioning
     * (e.g. the axis gizmo) on high-DPI displays must scale by this factor.
     *
     * @return Device pixel ratio the surface reports.
     */
    double devicePixelRatio() const;

    /**
     * @brief Gets where the surface lifecycle currently stands.
     *
     * @return The current state, one of SurfaceState.
     */
    SurfaceState state() const;

    /**
     * @brief Whether a frame is in the surface, or never will be.
     *
     * This is also the answer to "is the area showing render output rather than the window's own background": true
     * while state() is Presenting or Warming (both mean a picture is in the surface; in Warming it is simply the one
     * from before the last resize), and true once state() is Failed - a backend that cannot come up will not put a
     * frame in the surface either, so a host waiting for a picture is done waiting. Nothing has to wait for it to
     * uncover a window: this control never leaves an empty native window on screen.
     *
     * @return true while state() is Presenting, Warming or Failed.
     */
    bool hasPresented() const;

    /**
     * @brief Gets why the surface reached Failed, or an empty string otherwise.
     *
     * The backend's own explanation goes to the diagnostics channel (which the control forwards
     * to the log), so this is the host-facing summary.
     *
     * @return The failure summary; empty unless state() is Failed.
     */
    String failureReason() const;

    /**
     * @brief Fired on every surface lifecycle transition, on the application thread.
     *
     * A host that wants its own presentation while the area is not rendering yet (a spinner, a
     * placeholder, a disabled pane) or that wants to report an initialization failure subscribes
     * here instead of guessing a delay; the control's own log line already carries the timings.
     */
    Signal<SurfaceState> state_changed;

  private:
    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
