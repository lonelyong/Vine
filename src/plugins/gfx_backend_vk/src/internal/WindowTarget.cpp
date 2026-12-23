#include <vine/backend_vk/internal/WindowTarget.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/backend_vk/internal/WindowSystem.hpp>
#include <vine/graphics/RenderTarget.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

/// @brief The depth format every window target uses (the same D24 the off-screen targets use).
constexpr VkFormat kDepthFormat = VK_FORMAT_D24_UNORM_S8_UINT;

/// @brief How long an acquire waits for the presentation engine before the frame is skipped (see WindowTarget::acquire).
constexpr std::uint64_t kAcquireTimeoutNanoseconds = 1'000'000'000ULL;

/**
 * @brief How well one surface format pair fits this backend: 2 = 8-bit sRGB, 1 = some sRGB colour space, 0 = anything.
 *
 * THE PASSES WRITE LINEAR AND THE TARGET FORMAT CARRIES THE TRANSFER FUNCTION (see `RenderTarget::ColorFormat` and
 * `ADR-2026-11-26-linear-light-is-encoded-by-the-target-format`): an off-screen 8-bit target stores linear bytes and
 * nothing encodes into it, so a window is the one place that encoding can happen - an `*_SRGB` pair is what puts the
 * same linear light on screen at the right brightness. A surface that offers none still presents in what it lists.
 */
constexpr int formatRank(const VkSurfaceFormatKHR offered) noexcept
{
    if (offered.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
        return 0;
    }
    return offered.format == VK_FORMAT_B8G8R8A8_SRGB || offered.format == VK_FORMAT_R8G8B8A8_SRGB ? 2 : 1;
}

} // namespace

