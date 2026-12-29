#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>
#include <mutex>
#include <vector>

#include <volk.h>

VN_BACKEND_VK_NS_BEGIN

class DeviceCore;

/**
 * @brief Proof that the caller already holds this device's body gate (see `DeviceCore::waitIdleProof`).
 *
 * @details
 * - `DeviceQueue::waitIdle` never takes a frame/body gate itself: a host verb or frame already took it at its
 *   outermost entry, and re-entering would deadlock or turn the proof into a refusal (`P1`, `P29`). This value can
 *   only be issued by `DeviceCore` while the calling thread holds `body_gate`.
 */
class WaitIdleProof final {
  public:
    WaitIdleProof() = delete;

  private:
    friend class DeviceCore;
    friend class DeviceQueue;
    friend class PresentationDevice;

    explicit WaitIdleProof(const DeviceCore* owner) noexcept
        : owner_(owner)
    {
    }

    const DeviceCore* owner_{ nullptr };
};

/**
 * @brief The answer of one queue submit/wait protocol (see `DeviceQueue::submitAndWait`).
 */
struct SubmissionOutcome {
    std::uint64_t submission{ 0 };      ///< Submission sequence number; 0 = never numbered (the door was armed or no submit).
    VkResult      submit{ VK_SUCCESS }; ///< `vkQueueSubmit2`'s answer (or the refusal door's answer).
    VkResult      wait{ VK_SUCCESS };   ///< `vkWaitForFences`'s answer (`submit` when nothing was submitted).
    VkResult      reset{ VK_SUCCESS };  ///< `vkResetFences`'s answer after a proved wait.
    bool          submitted{ false };   ///< The queue accepted the command buffer.
    bool          completed{ false };   ///< The fence signalled: the command buffer ran to completion.
    bool          lost{ false };        ///< A result was `VK_ERROR_DEVICE_LOST` and `DeviceCore` recorded it.
    bool          fence_usable{ true }; ///< False when the fence must not be reused (failed wait or failed reset).
};

/**
 * @brief The answer of one non-submit queue/device operation (acquire, present, swapchain create/query, wait-idle).
 */
struct QueueOperationResult {
    VkResult result{ VK_SUCCESS }; ///< The driver's answer.
    bool     lost{ false };        ///< `result` was `VK_ERROR_DEVICE_LOST` and `DeviceCore` recorded it.
};

/**
 * @brief The one owner of this device's queue and queue/device synchronization calls.
 *
 * @details
 * - Every `vkQueueSubmit2`, `vkQueuePresentKHR`, `vkAcquireNextImageKHR`, fence wait/reset, `vkDeviceWaitIdle` and
 *   swapchain create/destroy goes through this service (N2). Callers receive operation results, not raw driver calls
 *   they have to classify.
 * - The queue-submit lock is held for the driver call and the submission-sequence mint only. Fence waits, acquire's
 *   finite timeout and loss classification run outside it, so two drivers' GPU work overlaps and a stuck window never
 *   stalls every submit (`P29`).
 * - The transient path (readback and other one-shot transfers) owns one fence behind its own serialization guard,
 *   separate from the queue-submit lock. A fence whose wait or reset failed is retired and never reused; a new fence
 *   is created for the next transient submission.
 * - `DeviceCore::noteDeviceLost` remains the session's one loss recorder: this service routes every device-loss result
 *   to it after releasing the queue lock.
 */
class VN_BACKEND_VK_API DeviceQueue final {
  public:
    explicit DeviceQueue(DeviceCore& owner) noexcept;
    ~DeviceQueue();

    DeviceQueue(const DeviceQueue&)            = delete;
    DeviceQueue& operator=(const DeviceQueue&) = delete;

