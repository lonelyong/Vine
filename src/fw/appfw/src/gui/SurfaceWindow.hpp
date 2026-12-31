#pragma once

#include <functional>

#include <QWindow>

#include <vine/String.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/async/Task.hpp>
#include <vine/windowing/InputEvent.hpp>
#include <vine/windowing/NativeWindowHandle.hpp>

class QEvent;
class QFocusEvent;
class QKeyEvent;
class QMouseEvent;
class QObject;
class QResizeEvent;
class QWheelEvent;
class QWidget;

namespace vn::graphics
{

class RenderEngine;
class RenderArea;
class SceneView;

} // namespace vn::graphics

VN_APPFWGUI_NS_BEGIN

class Viewer;

/**
 * @brief The render surface and the render session living on it.
 *
 * The native window a render backend binds to, plus what keeps a session on it: the engine and its viewer (see
 * Viewer - the request the area's picture is built from), the attach / re-announce rules, the deferred
 * resize path, and the Qt events translated into view input. RenderControl embeds one inside a window container
 * and re-publishes its state_changed; every lifecycle transition is reported through on_state_changed.
 *
 * The surface attaches itself: the constructor tries, and a show/resize of the host retries (see handleUpdate()).
 * An established session then follows a platform window Qt replaced on its own, and nothing is re-checked on a
 * timer. The surface does not manage its own visibility - the control shows the container it lives in exactly when
 * a frame is in the surface.
 *
 * @note Private header: an implementation detail of RenderControl, not installed. The lifecycle lines it logs keep
 * the "[RenderControl]" tag, which is what the log greps search for.
 */
class SurfaceWindow : public QWindow {
  public:
    /// The lifecycle states published through on_state_changed; see RenderControl::SurfaceState.
    using SurfaceState = RenderControl::SurfaceState;

  public:
    /**
     * @brief Creates the surface, its engine and its view, and tries the attach once.
     *
     * @param host Widget the surface is embedded in; its show - and the runtime container's show/resize - is what the
     *             attach is retried on, and its destruction cancels any context menu opened for the surface.
     */
    explicit SurfaceWindow(QWidget* host);
    ~SurfaceWindow() override;

  public:
    /**
     * @brief Gets the render engine this surface drives.
     *
     * @return The engine, or an empty handle when creation failed.
     */
    vn::sptr<vn::graphics::RenderEngine> engine() const;

    /**
     * @brief Gets the interactive primary view bound to the engine.
     *
     * @return The view (shared with this surface), or an empty handle when there is none.
     */
    vn::sptr<vn::graphics::SceneView> view() const;

    /**
     * @brief Gets the render surface of this window.
     *
     * What draws into it, how big it is and which window it is: the viewer declares the picture here (see Viewer),
     * and a host that builds its own main pass declares that pass instead - which is what keeps the default
     * pipeline from being built beside it.
     *
     * @return The surface (shared with this window), or an empty handle when there is none.
     */
    vn::sptr<vn::graphics::RenderArea> area() const;

    /**
     * @brief Gets the viewer managing this area's picture (see Viewer).
     *
     * It owns the request, the build/adopt/declare of the area's view and the area's default presentation;
     * RenderControl hands it out as viewer().
     *
     * @return The viewer (never null while the surface is alive).
     */
    Viewer* viewer() const;

    /**
     * @brief Attaches the backend to the live native surface and opens the session on it.
     *
     * The whole attach: the handle goes to the backend (a re-announce when Qt replaced the platform window), the
     * backend's initialize() builds the device, the session and every pipeline, the size goes to backend and view,
     * and the attach's one frame is rendered. Synchronous, on the calling thread, idempotent while the session is
     * bound to the surface the window reports now.
     *
     * @return true once the session is up; false when the surface is not ready yet (the next update retries, see
     *         handleUpdate()), no render backend is registered, or the backend refused the attach.
     */
    bool init();

    /**
     * @brief The awaitable spelling of init(), for a caller that is already a coroutine.
     *
     * The attach is synchronous, so this completes without suspending. It reads the scene graph (the pipelines come
     * from the registered passes, and the frame records it), so a host installs its content after it - automatic
     * here, since the attach returns before the call that started it does.
     *
     * @return A task that completes with the same answer as init().
     */
    vn::async::Task<bool> initAsync();