SurfaceSwapchain surfaceSwapchain(const VkSurfaceCapabilitiesKHR& capabilities,
                                  const std::span<const VkSurfaceFormatKHR> formats,
                                  const std::uint32_t wanted_width,
                                  const std::uint32_t wanted_height) noexcept
{
    SurfaceSwapchain shape{};
    if (formats.empty()) {
        shape.refusal = SurfaceRefusal::NoFormats;
        return shape;
    }

    // THE SURFACE'S ORDER IS ITS PREFERENCE, narrowed by what the engine's linear shading wants a window to decode:
    // the FIRST pair of the HIGHEST rank wins - an 8-bit sRGB pair beats any other sRGB colour space, which beats what
    // the surface listed first, and within one rank the earlier entry wins. One scan states the priority as the value
    // it is; the two scans this replaces (an sRGB one, then an 8-bit one overriding it) said the same thing through
    // loop order, so a third tier could only be added by reasoning about where to insert it.
    shape.format  = formats.front();
    int best_rank = formatRank(shape.format);
    for (const VkSurfaceFormatKHR& offered : formats) {
        const int rank = formatRank(offered);
        if (rank > best_rank) {
            shape.format = offered;
            best_rank    = rank;
        }
    }
    // THE UNDEFINED SENTINEL IS "NO PREFERRED FORMAT", NOT A FORMAT (review 29): a surface may answer with one entry
    // whose format is UNDEFINED meaning the application chooses, and `VkSwapchainCreateInfoKHR::imageFormat` may not be
    // UNDEFINED - so the classic 8-bit pair is chosen here, the same one vk-bootstrap falls back to.
    if (shape.format.format == VK_FORMAT_UNDEFINED) {
        shape.format = VkSurfaceFormatKHR{ VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    }

    // EXTENT: a windowed surface states one (and follows it); a free one takes the announced size.
    if (capabilities.currentExtent.width != std::numeric_limits<std::uint32_t>::max()) {
        shape.extent = capabilities.currentExtent;
    }
    else {
        const std::uint32_t announced_width  = wanted_width > 0U ? wanted_width : 64U;
        const std::uint32_t announced_height = wanted_height > 0U ? wanted_height : 64U;
        shape.extent.width  = std::clamp(announced_width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
        shape.extent.height = std::clamp(announced_height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
    }
    if (shape.extent.width == 0U || shape.extent.height == 0U) {
        shape.refusal = SurfaceRefusal::ZeroExtent;
        return shape;
    }

    // ONE IMAGE PRESENTING WHILE THE NEXT IS DRAWN, inside the range the surface states (`maxImageCount` 0 = no cap).
    shape.image_count = capabilities.minImageCount + 1U;
    if (capabilities.maxImageCount > 0U && shape.image_count > capabilities.maxImageCount) {
        shape.image_count = capabilities.maxImageCount;
    }

    shape.composite_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if ((capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) == 0U) {
        // Take the first supported mode rather than failing: the picture is the same. The LAST arm needs no test of
        // its own: the surface states at least one mode (Vulkan requires it), so with OPAQUE, POST and PRE all
        // absent the one bit left is INHERIT - a mode it supports.
        const VkCompositeAlphaFlagsKHR supported = capabilities.supportedCompositeAlpha;
        shape.composite_alpha = (supported & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR) != 0U ? VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR
                                : (supported & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) != 0U ? VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR
                                                                                                : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    }

    // THE ONE ANSWER THAT IS A REFUSAL (review 29): every pass this backend records draws into the window's image, so a
    // surface whose images are not colour attachments has no window target - said here, once, instead of surfacing as
    // a `vkCreateSwapchainKHR` failure whose sentence names no cause.
    if ((capabilities.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) == 0U) {
        shape.refusal = SurfaceRefusal::NoColorUsage;
        return shape;
    }
    return shape;
}

vn::String surfaceRefusalSentence(const SurfaceRefusal refusal)
{
    switch (refusal) {
    case SurfaceRefusal::NoFormats:
        return vn::String(u8"vk: the window surface offers no formats");
    case SurfaceRefusal::ZeroExtent:
        return vn::String(u8"vk: the window surface has a zero extent");
    case SurfaceRefusal::NoColorUsage:
        return vn::String(u8"vk: the window surface's images cannot be drawn into (its supportedUsageFlags has no "
                          u8"VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)");
    case SurfaceRefusal::None:
        break; // not a refusal, so no sentence (see the header)
    }
    return vn::String{};
}

struct WindowTarget::Impl {
    WindowDevice device{};
    bool         attached{ false };
    bool         detached{ false };
    /// The window this target presents through, with the API that may interpret it (see NativeWindowHandle).
    vn::windowing::NativeWindowHandle handle{};

    /// The device's window-system services: the connection a surface is created on (borrowed, never closed here).
    WindowSystem* window_system{ nullptr };
    VkInstance    instance{ VK_NULL_HANDLE };
    VkSurfaceKHR  surface{ VK_NULL_HANDLE };

    VkSwapchainKHR swapchain{ VK_NULL_HANDLE };
    VkFormat       format{ VK_FORMAT_UNDEFINED };
    VkColorSpaceKHR color_space{ VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    VkExtent2D     extent{ 64U, 64U };
    /// The pipeline compatibility cached with the chain's format: `compatibility()` answers a borrowed value, and
    /// PassTarget reads it per claimed pass, so a rebuild refreshes this value instead of rebuilding vectors per pass.
    RenderPassCompatibility compatibility{};
    int            requested_width{ 0 };
    int            requested_height{ 0 };
    bool           needs_recreate{ false };
    /// True once an acquire or present answered `VK_ERROR_DEVICE_LOST`: the session is over, and no swapchain can
    /// fix it (see WindowTarget::deviceLost).
    bool           device_lost{ false };

    std::vector<VkImage>     images;
    std::vector<VkImageView> views;

    VkImage       depth{ VK_NULL_HANDLE };
    MemorySlice   depth_memory{};
    VkImageView   depth_view{ VK_NULL_HANDLE };

    /// The layout each swapchain image is in, indexed like @ref images (see WindowTarget::beginPass): `Undefined` on its
    /// first use, `Present` once it has been presented, the colour attachment layout in between. PER IMAGE because the
    /// presentation engine hands out a different one each frame, and "never used yet" is not a fact about the target.
    std::vector<ImageLayout> image_layouts;
    /// The layout the shared depth image is in: `Undefined` on its first use, a depth attachment afterwards.
    ImageLayout depth_layout{ ImageLayout::Undefined };

    VkSemaphore image_available{ VK_NULL_HANDLE };
    /// ONE PRESENT-WAIT SEMAPHORE PER SWAPCHAIN IMAGE, indexed by the acquired image (see renderFinishedOfAcquiredImage).
    ///
    /// @note
    /// - WHY NOT ONE: `vkQueuePresentKHR` keeps the semaphore until the presentation engine is done with the image, and
    ///   an image may be presented and NOT re-acquired for several frames. Signalling one semaphore again before that
    ///   is a reuse the spec forbids (VUID-vkQueueSubmit-pSignalSemaphores-00067), which the validation layer reports
    ///   as "may still be in use by VkSwapchainKHR" - measured in the app. One per image makes each signal happen only
    ///   after that image's previous present has been consumed by the next acquire.
    std::vector<VkSemaphore> render_finished;

    std::uint32_t image_index{ 0U };
    bool          image_acquired{ false };
    /// True between @ref beginPass and @ref endPass in the file's own terms: it records whether a rendering instance is
    /// open, so the pair cannot close one that was never opened (see WindowTarget::beginPass' guard).
    bool          pass_open{ false };

    /** @brief Gets the present-wait semaphore of the image acquired NOW (`VK_NULL_HANDLE` when none is). */
    VkSemaphore renderFinishedOfAcquiredImage() const noexcept
    {
        return image_acquired && image_index < render_finished.size() ? render_finished[image_index] : VK_NULL_HANDLE;
    }

    /** @brief Refreshes the cached compatibility from the current swapchain format (see @ref compatibility). */
    void refreshCompatibility()
    {
        using vn::graphics::RenderTarget;
        compatibility.color_formats.assign(1U, RenderTarget::ColorFormat::RGBA8);
        compatibility.device_color_formats.assign(1U, DeviceFormat{ static_cast<std::uint32_t>(format) });
        compatibility.depth_format        = RenderTarget::DepthFormat::D24;
        compatibility.device_depth_format = DeviceFormat{ static_cast<std::uint32_t>(kDepthFormat) };
        compatibility.samples             = 1U;
        compatibility.render_pass_key     = kSingleSubpassRenderPass;
    }

    /** @brief Creates the swapchain's views, depth image and layout bookkeeping for the current images. */
    [[nodiscard]] bool createSwapchainObjects(vn::String* why)
    {
        // EVERY IMAGE STARTS UNDEFINED: a swapchain image nobody has presented is in `UNDEFINED` on its first use, and
        // which one the presentation engine hands out next is its choice - so the record is per image (see beginPass).
        image_layouts.assign(images.size(), ImageLayout::Undefined);
        depth_layout = ImageLayout::Undefined;
        views.resize(images.size(), VK_NULL_HANDLE);

        // THE ACQUIRE SEMAPHORE IS REBUILT WITH THE CHAIN, AND THAT IS THE REPAIR FOR AN ABANDONED FRAME: `abandonFrame`
        // gives the acquired image back without presenting it, so the signal `vkAcquireNextImageKHR` left on this
        // semaphore is never consumed - and the next acquire requires an UNSIGNALLED one
        // (VUID-vkAcquireNextImageKHR-semaphore-01286). Every path here ran after `destroySwapchainWhenIdle`, so nothing
        // waits on the old object and destroying it is legal.
        if (image_available != VK_NULL_HANDLE) {
            device.table->vkDestroySemaphore(device.device, image_available, nullptr);
            image_available = VK_NULL_HANDLE;
        }
        {
            VkSemaphoreCreateInfo acquire_info{};
            acquire_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            if (device.table->vkCreateSemaphore(device.device, &acquire_info, nullptr, &image_available) != VK_SUCCESS) {
                image_available = VK_NULL_HANDLE;
                if (why != nullptr) {
                    *why = vn::String(u8"vk: the window's acquire semaphore could not be created");
                }
                return false;
            }
        }
        for (std::size_t index = 0; index < images.size(); ++index) {
            VkImageViewCreateInfo view{};
            view.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view.image                           = images[index];
            view.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
            view.format                          = format;
            view.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
            view.subresourceRange.levelCount     = 1U;
            view.subresourceRange.layerCount     = 1U;
            if (device.table->vkCreateImageView(device.device, &view, nullptr, &views[index]) != VK_SUCCESS) {
                if (why != nullptr) {
                    *why = vn::String(u8"vk: a swapchain image view could not be created");
                }
                return false;
            }
        }

        // ONE PRESENT-WAIT SEMAPHORE PER IMAGE (see render_finished): created with the images they belong to, so a
        // rebuilt swapchain (a resize) gets a fresh set and nothing names a semaphore the presentation engine holds.
        VkSemaphoreCreateInfo semaphore_info{};
        semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        render_finished.assign(images.size(), VK_NULL_HANDLE);
        for (std::size_t index = 0; index < images.size(); ++index) {
            if (device.table->vkCreateSemaphore(device.device, &semaphore_info, nullptr, &render_finished[index]) != VK_SUCCESS) {
                render_finished[index] = VK_NULL_HANDLE;
                if (why != nullptr) {
                    *why = vn::String(u8"vk: the window's present semaphores could not be created");
                }
                return false;
            }
        }

        // THE DEPTH IMAGE: one image shared by every swapchain image (the first pass of every frame clears it).
        VkImageCreateInfo depth_info{};        depth_info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        depth_info.imageType     = VK_IMAGE_TYPE_2D;
        depth_info.extent        = VkExtent3D{ extent.width, extent.height, 1U };
        depth_info.mipLevels     = 1U;
        depth_info.arrayLayers   = 1U;
        depth_info.format        = kDepthFormat;
        depth_info.tiling        = VK_IMAGE_TILING_OPTIMAL;
        // THE CREATION LAYOUT IS THE TABLE'S Undefined ROW, the same value the depth record starts at (see BarrierPlan).
        depth_info.initialLayout = stateOf(ImageLayout::Undefined).layout;
        depth_info.usage         = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        depth_info.samples       = VK_SAMPLE_COUNT_1_BIT;
        depth_info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        if (device.table->vkCreateImage(device.device, &depth_info, nullptr, &depth) != VK_SUCCESS) {
            depth = VK_NULL_HANDLE;
            if (why != nullptr) {
                *why = vn::String(u8"vk: the window's depth image could not be created");
            }
            return false;
        }

        VkMemoryRequirements requirements{};
        device.table->vkGetImageMemoryRequirements(device.device, depth, &requirements);
        depth_memory = device.allocator->allocate(requirements, MemoryPurpose::DeviceLocal, MemoryTiling::Optimal);
        if (!depth_memory.valid()) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: the pool could not serve the window's depth image");
            }
            return false;
        }
        if (device.table->vkBindImageMemory(device.device, depth, depth_memory.memory, depth_memory.offset) != VK_SUCCESS) {
            device.allocator->release(depth_memory);
            if (why != nullptr) {
                *why = vn::String(u8"vk: the window's depth image memory could not be bound");
            }
            return false;
        }

        VkImageViewCreateInfo depth_view_info{};
        depth_view_info.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        depth_view_info.image                           = depth;
        depth_view_info.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
        depth_view_info.format                          = kDepthFormat;
        depth_view_info.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_DEPTH_BIT;
        depth_view_info.subresourceRange.levelCount     = 1U;
        depth_view_info.subresourceRange.layerCount     = 1U;
        if (device.table->vkCreateImageView(device.device, &depth_view_info, nullptr, &depth_view) != VK_SUCCESS) {
            depth_view = VK_NULL_HANDLE;
            if (why != nullptr) {
                *why = vn::String(u8"vk: the window's depth view could not be created");
            }
            return false;
        }

        // NO RENDER PASS AND NO FRAMEBUFFER: a window pass states these attachments on the command buffer (see
        // beginPass). The formats a pipeline is built for come from `compatibility()`, not from a structure.
        return true;
    }

    /**
     * @brief Ends the queue's use of the swapchain, then destroys it (idempotent).
     *
     * @details
     * - THE WAIT IS THE POINT: a submitted batch still refers to the swapchain and to its per-image present
     *   semaphores, so destroying either while the queue holds them is undefined behaviour - validation says so by
     *   name (`VUID-vkDestroySemaphore-semaphore-05149`, found by moving a window onto a new handle).
     * - Every teardown goes through this, never through destroySwapchain(): a host verb and a session teardown are
     *   both moments when frames may be in flight, and `createSwapchain` needs the same idle before it replaces the
     *   chain. The wait costs one stall per window move / resize / shutdown - never a steady frame.
     */
    void destroySwapchainWhenIdle() noexcept
    {
        // NOTHING THE QUEUE CAN STILL NAME, SO NOTHING TO STAND IT DOWN FOR: a target that lost its chain outright (a
        // rebuild that failed) is in that state every frame until the pool serves it again, and waiting for a device
        // that is already idle would put a stall on each retry (see WindowTarget::acquire).
        const bool holds_nothing = swapchain == VK_NULL_HANDLE && depth == VK_NULL_HANDLE && depth_view == VK_NULL_HANDLE &&
                                   views.empty() && render_finished.empty();
        if (!holds_nothing && device.device != VK_NULL_HANDLE && device.table != nullptr) {
            (void)device.table->vkDeviceWaitIdle(device.device);
        }
        destroySwapchain();
    }

    /** @brief Destroys the swapchain and everything hanging off it (idempotent).
     *
     * @warning The caller has proved the queue names none of it (see destroySwapchainWhenIdle).
     */
    void destroySwapchain() noexcept
    {
        // THE CHAIN IS OWED FROM HERE ON (`G4`, review 20 `Z23`): this is the ONE function that removes a chain, so the
        // flag that says "a build is due" is raised HERE rather than by each caller - `acquire` reads it to decide
        // whether to rebuild, and a caller that raised it by hand could forget, leaving a target with no chain and
        // nothing asking for one. Only a complete build (see createSwapchain) clears it.
        needs_recreate = true;
        if (device.device != VK_NULL_HANDLE && device.table != nullptr) {
            if (depth_view != VK_NULL_HANDLE) {
                device.table->vkDestroyImageView(device.device, depth_view, nullptr);
                depth_view = VK_NULL_HANDLE;
            }
            if (depth != VK_NULL_HANDLE) {
                device.table->vkDestroyImage(device.device, depth, nullptr);
                depth = VK_NULL_HANDLE;
            }
            if (device.allocator != nullptr) {
                device.allocator->release(depth_memory);
            }
            for (const VkImageView view : views) {
                if (view != VK_NULL_HANDLE) {
                    device.table->vkDestroyImageView(device.device, view, nullptr);
                }
            }
            views.clear();
            for (const VkSemaphore semaphore : render_finished) {
                if (semaphore != VK_NULL_HANDLE) {
                    device.table->vkDestroySemaphore(device.device, semaphore, nullptr);
                }
            }
            render_finished.clear();
            if (swapchain != VK_NULL_HANDLE) {
                device.table->vkDestroySwapchainKHR(device.device, swapchain, nullptr);
                swapchain = VK_NULL_HANDLE;
            }
            images.clear();
            image_layouts.clear();
            depth_layout = ImageLayout::Undefined;
        }
        image_acquired = false;
    }

    /** @brief Creates (or recreates) the swapchain from the surface's current capabilities. */
    [[nodiscard]] bool createSwapchain(vn::String* why)
    {
        if (!attached || detached || surface == VK_NULL_HANDLE || device.device == VK_NULL_HANDLE) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: the window target has no surface or device to build a swapchain on");
            }
            return false;
        }

        destroySwapchainWhenIdle();

        VkSurfaceCapabilitiesKHR capabilities{};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device.physical, surface, &capabilities) != VK_SUCCESS) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: the window surface reported no capabilities");
            }
            return false;
        }

        // THE LISTING CALL IS THE AUTHORITY ON ITS OWN COUNT (`G4`, review 31): the vector is sized by the count the
        // SECOND call writes, so the resolver sees exactly the pairs the driver listed - a list that shrank between the
        // two calls is not padded with entries nobody named, and a surface that now lists none reaches the
        // `SurfaceRefusal::NoFormats` answer below instead of a second sentence spoken here.
        std::uint32_t format_count = 0;
        if (vkGetPhysicalDeviceSurfaceFormatsKHR(device.physical, surface, &format_count, nullptr) != VK_SUCCESS) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: the window surface's format list could not be read");
            }
            return false;
        }
        std::vector<VkSurfaceFormatKHR> formats(format_count);
        if (format_count > 0U &&
            vkGetPhysicalDeviceSurfaceFormatsKHR(device.physical, surface, &format_count, formats.data()) != VK_SUCCESS) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: the window surface's format list could not be read");
            }
            return false;
        }
        formats.resize(format_count);
        // WHAT THIS SURFACE MAY BE, AS ONE VALUE (see `surfaceSwapchain`, review 29): the format pair, the extent, the
        // image count and a composite mode - every field inside what the surface allows, and each chosen by the one
        // rule the function states - so the request below restates nothing it has not read, and refuses before
        // `vkCreateSwapchainKHR` what the surface already said no to.
        const SurfaceSwapchain shape =
            surfaceSwapchain(capabilities,
                             formats,
                             requested_width > 0 ? static_cast<std::uint32_t>(requested_width) : 0U,
                             requested_height > 0 ? static_cast<std::uint32_t>(requested_height) : 0U);
        if (!shape.ok()) {
            // THE CAUSE'S OWN SENTENCE (`surfaceRefusalSentence`): one place spells each refusal, and none of them is
            // repeated in this function (review 31).
            if (why != nullptr) {
                *why = surfaceRefusalSentence(shape.refusal);
            }
            return false;
        }
        format      = shape.format.format;
        color_space = shape.format.colorSpace;
        extent      = shape.extent;
        refreshCompatibility();

        VkSwapchainCreateInfoKHR info{};
        info.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        info.surface          = surface;
        info.minImageCount    = shape.image_count;
        info.imageFormat      = format;
        info.imageColorSpace  = color_space;
        info.imageExtent      = extent;
        info.imageArrayLayers = 1U;
        // THE ONE USAGE THE SHAPE CHECKED (see `surfaceSwapchain`): colour attachment is what every window pass draws
        // into, and the window's pixels are read through the platform's capture, never a transfer - so one bit is the
        // whole request and `supportedUsageFlags` was asked before it was made.
        info.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        // THE SURFACE'S OWN CURRENT TRANSFORM: it is the transform the presentation engine applies, so it is one the
        // surface supports, and stating it is what lets the engine present without a second rotation.
        info.preTransform     = capabilities.currentTransform;
        info.compositeAlpha   = shape.composite_alpha;
        info.presentMode      = VK_PRESENT_MODE_FIFO_KHR;
        info.clipped          = VK_TRUE;
        info.oldSwapchain     = VK_NULL_HANDLE;
        if (device.table->vkCreateSwapchainKHR(device.device, &info, nullptr, &swapchain) != VK_SUCCESS) {
            swapchain = VK_NULL_HANDLE;
            if (why != nullptr) {
                *why = vn::String(u8"vk: vkCreateSwapchainKHR refused the window's surface");
            }
            return false;
        }

        std::uint32_t created = 0;
        if (device.table->vkGetSwapchainImagesKHR(device.device, swapchain, &created, nullptr) != VK_SUCCESS || created == 0U) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: the swapchain reported no images");
            }
            destroySwapchain(); // no half-built chain outlives a failed build (see the header)
            return false;
        }
        images.resize(created);
        if (device.table->vkGetSwapchainImagesKHR(device.device, swapchain, &created, images.data()) != VK_SUCCESS || created == 0U) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: the swapchain's images could not be read");
            }
            destroySwapchain();
            return false;
        }
        // THE LISTING CALL IS THE AUTHORITY ON ITS OWN COUNT, on this call too: a driver that wrote fewer images than
        // the first call reported leaves no default null entries for the views loop to trip over.
        images.resize(created);
        if (!createSwapchainObjects(why)) {
            destroySwapchain();
            return false;
        }
        needs_recreate = false;
        return true;
    }
};

