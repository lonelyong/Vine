#include <vine/backend_vk/internal/WindowTarget.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

#include <volk.h>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/DeviceQueue.hpp>
#include <vine/backend_vk/internal/ImageResource.hpp>
#include <vine/backend_vk/internal/PresentationDevice.hpp>
#include <vine/backend_vk/internal/Swapchain.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/backend_vk/internal/WindowConnection.hpp>
#include <vine/backend_vk/internal/WindowSystem.hpp>
#include <vine/graphics/RenderTarget.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

constexpr VkFormat kDepthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
constexpr std::uint64_t kAcquireTimeoutNanoseconds = 1'000'000'000ULL;

} // namespace

struct WindowTarget::Impl {
    WindowSystem*       window_system{ nullptr };
    PresentationDevice* presentation{ nullptr };
    vn::windowing::NativeWindowHandle handle{};

    // Declared before swapchain so reverse member destruction destroys swapchain first (through the destructor body).
    WindowSurface surface{};
    Swapchain     swapchain{};

    /// The window's presentation state. Window presence is `handle.isValid()`; the device binding is `attached`
    /// (a target stays bound to the device across a detach, so re-announcing a window recreates its surface).
    PresentationState state{ PresentationState::Detached };
    /// The swapchain and active surface are gone (no handle, or a surface could not be created), but the target
    /// remains attached to the device.
    bool attached{ false };
    int  requested_width{ 0 };
    int  requested_height{ 0 };
    bool pending_rebuild_after_present{ false };

    std::uint32_t image_index{ 0U };
    bool          image_acquired{ false };
    bool          pass_open{ false };

    /** @brief Releases the swapchain and the surface binding; false when a refused wait-idle leaves them owned. */
    [[nodiscard]] bool releaseBinding() noexcept
    {
        if (swapchain.exists() || swapchain.imageCount() > 0U) {
            if (presentation == nullptr || !presentation->destroySwapchain(swapchain)) {
                return false;
            }
        }
        surface = WindowSurface{};
        image_acquired = false;
        pass_open = false;
        pending_rebuild_after_present = false;
        return true;
    }

    /** @brief Builds the swapchain the target owes, destroying any previous chain after wait-idle first. */
    [[nodiscard]] bool buildSwapchain(vn::String* why)
    {
        image_acquired = false;
        pass_open = false;
        if (swapchain.exists() || swapchain.imageCount() > 0U) {
            if (!presentation->destroySwapchain(swapchain)) {
                if (why != nullptr) {
                    *why = vn::String(u8"vk: the window's previous swapchain could not be retired before rebuilding it");
                }
                state = PresentationState::NeedsSwapchain;
                return false;
            }
        }
        if (!surface.valid()) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: the window has no live surface to build a swapchain on");
            }
            state = attached && handle.isValid() ? PresentationState::NeedsSwapchain
                                                  : (handle.isValid() ? PresentationState::NotAttached : PresentationState::Detached);
            return false;
        }
        const SwapchainCreateStatus status = presentation->buildSwapchain(surface, swapchain, requested_width, requested_height, why);
        switch (status) {
        case SwapchainCreateStatus::Ok:
            state = PresentationState::Ready;
            pending_rebuild_after_present = false;
            return true;
        case SwapchainCreateStatus::SurfaceLost:
            if (!releaseBinding()) {
                state = PresentationState::SurfaceLost;
                return false;
            }
            state = PresentationState::SurfaceLost;
            return false;
        case SwapchainCreateStatus::DeviceLost:
            state = PresentationState::NeedsSwapchain;
            return false;
        case SwapchainCreateStatus::Refused:
            state = PresentationState::NeedsSwapchain;
            return false;
        }
        state = PresentationState::NeedsSwapchain;
        return false;
    }
};

WindowTarget::WindowTarget(WindowSystem& window_system, PresentationDevice& presentation, const vn::windowing::NativeWindowHandle native_handle)
  : impl(std::make_unique<Impl>())
{
    impl->window_system = &window_system;
    impl->presentation  = &presentation;
    impl->handle        = native_handle;
    impl->state         = native_handle.isValid() ? PresentationState::NotAttached : PresentationState::Detached;
}

WindowTarget::~WindowTarget()
{
    if (impl != nullptr && impl->presentation != nullptr) {
        impl->presentation->releaseSwapchainTeardown(impl->swapchain);
    }
}

bool WindowTarget::createSurface(const VkInstance instance, vn::String* const why)
{
    if (impl->surface.valid()) {
        return true;
    }
    if (!impl->handle.isValid()) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a window surface needs a valid tagged window handle");
        }
        return false;
    }
    if (impl->window_system == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window target has no window system to create its surface on");
        }
        return false;
    }
    return impl->window_system->createSurface(instance, impl->handle, impl->surface, why);
}

