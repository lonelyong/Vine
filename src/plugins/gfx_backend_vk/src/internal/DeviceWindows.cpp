#include <vine/backend_vk/internal/DeviceWindows.hpp>

#include <memory>
#include <utility>

#include <vine/backend_vk/internal/DeviceCore.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>

VN_BACKEND_VK_NS_BEGIN

using vn::graphics::DevicePresentation;
using vn::graphics::DiagnosticCategory;
using vn::graphics::DiagnosticSeverity;
using vn::graphics::PresentTarget;
using vn::graphics::SurfaceTargetResult;
using vn::graphics::SurfaceTargetStatus;

namespace
{

/// @brief The size a Probe device's own window comes up at (the device-created window's default: 640x360).
constexpr int kProbeWindowWidth  = 640;
constexpr int kProbeWindowHeight = 360;

} // namespace

DeviceWindows::DeviceWindows(DeviceCore& owner_device) noexcept
  : owner_(owner_device)
{
}

WindowSystem& DeviceWindows::system()
{
    if (window_system_ == nullptr) {
        window_system_ = std::make_unique<WindowSystem>();
    }
    return *window_system_;
}

bool DeviceWindows::ensureOwnWindow(vn::String* why)
{
    if (own_window_ != nullptr) {
        return true; // one window per device: the call is idempotent
    }
    if (!ownsWindow()) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: this device does not own a window (DevicePresentation::Handle names the host's)");
        }
        return false;
    }
    // THE WINDOW IS THE MODULE'S (`windowing-design.md` 2.6): the backend names a title and a client size, and the
    // platform half creates the native window. No toolkit, no platform type here.
    vn::windowing::WindowOptions options;
    options.title                             = vn::String(u8"Vine (vk)");
    options.width                             = kProbeWindowWidth;
    options.height                            = kProbeWindowHeight;
    options.visible                           = true;
    vn::windowing::WindowCreateResult created = vn::windowing::createWindow(options);
    if (created.window == nullptr) {
        if (why != nullptr) {
            *why = created.reason.empty() ? vn::String(u8"vk: the device-owned window could not be created") : std::move(created.reason);
        }
        return false;
    }
    own_window_       = std::move(created.window);
    // THE CLOSE REQUEST IS RECORDED, NOT ACTED ON: the platform raises it inside `processEvents`, and the decision
    // (drop the window, detach the targets) belongs to the frame's start, after that dispatch returned.
    own_window_close_ = own_window_->closeRequested.connect([this] { own_window_close_requested_ = true; });
    return true;
}

void DeviceWindows::pump(const FrameGate::Exclusive& proof) noexcept
{
    if (own_window_ == nullptr) {
        return;
    }
    // THE MODULE NEVER PUMPS BY ITSELF (window contract N5): the owner calls this, once per presenting frame, on the
    // thread that owns the window.
    own_window_->processEvents(own_window_);
    if (!own_window_close_requested_) {
        return;
    }
    // THE OWNER DECIDES (N4): a close request on a window whose whole purpose is presenting ends the presentation.
    releaseOwnWindow(proof);
    // AND THE SESSION SAYS SO: `capabilities().presentation` answers "can this device present a picture right now"
    // (see Capabilities). The window is gone and its target is detached, so the answer is false until a host asks
    // again (`createSurfaceTarget` brings up a new window and sets it back to true).
    stopPresenting();
}

void DeviceWindows::releaseOwnWindow(const FrameGate::Exclusive& proof) noexcept
{
    own_window_close_.disconnect();
    own_window_close_requested_ = false;
    if (own_window_ == nullptr) {
        return;
    }
    // SURFACES FIRST, THE WINDOW LAST (`Window`'s own note): a `VkSurfaceKHR` still names the native window while the
    // window exists, so the targets detach before it goes. The frame already holds the exclusive body gate, so the
    // detach uses that proof instead of re-entering it.
    const vn::windowing::NativeWindowHandle own_handle = own_window_->nativeHandle();
    for (const auto& target : targets_) {
        if (target != nullptr && target->nativeHandle() == own_handle) {
            target->setWindowHandleWithProof({}, proof);
        }
    }
    own_window_.reset();
}