WindowTarget::WindowTarget(WindowSystem& window_system, const vn::windowing::NativeWindowHandle native_handle)
  : impl(std::make_unique<Impl>())
{
    impl->window_system = &window_system;
    impl->handle        = native_handle;
    impl->detached      = !native_handle.isValid();
    impl->refreshCompatibility();
}

WindowTarget::~WindowTarget()
{
    if (impl == nullptr) {
        return;
    }
    // THE SESSION'S OWN TEARDOWN ALREADY STOOD THE QUEUE DOWN (Device::shutdown), so this wait answers "already idle"
    // - it is here so the destructor does not depend on that order being remembered (an object that is dropped while
    // a frame is in flight must still not hand a live semaphore to vkDestroySemaphore).
    impl->destroySwapchainWhenIdle();
    if (impl->device.device != VK_NULL_HANDLE && impl->device.table != nullptr) {
        if (impl->image_available != VK_NULL_HANDLE) {
            impl->device.table->vkDestroySemaphore(impl->device.device, impl->image_available, nullptr);
            impl->image_available = VK_NULL_HANDLE;
        }
    }
    if (impl->surface != VK_NULL_HANDLE && impl->instance != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(impl->instance, impl->surface, nullptr);
        impl->surface = VK_NULL_HANDLE;
    }
}

