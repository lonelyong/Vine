#include "SurfaceWindow.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>

#include <QApplication>
#include <QEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QObject>
#include <QPlatformSurfaceEvent>
#include <QPointer>
#include <QPoint>
#include <QResizeEvent>
#include <QScreen>
#include <QSurface>
#include <QTimer>
#include <QWheelEvent>
#include <QWidget>
#include <QWindow>

#include <vine/Ptr.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Menu.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/Viewer.hpp>
#include <vine/graphics/RenderArea.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/logging/Log.hpp>
#include <vine/windowing/KeyCode.hpp>
#include <vine/windowing/MouseButton.hpp>

#include "BackendChoice.hpp"

namespace
{

/**
 * @brief The platform API Qt's `winId()` hands out on this build.
 *
 * @details
 * - A Qt window is created by the platform plugin in use: xcb on Linux/X11, USER32 on Win32, AppKit on macOS - so the
 *   tag is a BUILD fact, not a runtime choice. A backend that does not serve the API refuses the handle by name
 *   instead of reinterpreting it (`windowing-design.md` 2.7 / 6.4).
 */
#if defined(_WIN32)
constexpr vn::windowing::NativeApi kQtNativeApi = vn::windowing::NativeApi::Win32;
#elif defined(__APPLE__)
constexpr vn::windowing::NativeApi kQtNativeApi = vn::windowing::NativeApi::Cocoa;
#else
constexpr vn::windowing::NativeApi kQtNativeApi = vn::windowing::NativeApi::Xcb;
#endif

} // namespace

VN_APPFWGUI_NS_BEGIN

namespace
{

/// Shorthand for the lifecycle state this implementation works with.
using State = SurfaceWindow::SurfaceState;

/// One entry (and one bit) per mouse button the window reports: a drag belongs to the button that started it, so
/// the bookkeeping is per button rather than one "a button is held" flag (see SurfaceWindow::handleMouse).
constexpr std::size_t kMouseButtonCount = static_cast<std::size_t>(vn::windowing::MouseButton::XButton2) + 1u;

/** @brief Names a surface state for the log. */
const char* stateName(State state)
{
    switch (state) {
    case State::Pending: return "Pending";
    case State::Warming: return "Warming";
    case State::Presenting: return "Presenting";
    case State::Failed: return "Failed";
    }
    return "?";
}

/** @brief Milliseconds elapsed since a time point. */
long long elapsedMs(std::chrono::steady_clock::time_point from)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count();
}

/** @brief Translates Qt keyboard modifiers. */
vn::windowing::ModifierKey toModifiers(Qt::KeyboardModifiers m)
{
    using namespace vn::windowing;
    ModifierKey r = ModifierKey::None;
    if (m & Qt::ShiftModifier) {
        r |= ModifierKey::Shift;
    }
    if (m & Qt::ControlModifier) {
        r |= ModifierKey::Control;
    }
    if (m & Qt::AltModifier) {
        r |= ModifierKey::Alt;
    }
    if (m & Qt::MetaModifier) {
        r |= ModifierKey::Super;
    }
    return r;
}

/** @brief Translates a Qt mouse button (None for one this framework does not model). */
vn::windowing::MouseButton toMouseButton(Qt::MouseButton b)
{
    using namespace vn::windowing;
    switch (b) {
    case Qt::LeftButton: return MouseButton::Left;
    case Qt::RightButton: return MouseButton::Right;
    case Qt::MiddleButton: return MouseButton::Middle;
    case Qt::XButton1: return MouseButton::XButton1;
    case Qt::XButton2: return MouseButton::XButton2;
    default: return MouseButton::None;
    }
}

/** @brief Translates a Qt key code (Unknown for one this framework does not model). */
vn::windowing::KeyCode toKeyCode(int key, bool numpad)
{
    using namespace vn::windowing;
    using KC = KeyCode;

    if (key >= Qt::Key_A && key <= Qt::Key_Z) {
        return static_cast<KC>(static_cast<int>(KC::A) + (key - Qt::Key_A));
    }
    if (key >= Qt::Key_0 && key <= Qt::Key_9) {
        return numpad ? static_cast<KC>(static_cast<int>(KC::Numpad0) + (key - Qt::Key_0)) : static_cast<KC>(static_cast<int>(KC::D0) + (key - Qt::Key_0));
    }
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12) {
        return static_cast<KC>(static_cast<int>(KC::F1) + (key - Qt::Key_F1));
    }

    switch (key) {
    case Qt::Key_Space: return KC::Space;
    case Qt::Key_Return: return numpad ? KC::NumpadEnter : KC::Enter;
    case Qt::Key_Enter: return KC::NumpadEnter;
    case Qt::Key_Tab: return KC::Tab;
    case Qt::Key_Backspace: return KC::Backspace;
    case Qt::Key_Delete: return KC::Delete;
    case Qt::Key_Insert: return KC::Insert;
    case Qt::Key_Home: return KC::Home;
    case Qt::Key_End: return KC::End;
    case Qt::Key_PageUp: return KC::PageUp;
    case Qt::Key_PageDown: return KC::PageDown;
    case Qt::Key_Left: return KC::Left;
    case Qt::Key_Right: return KC::Right;
    case Qt::Key_Up: return KC::Up;
    case Qt::Key_Down: return KC::Down;
    case Qt::Key_Shift: return KC::Shift;
    case Qt::Key_Control: return KC::Control;
    case Qt::Key_Alt: return KC::Alt;
    case Qt::Key_Meta: return KC::Super;
    case Qt::Key_Minus: return numpad ? KC::NumpadSubtract : KC::Minus;
    case Qt::Key_Equal: return KC::Equal;
    case Qt::Key_Plus: return numpad ? KC::NumpadAdd : KC::Equal;
    case Qt::Key_Asterisk: return numpad ? KC::NumpadMultiply : KC::Unknown;
    case Qt::Key_Slash: return numpad ? KC::NumpadDivide : KC::Slash;
    case Qt::Key_Period: return numpad ? KC::NumpadDecimal : KC::Period;
    case Qt::Key_BracketLeft: return KC::BracketLeft;
    case Qt::Key_BracketRight: return KC::BracketRight;
    case Qt::Key_Backslash: return KC::Backslash;
    case Qt::Key_Semicolon: return KC::Semicolon;
    case Qt::Key_Apostrophe: return KC::Apostrophe;
    case Qt::Key_Comma: return KC::Comma;
    case Qt::Key_QuoteLeft: return KC::Grave;
    case Qt::Key_Escape: return KC::Escape;
    case Qt::Key_Print: return KC::PrintScreen;
    case Qt::Key_Pause: return KC::Pause;
    case Qt::Key_Menu: return KC::Menu;
    case Qt::Key_Context1: return KC::ContextMenu;
    case Qt::Key_CapsLock: return KC::CapsLock;
    case Qt::Key_NumLock: return KC::NumLock;
    case Qt::Key_ScrollLock: return KC::ScrollLock;
    default: break;
    }
    return KC::Unknown;
}

