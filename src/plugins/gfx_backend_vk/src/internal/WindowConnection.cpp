#include <vine/backend_vk/internal/WindowConnection.hpp>

#include <cstdint>
#include <utility>

#if defined(_WIN32)
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#elif !defined(__APPLE__)
#    include <dlfcn.h>
#endif

VN_BACKEND_VK_NS_BEGIN

SurfaceQueryStatus surfaceQueryStatusOf(const VkResult result) noexcept
{
    switch (result) {
    case VK_SUCCESS: return SurfaceQueryStatus::Ok;
    case VK_ERROR_SURFACE_LOST_KHR: return SurfaceQueryStatus::SurfaceLost;
    case VK_ERROR_DEVICE_LOST: return SurfaceQueryStatus::DeviceLost;
    default: return SurfaceQueryStatus::Failed;
    }
}

namespace
{

/**
 * @brief The loader's surface-creation entry point, typed for one platform create-info.
 *
 * @note
 * - Defined on every platform: the Win32 and X11 branches both cast the loader's
 *   `vkCreate*SurfaceKHR` pointer to it, and it names Vulkan types only.
 */
template <typename Info>
using CreateSurfaceFn = VkResult (*)(VkInstance, const Info*, const VkAllocationCallbacks*, VkSurfaceKHR*);

#if !defined(_WIN32) && !defined(__APPLE__)
/**
 * @brief `VkXcbSurfaceCreateInfoKHR` / `VkXlibSurfaceCreateInfoKHR` without including platform headers.
 */
struct XcbSurfaceCreateInfo {
    VkStructureType          sType;
    const void*              pNext;
    VkFlags                  flags;
    struct xcb_connection_t* connection;
    std::uint32_t            window;
};

struct XlibSurfaceCreateInfo {
    VkStructureType sType;
    const void*     pNext;
    VkFlags         flags;
    void*           dpy;
    unsigned long   window;
};

static_assert(sizeof(void*) != 8 || (sizeof(XcbSurfaceCreateInfo) == 40 && sizeof(XlibSurfaceCreateInfo) == 40),
              "a hand-written surface create-info must keep Vulkan's x64 layout");
static_assert(sizeof(void*) != 4 || (sizeof(XcbSurfaceCreateInfo) == 20 && sizeof(XlibSurfaceCreateInfo) == 20),
              "a hand-written surface create-info must keep Vulkan's x86 layout");
#endif

} // namespace

struct WindowConnection::Impl {
#if !defined(_WIN32) && !defined(__APPLE__)
    enum class Api : std::uint8_t
    {
        Xcb,
        Xlib,
    };

    Api  api{ Api::Xcb };
    void* library{ nullptr };
    void* connection{ nullptr };

    using ConnectFn    = void* (*)(const char*, int*);
    using DisconnectFn = void (*)(void*);
    using HasErrorFn   = int (*)(void*);
    using OpenDisplayFn  = void* (*)(const char*);
    using CloseDisplayFn = int (*)(void*);

    ConnectFn    connect{ nullptr };
    DisconnectFn disconnect{ nullptr };
    HasErrorFn   has_error{ nullptr };
    OpenDisplayFn  open_display{ nullptr };
    CloseDisplayFn close_display{ nullptr };

    ~Impl()
    {
        if (api == Api::Xcb) {
            if (connection != nullptr && disconnect != nullptr) {
                disconnect(connection);
            }
        }
        else if (connection != nullptr && close_display != nullptr) {
            (void)close_display(connection);
        }
        if (library != nullptr) {
            dlclose(library);
        }
    }

    [[nodiscard]] bool open(const Api wanted, vn::String* why)
    {
        api = wanted;
        if (api == Api::Xcb) {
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
                return false;
            }
            int screen = 0;
            connection = connect(nullptr, &screen);
            if (connection == nullptr || has_error(connection) != 0) {
                if (why != nullptr) {
                    *why = vn::String(u8"vk: no X display is reachable for an xcb surface (is DISPLAY set?)");
                }
                return false;
            }
            return true;
        }

        library = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
        if (library == nullptr) {
            library = dlopen("libX11.so", RTLD_NOW | RTLD_LOCAL);
        }
        if (library == nullptr) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: libX11 is not available, so no Xlib window surface can be created");
            }
            return false;
        }
        open_display  = reinterpret_cast<OpenDisplayFn>(dlsym(library, "XOpenDisplay"));
        close_display = reinterpret_cast<CloseDisplayFn>(dlsym(library, "XCloseDisplay"));
        if (open_display == nullptr || close_display == nullptr) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: libX11 does not export the display entry points this backend needs");
            }
            return false;
        }
        connection = open_display(nullptr);
        if (connection == nullptr) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: no X display is reachable for an Xlib surface (is DISPLAY set?)");
            }
            return false;
        }
        return true;
    }
#endif
};

WindowConnection WindowConnection::openXcb(vn::String* why)
{
#if !defined(_WIN32) && !defined(__APPLE__)
    auto state = std::make_shared<Impl>();
    if (!state->open(Impl::Api::Xcb, why)) {
        return {};
    }
    WindowConnection connection;
    connection.impl_ = std::move(state);
    return connection;
#else
    (void)why;
    return {};
#endif
}

WindowConnection WindowConnection::openXlib(vn::String* why)
{
#if !defined(_WIN32) && !defined(__APPLE__)
    auto state = std::make_shared<Impl>();
    if (!state->open(Impl::Api::Xlib, why)) {
        return {};
    }
    WindowConnection connection;
    connection.impl_ = std::move(state);
    return connection;
#else
    (void)why;
    return {};
#endif
}

bool WindowConnection::valid() const noexcept
{
    return impl_ != nullptr;
}