bool WindowTarget::createSurface(const VkInstance instance, vn::String* why)
{
    if (impl->surface != VK_NULL_HANDLE) {
        return true;
    }
    if (!impl->handle.isValid()) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a window surface needs a valid tagged window handle");
        }
        return false;
    }
    impl->instance = instance;
    if (impl->window_system == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window target has no window system to create its surface on");
        }
        return false;
    }
    if (!impl->window_system->createSurface(instance, impl->handle, impl->surface, why)) {
        return false;
    }
    return true;
}

bool WindowTarget::attach(const WindowDevice& device, vn::String* why)
{
    impl->device      = device;
    impl->attached    = true;
    impl->device_lost = false; // a fresh device: the previous session's loss says nothing about this one
    if (!createSurface(device.instance, why)) {
        impl->attached = false;
        return false;
    }

    // THE QUEUE MUST BE ABLE TO PRESENT TO THIS SURFACE. The family was chosen from the FIRST surface the session had
    // (`Device::initialize`), and a session's SECOND window may sit on a surface that family cannot serve - a swapchain
    // built there would be refused by every present, forever. Asked here, once per surface, before anything is made;
    // the caller forwards the sentence through `vk.window.attach_failed`.
    VkBool32 presents = VK_FALSE;
    if (vkGetPhysicalDeviceSurfaceSupportKHR(device.physical, device.queue_family, impl->surface, &presents) != VK_SUCCESS || presents == VK_FALSE) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the device's queue family cannot present to this window's surface (the family is "
                              "the one the session chose for its first surface, and a second window may need another)");
        }
        impl->attached = false;
        return false;
    }

    // THE FIRST CHAIN IS OWED, NOT A CREATION GATE (`G3`, `G6`). `acquire` is the one verb that builds a chain - the
    // rule every later rebuild already follows - so binding a target and obtaining an image are two facts: a window
    // that is temporarily unpresentable (a minimised surface whose extent is zero) attaches here and is retried by the
    // next frame, instead of ending the session's presentation for a condition the next resize repairs. What this call
    // refuses is a window the DEVICE cannot serve at all: no surface, or a queue family that cannot present to it.
    impl->needs_recreate = true;
    return true;
}