  public:
    /**
     * @brief Submits one command buffer, waits its fence outside the queue lock and applies the evidence rules.
     *
     * @param commands         The command buffer to submit.
     * @param fence            The fence the submission signals and this call waits on.
     * @param wait_semaphore   The semaphore the submission waits on, or `VK_NULL_HANDLE`.
     * @param wait_stage       The wait semaphore's stage (ignored when @p wait_semaphore is null).
     * @param signal_semaphore The semaphore the submission signals, or `VK_NULL_HANDLE`.
     * @return The submission outcome, including whether @p fence may be reused.
     */
    [[nodiscard]] SubmissionOutcome submitAndWait(VkCommandBuffer       commands,
                                                  VkFence               fence,
                                                  VkSemaphore           wait_semaphore   = VK_NULL_HANDLE,
                                                  VkPipelineStageFlags2 wait_stage       = 0,
                                                  VkSemaphore           signal_semaphore = VK_NULL_HANDLE) noexcept;

    /**
     * @brief Submits one transfer command buffer through the queue's own transient fence, waits and proves it.
     *
     * @details
     * - The fence is owned by this service and serialized by its own guard; the caller owns only the command buffer
     *   and its staging bytes. A successful wait maps the result as `Completed`; a refused submit is `submitted == false`;
     *   an accepted submit whose wait failed leaves proof pending and retires the fence.
     *
     * @param commands The closed one-time command buffer to submit.
     * @return The submission outcome; `fence_usable` refers to the transient fence and is not a caller resource.
     */
    [[nodiscard]] SubmissionOutcome submitTransientAndWait(VkCommandBuffer commands) noexcept;

    /** @brief Acquires the next swapchain image without holding the queue-submit lock across the timeout. */
    [[nodiscard]] QueueOperationResult acquireNextImage(VkSwapchainKHR swapchain,
                                                        VkSemaphore    semaphore,
                                                        std::uint64_t  timeout_ns,
                                                        std::uint32_t& image_index) noexcept;

    /** @brief Presents an image; the queue-submit lock covers only the driver call. */
    [[nodiscard]] QueueOperationResult present(VkSwapchainKHR swapchain,
                                               std::uint32_t  image_index,
                                               VkSemaphore    wait_semaphore) noexcept;

    /** @brief Creates a swapchain; only this service issues `vkCreateSwapchainKHR`. */
    [[nodiscard]] QueueOperationResult createSwapchain(const VkSwapchainCreateInfoKHR& info, VkSwapchainKHR& swapchain) noexcept;

    /** @brief Destroys a swapchain handle; the caller must have proved idle or be on the lost-device path. */
    void destroySwapchain(VkSwapchainKHR& swapchain) noexcept;

    /** @brief Reads the swapchain's images, classifying a device-loss result. */
    [[nodiscard]] QueueOperationResult swapchainImages(VkSwapchainKHR swapchain, std::vector<VkImage>& images) noexcept;

    /**
     * @brief Waits for the device to become idle under the provided gate proof.
     *
     * @param proof The caller's proof that `body_gate` is already held on this thread.
     * @return The wait result; a failed wait leaves the device non-idle and reports `VK_ERROR_DEVICE_LOST` through
     *         `DeviceCore` when that is the result.
     */
    [[nodiscard]] QueueOperationResult waitIdle(const WaitIdleProof& proof) noexcept;

    /** @brief Destroys fences retired by failed waits/resets; called after the device is idle or lost. */
    void close() noexcept;

  private:
    [[nodiscard]] VkFence createFence() noexcept;
    [[nodiscard]] bool    ensureTransientFence() noexcept;
    void                  retireTransientFence() noexcept;

  private:
    DeviceCore& owner_;

    /// External synchronization for `VkQueue`: held only around the driver call and sequence mint.
    mutable std::mutex queue_submit_{};

    /// Serializes the one transient fence's user from fence choice through wait/reset.
    std::mutex transient_guard_{};
    VkFence    transient_fence_{ VK_NULL_HANDLE };
    bool       transient_fence_usable_{ false };
    /// Fences this service may not destroy while their submitted work may still be pending.
    std::vector<VkFence> retired_fences_{};
};

VN_BACKEND_VK_NS_END
