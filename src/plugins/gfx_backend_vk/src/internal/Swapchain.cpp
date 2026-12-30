#include <vine/backend_vk/internal/Swapchain.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>

#include <vine/backend_vk/internal/DeviceQueue.hpp>
#include <vine/graphics/RenderTarget.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

constexpr VkFormat kDepthFormat = VK_FORMAT_D24_UNORM_S8_UINT;

} // namespace

Swapchain::Swapchain()
{
    refreshCompatibility();
}

Swapchain::~Swapchain()
{
    destroy();
}

void Swapchain::refreshCompatibility() noexcept
{
    using vn::graphics::RenderTarget;
    compatibility_.color_formats.assign(1U, RenderTarget::ColorFormat::RGBA8);
    compatibility_.device_color_formats.assign(1U, DeviceFormat{ static_cast<std::uint32_t>(format_) });
    compatibility_.depth_format        = RenderTarget::DepthFormat::D24;
    compatibility_.device_depth_format = DeviceFormat{ static_cast<std::uint32_t>(kDepthFormat) };
    compatibility_.samples             = 1U;
}

ShapeOutcome Swapchain::queryShape(const VkPhysicalDevice physical, const WindowSurface& surface, const std::uint32_t wanted_w, const std::uint32_t wanted_h)
{
    ShapeOutcome answer{};
    if (surface.handle() == VK_NULL_HANDLE) {
        answer.status = SurfaceQueryStatus::Failed;
        return answer;
    }

    VkSurfaceCapabilitiesKHR capabilities{};
    const VkResult caps_result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface.handle(), &capabilities);
    if (caps_result != VK_SUCCESS) {
        answer.status = surfaceQueryStatusOf(caps_result);
        return answer;
    }

    std::uint32_t format_count = 0;
    const VkResult count_result = vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface.handle(), &format_count, nullptr);
    if (count_result != VK_SUCCESS) {
        answer.status = surfaceQueryStatusOf(count_result);
        return answer;
    }
    std::vector<VkSurfaceFormatKHR> formats(format_count);
    if (format_count > 0U) {
        const VkResult list_result = vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface.handle(), &format_count, formats.data());
        if (list_result != VK_SUCCESS) {
            answer.status = surfaceQueryStatusOf(list_result);
            return answer;
        }
        formats.resize(format_count);
    }

    answer.status = SurfaceQueryStatus::Ok;
    answer.shape  = surfaceSwapchain(capabilities, formats, wanted_w, wanted_h);
    return answer;
}

