#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>

#include <volk.h>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief The backend's ONE image and image-view factory: every `VkImage` and `VkImageView` this plugin creates is
 *        made here, with the birth rules and failure cleanup stated once.
 *
 * @details
 * - WHY ONE FACTORY (`G1` / `G6` / `G10`). Target attachments (`TargetObjects`), texture revisions and stand-ins
 *   (`ContentImages`) and the window's depth image (`WindowTarget`) each used to repeat the same sequence
 *   (`vkCreateImage` -> memory requirements -> pool slice -> bind -> view) and their own partial-failure cleanup.
 *   The rules an image is born under - 2D, optimal tiling, exclusive sharing, the barrier table's `Undefined` layout,
 *   device-local memory - are the same for all of them, so a new image kind (a layered target, a new attachment
 *   format) would otherwise copy the sequence again and could miss one of those rules (`G10`).
 * - WHAT THE CALLER DECIDES. Extent, format, usage, sample count, mip levels, array layers and create flags are
 *   the image's own facts (`ImageSpec`); the factory decides only the shared birth rules and the memory/binding
 *   mechanics. Device limits and format features stay with the caller that owns the refusal vocabulary
 *   (`TargetTable` / `ContentImages`), so the factory reports no diagnostic of its own.
 * - WHAT A FAILURE LEAVES BEHIND. `createImage` answers an `ImageCreateError` and leaves @p image null and @p memory
 *   invalid on every failure: a failed bind destroys the image it could not bind and returns its slice to the pool.
 *   That makes "did the caller remember to clean up the half-built image?" a question the factory has already
 *   answered, exactly as `HostBuffer.hpp` does for buffers. A memory refusal is also reported by the pool's own
 *   failure sink (see `MemoryAllocator`); `MemoryRefused` lets the caller keep its own sentence.
 * - VIEWS ARE THE SAME RULE. `createImageView` fills the shared view boilerplate (base mip/layer 0, the caller's
 *   view type/format/aspect/counts) and leaves @p view null on failure; `destroyImageView` clears it. The caller
 *   destroys the views before the image they name.
 * - IT IS A LOW-LEVEL UNIT (`C10`): nothing here includes `vine/graphics`, so the same helper can travel with
 *   `MemoryAllocator` / `HostBuffer` / `BarrierPlan` when a second consumer appears (`G8`: no shared library today).
 *
 * @warning Vulkan commands naming an image must be finished and the view destroyed before `destroyImage`; the
 *          helpers state creation and teardown mechanics, not the queue or frame lifetime that makes destruction legal.
 */