/** @brief Translates a Qt mouse event into the input event the view consumes. */
vn::windowing::MouseEvent toMouseEvent(const QMouseEvent& event, vn::windowing::MouseButton button, bool pressed)
{
    vn::windowing::MouseEvent e;
    e.button    = button;
    e.modifiers = toModifiers(event.modifiers());
    e.x         = event.position().x();
    e.y         = event.position().y();
    e.pressed   = pressed;
    return e;
}

/** @brief Translates a Qt key event into the input event the view consumes. */
vn::windowing::KeyEvent toKeyEvent(const QKeyEvent& event, bool pressed)
{
    const bool           numpad = bool(event.modifiers() & Qt::KeypadModifier);
    vn::windowing::KeyEvent e;
    e.code      = toKeyCode(event.key(), numpad);
    e.modifiers = toModifiers(event.modifiers());
    e.pressed   = pressed;
    e.repeat    = event.isAutoRepeat();
    return e;
}

/** @brief Translates a Qt wheel event into the input event the view consumes. */
vn::windowing::ScrollEvent toScrollEvent(const QWheelEvent& event)
{
    const auto              delta = event.angleDelta();
    vn::windowing::ScrollEvent e;
    // Qt angleDelta is in 1/8-degree units; convert to notches/lines.
    e.deltaX    = delta.x() / 120.0;
    e.deltaY    = delta.y() / 120.0;
    e.modifiers = toModifiers(event.modifiers());
    // Where the wheel turned: logical surface pixels, the same space the mouse events carry. A surface split
    // between several views routes the zoom by it (a view cannot zoom "the whole surface").
    e.x         = event.position().x();
    e.y         = event.position().y();
    return e;
}

/** @brief Says why a device handed out no surface target, in words a host can act on. */
String targetRefusalReason(vn::graphics::SurfaceTargetStatus status)
{
    switch (status) {
    case vn::graphics::SurfaceTargetStatus::NoPresentation: return u8"the render backend presents nothing, so this window has no target to draw through";
    case vn::graphics::SurfaceTargetStatus::UnsupportedSurface:
        return u8"the render backend cannot serve this window (it is not a surface it presents through)";
    case vn::graphics::SurfaceTargetStatus::WindowOccupied: return u8"this window already has a live surface target (one window carries one swapchain)";
    case vn::graphics::SurfaceTargetStatus::Ok: break;
    }
    return u8"the render backend handed out no surface target";
}

} // namespace

struct SurfaceWindow::Impl {
    /// The widget the surface is embedded in (the control's own); also the lifetime guard that cancels a context menu.
    QWidget*                                      host = nullptr;
    vn::sptr<vn::graphics::RenderEngine> engine;
    /// This surface's own view: one control holds one session (see appfw-document-model.md §9).
    vn::sptr<vn::graphics::SceneView> view;
    /// Which passes draw into this surface, and in which order (see RenderArea). The AREA belongs to the engine
    /// (RenderEngine::createArea) and this is the host's handle to the same object, so the member order here only
    /// says when the host stops looking at it - the area cannot outlive the engine, and dropping this handle early
    /// leaves the engine driving an area nobody presents into, which is a legal state.
    vn::sptr<vn::graphics::RenderArea> surface;
    /// The request this area's picture is built from (see Viewer). Declared after the engine, the view and
    /// the surface so it is destroyed before them: it borrows all three.
    std::unique_ptr<Viewer> viewer;
    /// true once a device and its pipelines were built on the surface's window: what makes a new handle a
    /// re-announce rather than a first attach, and what keeps the surface following a recreated window.
    /// The last frame whose picture outcome this control has looked at (see RenderControl's frame drive): a lost
    /// picture is acted on once, at the head of the next frame, and re-reading the same answer must not re-attach.
    std::uint64_t seen_present_frame = 0;
    bool has_session          = false;
    /// true while the last attach attempt reported success (implies has_session).
    bool backend_live         = false;
    /// Whether the VN_RECREATE_SURFACE_MS test hatch has been armed.
    bool recreate_hatch_armed = false;
    /// Lifecycle, published through state() / on_state_changed.
    State state               = State::Pending;
    /// Why the state reached Failed.
    String failure_reason;
    /// The platform refused a surface that is not on screen: the control was asked to show it, once.
    bool needs_visible_surface = false;
    /// Whether the "waiting for a usable surface" line was already said.
    bool deferral_logged       = false;
    /// Right-press tracking: a release within 6 px is a click (context menu), a drag is a pan.
    bool   right_press_active  = false;
    double right_press_x       = 0.0;
    double right_press_y       = 0.0;
    /// Product entries for the context menu, called per open; empty leaves the framework action alone.
    RenderControl::ContextMenuProvider context_menu_provider;
    /// Whether the native surface exists and is laid out (cleared while Qt replaces the platform window).
    bool surface_ok            = false;
    /// Coalesces resize/surface-created notices into one deferred update.
    bool resize_pending        = false;
    /// Whether an out-of-date chain has already been given its one repair frame. On-demand rendering posts no frame
    /// on its own, so an Outdated present that did NOT come with a resize would leave the old picture on screen for
    /// good; one frame is requested, and the flag keeps a permanently out-of-date surface from spinning the drive.
    bool repair_frame_requested = false;
    /// Last client size reported, by either the host widget or this window (the other one repeats it).
    int last_width             = -1;
    int last_height            = -1;
    /// Device pixel ratio that went with them: a scale-factor change is a surface change too.
    double last_ratio          = 0.0;
    /// Which view owns which point of the surface: ONE area, one picture (see routedView).
    /// The view each HELD button's drag belongs to, by MouseButton index - one entry per button, so a second
    /// button pressed elsewhere starts its own drag instead of taking the first one's, and releasing it cannot end
    /// the other drag (see routedView).
    vn::sptr<vn::graphics::SceneView> captured_views[kMouseButtonCount];
    /// Buttons currently held on this surface, one bit per button (see bitFor): "a button is down" is what makes a
    /// pointer move repaint, and what a key event belongs to (a modifier pressed during a drag is that drag's).
    unsigned held_buttons              = 0;
    /// The button whose press started the most recent drag: where a MOVE goes while it is still held (an event
    /// that carries no button of its own).
    vn::windowing::MouseButton last_press = vn::windowing::MouseButton::None;
    /// The timer that drives frames when continuous rendering is on (created on first use, owned by this window).
    QTimer* continuous                 = nullptr;
    /// For the lifecycle log lines (construction -> attach -> first frame).
    std::chrono::steady_clock::time_point created_at{};

    /**
     * @brief The bit a button owns in held_buttons: None carries no button, so it owns none.
     */
    static unsigned bitFor(vn::windowing::MouseButton button)
    {
        const auto index = static_cast<unsigned>(button);
        return index == 0u ? 0u : 1u << (index - 1u);
    }