bool WindowTarget::ready() const noexcept
{
    return impl != nullptr && impl->attached && !impl->detached && impl->swapchain != VK_NULL_HANDLE && impl->depth_view != VK_NULL_HANDLE;
}

WindowTarget::PresentationState WindowTarget::presentationState() const noexcept
{
    // THE FACTS IN THE ORDER THAT DECIDES THE SENTENCE (see the header): no window at all, a window this target was
    // never attached to, then the swapchain the (re)build leaves behind. `detached` always means "no binding": a move
    // whose surface could not be created drops the handle with the surface (see setWindowHandle), so the first
    // condition covers both "the window is gone" and "the move could not be served".
    if (impl == nullptr || !impl->handle.isValid() || impl->detached) {
        return PresentationState::Detached;
    }
    if (!impl->attached) {
        return PresentationState::NotAttached;
    }
    return ready() ? PresentationState::Ready : PresentationState::NoSwapchain;
}

bool WindowTarget::deviceLost() const noexcept
{
    return impl != nullptr && impl->device_lost;
}

VkSurfaceKHR WindowTarget::surfaceHandle() const noexcept
{
    return impl != nullptr ? impl->surface : VK_NULL_HANDLE;
}

bool WindowTarget::acquire(vn::String* why)
{
    if (impl->device_lost) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the device was lost; the window's next image cannot be acquired");
        }
        return false;
    }
    // THE GUARD ASKS THE WINDOW, NOT THE CHAIN (`G1` / `G4`, review 20 `Z23`). `ready()` answers "a chain exists right
    // now", and `createSwapchain` destroys the old chain BEFORE it builds the new one - so every way a rebuild can fail
    // (a zero extent, a refused `vkCreateSwapchainKHR`, a refused depth-image allocation) left an attached target with
    // no chain, and a guard on `ready()` refused it forever: the only call that could repair it was the call the guard
    // stopped. An attached, undetached target OWES a chain, and `needs_recreate` is what says so (see destroySwapchain),
    // so "there is none" is a state to repair here, never a reason to refuse.
    if (!impl->attached || impl->detached) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window target has no window to present on (its host window is gone, or it was "
                              "never attached to this device)");
        }
        return false;
    }
    if (impl->needs_recreate) {
        if (!impl->createSwapchain(why)) {
            return false;
        }
    }

    for (int attempt = 0; attempt < 2; ++attempt) {
        std::uint32_t index  = 0U;
        // A FINITE TIMEOUT. `UINT64_MAX` turns a surface the presentation engine never hands an image for (a stuck
        // window, a broken driver) into a hang with no diagnostic; a second is far longer than any healthy frame, so
        // a working surface never sees it, and the timeout is answered like any other failed acquire: the frame is
        // skipped and the episode is reported once (see the caller).
        const VkResult result = impl->device.table->vkAcquireNextImageKHR(impl->device.device,
                                                                          impl->swapchain,
                                                                          kAcquireTimeoutNanoseconds,
                                                                          impl->image_available,
                                                                          VK_NULL_HANDLE,
                                                                          &index);
        // `VK_SUBOPTIMAL_KHR` IS A SUCCESS (the same meaning `present()` gives it): the image index and the semaphore
        // signal are valid, and what the code states is that the chain no longer matches the surface - so this frame
        // draws and presents from it, and the NEXT acquire builds the replacement. Answering it as a failure dropped a
        // usable image, paid a device idle plus a full rebuild inside the frame, and made a second rebuild (with its own
        // ways to fail) part of a healthy resize (review 20 `Z24`).
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
            impl->image_index    = index;
            impl->image_acquired = true;
            if (result == VK_SUBOPTIMAL_KHR) {
                impl->needs_recreate = true; // the chain is owed a replacement; the next acquire builds it
            }
            return true;
        }
        if (result == VK_ERROR_DEVICE_LOST) {
            // NOT out of date: recreating the swapchain cannot fix a lost device (see deviceLost()). The device makes
            // the session-level report - this target only remembers the fact.
            impl->device_lost    = true;
            impl->image_acquired = false;
            if (why != nullptr) {
                *why = vn::String(u8"vk: vkAcquireNextImageKHR answered VK_ERROR_DEVICE_LOST");
            }
            return false;
        }
        if (result == VK_ERROR_OUT_OF_DATE_KHR) {
            impl->needs_recreate = true;
            if (attempt == 0) {
                // THE REBUILD REPORTS ITS OWN CAUSE (`createSwapchain` fills `why`): an out-of-date answer whose
                // replacement failed must reach the frame's report as the pool / surface refusal, not be overwritten
                // below by the generic "did not hand out an image" sentence.
                if (impl->createSwapchain(why)) {
                    continue;
                }
                impl->image_acquired = false;
                return false;
            }
        }
        impl->image_acquired = false;
        if (why != nullptr) {
            *why = vn::String(u8"vk: vkAcquireNextImageKHR did not hand out the window's next image");
        }
        return false;
    }
    return false;
}