    /** @brief Renders one frame through the engine (the attach's own frame is the first one).
     *
     * The control shows its render area on the transition this publishes, so the surface ends up on screen once a
     * frame is in it. This is the SYNCHRONOUS spelling: the frame is drawn inside the call. */
    void renderFrame();

    /** @brief Reads the last answered frame's picture outcome, once per answer.
     *
     * @details
     * - One answer is looked at once (the record's frame id is remembered): `Lost` puts the state back to Pending, which
     *   is what hides an area that is no longer showing a current picture, and says so once. The repair itself is not
     *   this method's: the engine re-announces the size (so the backend rebuilds the swapchain), and a window that is
     *   really gone is the attach's business - `renderFrame` already notices a recreated or null native handle.
     */
    void observePresentRecord();

    /** @brief Requests one frame: it is drawn on the next display-sync update, not inside this call.
     *
     * The request is coalesced by the window system - several calls before that update arrives produce one frame -
     * and it is not delivered while the window is not exposed (a hidden dock tab draws nothing; the show that
     * exposes it brings the frame). This is what the control hands to a caller that changed something the picture
     * shows without having anything to compute. */
    void requestFrame();

    /** @brief Fits the whole scene into the view and renders a frame (a no-op fit leaves the view alone). */
    void fitToScreen();

    /** @brief Drives frames on a timer instead of on demand (see RenderControl::setContinuousRendering).
     *
     * @param on          True to render one frame per tick, false to stop.
     * @param interval_ms Tick period in milliseconds (clamped to at least 1); ignored when @p on is false.
     */
    void setContinuousRendering(bool on, int interval_ms);

    /** @brief Returns where the surface lifecycle currently stands.
     *
     * @return The state the surface reports to its control.
     */
    SurfaceState state() const;

    /** @brief Returns why the surface reached Failed.
     *
     * @return The failure reason; empty unless the state is Failed.
     */
    String failureReason() const;

    /** @brief Installs the provider of product entries for the right-click context menu (see RenderControl). */
    void setContextMenuProvider(RenderControl::ContextMenuProvider provider);

  public:
    /// Fired on every lifecycle transition, on the application thread (RenderControl re-publishes it).
    std::function<void(SurfaceState)> on_state_changed;

    /// Fired when the platform refused a surface that is not on screen, so the control shows it before the retry.
    std::function<void()> on_needs_visible_surface;

  protected:
    /** @brief Reports the phases of the native platform surface. */
    bool event(QEvent* event) override;
    /** @brief Reports a resize of the window itself. */
    void resizeEvent(QResizeEvent* event) override;
    /** @brief Reports a resize or a show of the hosting container widget. */
    bool eventFilter(QObject* watched, QEvent* event) override;
    /** @brief Reports a mouse button press. */
    void mousePressEvent(QMouseEvent* event) override;
    /** @brief Reports a mouse button release. */
    void mouseReleaseEvent(QMouseEvent* event) override;
    /** @brief Reports a mouse motion (no button: that is how a drag differs from a hover). */
    void mouseMoveEvent(QMouseEvent* event) override;
    /** @brief Reports a wheel notch. */
    void wheelEvent(QWheelEvent* event) override;
    /** @brief Reports a key press. */
    void keyPressEvent(QKeyEvent* event) override;
    /** @brief Reports a key release. */
    void keyReleaseEvent(QKeyEvent* event) override;
    /** @brief Reports that the surface lost the focus, so a gesture whose release will never arrive is cancelled. */
    void focusOutEvent(QFocusEvent* event) override;