    /**
     * @brief The view one button's drag was captured from: null when that button is not dragging a view (or nothing claimed the point under its press).
     */
    vn::graphics::SceneView* captureFor(vn::windowing::MouseButton button) const
    {
        const auto index = static_cast<std::size_t>(button);
        if (index == 0u || index >= kMouseButtonCount || (held_buttons & bitFor(button)) == 0u) {
            return nullptr;
        }
        return captured_views[index].get();
    }

    /**
     * @brief The view the drag in flight belongs to: where an event that carries no button of its own - a pointer move, a key - goes. The most recent press'
     *   capture when that button is still held, else whichever drag is still in flight, else nothing (the caller then routes by position).
     */
    vn::graphics::SceneView* dragTarget() const
    {
        if (vn::graphics::SceneView* const recent = captureFor(last_press); recent != nullptr) {
            return recent;
        }
        for (std::size_t index = 1u; index < kMouseButtonCount; ++index) {
            const auto button = static_cast<vn::windowing::MouseButton>(index);
            if (vn::graphics::SceneView* const captured = captureFor(button); captured != nullptr) {
                return captured;
            }
        }
        return nullptr;
    }
};

SurfaceWindow::SurfaceWindow(QWidget* host)
  : d(new Impl())
{
    d->host = host;

    // Vulkan surface: Qt does not composite a raster backing store over the render surface.
    setSurfaceType(QSurface::VulkanSurface);
    // The surface does not manage its own visibility: RenderControl shows and hides the window container it is
    // embedded in (Qt owns an embedded window's visibility), which is what keeps an unpresented native window off
    // screen.

    d->created_at = std::chrono::steady_clock::now();
    d->engine     = vn::make_shared<vn::graphics::RenderEngine>();
    // THE HOST RUNS THE ENGINE HALF ON ITS OWN THREAD, and this is the default from here on: a GUI thread that pays
    // the O(drawables) expansion and the device wait per frame is a GUI thread that stutters, which is the whole
    // reason the two halves exist (design graphics-threading.md 2.12). The price is stated where it is paid - the
    // picture follows the content by one frame (N15) - and everything this window does around a frame already
    // respects it: an attach waits for the frame in flight, the first picture of a session is waited for so the area
    // is only shown with a picture in it, and `Presenting` is published on an ANSWERED frame, not a submitted one.
    // A host that wants the whole frame on its own thread says so: control->setFrameThreading(Inline).
    d->engine->setFrameThreading(vn::graphics::FrameThreading::EngineThread);
    // The engine is a pure scheduler (no passes, camera-agnostic); the view owns the camera, the content scene
    // and the orbit manipulator, and the pipeline it has adopted owns the passes that present them.
    d->view       = vn::make_shared<vn::graphics::SceneView>();
    d->view->setEngine(d->engine);
    // The one thing that knows which passes draw into THIS surface: the control falls back to its own view (see
    // init()), and a host that brought a main pass of its own declares it here (RenderArea::present). The AREA is
    // the engine's (createArea): this handle is the host's view of the same object, so the window can be torn down
    // in any order without leaving a surface that names a dead engine.
    d->surface = d->engine->createArea(d->engine);
    // The area's picture (see Viewer): the control's own view, registered with the default request but neither a
    // chain nor a declaration - the first attach is where that becomes a picture, so a host that never touches the
    // viewer pays no build until there is an area to draw into.
    d->viewer  = std::make_unique<Viewer>(d->engine, d->surface, d->view);

    // Backend diagnostics become log records: a windowed app never shows stderr, and a rejected geometry, a
    // fallback shader or an off-screen target that could not be built would otherwise go unseen.
    d->engine->setDiagnosticSink([](const vn::graphics::RenderDiagnostic& diagnostic) {
        const std::string message = diagnostic.message.as_std_str();
        switch (diagnostic.severity) {
        case vn::graphics::DiagnosticSeverity::Error: VN_LOGE("[graphics] {}", message); break;
        case vn::graphics::DiagnosticSeverity::Warning: VN_LOGW("[graphics] {}", message); break;
        case vn::graphics::DiagnosticSeverity::Info: VN_LOGI("[graphics] {}", message); break;
        }
    });

    // The constructor only assembles: it **picks no backend and does not attach** here. The first attach is queued for
    // the event loop's first turn (the fallback), so the host's synchronous "configure right after new" code
    // (engine()->setDevice(), view()->setOptions(), installing content) naturally runs before it - which is exactly the
    // order the SDK documents (construct => setDevice() => init()), and the reason that configuration window is always
    // open.
    //
    // The fallback does not compete: a host that calls init()/initAsync() explicitly (synchronous, idempotent)
    // attaches at once, and window events (show / resize / handle recreation) still take their turn. Whichever
    // arrives first wins.
    QTimer::singleShot(0, this, [this] { init(); });

    // A window moving to another screen can change the device pixel ratio without changing the logical size: the
    // deferred update is where both are settled (see handleResized / handleUpdate).
    QObject::connect(this, &QWindow::screenChanged, this, [this](QScreen*) { noteSurfaceUsable(); });
}

SurfaceWindow::~SurfaceWindow()
{
    delete d;
}

vn::sptr<vn::graphics::RenderEngine> SurfaceWindow::engine() const
{
    return d->engine;
}

vn::sptr<vn::graphics::SceneView> SurfaceWindow::view() const
{
    return d->view;
}

vn::sptr<vn::graphics::RenderArea> SurfaceWindow::area() const
{
    return d->surface;
}

Viewer* SurfaceWindow::viewer() const
{
    return d->viewer.get();
}

vn::windowing::NativeWindowHandle SurfaceWindow::nativeHandle() const
{
    const auto value = reinterpret_cast<void*>(winId());
    return value != nullptr ? vn::windowing::NativeWindowHandle{ value, kQtNativeApi } : vn::windowing::NativeWindowHandle{};
}

SurfaceWindow::SurfaceState SurfaceWindow::state() const
{
    return d->state;
}

String SurfaceWindow::failureReason() const
{
    return d->failure_reason;
}

vn::async::Task<bool> SurfaceWindow::initAsync()
{
    // The awaitable spelling of init() for a caller that is already a coroutine. Nothing is handed to the pool: the
    // native window is the one thing the backend's own initialize() needs and it exists as soon as the surface does,
    // so this completes without suspending (see the declaration).
    co_return init();
}

void SurfaceWindow::armRecreateHatch()
{
    if (d->recreate_hatch_armed) {
        return;
    }
    if (const char* recreate_ms = std::getenv("VN_RECREATE_SURFACE_MS"); recreate_ms != nullptr && *recreate_ms != '\0') {
        d->recreate_hatch_armed = true;
        const int delay_ms      = std::atoi(recreate_ms);
        QTimer::singleShot(delay_ms, this, [this] { recreateArea(); });
    }
}