void WindowTarget::beginPass(const VkCommandBuffer commands, const PassAttachmentOps& ops, BarrierTally* const tally)
{
    if (impl == nullptr || !impl->image_acquired || impl->image_index >= impl->images.size()) {
        return; // nothing acquired: the caller never reaches here (see acquire), and a pass with no image is nothing
    }
    const std::size_t index = impl->image_index;

    // THE IMAGE RENDERING WRITES is the acquired one; its colour FROM is what this image's own record says (Undefined on
    // first use, Present after it was presented, the colour layout between two passes of one frame). ONE IMAGE, ONE
    // RECORD, which is why the attachment's colour starting layouts are a one-entry span (see `PassAttachmentSet`).
    const VkImage     colour_image = impl->images[index];
    const VkImageView colour_view  = impl->views[index];
    const ImageLayout colour_from  = impl->image_layouts[index];

    PassAttachmentSet attachments{};
    attachments.extent   = VkExtent2D{ impl->extent.width, impl->extent.height };
    attachments.color    = PassRole{ std::span<const VkImage>(&colour_image, 1U),
                                     std::span<const VkImageView>(&colour_view, 1U),
                                     std::span<const ImageLayout>(&colour_from, 1U) };
    attachments.depth        = PassImage{ impl->depth, impl->depth_view, impl->depth_layout };
    attachments.depth_aspect = depthAspectMask(kDepthFormat);

    // A PRESENTED IMAGE IS ALWAYS STORED. `storeOp = DontCare` would discard the very picture the presentation engine
    // is about to hand to the compositor, so the window's one colour attachment takes `Store` whatever the pass
    // stated. The DEPTH is not forced: it is not presented, and a pass may discard it (a later pass that loads it is
    // the author's to order - the same rule every off-screen attachment follows).
    ResolvedAttachment window_colour = ops.color.empty() ? ResolvedAttachment{} : ops.color.front();
    window_colour.store              = vn::graphics::StoreOp::Store;
    const std::array<ResolvedAttachment, 1U> window_colour_ops{ window_colour };
    PassAttachmentOps                    effective = ops;
    effective.color                                    = std::span<const ResolvedAttachment>(window_colour_ops);

    // `beginRendering` records the barriers before the instance: every window pass announces its own, because the
    // instance may start in a layout the presentation engine left (Present) or one an earlier pass left (colour).
    beginRendering(*impl->device.table, commands, attachments, effective, tally);
    impl->image_layouts[index] = ImageLayout::ColorAttachment;
    impl->depth_layout         = ImageLayout::DepthAttachment;
    impl->pass_open            = true;
}

