#include <vine/appfw/gui/RenderControl.hpp>

#include <QVBoxLayout>
#include <QWidget>

#include <vine/appfw/gui/Viewer.hpp>

#include <vine/graphics/RenderArea.hpp>

#include "ControlData.hpp"
#include "SurfaceWindow.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(RenderControl, Control)

struct RenderControl::Impl : public ControlData {
    /// The surface and the render session on it. It is created bare and handed to the window
    /// container, which owns it from then on, so it lives exactly as long as this control's widget
    /// tree does.
    SurfaceWindow* surface = nullptr;
    /// The widget that holds the surface (a QWindowContainer). What the host sees of this control is this
    /// widget's visibility: a frame in the surface is what makes it worth showing (see the constructor).
    QWidget* container     = nullptr;
};

namespace
{

/// The backend name the application stated (see RenderControl::setDefaultBackendName). Process-wide, like the registry it is
/// read against: every surface in the process attaches to the same backend, and the host writes this once, at startup,
/// before anything has attached.
String s_default_backend_name;

} // namespace

String RenderControl::defaultBackendName()
{
    return s_default_backend_name;
}

void RenderControl::setDefaultBackendName(const String& name)
{
    s_default_backend_name = name;
}

RenderControl::RenderControl()
  : Control(new Impl(), new QWidget())
{
    auto* data = dptr();

    // The surface is built here, where the control can simply keep it: Qt exposes no accessor for the
    // window inside a QWindowContainer (the container is not the window, and its own windowHandle() is
    // null), so a factory that only returned the host widget would leave the surface to be looked up
    // again - a round-trip this does not need.
    data->surface = new SurfaceWindow(impl<QWidget>());

    // A QWidget-based host embeds the surface through a window container, which is laid out to fill the
    // host: the native window is then exactly the area this control was given, wherever the host puts it.
    auto* container = QWidget::createWindowContainer(data->surface, impl<QWidget>());
    auto* layout    = new QVBoxLayout(impl<QWidget>());
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(container);
    data->container = container;

    // The area shows render output exactly when a frame is in the surface, and this widget is where that rule
    // lives. Qt's window container fills its own rectangle with Qt::TRANSPARENT - it punches a hole for the native
    // child window it holds - so painting a background here is pointless (that fill is erased in the same pass)
    // and a *visible* container that has no frame in it is a hole whatever is behind the window shows through.
    // Hidden, the widget is not painted at all: there is no hole, and the window's own background shows in its
    // place. The container also owns the embedded window's visibility (Qt shows and hides it together with the
    // container), so nothing has to be called on the surface itself.
    container->setVisible(false);

    // The host widget is the one that reports resizes and shows to the surface, and the only one that has to: the
    // container is laid out to fill it exactly (margins 0), so their sizes never differ, and the native window's own
    // resize arrives on the window itself (SurfaceWindow::resizeEvent). Watching the host is also what makes a
    // control that has not attached yet work at all: its container is HIDDEN until a frame is in the surface (see
    // below), Qt sends no show event to a hidden child, and the host's own show is the "we have reached the screen"
    // an unattached control waits for.
    impl<QWidget>()->installEventFilter(data->surface);

    // Everything below is forwarding. The state signal is the one part of it that has to be relayed
    // rather than merely passed on: transitions are decided on the surface, and the control re-publishes
    // them so hosts keep the single subscription point this class documents - and shows or hides the area
    // with them, which is what the host observes as "there is a picture" / "there is nothing yet".
    data->surface->on_state_changed = [this](SurfaceState state) {
        auto* data = dptr();
        // A picture is in the surface: the area can show it. Warming counts too - there IS a picture, it is simply the
        // one from before the last resize; hiding the area here would stop the very frames that serve that resize (a
        // hidden window asks for none) and leave a hole on screen. Only Pending means there is nothing to show at all
        // (a platform window is being replaced), so the area goes back into the background.
        data->container->setVisible(state == SurfaceState::Presenting || state == SurfaceState::Warming);
        state_changed.trigger(state);
    };
    data->surface->on_needs_visible_surface = [this] {
        // The platform wants a surface that is on screen before it will attach (see SurfaceWindow): showing the
        // area is the only way to give it one, hole and all.
        dptr()->container->setVisible(true);
    };
}

