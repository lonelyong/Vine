#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <memory>
#include <span>

#include <volk.h>

#include <vine/String.hpp>
#include <vine/backend_vk/internal/WindowConnection.hpp>
#include <vine/windowing/NativeWindowHandle.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief One device session's surface services: the connections a `VkSurfaceKHR` is created on, and nothing else.
 *
 * @details
 * - WHY ONE OBJECT PER DEVICE. A window target needs two platform facts the Vulkan layer cannot invent: the connection
 *   a `VkSurfaceKHR` is created on, and the native handle it is created from. Both are the WINDOW SYSTEM's, so they live
 *   here, outlive every target made through them, and leave the device with one lifetime to obey (surfaces, then the
 *   connections).
 * - WHAT IT IS NOT. It does not create a window. A `Probe` device asks `windowing::createWindow()` and hands the
 *   handle here, so this backend owns no window of its own (`windowing-design.md` 2.6).
 * - THE PLATFORM SEAM. One file serves X11 (an xcb connection for `NativeApi::Xcb` handles and an Xlib display for
 *   `NativeApi::Xlib` handles, both reached with `dlopen` so the plugin keeps no build-time X dependency); Win32 serves
 *   `NativeApi::Win32` and needs no connection object. A platform this build does not serve answers false with a reason
 *   rather than pretending - the same honesty `SurfaceTargetStatus::UnsupportedSurface` carries; a handle whose API this
 *   build does not serve is refused BY NAME, not reinterpreted (`windowing-design.md` 2.7 / 6.4).
 * - A CONNECTION IS OPENED ON FIRST USE, by the surface that needs it (see @ref createSurface): a session that serves only
 *   a Qt host's xcb window never opens an Xlib display, and a Win32 session holds no connection at all. One rule for
 *   the whole seam - "the handle's API names the library, and the library is opened where the surface is created" - so
 *   there is no session-wide "can this machine present" answer that a later handle could contradict. An XCB
 *   connection that reports a fatal error is recreated by the next surface instead of being reused dead; an Xlib
 *   connection cannot be recovered (`windowing-design.md` 6.6).
 *
 * @note Not thread-safe as an object: surface creation and teardown reach it under the device's `body_gate`.
 *
 * @warning The connection must outlive every surface created through it: destroy the window targets, then @ref close -
 *          which is the order `Device::shutdown` states.
 */
class VN_BACKEND_VK_API WindowSystem final {
  public:
    WindowSystem();

    /** @brief Closes every connection this session opened (idempotent; the surfaces must be gone first). */
    ~WindowSystem();

    WindowSystem(const WindowSystem&)            = delete;
    WindowSystem& operator=(const WindowSystem&) = delete;

  public:
    /**
     * @brief Gets the instance extensions a surface needs on this build, or none where no window is served.
     *
     * @details
     * - Static because it is a fact about the BUILD, not a session: the device asks before an instance exists.
     * - On X11 both are named: `VK_KHR_xcb_surface` for the xcb window a UI host hands over and `VK_KHR_xlib_surface`
     *   for the Xlib window `windowing` creates - one session may serve either, and the instance enables what it gets.
     *
     * @return `{ "VK_KHR_win32_surface" }` on Win32, `{ "VK_KHR_xcb_surface", "VK_KHR_xlib_surface" }` on X11, and an
     *         empty span where no window is served.
     */
    static std::span<const char* const> instanceExtensions() noexcept;

    /**
     * @brief Closes every connection this session opened (idempotent; the surfaces must be gone first).
     */
    void close() noexcept;

    /**
     * @brief Creates the `VkSurfaceKHR` for @p window on @p instance, with the API the handle states.
     *
     * @details
     * - The handle decides which extension creates the surface: `NativeApi::Xcb` uses `vkCreateXcbSurfaceKHR` on the
     *   session's xcb connection, `NativeApi::Xlib` uses `vkCreateXlibSurfaceKHR` on its Xlib display, and
     *   `NativeApi::Win32` uses `vkCreateWin32SurfaceKHR`. A handle tagged with an API this build does not serve is
     *   refused with a sentence naming it - a window and a connection from two different libraries are the pairing
     *   `NativeWindowHandle` exists to refuse.
     * - THE CONNECTION IS OPENED HERE, on first use: a handle whose API needs `libxcb` or `libX11` opens that
     *   library's connection (idempotent, held until @ref close) before the surface is created, so a session that never
     *   serves that API never opens it - and a move onto another API opens that one then.
     *
     * @param instance The instance the surface belongs to.
     * @param window   The window to create the surface for (must be valid).
     * @param surface  Receives the surface and its connection lease on success (empty on failure).
     * @param why      Receives the reason when it cannot be created, or null.
     * @return true when @p surface exists.
     */
    [[nodiscard]] bool createSurface(VkInstance instance, vn::windowing::NativeWindowHandle window, WindowSurface& surface, vn::String* why);

  private:
    struct Impl;

    std::unique_ptr<Impl> impl;
};

VN_BACKEND_VK_NS_END