String SurfaceWindow::useDefaultBackend()
{
    // A FALLBACK, NOT A DECISION: this runs only when the engine has no backend of its own, so (a) a host that set
    // one through engine()->setDevice() is never overridden, and (b) a backend registered AFTER an attempt (a plugin
    // loaded late, a host that installs one later) is still picked up by the next attach instead of being locked out
    // by a decision made too early.
    if (d->engine->device() != nullptr) {
        return {};
    }

    // A default orbit manipulator (bound to the view's camera and scene) is
    // provided lazily by the SceneView on first input / fit; the view forwards
    // window input events to it, so nothing is wired here.

    // WHICH BACKEND IS NOT THE REGISTRY'S DECISION. This used to take entries().front(): that vector is ordered by
    // NAME, so the renderer was picked by the alphabet (an entry named "aa" would sort first) and such a plugin would
    // have switched every window without a single line changing (G4 - a default a reader cannot find is not a
    // contract). The application states its backend (RenderControl::setDefaultBackendName); chooseBackend owns the rule
    // for "stated none", and every refusal names what IS registered so the host can get it right from the message.
    const auto& registry = vn::graphics::RenderBackendRegistry::instance();
    const auto  entries  = registry.entries();
    const BackendChoice choice = chooseBackend(entries, RenderControl::defaultBackendName());
    if (!choice.refusal.empty()) {
        return choice.refusal;
    }

    // THE HOST OWNS THIS WINDOW, SO IT SAYS SO WHEN THE DEVICE IS MADE (DevicePresentation::Handle): the SDK's
    // default is Probe, and a Probe device owns a window of its own and refuses a host's handle by name - which is
    // exactly the pair this control is, since the attach below hands it `nativeHandle()` and every frame presents
    // into Qt's window (`windowing-design.md` 2.6). The handle is the creation input, so it is read here rather
    // than left for createSurfaceTarget() to contradict.
    const vn::graphics::DeviceDesc desc{ vn::graphics::DevicePresentation::Handle, nativeHandle() };
    if (vn::sptr<vn::graphics::RenderBackend> backend = registry.create(choice.name, desc); backend != nullptr) {
        d->engine->setDevice(std::move(backend));
        return {};
    }

    // The registry answered this name a moment ago and does not now (a plugin unloaded in between): say that instead
    // of reporting the backend as absent, which would be a different defect.
    return String(u8"the render backend \"") + choice.name + u8"\" could not be created";
}

void SurfaceWindow::setContinuousRendering(bool on, int interval_ms)
{
    if (!on) {
        if (d->continuous != nullptr) {
            d->continuous->stop();
        }
        return;
    }

    // A tick period of zero/negative would be "as often as the event loop lets you", which is a busy loop, not a
    // frame rate: the caller states a period and gets at least a millisecond of it.
    if (interval_ms < 1) {
        interval_ms = 1;
    }
    if (d->continuous == nullptr) {
        d->continuous = new QTimer(this);
        QObject::connect(d->continuous, &QTimer::timeout, this, [this] { tickContinuous(); });
    }
    d->continuous->setInterval(interval_ms);
    if (!d->continuous->isActive()) {
        d->continuous->start();
    }
}

void SurfaceWindow::tickContinuous()
{
    // Two "nothing to do" cases, both of which make the tick free instead of an invisible cost:
    //  - no session yet (or one being recreated): there is no device to draw with, and the attach's own frame is
    //    what brings the first picture, not a timer;
    //  - the native surface is not exposed: a hidden dock tab or a minimized window would otherwise keep the GPU
    //    busy drawing frames nobody can see. A host that wants them anyway (a background render target) drives
    //    renderFrame() itself.
    if (!d->backend_live || !isExposed()) {
        return;
    }
    renderFrame();
}

vn::graphics::SceneView* SurfaceWindow::routedView(int, int)
{
    // ONE AREA, ONE PICTURE: this surface draws through the one view it hosts, so every event belongs to it and
    // there is nothing to route. (A host that wants several pictures at once brings its own passes and their own
    // sub-viewports - the engine never manages layout.)
    return d->view.get();
}

void SurfaceWindow::pushToView(vn::graphics::SceneView* target, const vn::windowing::MouseEvent& event)
{
    if (target != nullptr) {
        target->pushEvent(event);
    }
}

void SurfaceWindow::pushToView(vn::graphics::SceneView* target, const vn::windowing::ScrollEvent& event)
{
    if (target != nullptr) {
        target->pushEvent(event);
    }
}

void SurfaceWindow::pushToView(vn::graphics::SceneView* target, const vn::windowing::KeyEvent& event)
{
    if (target != nullptr) {
        target->pushEvent(event);
    }
}

void SurfaceWindow::handleMouse(const vn::windowing::MouseEvent& event)
{
    // A right press starts a pan drag; a release within 6 px of it is a click and opens the context menu.
    const bool is_right = event.button == vn::windowing::MouseButton::Right;
    if (is_right) {
        if (event.pressed) {
            d->right_press_active = true;
            d->right_press_x      = event.x;
            d->right_press_y      = event.y;
        }
        else if (d->right_press_active) {
            d->right_press_active = false;
            const double dx       = event.x - d->right_press_x;
            const double dy       = event.y - d->right_press_y;
            if ((dx * dx + dy * dy) < 36.0) { // within 6 px: a click
                const int click_x = static_cast<int>(event.x + 0.5);
                const int click_y = static_cast<int>(event.y + 0.5);
                QTimer::singleShot(0, this, [this, click_x, click_y] { showContextMenu(Point{ click_x, click_y }); });
            }
        }
    }

    const bool is_press   = event.pressed && event.button != vn::windowing::MouseButton::None;
    const bool is_release = !event.pressed && event.button != vn::windowing::MouseButton::None;

    // A PRESS captures the view, and holds it until every button is up: a drag that leaves the surface keeps
    // steering it, and the held reference keeps that view alive while it is being steered even if the host lets go
    // of its own. Per button, so one button coming up does not end another button's drag (a view that never saw its
    // release would keep steering its camera on pure hover afterwards) - both steer the same view, which is what
    // "one area, one picture" means for input.
    if (is_press) {
        const auto index = static_cast<std::size_t>(event.button);
        d->held_buttons |= Impl::bitFor(event.button);
        d->last_press            = event.button;
        d->captured_views[index] = d->view;
    }

    // Where this event goes: the view a held button captured (so a release lands on the view that STARTED that
    // drag, wherever the pointer has wandered), else the surface's own view.
    vn::graphics::SceneView* target = event.button != vn::windowing::MouseButton::None ? d->captureFor(event.button) : nullptr;
    if (target == nullptr) {
        target = d->dragTarget();
    }
    if (target == nullptr) {
        target = routedView(event.x, event.y);
    }

    // The view is render-on-demand: without a frame here, orbit/pan/zoom would move the camera and show nothing.
    // A pure hover (no button held) normally only refreshes an active drag; navigation chrome (the ViewCube) also shows
    // hover feedback, so a surface with one requests a coalesced frame on hover moves.
    pushToView(target, event);
    if (is_release) {
        d->captured_views[static_cast<std::size_t>(event.button)] = nullptr; // this drag is over
        d->held_buttons &= ~Impl::bitFor(event.button);
        if (d->held_buttons == 0u) {
            d->last_press = vn::windowing::MouseButton::None;
        }
    }
    if (event.button != vn::windowing::MouseButton::None || d->held_buttons != 0u) {
        renderFrame();
    }
    else if (target != nullptr && target->hasNavigationChrome()) {
        requestFrame();
    }
}