bool DeviceWindows::prepare(const vn::windowing::NativeWindowHandle handle, const bool surfaces_available)
{
    // THE WINDOW HALF'S CREATION INTENT IS `mode_` (set by setMode). Handle names the host's window (a wiring error
    // otherwise); Probe's own window is brought up HERE, before the instance exists, because the surface is created on
    // it and the physical device is judged against that surface (see DevicePresentation). No connection is opened yet:
    // the window system opens the one a handle's API needs when its surface is created (see WindowSystem), so a Probe
    // session holds the window's own display plus one surface connection, and a Win32 session holds none.
    presenting_.store(mode_ != DevicePresentation::None, std::memory_order_relaxed);
    // THE INSTANCE'S SURFACE CAPABILITY IS INDEPENDENT OF WHETHER A WINDOW IS PRESENT RIGHT NOW: a Handle device whose
    // creation handle is invalid still enables the surface extensions, so a valid handle supplied after
    // `initialize()` can attach instead of naming entry points the instance never loaded.
    // A SESSION THAT CANNOT PRESENT ANSWERS BEFORE IT MAKES A WINDOW: the surface extensions are a fact about this
    // machine, known before anything is created. A Probe device PROMISED a window, so a missing one is a failed session
    // (the same answer as a window that would not come up) instead of a visible window that never presents; a Handle
    // device keeps its session and runs the off-screen frames (the host may fix its window and ask again).
    if (presenting() && !surfaces_available) {
        const bool probe = ownsWindow();
        owner_.report(deviceDiagnostic(probe ? DiagnosticSeverity::Error : DiagnosticSeverity::Warning,
                                      probe ? DiagnosticCategory::InitFailed : DiagnosticCategory::UnsupportedRequest,
                                      u8"vk.window.present_unsupported",
                                      probe ? vn::String(u8"vk: the instance does not offer a surface extension the window a Probe device promised needs")
                                            : vn::String(u8"vk: the instance does not offer a surface extension a window needs; this device presents nothing")));
        if (probe) {
            return false;
        }
        stopPresenting();
    }
    if (presenting() && ownsWindow() && targets_.empty()) {
        vn::String why;
        if (!ensureOwnWindow(&why)) {
            // A PROBE DEVICE PROMISED A WINDOW (it is what the creation input says), so not having one is a failed
            // session rather than a quiet degradation - a host that wants the off-screen form asks for None.
            owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.window.own_window_failed",
                                          why.empty() ? vn::String(u8"vk: the device-owned (Probe) window could not be brought up") : std::move(why)));
            return false;
        }
        targets_.push_back(std::make_unique<WindowTarget>(system(), owner_.presentationService(), own_window_->nativeHandle()));
    }
    if (presenting() && mode_ == DevicePresentation::Handle && !handle.isValid() && targets_.empty()) {
        // ONE CODE, ONE EPISODE, ONE SEVERITY: the same `reports_.creation[Reports::Creation::HandleMissing]` episode createTarget
        // reads, and a Warning like the other off-screen degradations (the session keeps running; a Probe promise is
        // what fails the session, see present_unsupported above).
        if (reports_.creation[Reports::Creation::HandleMissing].shouldReport()) {
            owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                          DiagnosticCategory::UnsupportedRequest,
                                          u8"vk.window.handle_missing",
                                          u8"vk: DevicePresentation::Handle needs a valid native window handle; this device presents nothing"));
        }
        stopPresenting();
    }
    if (presenting() && mode_ == DevicePresentation::Handle && targets_.empty()) {
        // The SDK's Handle form names the window as a CREATION input; the target object exists before the instance so
        // the surface can be created as soon as it does.
        targets_.push_back(std::make_unique<WindowTarget>(system(), owner_.presentationService(), handle));
    }
    return true;
}

