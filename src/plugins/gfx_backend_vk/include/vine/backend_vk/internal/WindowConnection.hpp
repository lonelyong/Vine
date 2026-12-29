#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>
#include <memory>

#include <volk.h>

#include <vine/String.hpp>
#include <vine/windowing/NativeWindowHandle.hpp>

VN_BACKEND_VK_NS_BEGIN

class WindowSystem;

/**
 * @brief The typed answer of one surface query (see `WindowSurface::queryQueueSupport` and `Swapchain::queryShape`).
 *
 * @details
 * - `VK_ERROR_SURFACE_LOST_KHR` and `VK_ERROR_DEVICE_LOST` are kept apart from an ordinary refusal: flattening them
 *   into a boolean turns a binding that must be dropped into "this window cannot present", and a lost session into a
 *   window problem (`G4` / `G11`).
 */
enum class SurfaceQueryStatus : std::uint8_t
{
    Ok,          ///< The query succeeded.
    SurfaceLost, ///< The surface no longer exists; the target must drop its surface/swapchain binding.
    DeviceLost,  ///< The logical device was lost; the session is over.
    Failed,      ///< Any other non-success result: a refusal a later retry may repair.
};

/// @brief Classifies one surface query result into the shared typed vocabulary.
SurfaceQueryStatus surfaceQueryStatusOf(VkResult result) noexcept;

/**
 * @brief One `VkSurfaceKHR` query's typed answer for a queue family.
 */
struct QueueSupportOutcome {
    SurfaceQueryStatus status{ SurfaceQueryStatus::Failed }; ///< How the query itself ended.
    bool              supported{ false };                    ///< True when @ref status is Ok and the family can present.
};

/**
 * @brief One platform connection and the library that owns it (X11; Win32 has no connection).
 *
 * @details
 * - A connection is shared through this value's `shared_ptr` state: every `WindowSurface` created on it copies the
 *   value as its lease. Reconnecting creates a NEW value and leaves the old state alive until its last surface lease
 *   drops, so a dead X11 connection is never closed or unloaded under a live `VkSurfaceKHR` (`T126`).
 * - Each connection owns its own `dlopen` reference, so the library outlives every surface created through it.
 * - Win32 has no connection object: a default `WindowConnection` is empty, while the surface itself still owns the
 *   `VkSurfaceKHR` and stays ordered before the native window.
 */
class VN_BACKEND_VK_API WindowConnection final {
  public:
    WindowConnection() = default;

    /** @brief Opens a new xcb connection (empty on failure; @p why receives the sentence). */
    static WindowConnection openXcb(vn::String* why = nullptr);

    /** @brief Opens a new Xlib display connection (empty on failure; @p why receives the sentence). */
    static WindowConnection openXlib(vn::String* why = nullptr);

    /** @brief Answers whether this value names an open connection. */
    bool valid() const noexcept;

    /**
     * @brief Answers whether an X11 connection has failed and a replacement should be opened.
     *
     * @details
     * - Win32 and Xlib connections answer false: Win32 has no connection, and an Xlib display cannot be probed for a
     *   fatal error without touching the library's private state, so it stays alive with its leases.
     */
    bool isDead() const noexcept;

    /**
     * @brief Creates a `VkSurfaceKHR` on this connection.
     *
     * @param instance The instance the surface child belongs to.
     * @param window   The tagged native window handle.
     * @param surface  Receives the created surface (`VK_NULL_HANDLE` on failure).
     * @param why      Receives a sentence when creation fails, or null.
     * @return true when @p surface exists.
     */
    [[nodiscard]] bool createSurface(VkInstance instance, vn::windowing::NativeWindowHandle window, VkSurfaceKHR& surface, vn::String* why) const;

  private:
    friend class WindowSystem;

    struct Impl;
    std::shared_ptr<Impl> impl_{};
};

/**
 * @brief One `VkSurfaceKHR` and the connection lease it was created on.
 *
 * @details
 * - The surface destroys its `VkSurfaceKHR` before the connection lease drops, then the lease drops before the
 *   connection (and its platform library) unloads. This ordering is the type's member order, not a caller's promise.
 * - Win32 holds no connection lease; X11 holds the lease that keeps the old connection alive across reconnect.
 */
class VN_BACKEND_VK_API WindowSurface final {
  public:
    WindowSurface() noexcept = default;

    /** @brief Destroys the surface (when valid), then releases its connection lease. */
    ~WindowSurface();

    WindowSurface(const WindowSurface&)            = delete;
    WindowSurface& operator=(const WindowSurface&) = delete;
    WindowSurface(WindowSurface&& other) noexcept;
    WindowSurface& operator=(WindowSurface&& other) noexcept;

  public:
    /** @brief Answers whether this value owns a live `VkSurfaceKHR`. */
    bool valid() const noexcept
    {
        return surface_ != VK_NULL_HANDLE;
    }

    /** @brief Gets the owned surface (`VK_NULL_HANDLE` when empty). */
    VkSurfaceKHR handle() const noexcept
    {
        return surface_;
    }

    /**
     * @brief Asks whether `family` can present to this surface, without flattening surface/device loss.
     *
     * @param physical The physical device to query.
     * @param family   The queue family index.
     * @return The typed query answer; @ref QueueSupportOutcome::supported is meaningful only when status is Ok.
     */
    QueueSupportOutcome queryQueueSupport(VkPhysicalDevice physical, std::uint32_t family) const noexcept;

  private:
    friend class WindowSystem;

    WindowSurface(VkInstance instance, VkSurfaceKHR surface, WindowConnection lease) noexcept
      : instance_(instance)
      , surface_(surface)
      , lease_(std::move(lease))
    {
    }

    void destroy() noexcept;

    VkInstance       instance_{ VK_NULL_HANDLE };
    VkSurfaceKHR     surface_{ VK_NULL_HANDLE };
    WindowConnection lease_{};
};

VN_BACKEND_VK_NS_END