void SurfaceWindow::handleScroll(const vn::windowing::ScrollEvent& event)
{
    // A wheel notch is instantaneous - there is no drag to hold - so it goes to the area's view.
    pushToView(routedView(static_cast<int>(event.x), static_cast<int>(event.y)), event);
    renderFrame();
}

void SurfaceWindow::handleKey(const vn::windowing::KeyEvent& event)
{
    // A key has no position: it goes to the view the pointer captured (a keyboard modifier during a drag belongs
    // to that drag), else to the area's view.
    vn::graphics::SceneView* target = d->dragTarget();
    pushToView(target != nullptr ? target : d->view.get(), event);
    renderFrame();
}

void SurfaceWindow::handleDestroyed()
{
    // Qt replaces the native platform window (layout change, screen change, reparent) - the session is NOT torn
    // down with it: the new handle is re-announced (WindowPresentTarget::setWindowHandle), so the device
    // and every compiled pipeline stay. Marking the surface unusable keeps frames off the dead window.
    d->surface_ok = false;

    // Pending claims nothing about the screen, which is what makes the control hide the area again: a visible
    // window container without a frame in it is a hole. The next attach republishes Presenting.
    setState(SurfaceState::Pending);
}

void SurfaceWindow::noteSurfaceUsable()
{
    d->surface_ok = true;
    // A surface that merely BECAME usable does not attach here: the deferred update is where both the resize and
    // the follow of a recreated window are settled (see handleUpdate()).
    scheduleUpdate();
}

void SurfaceWindow::handleResized(int width, int height)
{
    // The device pixel ratio is part of "the surface changed": a window dragged to a screen with another scale
    // factor has to re-announce its geometry even when the logical size is identical.
    const double ratio = devicePixelRatio();
    if (width == d->last_width && height == d->last_height && ratio == d->last_ratio) {
        return;
    }
    d->last_width  = width;
    d->last_height = height;
    d->last_ratio  = ratio;
    // THE PICTURE IN THE SURFACE NO LONGER MATCHES IT: it was drawn at the old size (or the old scale factor), and the
    // frame that serves this change has not presented yet. Warming is that fact stated - the area keeps showing the
    // last picture (that is what there is), and a present that fails before the serving frame is expected rather than
    // alarming (see SurfaceState). The serving frame promotes it back to Presenting.
    if (d->state == SurfaceState::Presenting) {
        setState(SurfaceState::Warming);
    }
    noteSurfaceUsable();
}

void SurfaceWindow::feedSurfaceSize(int width, int height)
{
    const double ratio = devicePixelRatio();
    // WHAT WAS ANNOUNCED IS WHAT THE SURFACE HAS: recording it here is what makes the next report COMPARABLE. The first
    // resize after an attach usually repeats the size the attach already fed, and that is not a change - without this
    // record it would look like one, and demote a surface that never moved (see handleResized).
    d->last_width  = width;
    d->last_height = height;
    d->last_ratio  = ratio;
    // Size AND ratio, stated once on the SURFACE: the size of the thing the picture ends up in is a fact about
    // it, so it is recorded there and fanned out to the view that presents it (see RenderArea::resize).
    d->surface->resize(width, height, ratio);
    // This surface's own view is fed separately ONLY when it does not present (a host declared a main pass of its
    // own, so nothing fans out to it): its geometry would otherwise stay at whatever it last saw.
    if (d->view != nullptr && !d->view->hasSurface()) {
        d->view->resize(width, height, ratio);
    }
}

void SurfaceWindow::scheduleUpdate()
{
    if (d->resize_pending) {
        return;
    }
    d->resize_pending = true;
    // After the current layout pass, not inside the resize dispatch: a backend that rebuilds its swapchain from
    // the window's real client rect would keep the old size mid-layout (see handleUpdate()).
    QTimer::singleShot(0, this, [this] { handleUpdate(); });
}

void SurfaceWindow::handleUpdate()
{
    d->resize_pending         = false;
    d->repair_frame_requested = false; // this update IS a frame at the settled size - no extra repair frame is due
    const int                              w      = width();
    const int                              h      = height();
    const vn::windowing::NativeWindowHandle handle = nativeHandle();

    // Nothing to update while the surface is not there (Qt destroying/recreating the platform window, or the
    // window not laid out): the surface events that follow bring this back in.
    if (!d->surface_ok || !handle.isValid() || w <= 0 || h <= 0) {
        return;
    }

    if (handle != nativeTargetHandle()) {
        // The window Qt shows now is not the one this area is bound to: a recreated platform window (which an
        // established session follows), or a first attach that had no usable window yet. Both attach here.
        init();
        return;
    }

    // The resize: swapchain at the final size, view aspect, ONE frame at that size - and no frame before the
    // layout step. A present before it would be the OLD picture stretched to the new aspect (a fullscreen program
    // samples its source through vn_uv), and the frame that follows snaps it back; that was tried on Windows and
    // rejected in favour of never showing a distorted picture (the grown part of the client area is simply filled
    // by this frame). See .ai/memory/graphics.md (2026-09-17).
    //
    // NO WAIT OF ITS OWN IS NEEDED HERE: the size handed to the area reaches the view's chain, whose resize is a
    // chain commit and waits for the frame in flight (PlanWait::Wait) - the same wait the frame() below takes, taken
    // by the party that changes the pass table. A surface whose view owns no chain lays out nothing and waits for
    // nothing.
    feedSurfaceSize(w, h);
    renderFrame();
}