SwapchainCreateStatus Swapchain::create(DeviceQueue&          queue,
                                        const VkDevice         device,
                                        const VolkDeviceTable& table,
                                        MemoryAllocator&      allocator,
                                        const VkSurfaceKHR    surface,
                                        const SurfaceSwapchain& shape,
                                        vn::String*           why)
{
    if (swapchain_ != VK_NULL_HANDLE || !images_.empty()) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window's swapchain was rebuilt while the previous chain still existed");
        }
        return SwapchainCreateStatus::Refused;
    }
    if (shape.refusal != SurfaceRefusal::None) {
        if (why != nullptr) {
            *why = surfaceRefusalSentence(shape.refusal);
        }
        return SwapchainCreateStatus::Refused;
    }

    queue_     = &queue;
    device_    = device;
    table_     = &table;
    allocator_ = &allocator;

    VkSwapchainCreateInfoKHR info{};
    info.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface          = surface;
    info.minImageCount    = shape.image_count;
    info.imageFormat      = shape.format.format;
    info.imageColorSpace  = shape.format.colorSpace;
    info.imageExtent      = shape.extent;
    info.imageArrayLayers = 1U;
    info.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    // The shape carries every surface answer the create info needs, including the transform; no second surface query
    // happens here, so there is no unclassified device-loss path left in the create.
    info.preTransform   = shape.transform;
    info.compositeAlpha = shape.composite_alpha;
    info.presentMode    = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped        = VK_TRUE;
    info.oldSwapchain   = VK_NULL_HANDLE;

    const QueueOperationResult created = queue.createSwapchain(info, swapchain_);
    if (created.result != VK_SUCCESS) {
        // A FAILED CREATE LEAVES THE VALUE EMPTY: `create` contract says a failure leaves no borrowed queue / device
        // / table / allocator behind, so a later `destroy()` or another create cannot act on stale pointers. The
        // queue already nulled the output handle on failure; `destroy()` resets every field.
        destroy();
        if (why != nullptr) {
            *why = vn::String(u8"vk: vkCreateSwapchainKHR refused the window's surface");
        }
        if (created.lost || created.result == VK_ERROR_DEVICE_LOST) {
            return SwapchainCreateStatus::DeviceLost;
        }
        if (created.result == VK_ERROR_SURFACE_LOST_KHR) {
            return SwapchainCreateStatus::SurfaceLost;
        }
        return SwapchainCreateStatus::Refused;
    }

    format_      = shape.format.format;
    color_space_ = shape.format.colorSpace;
    extent_      = shape.extent;
    refreshCompatibility();

    std::vector<VkImage> raw_images;
    const QueueOperationResult images_result = queue.swapchainImages(swapchain_, raw_images);
    if (images_result.result != VK_SUCCESS || raw_images.empty()) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the swapchain reported no images");
        }
        destroy();
        if (images_result.lost || images_result.result == VK_ERROR_DEVICE_LOST) {
            return SwapchainCreateStatus::DeviceLost;
        }
        if (images_result.result == VK_ERROR_SURFACE_LOST_KHR) {
            return SwapchainCreateStatus::SurfaceLost;
        }
        return SwapchainCreateStatus::Refused;
    }

    VkSemaphoreCreateInfo semaphore_info{};
    semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (table.vkCreateSemaphore(device, &semaphore_info, nullptr, &image_available_) != VK_SUCCESS) {
        image_available_ = VK_NULL_HANDLE;
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window's acquire semaphore could not be created");
        }
        destroy();
        return SwapchainCreateStatus::Refused;
    }

    images_.resize(raw_images.size());
    for (std::size_t index = 0; index < raw_images.size(); ++index) {
        images_[index].image = raw_images[index];
        detail::ImageViewSpec view_spec{};
        view_spec.image  = raw_images[index];
        view_spec.format = format_;
        if (!detail::createImageView(table, device, view_spec, images_[index].view)) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: a swapchain image view could not be created");
            }
            destroy();
            return SwapchainCreateStatus::Refused;
        }
        if (table.vkCreateSemaphore(device, &semaphore_info, nullptr, &images_[index].present_semaphore) != VK_SUCCESS) {
            images_[index].present_semaphore = VK_NULL_HANDLE;
            if (why != nullptr) {
                *why = vn::String(u8"vk: the window's present semaphores could not be created");
            }
            destroy();
            return SwapchainCreateStatus::Refused;
        }
    }

    detail::ImageSpec depth_spec{};
    depth_spec.width  = extent_.width;
    depth_spec.height = extent_.height;
    depth_spec.format = kDepthFormat;
    depth_spec.usage  = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const detail::ImageCreateError depth_creation = detail::createImage(table, device, allocator, depth_spec, depth_, depth_memory_);
    if (depth_creation != detail::ImageCreateError::None) {
        if (why != nullptr) {
            if (depth_creation == detail::ImageCreateError::CreateFailed) {
                *why = vn::String(u8"vk: the window's depth image could not be created");
            }
            else if (depth_creation == detail::ImageCreateError::MemoryRefused) {
                *why = vn::String(u8"vk: the pool could not serve the window's depth image");
            }
            else {
                *why = vn::String(u8"vk: the window's depth image memory could not be bound");
            }
        }
        destroy();
        return SwapchainCreateStatus::Refused;
    }

    detail::ImageViewSpec depth_view_spec{};
    depth_view_spec.image  = depth_;
    depth_view_spec.format = kDepthFormat;
    depth_view_spec.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    if (!detail::createImageView(table, device, depth_view_spec, depth_view_)) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window's depth view could not be created");
        }
        destroy();
        return SwapchainCreateStatus::Refused;
    }
    depth_layout_ = ImageLayout::Undefined;
    return SwapchainCreateStatus::Ok;
}

void Swapchain::destroyLocalResources() noexcept
{
    if (table_ != nullptr && device_ != VK_NULL_HANDLE) {
        detail::destroyImageView(*table_, device_, depth_view_);
        if (allocator_ != nullptr) {
            detail::destroyImage(*table_, device_, *allocator_, depth_, depth_memory_);
        }
        for (SwapchainImage& image : images_) {
            detail::destroyImageView(*table_, device_, image.view);
            if (image.present_semaphore != VK_NULL_HANDLE) {
                table_->vkDestroySemaphore(device_, image.present_semaphore, nullptr);
                image.present_semaphore = VK_NULL_HANDLE;
            }
        }
        if (image_available_ != VK_NULL_HANDLE) {
            table_->vkDestroySemaphore(device_, image_available_, nullptr);
            image_available_ = VK_NULL_HANDLE;
        }
    }
    images_.clear();
    depth_layout_ = ImageLayout::Undefined;
}

void Swapchain::destroy() noexcept
{
    destroyLocalResources();
    if (swapchain_ != VK_NULL_HANDLE && queue_ != nullptr) {
        queue_->destroySwapchain(swapchain_);
    }
    else {
        swapchain_ = VK_NULL_HANDLE;
    }
    queue_     = nullptr;
    device_    = VK_NULL_HANDLE;
    table_     = nullptr;
    allocator_ = nullptr;
    format_      = VK_FORMAT_UNDEFINED;
    color_space_ = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    extent_      = VkExtent2D{ 0U, 0U };
    refreshCompatibility();
}

VN_BACKEND_VK_NS_END
