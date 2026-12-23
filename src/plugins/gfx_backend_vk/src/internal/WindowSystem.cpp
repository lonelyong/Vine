#include <vine/backend_vk/internal/WindowSystem.hpp>

#include <cstdint>

#if defined(_WIN32)
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#elif !defined(__APPLE__)
#    include <dlfcn.h>
#endif

VN_BACKEND_VK_NS_BEGIN

namespace
{

#if defined(_WIN32)
/// @brief The one surface extension Win32 needs.
constexpr const char* kInstanceExtensions[] = { "VK_KHR_win32_surface" };
#elif !defined(__APPLE__)
/**
 * @brief BOTH X11 SURFACE APIS, because one session may serve both worlds.
 *
 * @details
 * - `VK_KHR_xcb_surface` is what a UI host hands over (Qt's `winId()` is an `xcb_window_t`), and `VK_KHR_xlib_surface`
 *   is what the window `windowing::createWindow()` creates needs - its X11 half is Xlib.
 * - The handle states which one it is (`NativeApi`), so the surface is created by the matching extension instead of
 *   hoping one library accepts the other's window.
 */
constexpr const char* kInstanceExtensions[] = { "VK_KHR_xcb_surface", "VK_KHR_xlib_surface" };
#endif

#if !defined(_WIN32) && !defined(__APPLE__)
/**
 * @brief `VkXcbSurfaceCreateInfoKHR` without including the platform header (same field order and sizes).
 */
struct XcbSurfaceCreateInfo {
    VkStructureType          sType;
    const void*              pNext;
    VkFlags                  flags;
    struct xcb_connection_t* connection;
    std::uint32_t            window;
};

/**
 * @brief `VkXlibSurfaceCreateInfoKHR` without including the platform header (same field order and sizes).
 */
struct XlibSurfaceCreateInfo {
    VkStructureType sType;
    const void*     pNext;
    VkFlags         flags;
    void*           dpy;
    unsigned long   window;
};

// VULKAN'S PLATFORM CREATE-INFO LAYOUT IS A FIXED ABI, and these structures are hand-written because this plugin
// includes no platform header (see the file note). The assertions pin the shape on both pointer widths: a field a
// future edit adds or drops fails here instead of handing `vkCreate*SurfaceKHR` a window read from the wrong offset.
static_assert(sizeof(void*) != 8 || (sizeof(XcbSurfaceCreateInfo) == 40 && sizeof(XlibSurfaceCreateInfo) == 40),
              "a hand-written surface create-info must keep Vulkan's x64 layout");
static_assert(sizeof(void*) != 4 || (sizeof(XcbSurfaceCreateInfo) == 20 && sizeof(XlibSurfaceCreateInfo) == 20),
              "a hand-written surface create-info must keep Vulkan's x86 layout");
#endif

/**
 * @brief `vkCreateXcbSurfaceKHR` / `vkCreateXlibSurfaceKHR` / `vkCreateWin32SurfaceKHR`, resolved without volk's
 *        platform declarations.
 *
 * @tparam Info The platform create-info type (same field order as the Vulkan header's).
 */
template <typename Info>
using CreateSurfaceFn = VkResult (*)(VkInstance, const Info*, const VkAllocationCallbacks*, VkSurfaceKHR*);

} // namespace

struct WindowSystem::Impl {
#if defined(_WIN32)
    // Win32 needs no connection object: the HWND and the module instance are the whole input.
#elif !defined(__APPLE__)
    /// The xcb half: the connection a `VK_KHR_xcb_surface` is created on.
    void* library{ nullptr };
    void* connection{ nullptr };

    using ConnectFn    = void* (*)(const char*, int*);
    using DisconnectFn = void (*)(void*);
    using HasErrorFn   = int (*)(void*);

    ConnectFn    connect{ nullptr };
    DisconnectFn disconnect{ nullptr };
    HasErrorFn   has_error{ nullptr };

    /// The Xlib half: the display a `VK_KHR_xlib_surface` is created on. A separate connection from the xcb one,
    /// because the two libraries cannot share a `Display*` / `xcb_connection_t` - and a session may serve windows of
    /// both kinds (`windowing`'s X11 half is Xlib).
    void* display_library{ nullptr };
    void* display{ nullptr };

    using OpenDisplayFn  = void* (*)(const char*);
    using CloseDisplayFn = int (*)(void*);

    OpenDisplayFn  open_display{ nullptr };
    CloseDisplayFn close_display{ nullptr };

        /** @brief Opens (once) the connection an `NativeApi::Xcb` surface is created on. */
    [[nodiscard]] bool openXcb(vn::String* why);

