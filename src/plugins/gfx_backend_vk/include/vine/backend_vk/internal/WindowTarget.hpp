#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>
#include <memory>

#include <volk.h>

#include <vine/String.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/backend_vk/internal/DynamicRendering.hpp>
#include <vine/backend_vk/internal/FrameGate.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/WindowPresentTarget.hpp>

VN_BACKEND_VK_NS_BEGIN

class WindowSystem;
class PresentationDevice;

/**
 * @brief A window's swapchain on the direct-Vulkan backend: the SDK adapter and typed presentation state machine.
 *
 * @details
 * - THE TARGET OWNS PRESENTATION STATE, NOT QUEUE/DEVICE POLICY. Surface creation is delegated to `WindowSystem`,
 *   every queue/device synchronization and swapchain create/destroy goes through `PresentationDevice`/`DeviceQueue`,
 *   and the target keeps only a typed state: `Ready`, `NeedsSwapchain`, `SurfaceLost`, `Detached` or `NotAttached`.
 * - NO `needs_recreate` BOOLEAN AND NO DEVICE-LOST MIRROR: the rebuild obligation is the `NeedsSwapchain` state, and
 *   device loss lives solely in `DeviceCore` (queried through `PresentationDevice` when needed).
 * - SURFACE LOSS DROPS THE BINDING: the swapchain and surface are released, acquire refuses until a handle is
 *   announced, and a later announcement of the same handle creates a fresh surface instead of being refused by handle
 *   equality. An abandoned acquire marks the chain `NeedsSwapchain` rather than reusing a possibly signaled acquire
 *   semaphore.
 * - `WindowTarget` performs no direct `VkQueue`/fence/lost-device call; `PresentationDevice` classifies every
 *   surface query, acquire and present result through the operation-specific action matrix.
 *
 * @warning Not thread-safe: host verbs and presenting frames are serialised under the device gates; off-screen
 *          frames may overlap, and a window target is not touched by them.
 */
class VN_BACKEND_VK_API WindowTarget final : public vn::graphics::WindowPresentTarget {
  public:
    /** @brief Why this target cannot present right now (see @ref presentationState). */
    enum class PresentationState : std::uint8_t
    {
        Ready,          ///< A swapchain and the depth image it draws with exist.
        NeedsSwapchain, ///< Attached and a surface bound, but a fresh swapchain is owed before the next acquire.
        SurfaceLost,    ///< The surface was lost; the binding is dropped until a handle is announced again.
        Detached,       ///< No live window: setWindowHandle({}), or a move whose surface could not be created.
        NotAttached,    ///< attach() was never called, or it was refused.
    };

  public:
    /**
     * @brief Creates a target for @p native_handle, without a surface yet (see @ref attach).
     *
     * @param window_system     The device's window-system services (borrowed; outlives this target).
     * @param presentation      The device's presentation facet (borrowed; outlives this target).
     * @param native_handle     The window to present through.
     */
    WindowTarget(WindowSystem& window_system, PresentationDevice& presentation, vn::windowing::NativeWindowHandle native_handle);

    /** @brief Destroys the swapchain and the surface through the presentation service. */
    ~WindowTarget() override;

    WindowTarget(const WindowTarget&)            = delete;
    WindowTarget& operator=(const WindowTarget&) = delete;

  public:
    /**
     * @brief Creates the surface on @p instance (the step that must happen before the logical device exists).
     *
     * @param instance The instance the surface belongs to.
     * @param why      Receives the reason when the surface cannot be created, or null.
     * @return true when the surface exists and the device may be brought up for it.
     */
    [[nodiscard]] bool createSurface(VkInstance instance, vn::String* why);

    /**
     * @brief Binds the target to the device through @ref presentation, checks queue support and owes a first chain.
     *
     * @param why Receives the reason when the surface cannot be created or the queue cannot present to it, or null.
     * @return true when the target is bound; the first chain is built by the next @ref acquire.
     */
    [[nodiscard]] bool attach(vn::String* why);

    /** @brief Answers whether a swapchain and its images currently exist. */
    bool ready() const noexcept;

    /** @brief Gets this target's typed presentation state. */
    PresentationState presentationState() const noexcept;

    /** @brief Answers whether the session's device is lost (from the one recorder, not a target mirror). */
    bool deviceLost() const noexcept;

    /** @brief Gets the surface the target presents through (`VK_NULL_HANDLE` when it has none). */
    VkSurfaceKHR surfaceHandle() const noexcept;

    /**
     * @brief Acquires the next image, building the swapchain first when the target owes one.
     *
     * @param why Receives the reason when no image could be acquired, or null.
     * @return true when an image was acquired.
     */
    [[nodiscard]] bool acquire(vn::String* why);

    /** @brief Records attachment transitions and opens the rendering instance. */
    void beginPass(VkCommandBuffer commands, const PassAttachmentOps& ops, BarrierTally* tally = nullptr);

    /** @brief Closes the rendering instance @ref beginPass opened. */
    void endPass(VkCommandBuffer commands) const noexcept;

    /** @brief Gets the swapchain's current extent in pixels. */
    std::uint32_t width() const noexcept;
    /** @brief Gets the swapchain's current height in pixels. */
    std::uint32_t height() const noexcept;

    /** @brief Gets the pipeline compatibility of the window's attachment set. */
    const RenderPassCompatibility& compatibility() const noexcept;

    /** @brief Gets the semaphore a submit must wait on (signaled by the acquire). */
    VkSemaphore imageAvailableSemaphore() const noexcept;
    /** @brief Gets the semaphore a submit must signal when the window's commands finished. */
    VkSemaphore renderFinishedSemaphore() const noexcept;

    /** @brief Records the transition from the attachment layout to `PRESENT_SRC_KHR`. */
    void recordPresentTransition(VkCommandBuffer commands, BarrierTally* tally = nullptr);

    /** @brief Presents the acquired image (the submit that produced it must have completed). */
    [[nodiscard]] vn::graphics::PresentOutcome present() override;

    /** @brief Abandons this frame's acquired image without presenting it. */
    void abandonFrame() noexcept;

  public:
    /** @brief Announces a surface size; the swapchain follows it on the next acquire. */
    void resize(int width, int height) override;

    /** @brief Moves the target onto @p native_handle. */
    void setWindowHandle(vn::windowing::NativeWindowHandle native_handle) override;

    /** @brief Gets the handle the target is attached to (invalid when detached). */
    vn::windowing::NativeWindowHandle nativeHandle() const override;

  private:
    friend class DeviceWindows;

    /// The host-verb move path that already holds the device's exclusive body gate (pump/release own window).
    void setWindowHandleWithProof(vn::windowing::NativeWindowHandle native_handle, const FrameGate::Exclusive& proof);

    struct Impl;

    std::unique_ptr<Impl> impl;
};

VN_BACKEND_VK_NS_END