bool WindowTarget::attach(vn::String* const why)
{
    impl->attached = false;
    impl->state    = PresentationState::NotAttached;
    if (impl->presentation == nullptr) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window target has no device to attach to");
        }
        return false;
    }
    if (!impl->handle.isValid()) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window target has no valid window handle to attach");
        }
        impl->state = PresentationState::Detached;
        return false;
    }
    if (!createSurface(impl->presentation->instance(), why)) {
        return false;
    }
    const QueueSupportOutcome support = impl->presentation->queryQueueSupport(impl->surface, impl->presentation->queueFamily());
    switch (support.status) {
    case SurfaceQueryStatus::Ok:
        if (!support.supported) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: the device's queue family cannot present to this window's surface (the family is "
                                  "the one the session chose for its first surface, and a second window may need another)");
            }
            return false;
        }
        impl->attached = true;
        impl->state    = PresentationState::NeedsSwapchain;
        return true;
    case SurfaceQueryStatus::SurfaceLost:
        impl->surface = WindowSurface{};
        impl->state   = PresentationState::SurfaceLost;
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window surface was lost while its queue support was queried");
        }
        return false;
    case SurfaceQueryStatus::DeviceLost:
        impl->state = PresentationState::NotAttached;
        if (why != nullptr) {
            *why = vn::String(u8"vk: the device was lost while the window surface's queue support was queried");
        }
        return false;
    case SurfaceQueryStatus::Failed:
        impl->state = PresentationState::NotAttached;
        if (why != nullptr) {
            *why = vn::String(u8"vk: the window surface's queue support could not be queried");
        }
        return false;
    }
    impl->state = PresentationState::NotAttached;
    return false;
}

bool WindowTarget::ready() const noexcept
{
    return impl != nullptr && impl->attached && impl->handle.isValid() && impl->state == PresentationState::Ready && impl->swapchain.ready();
}

WindowTarget::PresentationState WindowTarget::presentationState() const noexcept
{
    if (impl == nullptr || !impl->handle.isValid()) {
        return PresentationState::Detached;
    }
    if (impl->state == PresentationState::SurfaceLost) {
        return PresentationState::SurfaceLost;
    }
    if (!impl->attached) {
        return PresentationState::NotAttached;
    }
    if (impl->state == PresentationState::Ready && impl->swapchain.ready()) {
        return PresentationState::Ready;
    }
    return PresentationState::NeedsSwapchain;
}

bool WindowTarget::deviceLost() const noexcept
{
    return impl != nullptr && impl->presentation != nullptr && !impl->presentation->deviceUp();
}

VkSurfaceKHR WindowTarget::surfaceHandle() const noexcept
{
    return impl != nullptr ? impl->surface.handle() : VK_NULL_HANDLE;
}

bool WindowTarget::acquire(vn::String* const why)
{
    const auto fail = [&](const char8_t* const sentence) {
        if (why != nullptr) {
            *why = vn::String(sentence);
        }
        return false;
    };
    if (impl->state == PresentationState::SurfaceLost) {
        return fail(u8"vk: the window surface was lost; announce the window handle again");
    }
    if (!impl->attached || !impl->handle.isValid()) {
        return fail(u8"vk: the window target has no window to present on (its host window is gone, or it was never attached to this device)");
    }
    if (impl->state == PresentationState::NeedsSwapchain || !impl->swapchain.ready()) {
        if (!impl->buildSwapchain(why)) {
            return false;
        }
    }

    for (int attempt = 0; attempt < 2; ++attempt) {
        const AcquireOutcome outcome = impl->presentation->acquire(impl->swapchain.handle(), impl->swapchain.imageAvailable(), kAcquireTimeoutNanoseconds);
        switch (outcome.action) {
        case AcquireAction::Image:
        case AcquireAction::SuboptimalImage:
            if (outcome.image_index >= impl->swapchain.imageCount()) {
                impl->image_acquired = false;
                impl->state = PresentationState::NeedsSwapchain;
                return fail(u8"vk: the acquire returned an image index outside the swapchain");
            }
            impl->image_index    = outcome.image_index;
            impl->image_acquired = true;
            impl->pass_open      = false;
            impl->pending_rebuild_after_present = outcome.action == AcquireAction::SuboptimalImage;
            return true;
        case AcquireAction::Timeout:
            impl->image_acquired = false;
            return fail(u8"vk: the window's next image did not arrive within the acquire timeout");
        case AcquireAction::Rebuild:
            impl->image_acquired = false;
            if (attempt == 0) {
                if (!impl->buildSwapchain(why)) {
                    return false;
                }
                continue;
            }
            impl->state = PresentationState::NeedsSwapchain;
            return fail(u8"vk: the swapchain remained out of date after one rebuild");
        case AcquireAction::SurfaceLost:
            impl->image_acquired = false;
            if (!impl->releaseBinding()) {
                impl->state = PresentationState::SurfaceLost;
                return fail(u8"vk: the window surface was lost and the old swapchain could not be retired");
            }
            impl->state = PresentationState::SurfaceLost;
            return fail(u8"vk: the window surface was lost");
        case AcquireAction::DeviceLost:
            impl->image_acquired = false;
            return fail(u8"vk: the device was lost while the window's next image was acquired");
        case AcquireAction::Failed:
            impl->image_acquired = false;
            impl->state = PresentationState::NeedsSwapchain;
            return fail(u8"vk: the window's next image could not be acquired");
        }
        break;
    }
    return false;
}

