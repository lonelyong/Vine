#include <vine/backend_vk/internal/WindowSystem.hpp>

#include <cstdint>
#include <memory>
#include <utility>

VN_BACKEND_VK_NS_BEGIN

namespace
{

#if defined(_WIN32)
constexpr const char* kInstanceExtensions[] = { "VK_KHR_win32_surface" };
#elif !defined(__APPLE__)
constexpr const char* kInstanceExtensions[] = { "VK_KHR_xcb_surface", "VK_KHR_xlib_surface" };
#endif

} // namespace

struct WindowSystem::Impl {
#if !defined(_WIN32) && !defined(__APPLE__)
    /// One current connection per X11 API. A dead xcb connection is replaced by a new value; old values stay alive
    /// through the `WindowSurface` leases that name them until their last surface dies (T126).
    WindowConnection xcb{};
    WindowConnection xlib{};

    [[nodiscard]] bool connectionFor(const vn::windowing::NativeApi api, WindowConnection& out, vn::String* why)
    {
        if (api == vn::windowing::NativeApi::Xcb) {
            if (!xcb.valid() || xcb.isDead()) {
                // Drop only the session's current reference; a dead connection still leased by a live surface stays
                // alive (and connected) in that surface until it is destroyed (T126).
                xcb = WindowConnection::openXcb(why);
                if (!xcb.valid()) {
                    return false;
                }
            }
            out = xcb;
            return true;
        }
        if (api == vn::windowing::NativeApi::Xlib) {
            if (!xlib.valid()) {
                xlib = WindowConnection::openXlib(why);
                if (!xlib.valid()) {
                    return false;
                }
            }
            out = xlib;
            return true;
        }
        if (why != nullptr) {
            *why = vn::String(u8"vk: this build serves X11 windows only (NativeApi::Xcb or NativeApi::Xlib); that window belongs to another platform API");
        }
        return false;
    }
#endif
};

WindowSystem::WindowSystem()
  : impl(std::make_unique<Impl>())
{
}

WindowSystem::~WindowSystem()
{
    close();
}

std::span<const char* const> WindowSystem::instanceExtensions() noexcept
{
#if defined(__APPLE__)
    return {};
#else
    return std::span<const char* const>(kInstanceExtensions);
#endif
}

void WindowSystem::close() noexcept
{
#if !defined(_WIN32) && !defined(__APPLE__)
    if (impl == nullptr) {
        return;
    }
    // Drop the session's current references. Any connection still leased by a live surface stays intact until that
    // surface is destroyed: closing it here is the T126 defect.
    impl->xcb = WindowConnection{};
    impl->xlib = WindowConnection{};
#endif
}

bool WindowSystem::createSurface(const VkInstance instance, const vn::windowing::NativeWindowHandle window, WindowSurface& surface, vn::String* const why)
{
    surface = WindowSurface{};
    if (instance == VK_NULL_HANDLE || !window.isValid()) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a window surface needs an instance and a valid tagged window handle");
        }
        return false;
    }
#if defined(_WIN32)
    WindowConnection no_connection{};
    VkSurfaceKHR     handle = VK_NULL_HANDLE;
    if (!no_connection.createSurface(instance, window, handle, why)) {
        return false;
    }
    surface = WindowSurface(instance, handle, WindowConnection{});
    return true;
#elif defined(__APPLE__)
    (void)window;
    if (why != nullptr) {
        *why = vn::String(u8"vk: no window-system surface is served on this platform (X11 and Win32 are served)");
    }
    return false;
#else
    if (impl == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window system has no connection state");
        }
        return false;
    }
    WindowConnection connection{};
    if (!impl->connectionFor(window.api, connection, why)) {
        return false;
    }
    VkSurfaceKHR handle = VK_NULL_HANDLE;
    if (!connection.createSurface(instance, window, handle, why)) {
        return false;
    }
    surface = WindowSurface(instance, handle, std::move(connection));
    return true;
#endif
}

VN_BACKEND_VK_NS_END