namespace detail {

/**
 * @brief What one image is, beside the rules every image this backend creates shares.
 *
 * @details
 * - The common birth rules live in @ref createImage; this value names only the facts that vary between a target
 *   attachment, a texture and a window depth image.
 */
struct ImageSpec {
    std::uint32_t         width{ 0 };                         ///< Image width in pixels (must be > 0).
    std::uint32_t         height{ 0 };                        ///< Image height in pixels (must be > 0).
    VkFormat              format{ VK_FORMAT_UNDEFINED };      ///< Image format; must be a valid 2D colour or depth format.
    VkImageUsageFlags     usage{ 0 };                         ///< Usages the image is created with (non-zero).
    std::uint32_t         mip_levels{ 1U };                   ///< Mip levels (at least 1).
    std::uint32_t         array_layers{ 1U };                 ///< Array layers (1 for 2D; 6 for a cube).
    VkSampleCountFlagBits samples{ VK_SAMPLE_COUNT_1_BIT };   ///< Sample count the attachment is created with.
    VkImageCreateFlags    flags{ 0 };                         ///< Extra create flags (for example cube-compatible).
};

/**
 * @brief What a view over one image exposes: the caller's shape, with the shared boilerplate filled by the factory.
 */
struct ImageViewSpec {
    VkImage            image{ VK_NULL_HANDLE };              ///< Image the view names (must be a valid handle).
    VkImageViewType    view_type{ VK_IMAGE_VIEW_TYPE_2D };   ///< 2D or cube view.
    VkFormat           format{ VK_FORMAT_UNDEFINED };        ///< Format the view exposes.
    VkImageAspectFlags aspect{ VK_IMAGE_ASPECT_COLOR_BIT };  ///< Aspect mask (colour, or depth).
    std::uint32_t      mip_levels{ 1U };                     ///< Mip levels the view exposes (from base 0).
    std::uint32_t      array_layers{ 1U };                   ///< Array layers the view exposes (from base 0).
};

/**
 * @brief What @ref createImage answered: success, or the step that failed.
 */
enum class ImageCreateError : std::uint8_t
{
    None,          ///< The image exists, is bound to a pool slice and is ready for a view.
    CreateFailed,  ///< `vkCreateImage` refused the request; no object or slice was left behind.
    MemoryRefused, ///< The pool could not serve the image's memory (see `MemoryAllocator`); the image was destroyed.
    BindFailed,    ///< `vkBindImageMemory` refused the slice; the image was destroyed and the slice returned.
};

/**
 * @brief Creates one image, allocates a device-local slice for it and binds it; failure leaves nothing behind.
 *
 * @details
 * - THE IMAGE IS BORN UNDER THE BACKEND'S ONE RULE: 2D, optimal tiling, exclusive sharing, the barrier table's
 *   `Undefined` layout (`stateOf(ImageLayout::Undefined)`), `DeviceLocal` memory and `Optimal` tiling (see
 *   `MemoryAllocator`). The caller names only what differs in @p spec.
 * - EVERY FAILURE IS SELF-CLEANING: a create failure leaves null/invalid; a memory refusal destroys the image and
 *   leaves @p memory invalid; a bind failure destroys the image and releases the slice it could not bind. A caller
 *   therefore never holds a half-built image it must remember to destroy.
 * - THE POOL STILL REPORTS ITS OWN REFUSAL through its sink (see `MemoryAllocator`); @ref ImageCreateError::MemoryRefused
 *   is this call's classification, not a second diagnostic route.
 *
 * @param table     Device entry points.
 * @param device    Logical device the image belongs to.
 * @param allocator The device's memory pool (the image is bound into a slice of it).
 * @param spec      The image facts (extent, format, usage, counts and flags).
 * @param image     Receives the image on success; null on every failure.
 * @param memory    Receives the pool slice on success; invalid on every failure.
 * @return `None` on success; otherwise the step that failed (see @ref ImageCreateError).
 */
[[nodiscard]] inline ImageCreateError createImage(const VolkDeviceTable& table,
                                                  const VkDevice         device,
                                                  MemoryAllocator&       allocator,
                                                  const ImageSpec&       spec,
                                                  VkImage&               image,
                                                  MemorySlice&           memory) noexcept
{
    image  = VK_NULL_HANDLE;
    memory = MemorySlice{};

    VkImageCreateInfo info{};
    info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.flags         = spec.flags;
    info.imageType     = VK_IMAGE_TYPE_2D;
    info.format        = spec.format;
    info.extent        = VkExtent3D{ spec.width, spec.height, 1U };
    info.mipLevels     = spec.mip_levels;
    info.arrayLayers   = spec.array_layers;
    info.samples       = spec.samples;
    info.tiling        = VK_IMAGE_TILING_OPTIMAL;
    info.usage         = spec.usage;
    info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    // A NEW IMAGE IS BORN IN THE BARRIER TABLE'S Undefined ROW: its first transition reads the same record every
    // consumer keeps, so creation and that first barrier cannot disagree (see BarrierPlan).
    info.initialLayout = stateOf(ImageLayout::Undefined).layout;
    if (table.vkCreateImage(device, &info, nullptr, &image) != VK_SUCCESS) {
        image = VK_NULL_HANDLE;
        return ImageCreateError::CreateFailed;
    }

    VkMemoryRequirements requirements{};
    table.vkGetImageMemoryRequirements(device, image, &requirements);
    memory = allocator.allocate(requirements, MemoryPurpose::DeviceLocal, MemoryTiling::Optimal);
    if (!memory.valid()) {
        table.vkDestroyImage(device, image, nullptr);
        image  = VK_NULL_HANDLE;
        memory = MemorySlice{};
        return ImageCreateError::MemoryRefused;
    }
    if (table.vkBindImageMemory(device, image, memory.memory, memory.offset) != VK_SUCCESS) {
        table.vkDestroyImage(device, image, nullptr);
        image = VK_NULL_HANDLE;
        allocator.release(memory);
        return ImageCreateError::BindFailed;
    }
    return ImageCreateError::None;
}

/**
 * @brief Destroys @p image and returns its slice to @p allocator (idempotent).
 *
 * @warning Destroy every view over the image before calling this.
 *
 * @param table     Device entry points.
 * @param device    Logical device that created the image.
 * @param allocator The device's memory pool (the slice is returned to it).
 * @param image     Image to destroy; set to null.
 * @param memory    The pool slice bound to the image; cleared.
 */
inline void destroyImage(const VolkDeviceTable& table,
                         const VkDevice         device,
                         MemoryAllocator&       allocator,
                         VkImage&               image,
                         MemorySlice&           memory) noexcept
{
    if (image != VK_NULL_HANDLE) {
        table.vkDestroyImage(device, image, nullptr);
        image = VK_NULL_HANDLE;
    }
    allocator.release(memory);
}

/**
 * @brief Creates a view over @p spec's image; failure leaves @p view null.
 *
 * @param table Device entry points.
 * @param device Logical device that created the image.
 * @param spec  The view's shape (image, type, format, aspect and exposed mip/layer counts).
 * @param view  Receives the view on success; null on failure.
 * @return true when the view exists.
 */
[[nodiscard]] inline bool createImageView(const VolkDeviceTable& table,
                                          const VkDevice         device,
                                          const ImageViewSpec&   spec,
                                          VkImageView&           view) noexcept
{
    view = VK_NULL_HANDLE;
    VkImageViewCreateInfo create{};
    create.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    create.image                           = spec.image;
    create.viewType                        = spec.view_type;
    create.format                          = spec.format;
    create.subresourceRange.aspectMask     = spec.aspect;
    create.subresourceRange.baseMipLevel   = 0U;
    create.subresourceRange.levelCount     = spec.mip_levels;
    create.subresourceRange.baseArrayLayer = 0U;
    create.subresourceRange.layerCount     = spec.array_layers;
    if (table.vkCreateImageView(device, &create, nullptr, &view) != VK_SUCCESS) {
        view = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

/**
 * @brief Destroys @p view and sets it to null (idempotent).
 *
 * @param table  Device entry points.
 * @param device Logical device that created the view.
 * @param view   View to destroy; set to null.
 */
inline void destroyImageView(const VolkDeviceTable& table, const VkDevice device, VkImageView& view) noexcept
{
    if (view != VK_NULL_HANDLE) {
        table.vkDestroyImageView(device, view, nullptr);
        view = VK_NULL_HANDLE;
    }
}

} // namespace detail

VN_BACKEND_VK_NS_END