bool DeviceWindows::createSurfaces(const VkInstance instance)
{
    if (!presenting()) {
        return true;
    }
    // THE SURFACES, while the instance is the newest object: a Vulkan surface is created on the instance and is what
    // the physical device is judged against, which is why it exists before the device is picked.
    for (const auto& target : targets_) {
        vn::String why;
        if (!target->createSurface(instance, &why)) {
            const bool probe = ownsWindow();
            owner_.report(deviceDiagnostic(probe ? DiagnosticSeverity::Error : DiagnosticSeverity::Warning,
                                          probe ? DiagnosticCategory::InitFailed : DiagnosticCategory::UnsupportedRequest,
                                          u8"vk.window.surface_failed",
                                          why.empty() ? vn::String(u8"vk: the host window's surface could not be created") : std::move(why)));
            if (probe) {
                return false; // a Probe session promised its window and cannot silently continue off-screen
            }
            stopPresenting();
            break;
        }
    }
    return true;
}

bool DeviceWindows::attachSurfaces()
{
    if (!presenting()) {
        return true;
    }
    // THE TIMESLICE WHERE EACH TARGET IS BOUND: the device (and therefore its tables) exist, so each window's surface
    // can be created and checked against the queue. THE FIRST CHAIN IS OWED TO THE FIRST FRAME (see WindowTarget), so
    // a window that is temporarily unpresentable does not fail the session here. A target whose surface cannot be
    // created stays not-attached: the host still holds the object it was given, and every later call answers the truth.
    for (const auto& target : targets_) {
        vn::String why;
        if (!target->attach(&why)) {
            const bool probe = ownsWindow();
            // ONE CODE, ONE EPISODE: the same `reports_.creation[Reports::Creation::Attach]` createTarget reads, so the bring-up
            // refusal and a later target ask cannot report the same condition twice.
            if (reports_.creation[Reports::Creation::Attach].shouldReport()) {
                owner_.report(deviceDiagnostic(probe ? DiagnosticSeverity::Error : DiagnosticSeverity::Warning,
                                              probe ? DiagnosticCategory::InitFailed : DiagnosticCategory::UnsupportedRequest,
                                              u8"vk.window.attach_failed",
                                              why.empty() ? vn::String(u8"vk: the window target could not be attached to this device") : std::move(why)));
            }
            if (probe) {
                return false; // the device-owned window was the Probe promise (see createSurfaces)
            }
            stopPresenting();
            break;
        }
    }
    return true;
}

