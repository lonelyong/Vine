#include <vine/backend_vk/internal/StreamArena.hpp>

#include <algorithm>
#include <utility>

#include <vine/backend_vk/internal/HostBuffer.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

VkDeviceSize alignUp(const VkDeviceSize value, const VkDeviceSize alignment) noexcept
{
    if (alignment <= 1U) {
        return value;
    }
    return ((value + alignment - 1U) / alignment) * alignment;
}

} // namespace

StreamArena::~StreamArena()
{
    destroy();
}

bool StreamArena::create(const VolkDeviceTable& table, const VkDevice device, MemoryAllocator& allocator, const VkDeviceSize alignment)
{
    destroy();
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    table_          = &table;
    device_         = device;
    allocator_      = &allocator;
    alignment_      = std::max<VkDeviceSize>(4U, alignment);
    next_block_size_ = 256U * 1024U;
    return true;
}

void StreamArena::destroy() noexcept
{
    if (table_ != nullptr && device_ != VK_NULL_HANDLE && allocator_ != nullptr) {
        for (Block& block : blocks_) {
            detail::destroyBuffer(*table_, device_, *allocator_, block.buffer, block.memory);
        }
    }
    blocks_.clear();
    table_          = nullptr;
    device_         = VK_NULL_HANDLE;
    allocator_      = nullptr;
    blocks_created_ = 0;
    slices_allocated_ = 0;
}

bool StreamArena::addBlock(const VkDeviceSize bytes) noexcept
{
    if (table_ == nullptr || device_ == VK_NULL_HANDLE || allocator_ == nullptr) {
        return false;
    }
    const VkDeviceSize capacity = std::max(alignUp(bytes, alignment_), next_block_size_);
    Block              block;
    constexpr VkBufferUsageFlags kUsage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (!detail::createBuffer(*table_, device_, *allocator_, capacity, kUsage, MemoryPurpose::Stream, block.buffer, block.memory)) {
        return false;
    }
    block.size = capacity;
    try {
        block.free.emplace_back(0U, capacity);
        blocks_.push_back(std::move(block));
    }
    catch (...) {
        // The arena's contract is no-throw allocation failure: release the Vulkan block we created so a host memory
        // failure leaves no buffer behind, and let the caller see the same "no room" answer as a pool refusal.
        detail::destroyBuffer(*table_, device_, *allocator_, block.buffer, block.memory);
        return false;
    }
    ++blocks_created_;
    next_block_size_ = std::min(next_block_size_ * 2U, VkDeviceSize{ 64U * 1024U * 1024U });
    return true;
}

StreamSlice StreamArena::allocate(const VkDeviceSize bytes) noexcept
{
    if (bytes == 0U || table_ == nullptr || device_ == VK_NULL_HANDLE || allocator_ == nullptr) {
        return {};
    }
    const VkDeviceSize needed = alignUp(bytes, alignment_);
    for (std::size_t block_index = 0; block_index < blocks_.size(); ++block_index) {
        Block& block = blocks_[block_index];
        for (std::size_t range_index = 0; range_index < block.free.size(); ++range_index) {
            const auto [range_offset, range_size] = block.free[range_index];
            if (range_size < needed) {
                continue;
            }
            // First fit: carve from the front and keep the remainder.
            if (range_size == needed) {
                block.free.erase(block.free.begin() + static_cast<std::ptrdiff_t>(range_index));
            }
            else {
                block.free[range_index] = { range_offset + needed, range_size - needed };
            }
            ++slices_allocated_;
            return StreamSlice{ block.buffer, range_offset, needed, static_cast<std::uint32_t>(block_index) };
        }
    }
    if (!addBlock(needed)) {
        return {};
    }
    Block& block = blocks_.back();
    // A fresh block starts with exactly one free range [0, size); carve from its front without allocating again.
    if (block.size == needed) {
        block.free.clear();
    }
    else {
        block.free.front() = { needed, block.size - needed };
    }
    ++slices_allocated_;
    return StreamSlice{ block.buffer, 0U, needed, static_cast<std::uint32_t>(blocks_.size() - 1U) };
}

void StreamArena::release(StreamSlice& slice) noexcept
{
    if (!slice.valid() || slice.block >= blocks_.size()) {
        slice = {};
        return;
    }
    Block& block = blocks_[slice.block];
    auto   it    = std::lower_bound(block.free.begin(), block.free.end(), slice.offset,
                                    [](const std::pair<VkDeviceSize, VkDeviceSize>& range, const VkDeviceSize value) { return range.first < value; });
    try {
        it = block.free.insert(it, { slice.offset, slice.size });
    }
    catch (...) {
        // A no-throw release cannot report a free-list allocation failure. Dropping the range leaks those bytes
        // until the block itself is destroyed, which is safe and bounded by the block; the caller's slice is cleared.
        slice = {};
        return;
    }
    // Merge with next.
    auto next = it + 1;
    if (next != block.free.end() && it->first + it->second == next->first) {
        it->second += next->second;
        block.free.erase(next);
    }
    // Merge with previous.
    if (it != block.free.begin()) {
        auto prev = it - 1;
        if (prev->first + prev->second == it->first) {
            prev->second += it->second;
            block.free.erase(it);
        }
    }
    slice = {};
}

