#include <vine/backend_vk/internal/DeviceQueue.hpp>

#include <cassert>
#include <utility>

#include <vine/backend_vk/internal/DeviceCore.hpp>

VN_BACKEND_VK_NS_BEGIN

DeviceQueue::DeviceQueue(DeviceCore& owner) noexcept
  : owner_(owner)
{
}

DeviceQueue::~DeviceQueue()
{
    close();
}

VkFence DeviceQueue::createFence() noexcept
{
    if (owner_.device == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    VkFenceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence = VK_NULL_HANDLE;
    if (owner_.device_table.vkCreateFence(owner_.device, &info, nullptr, &fence) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return fence;
}

bool DeviceQueue::ensureTransientFence() noexcept
{
    if (transient_fence_ != VK_NULL_HANDLE && transient_fence_usable_) {
        return true;
    }
    if (transient_fence_ != VK_NULL_HANDLE) {
        // A failed wait/reset makes the old fence unusable; keep it until teardown rather than destroying a possibly
        // pending fence.
        retired_fences_.push_back(transient_fence_);
        transient_fence_        = VK_NULL_HANDLE;
        transient_fence_usable_ = false;
    }
    transient_fence_ = createFence();
    transient_fence_usable_ = transient_fence_ != VK_NULL_HANDLE;
    return transient_fence_usable_;
}

void DeviceQueue::retireTransientFence() noexcept
{
    if (transient_fence_ != VK_NULL_HANDLE) {
        retired_fences_.push_back(transient_fence_);
        transient_fence_        = VK_NULL_HANDLE;
        transient_fence_usable_ = false;
    }
}

SubmissionOutcome DeviceQueue::submitAndWait(const VkCommandBuffer       commands,
                                             const VkFence               fence,
                                             const VkSemaphore           wait_semaphore,
                                             const VkPipelineStageFlags2 wait_stage,
                                             const VkSemaphore           signal_semaphore) noexcept
{
    VkCommandBufferSubmitInfo command_info{};
    command_info.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    command_info.commandBuffer = commands;

    VkSemaphoreSubmitInfo wait_info{};
    VkSemaphoreSubmitInfo signal_info{};
    if (wait_semaphore != VK_NULL_HANDLE) {
        wait_info.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        wait_info.semaphore = wait_semaphore;
        wait_info.stageMask = wait_stage;
    }
    if (signal_semaphore != VK_NULL_HANDLE) {
        signal_info.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signal_info.semaphore = signal_semaphore;
        signal_info.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    }

    VkSubmitInfo2 submit{};
    submit.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.commandBufferInfoCount = 1U;
    submit.pCommandBufferInfos    = &command_info;
    if (wait_semaphore != VK_NULL_HANDLE) {
        submit.waitSemaphoreInfoCount = 1U;
        submit.pWaitSemaphoreInfos    = &wait_info;
    }
    if (signal_semaphore != VK_NULL_HANDLE) {
        submit.signalSemaphoreInfoCount = 1U;
        submit.pSignalSemaphoreInfos    = &signal_info;
    }

    SubmissionOutcome outcome;
    // The queue lock covers the driver call and sequence mint only. The fence wait runs outside it.
    {
        const std::lock_guard<std::mutex> submit_held(queue_submit_);
        if (owner_.takeSubmitRefusal()) {
            outcome.submit = VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        else {
            outcome.submission = owner_.noteSubmission();
            outcome.submit     = owner_.device_table.vkQueueSubmit2(owner_.queue, 1U, &submit, fence);
        }
    }
    outcome.submitted = outcome.submit == VK_SUCCESS && outcome.submission != 0;
    outcome.wait      = outcome.submitted
                            ? owner_.device_table.vkWaitForFences(owner_.device, 1U, &fence, VK_TRUE, UINT64_MAX)
                            : outcome.submit;
    outcome.completed = outcome.submitted && outcome.wait == VK_SUCCESS;

    if (outcome.submission != 0 && (outcome.completed || !outcome.submitted)) {
        owner_.noteCompletion(outcome.submission);
    }
    if (outcome.completed) {
        outcome.reset = owner_.device_table.vkResetFences(owner_.device, 1U, &fence);
        outcome.fence_usable = outcome.reset == VK_SUCCESS;
    }
    else if (!outcome.submitted) {
        // A refused submit never associated the fence with work: the fresh fence remains usable.
        outcome.fence_usable = true;
    }
    else {
        // Accepted but not proved: the fence may still be pending and must not be waited/reused as if fresh.
        outcome.fence_usable = false;
    }

    // A reset failure is classified even when the wait proved the GPU work finished: a lost device on reset still
    // ends the session, and a plain reset refusal only retires the fence (the caller replaces it).
    if (outcome.reset != VK_SUCCESS) {
        outcome.lost = owner_.noteDeviceLost(outcome.reset, "vkResetFences") || outcome.lost;
    }
    if (!outcome.completed) {
        outcome.lost = owner_.noteDeviceLost(outcome.submit, "vkQueueSubmit2") ||
                       owner_.noteDeviceLost(outcome.wait, "vkWaitForFences") || outcome.lost;
    }
    return outcome;
}

SubmissionOutcome DeviceQueue::submitTransientAndWait(const VkCommandBuffer commands) noexcept
{
    SubmissionOutcome outcome;
    const std::lock_guard<std::mutex> transient_held(transient_guard_);
    if (!owner_.deviceUp()) {
        outcome.submit    = VK_ERROR_DEVICE_LOST;
        outcome.wait      = outcome.submit;
        outcome.lost      = true;
        outcome.completed = false;
        outcome.fence_usable = false;
        return outcome;
    }
    if (!ensureTransientFence()) {
        outcome.submit    = VK_ERROR_UNKNOWN;
        outcome.wait      = outcome.submit;
        outcome.fence_usable = false;
        return outcome;
    }

    VkCommandBufferSubmitInfo command_info{};
    command_info.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    command_info.commandBuffer = commands;
    VkSubmitInfo2 submit{};
    submit.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.commandBufferInfoCount = 1U;
    submit.pCommandBufferInfos    = &command_info;

    {
        const std::lock_guard<std::mutex> submit_held(queue_submit_);
        if (owner_.takeSubmitRefusal()) {
            outcome.submit = VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        else {
            outcome.submission = owner_.noteSubmission();
            outcome.submit     = owner_.device_table.vkQueueSubmit2(owner_.queue, 1U, &submit, transient_fence_);
        }
    }
    outcome.submitted = outcome.submit == VK_SUCCESS && outcome.submission != 0;
    outcome.wait      = outcome.submitted
                            ? owner_.device_table.vkWaitForFences(owner_.device, 1U, &transient_fence_, VK_TRUE, UINT64_MAX)
                            : outcome.submit;
    outcome.completed = outcome.submitted && outcome.wait == VK_SUCCESS;

    if (outcome.submission != 0 && (outcome.completed || !outcome.submitted)) {
        owner_.noteCompletion(outcome.submission);
    }
    if (outcome.completed) {
        outcome.reset = owner_.device_table.vkResetFences(owner_.device, 1U, &transient_fence_);
        if (outcome.reset != VK_SUCCESS) {
            outcome.fence_usable = false;
            retireTransientFence();
        }
        else {
            outcome.fence_usable = true;
        }
    }
    else if (outcome.submitted) {
        outcome.fence_usable = false;
        retireTransientFence();
    }
    else {
        // The fence was not associated with work and stays fresh/usable.
        outcome.fence_usable = transient_fence_usable_;
    }

    if (outcome.reset != VK_SUCCESS) {
        outcome.lost = owner_.noteDeviceLost(outcome.reset, "vkResetFences") || outcome.lost;
    }
    if (!outcome.completed) {
        outcome.lost = owner_.noteDeviceLost(outcome.submit, "vkQueueSubmit2") ||
                       owner_.noteDeviceLost(outcome.wait, "vkWaitForFences") || outcome.lost;
    }
    return outcome;
}

QueueOperationResult DeviceQueue::acquireNextImage(const VkSwapchainKHR swapchain,
                                                   const VkSemaphore    semaphore,
                                                   const std::uint64_t  timeout_ns,
                                                   std::uint32_t&       image_index) noexcept
{
    // No queue-submit lock: acquire has no queue parameter, the target's frame/body gate serializes its semaphore,
    // and the finite timeout must never stall another driver's submit (P29).
    QueueOperationResult answer;
    answer.result = owner_.device_table.vkAcquireNextImageKHR(owner_.device, swapchain, timeout_ns, semaphore, VK_NULL_HANDLE, &image_index);
    answer.lost   = owner_.noteDeviceLost(answer.result, "vkAcquireNextImageKHR");
    return answer;
}

QueueOperationResult DeviceQueue::present(const VkSwapchainKHR swapchain,
                                          const std::uint32_t  image_index,
                                          const VkSemaphore    wait_semaphore) noexcept
{
    VkPresentInfoKHR info{};
    info.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = wait_semaphore != VK_NULL_HANDLE ? 1U : 0U;
    info.pWaitSemaphores    = wait_semaphore != VK_NULL_HANDLE ? &wait_semaphore : nullptr;
    info.swapchainCount     = 1U;
    info.pSwapchains        = &swapchain;
    info.pImageIndices      = &image_index;

    QueueOperationResult answer;
    {
        const std::lock_guard<std::mutex> submit_held(queue_submit_);
        answer.result = owner_.device_table.vkQueuePresentKHR(owner_.queue, &info);
    }
    answer.lost = owner_.noteDeviceLost(answer.result, "vkQueuePresentKHR");
    return answer;
}

QueueOperationResult DeviceQueue::createSwapchain(const VkSwapchainCreateInfoKHR& info, VkSwapchainKHR& swapchain) noexcept
{
    QueueOperationResult answer;
    answer.result = owner_.device_table.vkCreateSwapchainKHR(owner_.device, &info, nullptr, &swapchain);
    if (answer.result != VK_SUCCESS) {
        swapchain = VK_NULL_HANDLE;
    }
    answer.lost = owner_.noteDeviceLost(answer.result, "vkCreateSwapchainKHR");
    return answer;
}

void DeviceQueue::destroySwapchain(VkSwapchainKHR& swapchain) noexcept
{
    if (swapchain != VK_NULL_HANDLE && owner_.device != VK_NULL_HANDLE) {
        owner_.device_table.vkDestroySwapchainKHR(owner_.device, swapchain, nullptr);
    }
    swapchain = VK_NULL_HANDLE;
}

QueueOperationResult DeviceQueue::swapchainImages(const VkSwapchainKHR swapchain, std::vector<VkImage>& images) noexcept
{
    QueueOperationResult answer;
    std::uint32_t count = 0;
    answer.result = owner_.device_table.vkGetSwapchainImagesKHR(owner_.device, swapchain, &count, nullptr);
    if (answer.result != VK_SUCCESS || count == 0U) {
        if (answer.result == VK_SUCCESS) {
            answer.result = VK_ERROR_UNKNOWN;
        }
        answer.lost = owner_.noteDeviceLost(answer.result, "vkGetSwapchainImagesKHR");
        return answer;
    }
    images.resize(count);
    answer.result = owner_.device_table.vkGetSwapchainImagesKHR(owner_.device, swapchain, &count, images.data());
    if (answer.result == VK_SUCCESS) {
        images.resize(count);
    }
    answer.lost = owner_.noteDeviceLost(answer.result, "vkGetSwapchainImagesKHR");
    return answer;
}

QueueOperationResult DeviceQueue::waitIdle(const WaitIdleProof& proof) noexcept
{
    assert(proof.owner_ == &owner_ && "wait-idle needs this device's gate proof");
    QueueOperationResult answer;
    {
        const std::lock_guard<std::mutex> submit_held(queue_submit_);
        answer.result = owner_.device_table.vkDeviceWaitIdle(owner_.device);
    }
    answer.lost = owner_.noteDeviceLost(answer.result, "vkDeviceWaitIdle");
    return answer;
}

void DeviceQueue::close() noexcept
{
    if (owner_.device != VK_NULL_HANDLE) {
        if (transient_fence_ != VK_NULL_HANDLE) {
            owner_.device_table.vkDestroyFence(owner_.device, transient_fence_, nullptr);
            transient_fence_ = VK_NULL_HANDLE;
        }
        for (const VkFence fence : retired_fences_) {
            if (fence != VK_NULL_HANDLE) {
                owner_.device_table.vkDestroyFence(owner_.device, fence, nullptr);
            }
        }
    }
    retired_fences_.clear();
    transient_fence_usable_ = false;
}

VN_BACKEND_VK_NS_END
