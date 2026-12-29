#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>

#include <volk.h>

#include <vine/String.hpp>
#include <vine/backend_vk/internal/DeviceQueue.hpp>
#include <vine/backend_vk/internal/FrameGate.hpp>
#include <vine/backend_vk/internal/Swapchain.hpp>
#include <vine/backend_vk/internal/WindowConnection.hpp>
#include <vine/graphics/PresentTarget.hpp>

VN_BACKEND_VK_NS_BEGIN

class DeviceCore;

/** @brief Operation-specific action for one acquire result (F2 / N3). */
enum class AcquireAction : std::uint8_t
{
    Image,            ///< `VK_SUCCESS`: a valid image and signaled acquire semaphore.
    SuboptimalImage,  ///< `VK_SUBOPTIMAL_KHR`: a valid image, proceed and rebuild after present.
    Timeout,          ///< `VK_TIMEOUT`: no image, chain and semaphore stay intact; skip the frame.
    Rebuild,          ///< `VK_ERROR_OUT_OF_DATE_KHR`: no image, rebuild with a bounded retry.
    SurfaceLost,      ///< `VK_ERROR_SURFACE_LOST_KHR`: drop the surface/chain binding.
    DeviceLost,       ///< `VK_ERROR_DEVICE_LOST`: end the session, never request a swapchain rebuild.
    Failed,           ///< Any other failure: mark the chain as needing a rebuild.
};

/** @brief Classifies one `vkAcquireNextImageKHR` result into its action. */
AcquireAction acquireActionOf(VkResult result) noexcept;

/** @brief Operation-specific action for one present result. */
enum class PresentAction : std::uint8_t
{
    Presented,          ///< `VK_SUCCESS`.
    PresentedSuboptimal,///< `VK_SUBOPTIMAL_KHR`: counted as presented, chain owes a rebuild.
    Outdated,           ///< `VK_ERROR_OUT_OF_DATE_KHR`: not presented, chain owes a rebuild.
    SurfaceLost,        ///< `VK_ERROR_SURFACE_LOST_KHR`: drop binding, `PresentOutcome::Lost`.
    DeviceLost,         ///< `VK_ERROR_DEVICE_LOST`: session over, never request a rebuild, `PresentOutcome::Lost`.
    Failed,             ///< Any other failure: chain owes a rebuild, `PresentOutcome::Lost`.
};

/** @brief Classifies one `vkQueuePresentKHR` result into its action. */
PresentAction presentActionOf(VkResult result) noexcept;

/** @brief Maps a present action to the public `PresentOutcome` the frame answers. */
vn::graphics::PresentOutcome presentOutcomeOf(PresentAction action) noexcept;

/** @brief Result of one acquire attempt: action plus the acquired image index when valid. */
struct AcquireOutcome {
    AcquireAction action{ AcquireAction::Failed };
    std::uint32_t image_index{ 0 };
};

/** @brief Result of one present attempt: action plus the public outcome. */
struct PresentAttempt {
    PresentAction action{ PresentAction::Failed };
    vn::graphics::PresentOutcome outcome{ vn::graphics::PresentOutcome::Lost };

    bool needsSwapchain() const noexcept
    {
        return action == PresentAction::PresentedSuboptimal || action == PresentAction::Outdated || action == PresentAction::Failed;
    }
    bool surfaceLost() const noexcept { return action == PresentAction::SurfaceLost; }
    bool deviceLost() const noexcept { return action == PresentAction::DeviceLost; }
};

/**
 * @brief The window-facing facet of `DeviceQueue`: presentation action matrix and swapchain lifetime.
 *
 * @details
 * - `DeviceQueue` owns the raw queue/swapchain calls and submission protocol; this type classifies surface queries,
 *   acquire and present results per operation and applies the loss/binding actions. A surface-query result is never
 *   flattened into a boolean, and a device-loss result is routed to `DeviceCore`'s one recorder.
 */
class VN_BACKEND_VK_API PresentationDevice final {
  public:
    PresentationDevice(DeviceCore& owner, DeviceQueue& queue) noexcept;

    PresentationDevice(const PresentationDevice&)            = delete;
    PresentationDevice& operator=(const PresentationDevice&) = delete;

  public:
    /** @brief Enters the exclusive host-verb gate for a window host call. */
    [[nodiscard]] FrameGate::Exclusive enterHostVerb(const char8_t* verb);

    /** @brief Queries whether a queue family can present to @p surface; surface/device loss stays typed. */
    [[nodiscard]] QueueSupportOutcome queryQueueSupport(const WindowSurface& surface, std::uint32_t family) const;

    /** @brief Resolves a surface's capability/format answer into one shape; loss stays typed. */
    [[nodiscard]] ShapeOutcome querySwapchainShape(const WindowSurface& surface, int wanted_width, int wanted_height) const;

    /** @brief Builds a fresh swapchain value from the surface's current shape. */
    [[nodiscard]] SwapchainCreateStatus buildSwapchain(const WindowSurface& surface,
                                                       Swapchain&           chain,
                                                       int                  wanted_width,
                                                       int                  wanted_height,
                                                       vn::String*          why);

    /** @brief Acquires the next image under the operation-specific action matrix (no queue lock across timeout). */
    [[nodiscard]] AcquireOutcome acquire(VkSwapchainKHR swapchain, VkSemaphore image_available, std::uint64_t timeout_ns) noexcept;

    /** @brief Presents an image under the operation-specific action matrix. */
    [[nodiscard]] PresentAttempt present(VkSwapchainKHR swapchain, std::uint32_t image_index, VkSemaphore wait_semaphore) noexcept;

    /**
     * @brief Destroys @p chain after proving queue idle with the caller's already-held body-gate proof.
     *
     * @return true when the chain was destroyed; a refused wait or missing gate proof leaves it owned and returns false.
     */
    [[nodiscard]] bool destroySwapchain(Swapchain& chain) noexcept;

    /** @brief Destroys @p chain on the close/teardown path (the device is already idle or lost). */
    void releaseSwapchainTeardown(Swapchain& chain) noexcept;

    /** @brief Answers whether the device is up (not lost and handle exists). */
    bool deviceUp() const noexcept;

    VkInstance instance() const noexcept;
    VkPhysicalDevice physical() const noexcept;
    VkDevice device() const noexcept;
    std::uint32_t queueFamily() const noexcept;
    const VolkDeviceTable& deviceTable() const noexcept;

  private:
    DeviceCore& owner_;
    DeviceQueue& queue_;
};

VN_BACKEND_VK_NS_END