bool SurfaceWindow::init()
{
    // The one attach, and the entry point: idempotent while the session is bound to the surface the window reports
    // NOW - after Qt recreated the platform window this has to re-attach (a re-announce, so the backend can move)
    // rather than report the old attach as current.
    if (d->backend_live && nativeHandle() == nativeTargetHandle()) {
        return true; // Already bound to this very surface (backend_live implies has_session).
    }

    if (d->state == SurfaceState::Failed) {
        // An explicit attach is the caller saying "try again": clear the verdict and let this attempt speak for
        // itself.
        d->failure_reason.clear();
        setState(SurfaceState::Pending);
    }

    // The area's picture: this control's viewer declares it unless a pass the host declared presents it instead
    // (see Viewer::takeArea). That happens BEFORE the backend check on purpose: which passes
    // draw a view is decided by the pipeline it adopted, not by a device - a host with no backend registered still
    // has a view with a pipeline it can inspect (and the pass is what the backend will draw when it does come up).
    d->viewer->takeArea();

    // No backend yet? Attach the one the application named (or the only registered one); a host that wants its own
    // sets it on the engine before this.
    if (const String why = useDefaultBackend(); !why.empty()) {
        // Nothing to attach to at all, and waiting will not change that, so say it once instead of staying Pending
        // forever. The reason is the host's answer to "why is my render area empty?" - and it names what it is about
        // (a backend the application named that is not registered, or several registered and none named).
        failAttach(why);
        return false;
    }

    // Test hatch: force a platform-window recreation after VN_RECREATE_SURFACE_MS, once per session (following a
    // recreated window re-enters here, and re-arming would recreate it forever). See recreateArea().
    armRecreateHatch();

    // THE DEVICE AND THE SURFACE BELONG TO THE ENGINE'S SIDE OF THE SEAM (design graphics-threading.md 2.12): a
    // frame's engine half records into the swapchain that hangs off these objects, and moving or replacing them
    // while it does is undefined behaviour, not a wrong picture. So an attach WAITS for the frame in flight first,
    // and with no bound: a frame slower than any timeout is still a frame the attach must not land in
    // (waitBetweenFrames). Inline (the default) it is a no-op, because a frame and its attach are the same thread.
    d->engine->waitBetweenFrames();

    const vn::windowing::NativeWindowHandle handle = nativeHandle();
    if (!handle.isValid() || width() <= 0 || height() <= 0) {
        // Defer: attaching to a dead or empty handle is worse than waiting. The surface events that follow bring
        // the caller back (a first attach is retried by handleUpdate(), an established session follows the window).
        if (!d->deferral_logged) {
            // Once per session: this line is the answer to "why is my render area empty?". It also says how long
            // the caller's own startup kept the surface unusable.
            d->deferral_logged = true;
            VN_LOGI("[RenderControl] waiting for a usable surface ({}x{}, {} ms after construction)",
                    width(),
                    height(),
                    elapsedMs(d->created_at));
        }
        return d->backend_live;
    }
    if (d->has_session && handle != nativeTargetHandle()) {
        // The platform window was recreated: re-announce the new handle on the TARGET (WindowPresentTarget::
        // setWindowHandle) instead of tearing the session down, so the device and every compiled pipeline stay.
        VN_LOGI("[RenderControl] the render surface was recreated: re-announcing the new handle so the backend can follow it");
    }
    // The window this area is presented through belongs to the AREA, and the DEVICE is what makes the target that
    // names it (RenderDevice::createSurfaceTarget): the device is the party that knows whether it presents at all
    // and whether this window is already taken, and it answers why when it hands none out. A FIRST attach asks for
    // one (before the session comes up, which is what a Vulkan device needs); a window Qt recreated is MOVED onto
    // the target the area already holds - the device, its caches and every compiled pipeline stay behind that.
    if (d->surface->target() == nullptr) {
        const vn::graphics::SurfaceTargetResult answer = d->engine->device()->createSurfaceTarget(handle);
        if (answer.ok()) {
            d->surface->bindTarget(answer.target);
        }
        else {
            failAttach(targetRefusalReason(answer.status));
            return false;
        }
    }
    else {
        d->surface->target()->setWindowHandle(handle);
    }

    // The size the surface has NOW goes to the SURFACE first: the surface owns it (PresentTarget::resize's authority
    // order), and it is what the device creates its window at. Announcing it after the device came up would buy a
    // swapchain rebuild - a counted device stop - for a size the window could have been born at.
    feedSurfaceSize(width(), height());

    // THE DEVICE BELONGS TO ITS CREATOR (RenderDevice::initialize): the area's target (a creation input) and the
    // announced size are in place, so the device is brought up HERE - and again on every attach, because that is
    // also what FOLLOWS a re-announced window (the engine, which only borrows the device, never drives this).
    // A device that does not come up is a RETRYABLE refusal, not a verdict: the reason is on the diagnostics channel
    // and the surface stays Pending, which is the same answer this attach gave when the engine drove the session.
    d->backend_live = d->engine->device()->initialize() && d->engine->initialize();

    if (!d->backend_live) {
        // This platform will not attach to a surface that is not on screen (Wayland): ask the control to show the
        // area so the next attach can use it. Said out loud once - it also explains a longer startup there.
        if (!d->needs_visible_surface) {
            d->needs_visible_surface = true;
            VN_LOGI("[RenderControl] attaching to a surface that is not on screen failed: this platform wants a visible window, "
                    "showing the surface so the next attach can use it");
            if (on_needs_visible_surface) {
                on_needs_visible_surface();
            }
        }
        return false;
    }

    // The attach's own timing, on its own line: this is the device + session + pipeline build, the half a startup
    // cares about (the frame below is the other half, and the Presenting transition logs it).
    VN_LOGI("[RenderControl] session up after {} ms (device, session and pipelines)", elapsedMs(d->created_at));
    d->has_session = true;
    // failureReason() is the answer only while the state is Failed: a session that comes up after a failed attempt
    // clears the old verdict, so a host that reports the reason cannot keep showing one for a running session.
    d->failure_reason.clear();
    // The size the surface has NOW goes to the frame and the view, so the frame below is built at it (undistorted
    // aspect, viewport tracking). At construction that is a placeholder size (measured 160x160 against the 752x480
    // of the settled window); the layout's real size arrives through handleUpdate() and is served in place.
    feedSurfaceSize(width(), height());
    // The frame the attach owes - the same frame as any other, and it is what pays the session's one-time build
    // (pass graphs, program slots, compiled pipelines - measured 183.6 ms for the demo's 5 slots).
    renderFrame();
    return true;
}

void SurfaceWindow::fitToScreen()
{
    // A FIT THAT FRAMES NOTHING LEAVES THE VIEW ALONE: the old fallback to `home()` turned a refused fit (no scene, an
    // empty box) into a different viewpoint, which reads as "fit to window changed my view". A host that wants the
    // construction view calls `SceneView::home()` itself.
    if (d->view != nullptr) {
        (void)d->view->fitToScreen();
    }
    renderFrame();
}

void SurfaceWindow::recreateArea()
{
    // destroy() + create() is how a platform window is recreated; the follow path does the rest.
    VN_LOGI("[RenderControl] test hatch: recreating the render surface");
    destroy();
    create();
    show();
    scheduleUpdate();
}

void SurfaceWindow::setContextMenuProvider(RenderControl::ContextMenuProvider provider)
{
    d->context_menu_provider = std::move(provider);
}