void WindowTarget::endPass(const VkCommandBuffer commands) const noexcept
{
    if (impl == nullptr || !impl->pass_open) {
        return; // nothing was opened (see beginPass): the pair closes only what it opened
    }
    impl->pass_open = false;
    endRendering(*impl->device.table, commands);
}

std::uint32_t WindowTarget::width() const noexcept
{
    return impl->extent.width;
}

std::uint32_t WindowTarget::height() const noexcept
{
    return impl->extent.height;
}

const RenderPassCompatibility& WindowTarget::compatibility() const noexcept
{
    return impl->compatibility;
}

VkSemaphore WindowTarget::imageAvailableSemaphore() const noexcept
{
    return impl->image_available;
}

VkSemaphore WindowTarget::renderFinishedSemaphore() const noexcept
{
    return impl->renderFinishedOfAcquiredImage();
}

void WindowTarget::recordPresentTransition(const VkCommandBuffer commands, BarrierTally* const tally)
{
    if (commands == VK_NULL_HANDLE || impl == nullptr || !impl->image_acquired || impl->image_index >= impl->images.size()) {
        return;
    }
    // THE TRANSITION IS TWO ROWS OF THE BARRIER TABLE: colour attachment -> present, with the record written by the same
    // call (see BarrierPlan::transitionImage). The table owns the layouts, the stage masks and the access masks, so this
    // function names none of them and cannot pair a layout with the wrong mask. The next acquire of this image then
    // starts from Present (see beginPass). The tally counts this dependency with the frame's other recorded barriers
    // (review 57: the present transition used to be invisible to `Device::recordingNumbers`).
    (void)transitionImage(*impl->device.table,
                          commands,
                          impl->images[impl->image_index],
                          impl->image_layouts[impl->image_index],
                          ImageLayout::Present,
                          VK_IMAGE_ASPECT_COLOR_BIT,
                          tally);
}