  private:
    /** @brief Pushes a mouse event to the view that owns the point, refreshes the frame, and opens the context
     * menu on a right-click. */
    void handleMouse(const vn::windowing::MouseEvent& event);
    /** @brief Pushes a scroll event to the view that owns the point and refreshes the frame. */
    void handleScroll(const vn::windowing::ScrollEvent& event);
    /** @brief Pushes a key event to the routed (or this surface's own) view and refreshes the frame. */
    void handleKey(const vn::windowing::KeyEvent& event);
    /** @brief Renders the frame a continuous tick owes, unless there is nothing to draw into or for. */
    void tickContinuous();
    /** @brief Resolves the view that owns a surface point (the router's answer, vetted; own view otherwise). */
    vn::graphics::SceneView* routedView(int x, int y);
    /** @brief Pushes an event to @p target when it is not null (the one place a view is handed an event). */
    void                     pushToView(vn::graphics::SceneView* target, const vn::windowing::MouseEvent& event);
    void                     pushToView(vn::graphics::SceneView* target, const vn::windowing::ScrollEvent& event);
    void                     pushToView(vn::graphics::SceneView* target, const vn::windowing::KeyEvent& event);
    /** @brief Reports the client size once per change, whichever object saw it first. */
    void handleResized(int width, int height);
    /** @brief Records the client size on the surface, and on this surface's own view when it stands outside it. */
    void feedSurfaceSize(int width, int height);
    /** @brief Marks the native surface usable and schedules the update that follows it. */
    void noteSurfaceUsable();
    /** @brief Handles native-surface destruction: marks the surface unusable and takes the state back to
     * Pending, so the control stops showing an area that has nothing to show. */
    void handleDestroyed();
    /** @brief Coalesces and defers a surface update until after Qt's layout pass. */
    void scheduleUpdate();
    /** @brief Settles a deferred surface update: follows a recreated platform window onto its new
     * surface, or resizes the backend to the final surface size and renders one frame. */
    void handleUpdate();
    /** @brief Gets the native handle of the window this area is presented through, or an invalid one when it has none.
     *
     * The handle belongs to the TARGET the area holds (WindowPresentTarget::nativeHandle), never to this control:
     * "the window Qt shows now is not the one the session is on" is asked here, and re-announcing that window is
     * what the target follows. It is tagged with its API, so the comparison is "the same window", not "the same
     * bits".
     *
     * @return The bound window handle, or an invalid handle (no target, or a target that owns its own window).
     */
    vn::windowing::NativeWindowHandle nativeTargetHandle() const;
    /** @brief Arms the platform-window recreation test hatch (VN_RECREATE_SURFACE_MS), once per session. */
    void armRecreateHatch();

    /** @brief Attaches the backend the application named, or the only registered one; nothing when the engine has one.
     *
     * @details
     * - Idempotent, and never overrides a device the host installed on the engine.
     * - Which backend is taken is `chooseBackend`'s rule (BackendChoice.hpp), never the registry's name order: a
     *   stated name wins, one registered backend needs no name, and several without a name is a refusal that names
     *   them instead of a guess.
     *
     * @return Why no backend could be attached; empty when the engine has one after the call.
     */
    String useDefaultBackend();

    /** @brief Publishes a lifecycle transition (silent when the state is unchanged). */
    void setState(SurfaceState next);
    /** @brief Records a permanent attach failure and publishes it. */
    void failAttach(String reason);
    /** @brief Opens the view context menu at @p click (logical surface coordinates), then closes on teardown. */
    void showContextMenu(const Point& click);
    /** @brief Gets the native handle of the render surface, tagged with the API Qt created it through.
     *
     * @details
     * - Qt's `winId()` is an xcb window on Linux/X11, an `HWND` on Win32 and an `NSView*` on macOS: the tag is a
     *   BUILD fact, and a backend refuses an API it does not serve instead of guessing (`windowing-design.md` 2.7).
     *
     * @return The surface's handle; `isValid()` is false when the platform window does not exist (yet).
     */
    vn::windowing::NativeWindowHandle nativeHandle() const;

    /** @brief Recreates the native render surface, forcing the follow path (test hatch, VN_RECREATE_SURFACE_MS).
     *
     * A window-system recreation cannot be produced on demand from outside the process, and the answer to it
     * (re-announce the handle) is the thing worth gating. */
    void recreateArea();

    struct Impl;
    Impl* const d;
};

VN_APPFWGUI_NS_END