void SurfaceWindow::showContextMenu(const Point& click)
{
    if (d->view == nullptr || QApplication::activePopupWidget() != nullptr) {
        return;
    }

    // The menu is a generic GUI surface: the product populates its actions at the pointer, then the framework adds
    // its own view action after a divider. The menu trims empty dividers and submenus and closes on host teardown.
    Menu menu(d->host);
    if (d->context_menu_provider) {
        d->context_menu_provider(menu, click);
    }
    menu.addSeparator();
    const QPointer<SurfaceWindow> self(this);
    menu.addAction(vn::appfw::translate("appfw", "Fit to window"), [self] {
        if (self != nullptr) {
            self->fitToScreen();
        }
    });
    const QPoint global = mapToGlobal(QPoint(click.x, click.y));
    menu.exec(Point{ global.x(), global.y() });
}

void SurfaceWindow::requestFrame()
{
    // A REQUEST, not a draw: Qt posts QEvent::UpdateRequest and delivers it on the display's own tick, coalescing
    // every call made before it arrives into one frame - and delivering nothing while the window is not exposed.
    // The drawing half is in event(), not here: a caller that changed the picture must not be held in the frame.
    requestUpdate();
}

void SurfaceWindow::renderFrame()
{
    // A recreated platform window is the case this is for: follow it now rather than present to a window the
    // session is not bound to (acquireNextFrame() against the dead handle spams validation errors).
    const vn::windowing::NativeWindowHandle h = nativeHandle();
    if (!h.isValid()) {
        return;
    }
    if (d->has_session && h != nativeTargetHandle()) {
        init();
        return;
    }
    if (!d->backend_live) {
        // No session (never attached, or the last attempt failed): there is no device to draw with, so this frame
        // cannot put a picture in the surface - and "a frame is in the surface" is exactly what Presenting means,
        // and what makes the control show the area. Showing it without one would leave the hole the control's
        // hasPresented() says it never leaves on screen. The attach's own frame is the first picture; a host that
        // renders before attaching gets its frames from the attach. Same rule as setContinuousRendering()'s.
        return;
    }

    // NO FRAME OUTRUNS THE LAYOUT - the rule handleUpdate() states, enforced here, and only for a surface that HAS a
    // session: a resize that was noticed but not served means the size this frame would be laid out on is the old one,
    // while the swapchain is about to be rebuilt under it, so presenting it is a frame answered `Outdated` at best and
    // the old picture stretched over the new client area at worst. Serving the update IS the frame - it ends in
    // renderFrame() at the settled size. Before a session there is nothing to outrun: the attach feeds the size it
    // finds, and a frame asked for here stays the no-op the branch above describes.
    if (d->resize_pending) {
        handleUpdate();
        return;
    }

    // A PICTURE THAT DID NOT REACH THE SURFACE is noticed here, once per answer, and NOTHING is torn down for it - a
    // lost picture is a surface asking to be rebuilt, not a session to be replaced. WHAT REPAIRS IT IS NOT THIS METHOD:
    //   * the ENGINE already forgot the size it told the target, so the next frame re-announces the extent and the
    //     backend rebuilds the swapchain (see RenderEngine::runEngineHalf) - that is the common case;
    //   * a WINDOW that is really gone is the case the head of this method already handles: a new native handle
    //     re-attaches, and a null handle is not a frame at all.
    observePresentRecord();

    // THE HOST'S PUBLICATION, ONCE PER FRAME AND BEFORE THE FRAME IS BUILT: the view folds the content it owns into
    // immutable publications, and the frame that follows draws exactly those values (see SceneView::publishContent).
    // No wait and no bind is needed - a frame takes the publication that stood when it was BUILT, so one landing while
    // an earlier frame is being answered cannot change that frame's picture.
    //
    // THE OVERLAYS' OWN WORK RUNS FIRST (see FrameUpdate): a gizmo mirrors, a readout repaints, and what they publish
    // is what this frame draws - so update, then publish, then build.
    if (const vn::sptr<vn::graphics::SceneView> primary = view(); primary != nullptr) {
        // ONE CONTEXT FOR THE WHOLE FRAME (see FrameContext): the engine states the frame id, the interval and the
        // surface, and every overlay of this frame is handed that same value.
        primary->update(d->engine->frameContext());
        primary->publishContent();
    }

    d->engine->frame();
    if (d->state != SurfaceState::Presenting) {
        // THE FIRST PICTURE OF A SESSION is what lets the control SHOW the area, so this one is waited for, and with
        // no bound (waitBetweenFrames): it is the attach's own frame (that is where a session's first picture comes
        // from), and a heavy frame that outlasts any timeout is still the picture the control is waiting to show - a
        // timed-out wait would leave the area hidden with nothing asking for another frame. Inline the wait is a
        // no-op, because the frame was answered inside frame().
        d->engine->waitBetweenFrames();
        observePresentRecord();
        if (d->engine->presentRecord().outcome == vn::graphics::PresentOutcome::Presented) {
            setState(SurfaceState::Presenting);
        }
        return;
    }
    // STEADY STATE: a submitted frame is enough to keep the area on screen, and the NEXT tick's head is where a lost
    // picture is noticed (with a frame thread the answer to this frame arrives while the next one is built).
}

void SurfaceWindow::observePresentRecord()
{
    // ONE ANSWER IS LOOKED AT ONCE (the record's frame id is remembered), so a lost picture costs one transition and one
    // line, not one per tick - and a surface that stays broken does not turn the frame drive into a log.
    const vn::graphics::RenderEngine::PresentRecord seen = d->engine->presentRecord();
    if (seen.frame == d->seen_present_frame) {
        return;
    }
    d->seen_present_frame = seen.frame;
    // THE PICTURE THE USER CAN SEE is now this frame, so the view's pointer queries aim with THAT camera instead of the
    // live one (design N17): at low frame rate a press would otherwise resolve a pivot or a selection against a pose
    // that has not been shown yet. Empty (nothing presents the area) clears it, and a query falls back to the camera.
    if (vn::rptr<vn::graphics::SceneView> presented = d->surface->presentedView(); presented != nullptr) {
        presented->setPresentedCamera(d->engine->presentedCamera().value_or(vn::graphics::CameraSnapshot{}));
    }
    // THE TWO WAYS A PICTURE MISSES THE SURFACE ARE NOT THE SAME EVENT, and only one of them is worth a line.
    // #Outdated is the chain no longer matching the surface - a resize landing between a frame's acquire and its
    // present, which is what dragging a window looks like. The backend has already asked for a replacement and the
    // engine has forgotten the announced size; the rebuild happens on the NEXT frame. A resize normally queued that
    // frame already, but a surface whose extent moved without a Qt resize would otherwise keep the old picture for
    // good in this on-demand control - so ask for ONE repair frame, and no more until a frame gets through.
    if (seen.outcome == vn::graphics::PresentOutcome::Outdated) {
        VN_LOGD("[RenderControl] frame {} found the swapchain out of date: the next frame presents into the rebuilt one",
                seen.frame);
        if (!d->resize_pending && !d->repair_frame_requested) {
            d->repair_frame_requested = true;
            requestFrame();
        }
        return;
    }
    // A frame that reached its target (or had nothing to present into) ends an Outdated episode.
    if (seen.outcome == vn::graphics::PresentOutcome::Presented || seen.outcome == vn::graphics::PresentOutcome::Skipped) {
        d->repair_frame_requested = false;
        return;
    }
    if (seen.outcome != vn::graphics::PresentOutcome::Lost) {
        return;
    }
    // A LOST PICTURE BEFORE THE SURFACE HAS SETTLED IS EXPECTED, not alarming: a resize has been noticed and the frame
    // that serves it has not presented yet, so the surface is moving under the picture it holds and a refused present
    // is the ordinary shape of that moment. Warming is where that is normal; Presenting is where it is not.
    if (d->state != SurfaceState::Presenting) {
        VN_LOGI("[RenderControl] frame {} did not reach the surface (state {}): the frame that serves the surface "
                "change presents at the settled size",
                seen.frame,
                stateName(d->state));
        return;
    }
    // THE STATE DOES NOT CHANGE, and that is deliberate: `Presenting` is "a picture is in the surface", and the LAST
    // picture still is - hiding the area here would also stop the frames that repair it (a hidden window asks for none),
    // which turns a recoverable swapchain into a dead one. So this says it once and leaves the repair to the engine
    // (the next frame re-announces the size) and to the handle check at the head of the drive (a window that is gone).
    VN_LOGW("[RenderControl] frame {} did not reach the surface: the next frame re-announces "
            "the size so the backend rebuilds the swapchain",
            seen.frame);
}