    /** @brief Opens (once) the display an `NativeApi::Xlib` surface is created on. */
    [[nodiscard]] bool openXlib(vn::String* why);

    /** @brief Closes the xcb connection and unloads the library (idempotent). */
    void closeXcb() noexcept;

    /** @brief Closes the Xlib display and unloads the library (idempotent). */
    void closeXlib() noexcept;

    /** @brief Creates a `VkSurfaceKHR` from an xcb window on the session's xcb connection. */
    [[nodiscard]] bool createXcbSurface(VkInstance instance, const void* window, VkSurfaceKHR& surface, vn::String* why);

    /** @brief Creates a `VkSurfaceKHR` from an Xlib window on the session's Xlib display. */
    [[nodiscard]] bool createXlibSurface(VkInstance instance, const void* window, VkSurfaceKHR& surface, vn::String* why);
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
    // No surface extension: this build serves no window on macOS (the Vulkan port there uses a different WSI).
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
    impl->closeXcb();
    impl->closeXlib();
#endif
}

#if !defined(_WIN32) && !defined(__APPLE__)
bool WindowSystem::Impl::openXcb(vn::String* why)
{
    if (connection != nullptr && has_error != nullptr && has_error(connection) == 0) {
        return true; // opened once per session, by the first xcb handle that needs it (see createXcbSurface)
    }
    if (connection != nullptr) {
        // THE CONNECTION DIED (the X server restarted, a socket was severed): drop what is left and open a new one.
        // A surface created on the dead connection cannot present, and reusing it silently is the failure
        // `xcb_connection_has_error` exists to answer - a host that recreated its window after the restart can be
        // served again once `createSurface` is asked for the new handle.
        closeXcb();
    }
    library = dlopen("libxcb.so.1", RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr) {
        library = dlopen("libxcb.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (library == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: libxcb is not available, so no xcb window surface can be created");
        }
        return false;
    }
    connect    = reinterpret_cast<ConnectFn>(dlsym(library, "xcb_connect"));
    disconnect = reinterpret_cast<DisconnectFn>(dlsym(library, "xcb_disconnect"));
    has_error  = reinterpret_cast<HasErrorFn>(dlsym(library, "xcb_connection_has_error"));
    if (connect == nullptr || disconnect == nullptr || has_error == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: libxcb does not export the connection entry points this backend needs");
        }
        closeXcb();
        return false;
    }
    int screen = 0;
    connection = connect(nullptr, &screen);
    if (connection == nullptr || has_error(connection) != 0) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: no X display is reachable for an xcb surface (is DISPLAY set?)");
        }
        closeXcb();
        return false;
    }
    return true;
}

bool WindowSystem::Impl::openXlib(vn::String* why)
{
    if (display != nullptr) {
        return true; // opened once per session, by the first Xlib handle that needs it (see createXlibSurface)
    }
    display_library = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
    if (display_library == nullptr) {
        display_library = dlopen("libX11.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (display_library == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: libX11 is not available, so no Xlib window surface can be created");
        }
        return false;
    }
    open_display  = reinterpret_cast<OpenDisplayFn>(dlsym(display_library, "XOpenDisplay"));
    close_display = reinterpret_cast<CloseDisplayFn>(dlsym(display_library, "XCloseDisplay"));
    if (open_display == nullptr || close_display == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: libX11 does not export the display entry points this backend needs");
        }
        closeXlib();
        return false;
    }
    display = open_display(nullptr);
    if (display == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: no X display is reachable for an Xlib surface (is DISPLAY set?)");
        }
        closeXlib();
        return false;
    }
    return true;
}

void WindowSystem::Impl::closeXcb() noexcept
{
    if (connection != nullptr && disconnect != nullptr) {
        disconnect(connection);
        connection = nullptr;
    }
    if (library != nullptr) {
        dlclose(library);
        library    = nullptr;
        connect    = nullptr;
        disconnect = nullptr;
        has_error  = nullptr;
    }
}

void WindowSystem::Impl::closeXlib() noexcept
{
    if (display != nullptr && close_display != nullptr) {
        (void)close_display(display);
        display = nullptr;
    }
    if (display_library != nullptr) {
        dlclose(display_library);
        display_library = nullptr;
        open_display    = nullptr;
        close_display   = nullptr;
    }
}
#endif

bool WindowSystem::createSurface(const VkInstance instance, const vn::windowing::NativeWindowHandle window, VkSurfaceKHR& surface, vn::String* why)
{
    surface = VK_NULL_HANDLE;
    if (instance == VK_NULL_HANDLE || !window.isValid()) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a window surface needs an instance and a valid tagged window handle");
        }
        return false;
    }