bool WindowConnection::isDead() const noexcept
{
#if !defined(_WIN32) && !defined(__APPLE__)
    return impl_ != nullptr && impl_->api == Impl::Api::Xcb && impl_->connection != nullptr && impl_->has_error != nullptr && impl_->has_error(impl_->connection) != 0;
#else
    return false;
#endif
}

bool WindowConnection::createSurface(const VkInstance instance, const vn::windowing::NativeWindowHandle window, VkSurfaceKHR& surface, vn::String* const why) const
{
    surface = VK_NULL_HANDLE;
    if (instance == VK_NULL_HANDLE || !window.isValid()) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a window surface needs an instance and a valid tagged window handle");
        }
        return false;
    }
#if defined(_WIN32)
    if (window.api != vn::windowing::NativeApi::Win32) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: this build serves NativeApi::Win32 windows only; that window belongs to another platform API");
        }
        return false;
    }
    struct Win32SurfaceCreateInfo {
        VkStructureType sType;
        const void*     pNext;
        VkFlags         flags;
        void*           hinstance;
        void*           hwnd;
    };
    static_assert(sizeof(void*) != 8 || sizeof(Win32SurfaceCreateInfo) == 40, "a hand-written surface create-info must keep Vulkan's x64 layout");
    static_assert(sizeof(void*) != 4 || sizeof(Win32SurfaceCreateInfo) == 20, "a hand-written surface create-info must keep Vulkan's x86 layout");
    const auto create = reinterpret_cast<CreateSurfaceFn<Win32SurfaceCreateInfo>>(vkGetInstanceProcAddr(instance, "vkCreateWin32SurfaceKHR"));
    if (create == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the loader does not export vkCreateWin32SurfaceKHR");
        }
        return false;
    }
    Win32SurfaceCreateInfo info{};
    info.sType     = static_cast<VkStructureType>(1000009000U);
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
    if (impl_ == nullptr || impl_->connection == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the surface has no live platform connection to be created on");
        }
        return false;
    }
    if (window.api == vn::windowing::NativeApi::Xcb) {
        const auto create = reinterpret_cast<CreateSurfaceFn<XcbSurfaceCreateInfo>>(vkGetInstanceProcAddr(instance, "vkCreateXcbSurfaceKHR"));
        if (create == nullptr) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: the loader does not export vkCreateXcbSurfaceKHR");
            }
            return false;
        }
        XcbSurfaceCreateInfo info{};
        info.sType      = static_cast<VkStructureType>(1000005000U);
        info.connection = static_cast<struct xcb_connection_t*>(impl_->connection);
        info.window     = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(window.value));
        if (create(instance, &info, nullptr, &surface) != VK_SUCCESS) {
            surface = VK_NULL_HANDLE;
            if (why != nullptr) {
                *why = vn::String(u8"vk: vkCreateXcbSurfaceKHR refused the host window");
            }
            return false;
        }
        return true;
    }
    if (window.api == vn::windowing::NativeApi::Xlib) {
        const auto create = reinterpret_cast<CreateSurfaceFn<XlibSurfaceCreateInfo>>(vkGetInstanceProcAddr(instance, "vkCreateXlibSurfaceKHR"));
        if (create == nullptr) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: the loader does not export vkCreateXlibSurfaceKHR");
            }
            return false;
        }
        XlibSurfaceCreateInfo info{};
        info.sType  = static_cast<VkStructureType>(1000004000U);
        info.dpy    = impl_->connection;
        info.window = static_cast<unsigned long>(reinterpret_cast<std::uintptr_t>(window.value));
        if (create(instance, &info, nullptr, &surface) != VK_SUCCESS) {
            surface = VK_NULL_HANDLE;
            if (why != nullptr) {
                *why = vn::String(u8"vk: vkCreateXlibSurfaceKHR refused the host window");
            }
            return false;
        }
        return true;
    }
    if (why != nullptr) {
        *why = vn::String(u8"vk: this build serves X11 windows only (NativeApi::Xcb or NativeApi::Xlib); that window belongs to another platform API");
    }
    return false;
#endif
}

WindowSurface::~WindowSurface()
{
    destroy();
}

WindowSurface::WindowSurface(WindowSurface&& other) noexcept
  : instance_(std::exchange(other.instance_, VK_NULL_HANDLE))
  , surface_(std::exchange(other.surface_, VK_NULL_HANDLE))
  , lease_(std::move(other.lease_))
{
}

WindowSurface& WindowSurface::operator=(WindowSurface&& other) noexcept
{
    if (this != &other) {
        destroy();
        instance_ = std::exchange(other.instance_, VK_NULL_HANDLE);
        surface_  = std::exchange(other.surface_, VK_NULL_HANDLE);
        lease_    = std::move(other.lease_);
    }
    return *this;
}

void WindowSurface::destroy() noexcept
{
    if (surface_ != VK_NULL_HANDLE && instance_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
    }
    surface_  = VK_NULL_HANDLE;
    instance_ = VK_NULL_HANDLE;
    lease_    = WindowConnection{};
}

QueueSupportOutcome WindowSurface::queryQueueSupport(const VkPhysicalDevice physical, const std::uint32_t family) const noexcept
{
    QueueSupportOutcome answer{};
    if (surface_ == VK_NULL_HANDLE) {
        answer.status = SurfaceQueryStatus::Failed;
        return answer;
    }
    VkBool32 supported = VK_FALSE;
    const VkResult result = vkGetPhysicalDeviceSurfaceSupportKHR(physical, family, surface_, &supported);
    answer.status    = surfaceQueryStatusOf(result);
    answer.supported = result == VK_SUCCESS && supported == VK_TRUE;
    return answer;
}

VN_BACKEND_VK_NS_END
