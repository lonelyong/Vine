#include <vine/backend_vk/internal/PresentationDevice.hpp>

#include <optional>
#include <utility>

#include <vine/backend_vk/internal/DeviceCore.hpp>

VN_BACKEND_VK_NS_BEGIN

AcquireAction acquireActionOf(const VkResult result) noexcept
{
    switch (result) {
    case VK_SUCCESS: return AcquireAction::Image;
    case VK_SUBOPTIMAL_KHR: return AcquireAction::SuboptimalImage;
    case VK_TIMEOUT: return AcquireAction::Timeout;
    case VK_ERROR_OUT_OF_DATE_KHR: return AcquireAction::Rebuild;
    case VK_ERROR_SURFACE_LOST_KHR: return AcquireAction::SurfaceLost;
    case VK_ERROR_DEVICE_LOST: return AcquireAction::DeviceLost;
    default: return AcquireAction::Failed;
    }
}

PresentAction presentActionOf(const VkResult result) noexcept
{
    switch (result) {
    case VK_SUCCESS: return PresentAction::Presented;
    case VK_SUBOPTIMAL_KHR: return PresentAction::PresentedSuboptimal;
    case VK_ERROR_OUT_OF_DATE_KHR: return PresentAction::Outdated;
    case VK_ERROR_SURFACE_LOST_KHR: return PresentAction::SurfaceLost;
    case VK_ERROR_DEVICE_LOST: return PresentAction::DeviceLost;
    default: return PresentAction::Failed;
    }
}

vn::graphics::PresentOutcome presentOutcomeOf(const PresentAction action) noexcept
{
    using vn::graphics::PresentOutcome;
    switch (action) {
    case PresentAction::Presented:
    case PresentAction::PresentedSuboptimal: return PresentOutcome::Presented;
    case PresentAction::Outdated: return PresentOutcome::Outdated;
    case PresentAction::SurfaceLost:
    case PresentAction::DeviceLost:
    case PresentAction::Failed: return PresentOutcome::Lost;
    }
    return PresentOutcome::Lost;
}

PresentationDevice::PresentationDevice(DeviceCore& owner, DeviceQueue& queue) noexcept
  : owner_(owner)
  , queue_(queue)
{
}

FrameGate::Exclusive PresentationDevice::enterHostVerb(const char8_t* const verb)
{
    return owner_.enterHostVerb(verb);
}

QueueSupportOutcome PresentationDevice::queryQueueSupport(const WindowSurface& surface, const std::uint32_t family) const
{
    QueueSupportOutcome answer = surface.queryQueueSupport(owner_.physical, family);
    if (answer.status == SurfaceQueryStatus::DeviceLost) {
        (void)owner_.noteDeviceLost(VK_ERROR_DEVICE_LOST, "vkGetPhysicalDeviceSurfaceSupportKHR");
    }
    return answer;
}

ShapeOutcome PresentationDevice::querySwapchainShape(const WindowSurface& surface, const int wanted_width, const int wanted_height) const
{
    const ShapeOutcome answer = Swapchain::queryShape(owner_.physical,
                                                      surface,
                                                      wanted_width > 0 ? static_cast<std::uint32_t>(wanted_width) : 0U,
                                                      wanted_height > 0 ? static_cast<std::uint32_t>(wanted_height) : 0U);
    if (answer.status == SurfaceQueryStatus::DeviceLost) {
        (void)owner_.noteDeviceLost(VK_ERROR_DEVICE_LOST, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    }
    return answer;
}

SwapchainCreateStatus PresentationDevice::buildSwapchain(const WindowSurface& surface,
                                                         Swapchain&           chain,
                                                         const int            wanted_width,
                                                         const int            wanted_height,
                                                         vn::String* const    why)
{
    const ShapeOutcome shape = querySwapchainShape(surface, wanted_width, wanted_height);
    if (shape.status == SurfaceQueryStatus::SurfaceLost) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window surface was lost");
        }
        return SwapchainCreateStatus::SurfaceLost;
    }
    if (shape.status == SurfaceQueryStatus::DeviceLost) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the device was lost while the window surface was queried");
        }
        return SwapchainCreateStatus::DeviceLost;
    }
    if (shape.status != SurfaceQueryStatus::Ok) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window surface's capabilities could not be read");
        }
        return SwapchainCreateStatus::Refused;
    }
    if (shape.shape.refusal != SurfaceRefusal::None) {
        if (why != nullptr) {
            *why = surfaceRefusalSentence(shape.shape.refusal);
        }
        return SwapchainCreateStatus::Refused;
    }
    const SwapchainCreateStatus status = chain.create(queue_,
                                                      owner_.device,
                                                      owner_.device_table,
                                                      owner_.allocator,
                                                      surface.handle(),
                                                      shape.shape,
                                                      why);
    if (status == SwapchainCreateStatus::Refused && !deviceUp()) {
        return SwapchainCreateStatus::DeviceLost;
    }
    return status;
}

AcquireOutcome PresentationDevice::acquire(const VkSwapchainKHR swapchain, const VkSemaphore image_available, const std::uint64_t timeout_ns) noexcept
{
    AcquireOutcome answer;
    std::uint32_t index = 0;
    const QueueOperationResult result = queue_.acquireNextImage(swapchain, image_available, timeout_ns, index);
    answer.image_index = index;
    answer.action = result.lost ? AcquireAction::DeviceLost : acquireActionOf(result.result);
    return answer;
}

PresentAttempt PresentationDevice::present(const VkSwapchainKHR swapchain, const std::uint32_t image_index, const VkSemaphore wait_semaphore) noexcept
{
    const QueueOperationResult result = queue_.present(swapchain, image_index, wait_semaphore);
    PresentAttempt             answer;
    answer.action  = result.lost ? PresentAction::DeviceLost : presentActionOf(result.result);
    answer.outcome = presentOutcomeOf(answer.action);
    return answer;
}

bool PresentationDevice::destroySwapchain(Swapchain& chain) noexcept
{
    if (!chain.exists() && chain.imageCount() == 0U) {
        return true;
    }
    if (owner_.device != VK_NULL_HANDLE && deviceUp()) {
        const std::optional<WaitIdleProof> proof = owner_.waitIdleProof();
        if (!proof.has_value()) {
            return false; // wait-idle needs the caller's already-held gate proof (P29)
        }
        const QueueOperationResult idle = queue_.waitIdle(*proof);
        if (idle.result != VK_SUCCESS && idle.result != VK_ERROR_DEVICE_LOST) {
            return false; // A refused wait-idle leaves the chain owned; a later proof or teardown retries.
        }
    }
    chain.destroy();
    return true;
}

void PresentationDevice::releaseSwapchainTeardown(Swapchain& chain) noexcept
{
    chain.destroy();
}

bool PresentationDevice::deviceUp() const noexcept
{
    return owner_.device != VK_NULL_HANDLE && owner_.deviceUp();
}

VkInstance PresentationDevice::instance() const noexcept
{
    return owner_.instance;
}

VkPhysicalDevice PresentationDevice::physical() const noexcept
{
    return owner_.physical;
}

VkDevice PresentationDevice::device() const noexcept
{
    return owner_.device;
}

std::uint32_t PresentationDevice::queueFamily() const noexcept
{
    return owner_.queue_family;
}

const VolkDeviceTable& PresentationDevice::deviceTable() const noexcept
{
    return owner_.device_table;
}

VN_BACKEND_VK_NS_END