void SurfaceWindow::setState(SurfaceState next)
{
    if (d->state == next) {
        return;
    }

    const SurfaceState previous = d->state;
    d->state                    = next;

    // One line per transition, with the elapsed time: "construction -> the attach's frame" is the number that says
    // whether a startup pays the device and pipeline build before its window exists.
    if (next == SurfaceState::Failed) {
        VN_LOGE("[RenderControl] surface {} -> {} after {} ms: {}",
                stateName(previous),
                stateName(next),
                elapsedMs(d->created_at),
                d->failure_reason.as_std_str());
    }
    else if (previous == SurfaceState::Pending || next == SurfaceState::Pending) {
        // A LINE ONLY FOR WHAT IS NEWS: a session's first picture (leaving Pending, which carries the startup number)
        // and a surface that went away (entering it, i.e. Qt replaced the platform window). Warming <-> Presenting is
        // one session moving a picture around - it happens twice per resize event while a window is dragged - so it
        // is debug, not a lifecycle line.
        VN_LOGI("[RenderControl] surface {} -> {} after {} ms (surface visible={}, exposed={})",
                stateName(previous),
                stateName(next),
                elapsedMs(d->created_at),
                isVisible(),
                isExposed());
    }
    else {
        VN_LOGD("[RenderControl] surface {} -> {} after {} ms", stateName(previous), stateName(next), elapsedMs(d->created_at));
    }

    if (on_state_changed) {
        on_state_changed(next);
    }
}

vn::windowing::NativeWindowHandle SurfaceWindow::nativeTargetHandle() const
{
    const vn::rptr<vn::graphics::WindowPresentTarget> target = d->surface->target();
    return target != nullptr ? target->nativeHandle() : vn::windowing::NativeWindowHandle{};
}

void SurfaceWindow::failAttach(String reason)
{
    d->failure_reason = std::move(reason);
    setState(SurfaceState::Failed);
}

bool SurfaceWindow::event(QEvent* event)
{
    // The one event kind QWindow has no protected handler for: the phases of the native platform surface.
    switch (event->type()) {
    case QEvent::PlatformSurface:
    {
        auto* e = static_cast<QPlatformSurfaceEvent*>(event);
        // Qt destroys and recreates the native platform window (a new HWND / xcb window) on
        // layout changes, screen changes and reparents: report both phases, and the session
        // keeps itself and moves onto the new surface on the second one.
        if (e->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) {
            handleDestroyed();
        }
        else if (e->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated) {
            noteSurfaceUsable();
        }
        break;
    }
    case QEvent::UpdateRequest:
        // The frame SurfaceWindow::requestFrame() asked for: drawn here, on the display's tick, so the request
        // stays coalesced and off the caller's stack (see requestFrame).
        renderFrame();
        break;
    default: break;
    }
    return QWindow::event(event);
}

void SurfaceWindow::resizeEvent(QResizeEvent* event)
{
    handleResized(event->size().width(), event->size().height());
    QWindow::resizeEvent(event);
}

bool SurfaceWindow::eventFilter(QObject* watched, QEvent* event)
{
    // The widget(s) whose events are forwarded here (RenderControl installs this filter on both the window
    // container and its own widget, since the container is hidden until a frame is in the surface): a resize is
    // what carries the surface's final size, a show is the "we have reached the screen" that a surface which has
    // not attached yet is waiting for.
    if (event->type() == QEvent::Resize) {
        handleResized(static_cast<QResizeEvent*>(event)->size().width(), static_cast<QResizeEvent*>(event)->size().height());
    }
    else if (event->type() == QEvent::Show) {
        scheduleUpdate();
    }
    return QWindow::eventFilter(watched, event);
}

void SurfaceWindow::mousePressEvent(QMouseEvent* event)
{
    handleMouse(toMouseEvent(*event, toMouseButton(event->button()), true));
    QWindow::mousePressEvent(event);
}

void SurfaceWindow::mouseReleaseEvent(QMouseEvent* event)
{
    handleMouse(toMouseEvent(*event, toMouseButton(event->button()), false));
    QWindow::mouseReleaseEvent(event);
}

void SurfaceWindow::mouseMoveEvent(QMouseEvent* event)
{
    handleMouse(toMouseEvent(*event, vn::windowing::MouseButton::None, false));
    QWindow::mouseMoveEvent(event);
}

void SurfaceWindow::wheelEvent(QWheelEvent* event)
{
    handleScroll(toScrollEvent(*event));
    QWindow::wheelEvent(event);
}

void SurfaceWindow::keyPressEvent(QKeyEvent* event)
{
    handleKey(toKeyEvent(*event, true));
    QWindow::keyPressEvent(event);
}

void SurfaceWindow::keyReleaseEvent(QKeyEvent* event)
{
    handleKey(toKeyEvent(*event, false));
    QWindow::keyReleaseEvent(event);
}

void SurfaceWindow::focusOutEvent(QFocusEvent* event)
{
    // A surface that loses the focus may never receive the release of the drag it is holding (Alt-Tab mid-drag), so the
    // gesture is ended here instead of leaving a tool - or the manipulator - waiting for an event that will not arrive
    // (design graphics-interaction.md C12 / P12). Nothing is committed.
    d->right_press_active = false; // a right click whose release will never arrive must not open a menu later
    if (d->view != nullptr) {
        d->view->cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);
    }
    QWindow::focusOutEvent(event);
}

VN_APPFWGUI_NS_END