SurfaceTargetResult DeviceWindows::createTarget(const vn::windowing::NativeWindowHandle handle, const bool session_up)
{
    // A DISPLAY-LESS DEVICE ANSWERS SILENTLY: that is a first-class state, not a failure (see SurfaceTargetStatus).
    if (mode_ == DevicePresentation::None) {
        return SurfaceTargetResult(SurfaceTargetStatus::NoPresentation, nullptr);
    }

    // A HANDLE THAT NAMES NOTHING IS THE DEVICE'S OWN WINDOW on a Probe device (see DevicePresentation): created here
    // when the host asks before initialize() - the SDK's documented order - or when the device came up. A Handle
    // device has no window of its own, so an invalid handle there is wiring this device cannot repair.
    vn::windowing::NativeWindowHandle window_handle = handle;
    if (!window_handle.isValid()) {
        if (!ownsWindow()) {
            if (reports_.creation[Reports::Creation::HandleMissing].shouldReport()) {
                owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                              DiagnosticCategory::UnsupportedRequest,
                                              u8"vk.window.handle_missing",
                                              u8"vk: DevicePresentation::Handle needs a valid native window handle; this device presents nothing"));
            }
            return SurfaceTargetResult(SurfaceTargetStatus::UnsupportedSurface, nullptr);
        }
        vn::String why_window;
        if (!ensureOwnWindow(&why_window)) {
            if (reports_.creation[Reports::Creation::OwnWindow].shouldReport()) {
                owner_.report(
                    deviceDiagnostic(DiagnosticSeverity::Warning,
                                     DiagnosticCategory::UnsupportedRequest,
                                     u8"vk.window.own_window_failed",
                                     why_window.empty() ? vn::String(u8"vk: the device-owned (Probe) window could not be brought up") : std::move(why_window)));
            }
            return SurfaceTargetResult(SurfaceTargetStatus::UnsupportedSurface, nullptr);
        }
        window_handle = own_window_->nativeHandle();
    }
    else if (ownsWindow()) {
        // A PROBE DEVICE SERVES THE WINDOW IT MADE (see DevicePresentation): a host window is the Handle mode's
        // creation input, so a valid handle here is a mode this device did not choose - refused by name, once, instead
        // of leaving the surface creation to fail with a message about a window nobody asked this device to serve.
        if (own_window_ == nullptr || !(own_window_->nativeHandle() == window_handle)) {
            if (reports_.creation[Reports::Creation::ForeignWindow].shouldReport()) {
                owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                              DiagnosticCategory::UnsupportedRequest,
                                              u8"vk.window.foreign_window",
                                              u8"vk: this device owns its window (DevicePresentation::Probe); a host that brings its own states Handle"));
            }
            return SurfaceTargetResult(SurfaceTargetStatus::UnsupportedSurface, nullptr);
        }
    }
    for (const auto& target : targets_) {
        if (target->nativeHandle() == window_handle) {
            // THE ASK IS REFUSED, and the host already holds the target the first ask answered (see RenderDevice):
            // one window carries one live swapchain, so a second target would be a second owner of the same surface.
            // AND THE HOST HAS TO HEAR IT: createSurfaceTarget promises that the two refusals which are not "this
            // device presents nothing" are said once per episode, and a host that asked has to learn why the picture
            // it expected never appears.
            if (reports_.window[Reports::Window::Occupied].shouldReport()) {
                owner_.report(deviceDiagnostic(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::UnsupportedRequest,
                    u8"vk.window.occupied",
                    u8"vk: this device already serves that window - one window carries one live swapchain, so the second ask hands out no target"));
            }
            return SurfaceTargetResult(SurfaceTargetStatus::WindowOccupied, nullptr);
        }
    }

    auto target = std::make_unique<WindowTarget>(system(), owner_.presentationService(), window_handle);
    if (session_up) {
        vn::String reason;
        const DeviceFacts* facts = owner_.facts();
        const bool surfaces = facts != nullptr && facts->surface_extensions_enabled;
        const bool swapchain = facts != nullptr && facts->swapchain_enabled;
        if (!surfaces || !swapchain) {
            reason = !surfaces
                         ? vn::String(u8"vk: the session was created without surface extensions, so a window target cannot be attached to it")
                         : vn::String(u8"vk: the device was created without VK_KHR_swapchain, so a window target cannot present on it");
        }
        else if (!target->attach(&reason)) {
            reason = reason.empty() ? vn::String(u8"vk: the window target could not be attached to this device") : std::move(reason);
        }
        else {
            reason.clear();
        }
        if (!reason.empty()) {
            if (reports_.creation[Reports::Creation::Attach].shouldReport()) {
                owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                              DiagnosticCategory::UnsupportedRequest,
                                              u8"vk.window.attach_failed",
                                              std::move(reason)));
            }
            return SurfaceTargetResult(SurfaceTargetStatus::UnsupportedSurface, nullptr);
        }
        reports_.creation[Reports::Creation::Attach].rearm(); // the surface and swapchain exist: this episode is over
        // A target accepted after initialize() still means this session presents.
        presenting_.store(true, std::memory_order_relaxed);
    }
    // Before initialize(): the target only remembers the handle; the surface and swapchain are created when the
    // instance and the device exist (see Device::initialize).
    WindowTarget* raw = target.get();
    targets_.push_back(std::move(target));
    // A TARGET IS BEING HANDED OUT: every creation episode is over, so the next refusal is a new one (see
    // Reports).
    reports_.rearmCreation();
    return SurfaceTargetResult(SurfaceTargetStatus::Ok, raw);
}