#if defined(_WIN32)
    // THE API IS PART OF THE HANDLE (`windowing-design.md` 2.7): a window created by another library is refused by
    // name, never reinterpreted as an HWND.
    if (window.api != vn::windowing::NativeApi::Win32) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: this build serves NativeApi::Win32 windows only; that window belongs to another platform API");
        }
        return false;
    }
    // `VkWin32SurfaceCreateInfoKHR` without including <vulkan/vulkan_win32.h>.
    struct Win32SurfaceCreateInfo {
        VkStructureType sType;
        const void*     pNext;
        VkFlags         flags;
        void*           hinstance;
        void*           hwnd;
    };
    static_assert(sizeof(void*) != 8 || sizeof(Win32SurfaceCreateInfo) == 40,
                  "a hand-written surface create-info must keep Vulkan's x64 layout");
    static_assert(sizeof(void*) != 4 || sizeof(Win32SurfaceCreateInfo) == 20,
                  "a hand-written surface create-info must keep Vulkan's x86 layout");
    const auto create = reinterpret_cast<CreateSurfaceFn<Win32SurfaceCreateInfo>>(vkGetInstanceProcAddr(instance, "vkCreateWin32SurfaceKHR"));
    if (create == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the loader does not export vkCreateWin32SurfaceKHR");
        }
        return false;
    }
    Win32SurfaceCreateInfo info{};
    info.sType     = static_cast<VkStructureType>(1000009000U); // VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR
    info.hinstance = GetModuleHandleW(nullptr);
    info.hwnd      = window.value;
    if (create(instance, &info, nullptr, &surface) != VK_SUCCESS) {
        surface = VK_NULL_HANDLE;
        if (why != nullptr) {
            *why = vn::String(u8"vk: vkCreateWin32SurfaceKHR refused the host window");
        }
        return false;
    }
    return true;
#elif defined(__APPLE__)
    (void)window;
    if (why != nullptr) {
        *why = vn::String(u8"vk: no window-system surface is served on this platform (X11 and Win32 are served)");
    }
    return false;
#else
    switch (window.api) {
    case vn::windowing::NativeApi::Xcb:
        return impl->createXcbSurface(instance, window.value, surface, why);
    case vn::windowing::NativeApi::Xlib:
        return impl->createXlibSurface(instance, window.value, surface, why);
    default:
        if (why != nullptr) {
            *why = vn::String(u8"vk: this build serves X11 windows only (NativeApi::Xcb or NativeApi::Xlib); that window belongs to another platform API");
        }
        return false;
    }
#endif
}

#if !defined(_WIN32) && !defined(__APPLE__)
bool WindowSystem::Impl::createXcbSurface(const VkInstance instance, const void* window, VkSurfaceKHR& surface, vn::String* why)
{
    if (connection == nullptr && !openXcb(why)) {
        return false;
    }
    const auto create = reinterpret_cast<CreateSurfaceFn<XcbSurfaceCreateInfo>>(vkGetInstanceProcAddr(instance, "vkCreateXcbSurfaceKHR"));
    if (create == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the loader does not export vkCreateXcbSurfaceKHR");
        }
        return false;
    }
    XcbSurfaceCreateInfo info{};
    info.sType      = static_cast<VkStructureType>(1000005000U); // VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR
    info.connection = static_cast<struct xcb_connection_t*>(connection);
    info.window     = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(window));
    if (create(instance, &info, nullptr, &surface) != VK_SUCCESS) {
        surface = VK_NULL_HANDLE;
        if (why != nullptr) {
            *why = vn::String(u8"vk: vkCreateXcbSurfaceKHR refused the host window");
        }
        return false;
    }
    return true;
}

bool WindowSystem::Impl::createXlibSurface(const VkInstance instance, const void* window, VkSurfaceKHR& surface, vn::String* why)
{
    if (display == nullptr && !openXlib(why)) {
        return false;
    }
    const auto create = reinterpret_cast<CreateSurfaceFn<XlibSurfaceCreateInfo>>(vkGetInstanceProcAddr(instance, "vkCreateXlibSurfaceKHR"));
    if (create == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the loader does not export vkCreateXlibSurfaceKHR");
        }
        return false;
    }
    XlibSurfaceCreateInfo info{};
    info.sType  = static_cast<VkStructureType>(1000004000U); // VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR
    info.dpy    = display;
    info.window = static_cast<unsigned long>(reinterpret_cast<std::uintptr_t>(window));
    if (create(instance, &info, nullptr, &surface) != VK_SUCCESS) {
        surface = VK_NULL_HANDLE;
        if (why != nullptr) {
            *why = vn::String(u8"vk: vkCreateXlibSurfaceKHR refused the host window");
        }
        return false;
    }
    return true;
}
#endif

VN_BACKEND_VK_NS_END


