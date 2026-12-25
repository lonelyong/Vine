#pragma once
#include "graphics_global.hpp"

#include <vine/windowing/NativeWindowHandle.hpp>

#include "PresentTarget.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief A presenter that IS a platform window: PresentTarget plus the window's own two questions.
 *
 * @details
 * - WHY THE WINDOW FACE IS SEPARATE. Everything a FRAME needs is on PresentTarget (a size, a present); a native
 *   handle is not one of them. Who asks for it is a host that owns the window: it compares the handle it has with the
 *   one the target is attached to (so it knows whether a re-announcement is needed) and it re-announces when the
 *   platform RECREATES the window underneath it - which MOVES the binding instead of rebuilding it, so the device,
 *   its caches and every compiled pipeline survive a window recreation. A presenter that is not a window (an encoder,
 *   a network sink, a file) has none of that, and the frame never asks.
 * - WHO HANDS ONE OUT. The DEVICE (RenderDevice::createSurfaceTarget, from the host's native handle): one presenter
 *   per window, because the platform allows one live swapchain per window, so a device that serves several windows
 *   hands out one per window and a device that presents nothing hands out none (it answers "no presentation"
 *   instead). The AREA holds it (RenderArea::bindTarget) and is what announces the host's window and size
 *   (RenderArea::resize, WindowPresentTarget::setWindowHandle), and the executor presents the frame it just ran
 *   through the presenter that frame named (see RenderFrameExecutor::executeFrame).
 * - THREAD [HOST SERIALIZED] (default): lifetime and call serialization follow the device's rules (`RenderDevice`).
 *   `resize` / `present` are the engine half's calls inside the frame interval; `setWindowHandle` is a host call
 *   made between frames (the host waits for the frame interval first, `.ai/design/graphics-threading.md` P3). A
 *   target outlives neither the window it is on nor the device that made it.
 */
class VN_GRAPHICS_API WindowPresentTarget : public PresentTarget {
  public:
    /** @brief Binds a native window this target presents through, tagged with the API that may interpret it.
     *
     * @details
     * - Called when the platform recreates the window a target is already on: the binding is MOVED to the new handle
     *   rather than rebuilt, so the device, its caches and every compiled pipeline survive a window recreation
     *   instead of being taken down and built again (see RenderDevice::createSurfaceTarget for the first window,
     *   which is a creation input rather than a move).
     * - The handle states its API (`NativeApi`): a target whose device cannot create a surface for that API refuses it
     *   instead of guessing, which is the failure `windowing-design.md` 6.4 describes.
     *
     * @param native_handle The window to present through; an invalid handle (`isValid()` false) detaches the target -
     *                      its window is gone, and every later call answers the truth instead of touching a dead surface.
     *                      A handle whose API this device cannot create a surface for detaches it the same way, and the
     *                      binding is dropped: announcing that window again is a fresh attempt, not a no-op.
     */
    virtual void setWindowHandle(vn::windowing::NativeWindowHandle native_handle) = 0;

    /** @brief Gets the native handle the target is currently attached to, tagged with its API.
     *
     * @details
     * - Answers "which surface am I on" for a host that has to notice the windowing system recreating that surface
     *   underneath the target: re-announcing through setWindowHandle() is how the target is moved to the new one, and
     *   this is how a host decides whether that is necessary.
     * - The API is part of the answer: a host window created by one library is never mistaken for another's, and a
     *   target that follows a window the device owns answers that window's API too.
     *
     * @return The handle the target is BOUND to; `isValid()` is false only while the target is detached (an invalid
     *         handle was announced, or the surface for a moved handle could not be created - see @ref setWindowHandle).
     *         A target that has not been attached yet still answers the handle it was created with.
     */
    virtual vn::windowing::NativeWindowHandle nativeHandle() const = 0;
};

VN_GRAPHICS_NS_END
