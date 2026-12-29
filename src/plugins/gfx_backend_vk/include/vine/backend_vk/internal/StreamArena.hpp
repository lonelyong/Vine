#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/MemoryAllocator.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief One stream's slice inside a `StreamArena` block.
 */
struct StreamSlice {
    VkBuffer     buffer{ VK_NULL_HANDLE };
    VkDeviceSize offset{ 0 };
    VkDeviceSize size{ 0 };
    std::uint32_t block{ 0 };

    bool valid() const noexcept
    {
        return buffer != VK_NULL_HANDLE && size != 0U;
    }
};

/**
 * @brief The device-local stream byte arena: a few large `VkBuffer` blocks holding many streams as suballocated slices.
 *
 * @details
 * - `StreamCache` owns one arena for its session. Every stream is a `StreamSlice`, not its own `VkBuffer`; blocks are
 *   created with vertex, index and transfer-destination usage and backed by `MemoryPurpose::Stream` slices. All
 *   slice offsets are aligned from the device facts' copy/vertex/index alignments.
 * - A released slice returns to its block's free list; blocks live until device teardown, so a stream never owns a block.
 */
class VN_BACKEND_VK_API StreamArena final {
  public:
    StreamArena() = default;
    ~StreamArena();

    StreamArena(const StreamArena&)            = delete;
    StreamArena& operator=(const StreamArena&) = delete;

  public:
    /** @brief Binds the arena to the device and alignment facts. */
    [[nodiscard]] bool create(const VolkDeviceTable& table, VkDevice device, MemoryAllocator& allocator, VkDeviceSize alignment);

    /** @brief Destroys all blocks (teardown only; the device is idle). */
    void destroy() noexcept;

    /** @brief Allocates a slice of at least @p bytes aligned from the device facts. */
    [[nodiscard]] StreamSlice allocate(VkDeviceSize bytes) noexcept;

    /** @brief Releases @p slice back to its block's free list (idempotent for an invalid slice). */
    void release(StreamSlice& slice) noexcept;

    /** @brief Maps the slice's bytes through the pool; null when stream memory is not host-visible. */
    [[nodiscard]] void* mapSlice(const StreamSlice& slice) const noexcept;

    /** @brief Gets the block buffer for a block index (or null). */
    [[nodiscard]] VkBuffer blockBuffer(std::uint32_t block) const noexcept;

    std::uint64_t blocksCreated() const noexcept { return blocks_created_; }
    std::uint64_t slicesAllocated() const noexcept { return slices_allocated_; }

  private:
    struct Block {
        VkBuffer                                  buffer{ VK_NULL_HANDLE };
        MemorySlice                               memory{};
        VkDeviceSize                              size{ 0 };
        std::vector<std::pair<VkDeviceSize, VkDeviceSize>> free{};
    };

    [[nodiscard]] bool addBlock(VkDeviceSize bytes) noexcept;

    const VolkDeviceTable* table_{ nullptr };
    VkDevice               device_{ VK_NULL_HANDLE };
    MemoryAllocator*       allocator_{ nullptr };
    VkDeviceSize           alignment_{ 4 };
    VkDeviceSize           next_block_size_{ 256U * 1024U };
    std::vector<Block>     blocks_{};
    std::uint64_t          blocks_created_{ 0 };
    std::uint64_t          slices_allocated_{ 0 };
};

/**
 * @brief A host-visible coherent staging arena for one batch's stream copies.
 *
 * @details
 * - One arena owns a small number of large host-visible blocks and bump-allots aligned ranges from them; a completed or
 *   refused batch calls `reset()` and reuses the blocks, while an unproven batch moves the whole arena into the
 *   coordinator's quarantine and destroys it only at device teardown.
 */
class VN_BACKEND_VK_API StagingArena final {
  public:
    StagingArena() = default;
    ~StagingArena();

    StagingArena(const StagingArena&)            = delete;
    StagingArena& operator=(const StagingArena&) = delete;
    StagingArena(StagingArena&& other) noexcept;
    StagingArena& operator=(StagingArena&& other) noexcept;

  public:
    [[nodiscard]] bool create(const VolkDeviceTable& table, VkDevice device, MemoryAllocator& allocator, VkDeviceSize alignment);

    /** @brief Reserves an aligned range of @p bytes for one copy; returns false when no block could serve it. */
    [[nodiscard]] bool reserve(VkDeviceSize bytes, VkBuffer& buffer, VkDeviceSize& offset) noexcept;

    /** @brief Maps a reserved range starting at @p offset inside @p buffer. */
    [[nodiscard]] void* mapRange(VkBuffer buffer, VkDeviceSize offset) const noexcept;

    /** @brief Resets each block's bump cursor (the batch completed or was refused). */
    void reset() noexcept;

    /** @brief Destroys all blocks (idempotent). */
    void destroy() noexcept;

    std::uint64_t blocksCreated() const noexcept { return blocks_created_; }

  private:
    struct Block {
        VkBuffer     buffer{ VK_NULL_HANDLE };
        MemorySlice  memory{};
        VkDeviceSize capacity{ 0 };
        VkDeviceSize used{ 0 };
    };

    [[nodiscard]] bool addBlock(VkDeviceSize bytes) noexcept;

    const VolkDeviceTable* table_{ nullptr };
    VkDevice               device_{ VK_NULL_HANDLE };
    MemoryAllocator*       allocator_{ nullptr };
    VkDeviceSize           alignment_{ 4 };
    std::vector<Block>     blocks_{};
    std::uint64_t          blocks_created_{ 0 };
};

VN_BACKEND_VK_NS_END
