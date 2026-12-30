#include <vine/backend_vk/internal/ReadbackStaging.hpp>

#include <limits>

#include <vine/backend_vk/internal/HostBuffer.hpp>

VN_BACKEND_VK_NS_BEGIN

ReadbackStaging::~ReadbackStaging()
{
    release();
}

StagingRefusal ReadbackStaging::open(const VolkDeviceTable& table,
                                     const VkDevice         device,
                                     MemoryAllocator&       allocator,
                                     const std::uint32_t    queue_family,
                                     const VkDeviceSize     bytes)
{
    // REOPENING IS A FRESH OPEN: a staging object reused for a second copy releases the first copy's pool, buffer and
    // slice first instead of overwriting their handles and leaking them.
    release();
    // THE BORROWED FACTS FIRST, so every failure path below can release through them.
    table_     = &table;
    device_    = device;
    allocator_ = &allocator;
    bytes_     = bytes;

    // THE COPY'S OWN COMMAND MACHINERY, first: it was the reason this type exists next to a frame driver (see the
    // include note). A transient pool holds one one-shot command buffer, which the pool's destruction frees again.
    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool_info.queueFamilyIndex = queue_family;
    if (table.vkCreateCommandPool(device, &pool_info, nullptr, &pool_) != VK_SUCCESS) {
        pool_ = VK_NULL_HANDLE;
        release();
        return StagingRefusal::Failed;
    }

    // THE ONE BUFFER FACTORY (see detail::createHostBuffer): creation, the pool's two size ceilings and the binding
    // are its rule, so a readback is refused for exactly the reasons every other buffer is - and never hands the
    // driver a size `vkCreateBuffer` would reject.
    MemoryRefusal refusal = MemoryRefusal::Ok;
    if (!detail::createHostBuffer(table, device, allocator, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, buffer_, memory_, &refusal)) {
        release();
        // NOT A FAILURE OF A DRIVER CALL IS `Unsupported`: no host-visible coherent type serves the copy, or the
        // picture is larger than any buffer this device creates (or of zero bytes) - either way THIS device cannot
        // copy it in one buffer, and a retry cannot change that. A driver call that failed stays `Failed` (its refusal
        // is `Ok`, which says the pool never refused the size).
        switch (refusal) {
        case MemoryRefusal::NoType:
        case MemoryRefusal::BeyondAllocationLimit:
        case MemoryRefusal::BeyondBufferLimit:
        case MemoryRefusal::InvalidRequest: return StagingRefusal::Unsupported;
        default: return StagingRefusal::Failed;
        }
    }

    VkCommandBufferAllocateInfo command_allocate{};
    command_allocate.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    command_allocate.commandPool        = pool_;
    command_allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_allocate.commandBufferCount = 1U;
    if (table.vkAllocateCommandBuffers(device, &command_allocate, &commands_) != VK_SUCCESS) {
        commands_ = VK_NULL_HANDLE;
        release();
        return StagingRefusal::Failed;
    }

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (table.vkBeginCommandBuffer(commands_, &begin) != VK_SUCCESS) {
        release();
        return StagingRefusal::Failed;
    }
    return StagingRefusal::Ok;
}

VkCommandBuffer ReadbackStaging::commands() const noexcept
{
    return commands_;
}

void ReadbackStaging::recordCopy(const VkImage image, const VkImageAspectFlags aspect, const VkExtent3D extent, const VkImageLayout layout) noexcept
{
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = aspect;
    region.imageSubresource.layerCount = 1U;
    region.imageExtent                 = extent;
    // THE LAYOUT IS THE CALLER'S FACT (see the header): the caller moved the image there through the barrier table, and
    // this unit records the copy that reads it - naming no layout of its own.
    table_->vkCmdCopyImageToBuffer(commands_, image, layout, buffer_, 1U, &region);
}

VkResult ReadbackStaging::end() noexcept
{
    if (commands_ == VK_NULL_HANDLE) {
        return VK_ERROR_UNKNOWN;
    }
    return table_->vkEndCommandBuffer(commands_);
}

void ReadbackStaging::completed() noexcept
{
    if (allocator_ != nullptr) {
        // A failed mapping is not a failed copy: bytes() answers empty and the caller's "is this a whole picture"
        // check refuses the read.
        mapped_ = allocator_->map(memory_);
    }
}

std::span<const std::byte> ReadbackStaging::bytes() const noexcept
{
    if (mapped_ == nullptr) {
        return {};
    }
    return std::span<const std::byte>(static_cast<const std::byte*>(mapped_), static_cast<std::size_t>(bytes_));
}

void ReadbackStaging::release() noexcept
{
    if (table_ == nullptr) {
        return;
    }
    mapped_ = nullptr;
    // THE POOL OWNS THE COMMAND BUFFER: destroying it frees the buffer with it (the copy waited for its fence, or never
    // submitted, so nothing is still recording against it).
    commands_ = VK_NULL_HANDLE;
    if (pool_ != VK_NULL_HANDLE) {
        table_->vkDestroyCommandPool(device_, pool_, nullptr);
        pool_ = VK_NULL_HANDLE;
    }
    if (allocator_ != nullptr) {
        // THE FACTORY'S OWN DESTROYER (see HostBuffer.hpp): the buffer goes before the slice it is bound in, in the one
        // order every other buffer here is released in.
        detail::destroyBuffer(*table_, device_, *allocator_, buffer_, memory_);
    } else if (buffer_ != VK_NULL_HANDLE) {
        table_->vkDestroyBuffer(device_, buffer_, nullptr);
        buffer_ = VK_NULL_HANDLE;
    }
    // THE BORROWED FACTS ARE PER OPEN, not per object: resetting them makes a second release a true no-op and lets a
    // later open name another device without consulting the previous one.
    table_     = nullptr;
    device_    = VK_NULL_HANDLE;
    allocator_ = nullptr;
    bytes_     = 0U;
}

VN_BACKEND_VK_NS_END