vn::graphics::PresentOutcome WindowTarget::present()
{
    if (impl == nullptr || !impl->image_acquired || impl->swapchain == VK_NULL_HANDLE ||
        impl->image_index >= impl->render_finished.size()) {
        return vn::graphics::PresentOutcome::Skipped;
    }

    VkPresentInfoKHR info{};
    info.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = 1U;
    info.pWaitSemaphores    = &impl->render_finished[impl->image_index];
    info.swapchainCount     = 1U;
    info.pSwapchains        = &impl->swapchain;
    info.pImageIndices      = &impl->image_index;
    const VkResult result   = impl->device.table->vkQueuePresentKHR(impl->device.queue, &info);
    impl->image_acquired    = false;

    if (result == VK_SUCCESS) {
        return vn::graphics::PresentOutcome::Presented;
    }
    if (result == VK_ERROR_DEVICE_LOST) {
        // NOT a window problem: a recreate cannot fix a lost device, so needs_recreate stays where it is and the
        // device ends the session once (see deviceLost(), and DeviceCore::noteDeviceLost for the report).
        impl->device_lost = true;
        return vn::graphics::PresentOutcome::Lost;
    }
    if (result == VK_SUBOPTIMAL_KHR) {
        impl->needs_recreate = true;
        return vn::graphics::PresentOutcome::Presented;
    }
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        // THE CHAIN NO LONGER MATCHES THE SURFACE - a rebuild, not a loss (Vulkan: "the swapchain is no longer
        // compatible with the surface and must be recreated"). The surface stated a new extent between this frame's
        // acquire and its present, which is what a layout landing mid-frame looks like. The replacement is built from
        // the extent the surface states NOW (see swapchainShape), and the NEXT frame draws the same content into it:
        // the engine forgets the announced size so the rebuild hangs off that announcement (RenderEngine::runEngineHalf).
        // There is no retry inside this frame - a host that reads this answer owes no move.
        impl->needs_recreate = true;
        return vn::graphics::PresentOutcome::Outdated;
    }
    if (result == VK_ERROR_SURFACE_LOST_KHR) {
        // THE SURFACE ITSELF IS GONE (the window was destroyed under it): a swapchain rebuild has nothing to hang off,
        // so this is the answer a host acts on by re-attaching. `needs_recreate` still goes up, so the next acquire
        // reports the same fact instead of drawing into an image that no longer belongs to a window.
        impl->needs_recreate = true;
        return vn::graphics::PresentOutcome::Lost;
    }
    impl->needs_recreate = true;
    return vn::graphics::PresentOutcome::Lost;
}

void WindowTarget::abandonFrame() noexcept
{
    if (impl == nullptr || !impl->image_acquired) {
        return; // nothing was taken from the presentation engine, so there is nothing to give back
    }
    // THE IMAGE AND THE SEMAPHORE BOTH GO BACK: `needs_recreate` makes the next acquire rebuild the chain, which
    // returns the acquired image, retires the signalled `image_available` and starts every layout record at Undefined
    // (see the header's note and `createSwapchainObjects`). Setting `image_acquired` false first keeps `present()` and
    // `endPass()` from touching an image this target no longer holds.
    impl->image_acquired = false;
    impl->pass_open      = false;
    impl->needs_recreate = true;
}

void WindowTarget::resize(const int width, const int height)
{
    if (impl == nullptr || width <= 0 || height <= 0) {
        return;
    }
    if (impl->requested_width != width || impl->requested_height != height) {
        impl->requested_width  = width;
        impl->requested_height = height;
        impl->needs_recreate   = true;
    }
}

void WindowTarget::setWindowHandle(const vn::windowing::NativeWindowHandle native_handle)
{
    if (impl == nullptr || impl->handle == native_handle) {
        return;
    }
    impl->destroySwapchainWhenIdle();
    if (impl->surface != VK_NULL_HANDLE && impl->instance != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(impl->instance, impl->surface, nullptr);
        impl->surface = VK_NULL_HANDLE;
    }
    // The CONNECTION is the device's (one per session), so a moved handle re-creates its surface on it: closing it
    // here would take every other window target's surface with it.
    impl->handle   = native_handle;
    impl->detached = !native_handle.isValid();
    if (impl->detached || !impl->attached) {
        return;
    }
    // THE MOVE RE-CREATES THE SURFACE AND OWES A CHAIN (`G3`, `G4`). The chain is the NEXT ACQUIRE's verb - that is
    // the rule a failed rebuild already follows (see WindowTarget::acquire) - so a surface that was created here is
    // not built on eagerly, and the acquire reports whatever the surface refuses with its own sentence.
    vn::String why;
    if (createSurface(impl->instance, &why)) {
        impl->needs_recreate = true;
        return;
    }
    // A SURFACE THAT CANNOT BE CREATED IS DIFFERENT: no later call can present on it, so the target detaches AND
    // DROPS THE BINDING it could not serve. Clearing the handle is what makes the host's next announcement - the SAME
    // window included - a fresh attempt; keeping it would trip the `handle == native_handle` early return above and
    // leave the target permanently detached (the defect review F3 names).
    impl->handle   = {};
    impl->detached = true;
}

vn::windowing::NativeWindowHandle WindowTarget::nativeHandle() const
{
    return impl != nullptr ? impl->handle : vn::windowing::NativeWindowHandle{};
}

VN_BACKEND_VK_NS_END