void WindowTarget::beginPass(const VkCommandBuffer commands, const PassAttachmentOps& ops, BarrierTally* const tally)
{
    if (impl == nullptr || !impl->image_acquired || impl->image_index >= impl->swapchain.imageCount()) {
        return;
    }
    const std::size_t        index = impl->image_index;
    SwapchainImage&          acquired = impl->swapchain.image(index);
    const VkImage            colour_image = acquired.image;
    const VkImageView        colour_view  = acquired.view;
    const ImageLayout        colour_from  = acquired.layout;

    PassAttachmentSet attachments{};
    attachments.extent = impl->swapchain.extent();
    attachments.color  = PassRole{ std::span<const VkImage>(&colour_image, 1U),
                                   std::span<const VkImageView>(&colour_view, 1U),
                                   std::span<const ImageLayout>(&colour_from, 1U) };
    attachments.depth        = PassImage{ impl->swapchain.depthImage(), impl->swapchain.depthView(), impl->swapchain.depthLayout() };
    attachments.depth_aspect = depthAspectMask(kDepthFormat);

    ResolvedAttachment window_colour = ops.color.empty() ? ResolvedAttachment{} : ops.color.front();
    window_colour.store              = vn::graphics::StoreOp::Store;
    const std::array<ResolvedAttachment, 1U> window_colour_ops{ window_colour };
    PassAttachmentOps effective = ops;
    effective.color = std::span<const ResolvedAttachment>(window_colour_ops);

    beginRendering(impl->presentation->deviceTable(), commands, attachments, effective, tally);
    acquired.layout = ImageLayout::ColorAttachment;
    impl->swapchain.setDepthLayout(ImageLayout::DepthAttachment);
    impl->pass_open = true;
}

void WindowTarget::endPass(const VkCommandBuffer commands) const noexcept
{
    if (impl == nullptr || !impl->pass_open) {
        return;
    }
    impl->pass_open = false;
    endRendering(impl->presentation->deviceTable(), commands);
}

std::uint32_t WindowTarget::width() const noexcept
{
    return impl != nullptr ? impl->swapchain.extent().width : 0U;
}

std::uint32_t WindowTarget::height() const noexcept
{
    return impl != nullptr ? impl->swapchain.extent().height : 0U;
}

const RenderPassCompatibility& WindowTarget::compatibility() const noexcept
{
    return impl->swapchain.compatibility();
}

VkSemaphore WindowTarget::imageAvailableSemaphore() const noexcept
{
    return impl != nullptr ? impl->swapchain.imageAvailable() : VK_NULL_HANDLE;
}

VkSemaphore WindowTarget::renderFinishedSemaphore() const noexcept
{
    if (impl == nullptr || !impl->image_acquired || impl->image_index >= impl->swapchain.imageCount()) {
        return VK_NULL_HANDLE;
    }
    return impl->swapchain.image(impl->image_index).present_semaphore;
}

void WindowTarget::recordPresentTransition(const VkCommandBuffer commands, BarrierTally* const tally)
{
    if (commands == VK_NULL_HANDLE || impl == nullptr || !impl->image_acquired || impl->image_index >= impl->swapchain.imageCount()) {
        return;
    }
    SwapchainImage& acquired = impl->swapchain.image(impl->image_index);
    (void)transitionImage(impl->presentation->deviceTable(),
                          commands,
                          acquired.image,
                          acquired.layout,
                          ImageLayout::Present,
                          VK_IMAGE_ASPECT_COLOR_BIT,
                          tally);
}