RenderControl::~RenderControl()
{
    // Stop listening before the base destroys the widget: the window outlives this body by a moment,
    // and its teardown reports the platform surface going away. Nothing is freed here - the Impl is
    // the object UIElement keeps in its d and releases with the rest of the control.
    auto* data = dptr();
    if (data != nullptr && data->surface != nullptr) {
        data->surface->on_state_changed         = nullptr;
        data->surface->on_needs_visible_surface = nullptr;
    }
}

vn::sptr<vn::graphics::RenderEngine> RenderControl::engine() const
{
    return dptr()->surface->engine();
}

void RenderControl::setFrameThreading(vn::graphics::FrameThreading mode)
{
    // The engine owns the decision (and the thread); this is the control's spelling of it, so a host that owns a
    // control does not have to reach for engine()->... to ask for the one thing that changes how frames are driven.
    if (const vn::sptr<vn::graphics::RenderEngine> engine = this->engine(); engine != nullptr) {
        engine->setFrameThreading(mode, engine);
    }
}

vn::graphics::FrameThreading RenderControl::frameThreading() const
{
    const vn::sptr<vn::graphics::RenderEngine> engine = this->engine();
    return engine != nullptr ? engine->frameThreading() : vn::graphics::FrameThreading::Inline;
}

vn::sptr<vn::graphics::SceneView> RenderControl::view() const
{
    return dptr()->surface->view();
}

vn::sptr<vn::graphics::RenderArea> RenderControl::area() const
{
    return dptr()->surface->area();
}

Viewer* RenderControl::viewer() const
{
    return dptr()->surface->viewer();
}

ViewerOptions RenderControl::viewerOptions() const
{
    // This control's own view: one control hosts one render area, and one area draws one picture (see Viewer).
    return viewer()->viewerOptions();
}

bool RenderControl::setRecipe(const PipelineRecipe& recipe)
{
    return viewer()->setRecipe(recipe);
}

bool RenderControl::setStyle(const ViewStyle& style)
{
    return viewer()->setStyle(style);
}

bool RenderControl::setShadingMode(vn::graphics::ShadingMode mode)
{
    return viewer()->setShadingMode(mode);
}

bool RenderControl::init()
{
    return dptr()->surface->init();
}

vn::async::Task<bool> RenderControl::initAsync()
{
    return dptr()->surface->initAsync();
}

void RenderControl::setContinuousRendering(bool on, int interval_ms)
{
    dptr()->surface->setContinuousRendering(on, interval_ms);
}

void RenderControl::renderFrame()
{
    dptr()->surface->renderFrame();
}

void RenderControl::requestFrame()
{
    dptr()->surface->requestFrame();
}

void RenderControl::fitToScreen()
{
    dptr()->surface->fitToScreen();
}

double RenderControl::devicePixelRatio() const
{
    return dptr()->surface->devicePixelRatio();
}

RenderControl::SurfaceState RenderControl::state() const
{
    return dptr()->surface->state();
}

bool RenderControl::hasPresented() const
{
    // The states a caller stops waiting in: a frame is in the surface (which is how the surface came on screen) - at
    // the settled size or not, the picture exists - or the backend cannot come up at all. Warming is one of them on
    // purpose: the caller is waiting for "something to show", and a probe frame already is something to show.
    const SurfaceState current = state();
    return current == SurfaceState::Presenting || current == SurfaceState::Warming || current == SurfaceState::Failed;
}

String RenderControl::failureReason() const
{
    return dptr()->surface->failureReason();
}

inline auto RenderControl::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto RenderControl::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END