void* StreamArena::mapSlice(const StreamSlice& slice) const noexcept
{
    if (!slice.valid() || slice.block >= blocks_.size()) {
        return nullptr;
    }
    const Block& block = blocks_[slice.block];
    void* const  base  = allocator_ != nullptr ? allocator_->map(block.memory) : nullptr;
    if (base == nullptr) {
        return nullptr;
    }
    return static_cast<std::byte*>(base) + slice.offset;
}

VkBuffer StreamArena::blockBuffer(const std::uint32_t block) const noexcept
{
    return block < blocks_.size() ? blocks_[block].buffer : VK_NULL_HANDLE;
}

StagingArena::~StagingArena()
{
    destroy();
}

StagingArena::StagingArena(StagingArena&& other) noexcept
  : table_(std::exchange(other.table_, nullptr))
  , device_(std::exchange(other.device_, VK_NULL_HANDLE))
  , allocator_(std::exchange(other.allocator_, nullptr))
  , alignment_(other.alignment_)
  , blocks_(std::move(other.blocks_))
  , blocks_created_(other.blocks_created_)
{
    other.blocks_.clear();
    other.blocks_created_ = 0;
}

StagingArena& StagingArena::operator=(StagingArena&& other) noexcept
{
    if (this != &other) {
        destroy();
        table_          = std::exchange(other.table_, nullptr);
        device_         = std::exchange(other.device_, VK_NULL_HANDLE);
        allocator_      = std::exchange(other.allocator_, nullptr);
        alignment_      = other.alignment_;
        blocks_         = std::move(other.blocks_);
        blocks_created_ = other.blocks_created_;
        other.blocks_.clear();
        other.blocks_created_ = 0;
    }
    return *this;
}

bool StagingArena::create(const VolkDeviceTable& table, const VkDevice device, MemoryAllocator& allocator, const VkDeviceSize alignment)
{
    destroy();
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    table_     = &table;
    device_    = device;
    allocator_ = &allocator;
    alignment_ = std::max<VkDeviceSize>(4U, alignment);
    return true;
}

void StagingArena::destroy() noexcept
{
    if (table_ != nullptr && device_ != VK_NULL_HANDLE && allocator_ != nullptr) {
        for (Block& block : blocks_) {
            detail::destroyBuffer(*table_, device_, *allocator_, block.buffer, block.memory);
        }
    }
    blocks_.clear();
    table_          = nullptr;
    device_         = VK_NULL_HANDLE;
    allocator_      = nullptr;
    blocks_created_ = 0;
}

bool StagingArena::addBlock(const VkDeviceSize bytes) noexcept
{
    if (table_ == nullptr || device_ == VK_NULL_HANDLE || allocator_ == nullptr) {
        return false;
    }
    const VkDeviceSize capacity = std::max(alignUp(bytes, alignment_), VkDeviceSize{ 512U * 1024U });
    Block              block;
    if (!detail::createHostBuffer(*table_, device_, *allocator_, capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, block.buffer, block.memory)) {
        return false;
    }
    block.capacity = capacity;
    try {
        blocks_.push_back(block);
    }
    catch (...) {
        detail::destroyBuffer(*table_, device_, *allocator_, block.buffer, block.memory);
        return false;
    }
    ++blocks_created_;
    return true;
}

bool StagingArena::reserve(const VkDeviceSize bytes, VkBuffer& buffer, VkDeviceSize& offset) noexcept
{
    buffer = VK_NULL_HANDLE;
    offset = 0U;
    if (bytes == 0U || table_ == nullptr || device_ == VK_NULL_HANDLE || allocator_ == nullptr) {
        return false;
    }
    const VkDeviceSize needed = alignUp(bytes, alignment_);
    for (Block& block : blocks_) {
        const VkDeviceSize aligned_used = alignUp(block.used, alignment_);
        if (aligned_used + needed <= block.capacity) {
            offset = aligned_used;
            block.used = aligned_used + needed;
            buffer = block.buffer;
            return true;
        }
    }
    if (!addBlock(needed)) {
        return false;
    }
    Block& block = blocks_.back();
    offset       = 0U;
    block.used   = needed;
    buffer       = block.buffer;
    return true;
}

void* StagingArena::mapRange(const VkBuffer buffer, const VkDeviceSize offset) const noexcept
{
    if (table_ == nullptr || allocator_ == nullptr || buffer == VK_NULL_HANDLE) {
        return nullptr;
    }
    for (const Block& block : blocks_) {
        if (block.buffer == buffer) {
            void* const base = allocator_->map(block.memory);
            return base != nullptr ? static_cast<std::byte*>(base) + offset : nullptr;
        }
    }
    return nullptr;
}

void StagingArena::reset() noexcept
{
    for (Block& block : blocks_) {
        block.used = 0U;
    }
}

VN_BACKEND_VK_NS_END
