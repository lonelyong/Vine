#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>
#include <vector>

#include <volk.h>

#include <vine/String.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/backend_vk/internal/ImageLayout.hpp>
#include <vine/backend_vk/internal/ImageResource.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/WindowConnection.hpp>
#include <vine/backend_vk/internal/WindowSurface.hpp>

VN_BACKEND_VK_NS_BEGIN

class DeviceQueue;

/**
 * @brief One swapchain image's complete value: image, view, layout and its present-wait semaphore.
 */
struct SwapchainImage {
    VkImage      image{ VK_NULL_HANDLE };
    VkImageView  view{ VK_NULL_HANDLE };
    ImageLayout  layout{ ImageLayout::Undefined }; ///< Layout this image is in (per-image, see WindowTarget::beginPass).
    VkSemaphore  present_semaphore{ VK_NULL_HANDLE }; ///< Semaphore this image's submit signals and present waits on.
};

/** @brief The result of one surface capability/format query and shape resolution. */
struct ShapeOutcome {
    SurfaceQueryStatus status{ SurfaceQueryStatus::Failed };
    SurfaceSwapchain   shape{};
};

/** @brief The result of creating one complete swapchain value. */
enum class SwapchainCreateStatus : std::uint8_t
{
    Ok,          ///< Chain, images, views, semaphores and depth exist.
    SurfaceLost, ///< `VK_ERROR_SURFACE_LOST_KHR`; the caller drops its binding.
    DeviceLost,  ///< `VK_ERROR_DEVICE_LOST`; the session is over.
    Refused,     ///< Any other refusal; the target remains attached and owes a chain.
};

/**
 * @brief A swapchain and every object hanging off it, as one value.
 *
 * @details
 * - OWNS the `VkSwapchainKHR`, one `SwapchainImage` per image, the acquire semaphore and one shared depth image/view.
 * - NO DIRECT QUEUE/DEVICE SYNCHRONIZATION: raw swapchain create/destroy and acquire/present are issued by
 *   `DeviceQueue`, and only `PresentationDevice` destroys a live chain after `DeviceQueue::waitIdle` proved idle (or
 *   on the lost-device path). Optional surface queries return typed outcomes rather than booleans.
 * - A failed create runs ONE cleanup path (`destroy`), leaving no half-built chain behind.
 */
class VN_BACKEND_VK_API Swapchain final {
  public:
    Swapchain();
    ~Swapchain();

    Swapchain(const Swapchain&)            = delete;
    Swapchain& operator=(const Swapchain&) = delete;
    Swapchain(Swapchain&&)                 = delete;
    Swapchain& operator=(Swapchain&&)      = delete;

  public:
    /**
     * @brief Queries the surface's capabilities and formats and resolves them into one shape.
     *
     * @param physical    Physical device the surface belongs to.
     * @param surface     The live surface to query.
     * @param wanted_w    Announced width for a free surface (0 uses the 64 fallback).
     * @param wanted_h    Announced height for a free surface (0 uses the 64 fallback).
     * @return The typed query status and resolved shape; refusal causes remain in `shape.refusal`.
     */
    [[nodiscard]] static ShapeOutcome queryShape(VkPhysicalDevice   physical,
                                                 const WindowSurface& surface,
                                                 std::uint32_t      wanted_w,
                                                 std::uint32_t      wanted_h);

    /**
     * @brief Builds a fresh swapchain and its dangling resources from @p shape.
     *
     * @details
     * - The value must be empty (destroy the previous chain after wait-idle first). Any failure destroys every
     *   object built so far and leaves the value empty.
     *
     * @param queue      The queue service (raw create/get-images/destroy go through it).
     * @param device     Logical device.
     * @param table      Device entry points.
     * @param allocator  Device memory pool for the shared depth image.
     * @param surface    Surface the chain presents to.
     * @param shape      Resolved shape from @ref queryShape.
     * @param why        Receives a sentence on refusal, or null.
     * @return The create status; a refusal leaves the value empty.
     */
    [[nodiscard]] SwapchainCreateStatus create(DeviceQueue&         queue,
                                               VkDevice             device,
                                               const VolkDeviceTable& table,
                                               MemoryAllocator&     allocator,
                                               VkSurfaceKHR         surface,
                                               const SurfaceSwapchain& shape,
                                               vn::String*          why);

    /**
     * @brief Destroys every object of this chain (idempotent).
     *
     * @warning The caller has proved the queue names none of it, or is on the lost-device shutdown path.
     */
    void destroy() noexcept;

    /** @brief Answers whether a live swapchain handle exists. */
    bool exists() const noexcept
    {
        return swapchain_ != VK_NULL_HANDLE;
    }

    /** @brief Answers whether the chain has images, views, semaphores and a depth picture. */
    bool ready() const noexcept
    {
        return swapchain_ != VK_NULL_HANDLE && !images_.empty() && depth_view_ != VK_NULL_HANDLE;
    }

  public:
    VkSwapchainKHR handle() const noexcept { return swapchain_; }
    VkSwapchainKHR* handlePtr() noexcept { return &swapchain_; }
    VkFormat format() const noexcept { return format_; }
    VkColorSpaceKHR colorSpace() const noexcept { return color_space_; }
    VkExtent2D extent() const noexcept { return extent_; }
    const RenderPassCompatibility& compatibility() const noexcept { return compatibility_; }
    VkSemaphore imageAvailable() const noexcept { return image_available_; }

    std::size_t imageCount() const noexcept { return images_.size(); }
    const SwapchainImage& image(std::size_t index) const noexcept { return images_[index]; }
    SwapchainImage& image(std::size_t index) noexcept { return images_[index]; }

    VkImage depthImage() const noexcept { return depth_; }
    VkImageView depthView() const noexcept { return depth_view_; }
    ImageLayout depthLayout() const noexcept { return depth_layout_; }
    void setDepthLayout(ImageLayout layout) noexcept { depth_layout_ = layout; }

  private:
    void destroyLocalResources() noexcept;
    void refreshCompatibility() noexcept;

    DeviceQueue*      queue_{ nullptr };
    VkDevice          device_{ VK_NULL_HANDLE };
    const VolkDeviceTable* table_{ nullptr };
    MemoryAllocator*  allocator_{ nullptr };

    VkSwapchainKHR swapchain_{ VK_NULL_HANDLE };
    VkFormat       format_{ VK_FORMAT_UNDEFINED };
    VkColorSpaceKHR color_space_{ VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    VkExtent2D     extent_{ 0U, 0U }; ///< Extent of the live chain; 0x0 when no chain exists (see create/destroy).
    RenderPassCompatibility compatibility_{};

    std::vector<SwapchainImage> images_{};
    VkSemaphore image_available_{ VK_NULL_HANDLE };
    VkImage     depth_{ VK_NULL_HANDLE };
    MemorySlice depth_memory_{};
    VkImageView depth_view_{ VK_NULL_HANDLE };
    ImageLayout depth_layout_{ ImageLayout::Undefined };
};

VN_BACKEND_VK_NS_END