vn::graphics::PresentOutcome WindowTarget::present()
{
    if (impl == nullptr || !impl->image_acquired || !impl->swapchain.exists() || impl->image_index >= impl->swapchain.imageCount()) {
        return vn::graphics::PresentOutcome::Skipped;
    }
    const VkSemaphore wait_semaphore = impl->swapchain.image(impl->image_index).present_semaphore;
    const PresentAttempt attempt = impl->presentation->present(impl->swapchain.handle(), impl->image_index, wait_semaphore);
    impl->image_acquired = false;
    impl->pass_open      = false;
    const bool rebuild_after = std::exchange(impl->pending_rebuild_after_present, false);

    switch (attempt.action) {
    case PresentAction::Presented:
        impl->state = rebuild_after ? PresentationState::NeedsSwapchain : PresentationState::Ready;
        return vn::graphics::PresentOutcome::Presented;
    case PresentAction::PresentedSuboptimal:
        impl->state = PresentationState::NeedsSwapchain;
        return vn::graphics::PresentOutcome::Presented;
    case PresentAction::Outdated:
        impl->state = PresentationState::NeedsSwapchain;
        return vn::graphics::PresentOutcome::Outdated;
    case PresentAction::SurfaceLost:
        // A refused wait-idle can leave the old binding owned here; either way the surface is unusable until the
        // host announces a handle again, which retries the release before making a new one.
        (void)impl->releaseBinding();
        impl->state = PresentationState::SurfaceLost;
        return vn::graphics::PresentOutcome::Lost;
    case PresentAction::DeviceLost:
        // A lost device never asks for a swapchain rebuild; DeviceCore owns the session end.
        return vn::graphics::PresentOutcome::Lost;
    case PresentAction::Failed:
        impl->state = PresentationState::NeedsSwapchain;
        return vn::graphics::PresentOutcome::Lost;
    }
    impl->state = PresentationState::NeedsSwapchain;
    return vn::graphics::PresentOutcome::Lost;
}

void WindowTarget::abandonFrame() noexcept
{
    if (impl == nullptr || !impl->image_acquired) {
        return;
    }
    impl->image_acquired = false;
    impl->pass_open      = false;
    impl->pending_rebuild_after_present = false;
    impl->state = PresentationState::NeedsSwapchain;
}

void WindowTarget::resize(const int width, const int height)
{
    if (impl == nullptr || width <= 0 || height <= 0) {
        return;
    }
    const FrameGate::Exclusive host = impl->presentation->enterHostVerb(u8"resize()");
    if (!host) {
        return;
    }
    if (impl->requested_width != width || impl->requested_height != height) {
        impl->requested_width  = width;
        impl->requested_height = height;
        if (impl->attached && impl->handle.isValid() && impl->state != PresentationState::SurfaceLost) {
            impl->state = PresentationState::NeedsSwapchain;
            impl->pending_rebuild_after_present = false;
        }
    }
}

void WindowTarget::setWindowHandleWithProof(const vn::windowing::NativeWindowHandle native_handle, const FrameGate::Exclusive& proof)
{
    (void)proof; // The caller already holds the device body gate, so wait-idle proof exists.
    if (impl == nullptr) {
        return;
    }
    if (impl->handle == native_handle && impl->state != PresentationState::SurfaceLost) {
        return;
    }
    if (impl->swapchain.exists() || impl->swapchain.imageCount() > 0U) {
        if (!impl->presentation->destroySwapchain(impl->swapchain)) {
            return; // A refused wait-idle leaves the old binding owned; the move is refused.
        }
    }
    const bool was_attached = impl->attached;
    impl->surface = WindowSurface{};
    impl->image_acquired = false;
    impl->pass_open = false;
    impl->pending_rebuild_after_present = false;
    impl->handle   = native_handle;
    if (!native_handle.isValid()) {
        impl->state = PresentationState::Detached;
        return;
    }
    if (!was_attached) {
        impl->state = PresentationState::NotAttached;
        return;
    }
    vn::String why;
    if (createSurface(impl->presentation->instance(), &why)) {
        impl->state = PresentationState::NeedsSwapchain;
        return;
    }
    impl->handle = {};
    impl->state  = PresentationState::Detached;
}

void WindowTarget::setWindowHandle(const vn::windowing::NativeWindowHandle native_handle)
{
    if (impl == nullptr || impl->presentation == nullptr) {
        return;
    }
    const FrameGate::Exclusive host = impl->presentation->enterHostVerb(u8"setWindowHandle()");
    if (!host) {
        return;
    }
    setWindowHandleWithProof(native_handle, host);
}

vn::windowing::NativeWindowHandle WindowTarget::nativeHandle() const
{
    return impl != nullptr ? impl->handle : vn::windowing::NativeWindowHandle{};
}

VN_BACKEND_VK_NS_END