WindowTarget* DeviceWindows::presenter(const PresentTarget* const present_to) const noexcept
{
    if (present_to == nullptr) {
        return nullptr;
    }
    const auto* const candidate = dynamic_cast<const WindowTarget*>(present_to);
    for (const auto& target : targets_) {
        if (target.get() == candidate) {
            return target.get();
        }
    }
    return nullptr;
}

VkSurfaceKHR DeviceWindows::presentationSurface() const noexcept
{
    return presenting() && !targets_.empty() ? targets_.front()->surfaceHandle() : VK_NULL_HANDLE;
}

void DeviceWindows::releaseTargets() noexcept
{
    targets_.clear();
    stopPresenting();
}


void DeviceWindows::reportPresenterMissing() noexcept
{
    if (reports_.window[Reports::Window::Presenter].shouldReport()) {
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                      DiagnosticCategory::UnsupportedRequest,
                                      u8"vk.window.presenter_missing",
                                      u8"vk: a window pass names no presenter this device handed out; it was left out"));
    }
}

void DeviceWindows::reportWindowNotReady(const WindowTarget& target) noexcept
{
    if (!reports_.window[Reports::Window::NotReady].shouldReport()) {
        return;
    }
    const WindowTarget::PresentationState state = target.presentationState();
    const vn::String message =
        state == WindowTarget::PresentationState::Detached
            ? vn::String(u8"vk: a window pass names this device's presenter, but the window is detached (its host window is gone, or the move to a new handle could not be rebuilt); the pass was left out")
        : state == WindowTarget::PresentationState::SurfaceLost
            ? vn::String(u8"vk: a window pass names this device's presenter, but its surface was lost; announce the window handle again")
        : state == WindowTarget::PresentationState::NotAttached
            ? vn::String(u8"vk: a window pass names this device's presenter, but it was never attached to this device (or its attach was refused); the pass was left out")
            : vn::String(u8"vk: a window pass names this device's presenter, but it has no live swapchain - the last (re)build produced none, and its own refusal was reported when it happened; the pass was left out");
    owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest, u8"vk.window.not_ready", message));
}

void DeviceWindows::reportAcquireFailure(const WindowTarget& target, const vn::String& why) noexcept
{
    const WindowTarget::PresentationState state = target.presentationState();
    if (state == WindowTarget::PresentationState::Detached || state == WindowTarget::PresentationState::NotAttached ||
        state == WindowTarget::PresentationState::SurfaceLost) {
        reportWindowNotReady(target);
        return;
    }
    if (reports_.window[Reports::Window::Acquire].shouldReport()) {
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                      DiagnosticCategory::UnsupportedRequest,
                                      u8"vk.window.acquire_failed",
                                      why.empty() ? vn::String(u8"vk: the window's next image could not be acquired") : why));
    }
}

void DeviceWindows::rearmPresenter() noexcept
{
    reports_.window[Reports::Window::Presenter].rearm();
}

void DeviceWindows::rearmNotReady() noexcept
{
    reports_.window[Reports::Window::NotReady].rearm();
}

void DeviceWindows::rearmAcquire() noexcept
{
    reports_.window[Reports::Window::Acquire].rearm();
}

void DeviceWindows::close(const FrameGate::Exclusive& proof) noexcept
{
    // THE SURFACES GO WHILE THEIR INSTANCE IS STILL VALID (a VkSurfaceKHR is a child of it, see releaseTargets);
    // THE WINDOW GOES AFTER THE SURFACES AND BEFORE THE CONNECTIONS: a VkSurfaceKHR still names the native window
    // while it exists, and the windowing module's own display is independent of the surface connections (see
    // WindowSystem's lifetime warning). Whether or not a Vulkan session came up: a window created before a failed
    // instance must not outlive it.
    releaseTargets();
    releaseOwnWindow(proof);
    if (window_system_ != nullptr) {
        window_system_->close();
        window_system_.reset();
    }
    // THE CREATION INTENT SURVIVES THE SESSION (see `Device::Device`): a shut-down Probe device still intends to
    // present when it is brought up again.
    presenting_.store(mode_ != DevicePresentation::None, std::memory_order_relaxed);
    reports_.rearmAll();
}

VN_BACKEND_VK_NS_END
