#include <vine/backend_vk/internal/MemoryAllocator.hpp>

#include <vine/backend_vk/internal/DeviceFacts.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <mutex>
#include <cstddef>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vine/String.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

/// @brief The active thread-local failure capture (see MemoryFailureBatch); null unless a caller is deferring reports.
thread_local std::vector<MemoryRefusalReport>* active_failure_capture = nullptr;

}

MemoryFailureBatch::MemoryFailureBatch(std::vector<MemoryRefusalReport>& captured) noexcept
  : previous_(active_failure_capture)
{
    active_failure_capture = &captured;
}

MemoryFailureBatch::~MemoryFailureBatch()
{
    active_failure_capture = previous_;
}

namespace
{

/// @brief The alignment a block's own size is rounded to (it also keeps a slice of a small resource from sharing a page).
constexpr VkDeviceSize kBlockAlignment = 64U * 1024U;

/**
 * @brief Rounds @p value up to a multiple of @p alignment.
 *
 * @param value     The value to round.
 * @param alignment The multiple (1 and 0 round nothing).
 * @return The rounded value.
 */
constexpr VkDeviceSize alignedUp(const VkDeviceSize value, const VkDeviceSize alignment) noexcept
{
    if (alignment <= 1U) {
        return value;
    }
    return ((value + alignment - 1U) / alignment) * alignment;
}

/**
 * @brief Finds a memory type that both the resource allows and the purpose needs.
 *
 * @details
 * - THE PURPOSE IS THE WHOLE SEARCH (see MemoryPurpose): `DeviceLocal` needs `DEVICE_LOCAL`, `HostVisible` needs
 *   `HOST_VISIBLE|HOST_COHERENT` - this backend never flushes, so a type that would need it is not a candidate.
 * - The first match wins: the memory type order is the device's own preference, and re-ranking it here would be a
 *   policy nobody asked for.
 *
 * @param memory  The device's memory properties.
 * @param bits    The type bits the resource reports.
 * @param purpose What the memory is for.
 * @return The type index, or nullopt when the device has none.
 */
std::optional<std::uint32_t> findMemoryType(const VkPhysicalDeviceMemoryProperties& memory,
                                            const std::uint32_t                     bits,
                                            const MemoryPurpose                     purpose) noexcept
{
    constexpr VkMemoryPropertyFlags kDeviceLocal = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    constexpr VkMemoryPropertyFlags kHostVisible =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const auto firstWith = [&memory, bits](const VkMemoryPropertyFlags wanted) -> std::optional<std::uint32_t> {
        for (std::uint32_t index = 0; index < memory.memoryTypeCount; ++index) {
            if ((bits & (1U << index)) != 0U && (memory.memoryTypes[index].propertyFlags & wanted) == wanted) {
                return index;
            }
        }
        return std::nullopt;
    };
    if (purpose == MemoryPurpose::Stream) {
        // A STREAM IS READ BY THE GPU EVERY DRAW, so its home is the device-local heap (a host-visible type on a discrete
        // device is system memory the vertex fetch crosses PCIe to read - backlog T67). THE LARGEST device-local heap
        // wins: a device that exposes a small BAR window as a device-local, host-visible type (an RTX 3050 exposes a
        // 224 MiB one beside its 8 GiB heap) must not have a whole model's streams allocated in that window. WITHIN that
        // heap a HOST_VISIBLE | HOST_COHERENT type is preferred, because a unified-memory device (integrated, lavapipe)
        // then takes the direct write and owes no copy.
        std::optional<std::uint32_t> best;
        VkDeviceSize                 best_heap = 0;
        bool                         best_host = false;
        for (std::uint32_t index = 0; index < memory.memoryTypeCount; ++index) {
            if ((bits & (1U << index)) == 0U || (memory.memoryTypes[index].propertyFlags & kDeviceLocal) == 0U) {
                continue;
            }
            const std::uint32_t heap_index = memory.memoryTypes[index].heapIndex;
            const VkDeviceSize  heap       = heap_index < memory.memoryHeapCount ? memory.memoryHeaps[heap_index].size : 0U;
            const bool          host       = (memory.memoryTypes[index].propertyFlags & kHostVisible) == kHostVisible;
            if (!best.has_value() || heap > best_heap || (heap == best_heap && host && !best_host)) {
                best      = index;
                best_heap = heap;
                best_host = host;
            }
        }
        return best;
    }
    const VkMemoryPropertyFlags wanted = purpose == MemoryPurpose::DeviceLocal ? kDeviceLocal : kHostVisible;
    return firstWith(wanted);
}

/**
 * @brief Gets how many bytes a memory type's heap holds (0 when the properties do not name one).
 *
 * @param memory The device's memory properties.
 * @param type   The memory type index.
 * @return The heap's size, or 0.
 */
VkDeviceSize heapBytesOf(const VkPhysicalDeviceMemoryProperties& memory, const std::uint32_t type) noexcept
{
    if (type >= memory.memoryTypeCount) {
        return 0U;
    }
    const std::uint32_t heap = memory.memoryTypes[type].heapIndex;
    return heap < memory.memoryHeapCount ? memory.memoryHeaps[heap].size : 0U;
}

/**
 * @brief Classifies `vkAllocateMemory`'s answer into the classes a caller ACTS ON (see MemoryRefusal).
 *
 * @details
 * - THE POINT OF THE SPLIT IS THE FIRST TWO CASES: a lost device ends the session (and is the device's one
 *   classification point to handle), while an exhausted heap is a fact a host can act on by releasing content. They
 *   used to be one value, so a lost device was reported as "out of memory" and the session kept running on a dead
 *   device.
 * - Everything else is `DriverRefused` WITH THE RAW RESULT KEPT (see MemoryRefusalReport::driver_result): the sentence
 *   can then name `VK_ERROR_TOO_MANY_OBJECTS` instead of guessing, which is the difference between a report a host can
 *   act on and one it cannot.
 *
 * @param result `vkAllocateMemory`'s answer.
 * @return The class that answer belongs to.
 */
MemoryRefusal refusalOf(const VkResult result) noexcept
{
    switch (result) {
    case VK_SUCCESS: return MemoryRefusal::Ok;
    case VK_ERROR_DEVICE_LOST: return MemoryRefusal::DeviceLost;
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
    case VK_ERROR_OUT_OF_HOST_MEMORY: return MemoryRefusal::OutOfMemory;
    default: return MemoryRefusal::DriverRefused;
    }
}

} // namespace

const char8_t* memoryRefusalClause(const MemoryRefusal refusal) noexcept
{
    // ONE CLAUSE PER CAUSE, and no `default`: a value added to the enum without a clause falls out of this switch as
    // null, and the vocabulary test walks every value, so the omission is red instead of a sentence that never forms.
    switch (refusal) {
    case MemoryRefusal::Ok: return nullptr;
    case MemoryRefusal::NoType: return u8"this device has no memory type that serves the request";
    case MemoryRefusal::DeviceLost: return u8"the device was lost while memory was being allocated";
    case MemoryRefusal::OutOfMemory: return u8"the device is out of memory";
    case MemoryRefusal::BeyondAllocationLimit:
        return u8"the resource is larger than this device can allocate in one block";
    case MemoryRefusal::BeyondBufferLimit:
        return u8"the resource is larger than this device can create as one buffer";
    case MemoryRefusal::DriverRefused: return u8"the driver refused an allocation";
    case MemoryRefusal::InvalidRequest: return u8"a resource asked for zero bytes of memory";
    case MemoryRefusal::NotOpen: return u8"device memory was asked for before the pool was opened";
    case MemoryRefusal::Internal: return u8"the pool could not place a resource in a block it had just made";
    case MemoryRefusal::Count: break; // the sentinel is not a refusal (see MemoryRefusal)
    }
    return nullptr;
}

const char8_t* memoryPurposeClause(const MemoryPurpose purpose) noexcept
{
    // ONE PHRASE PER PURPOSE, with no `default`: a purpose added to the enum without its words fails to compile
    // (VN_COMPILE_OPTIONS turns an unhandled enumerator into an error), and the phrase names the memory a host can act
    // on - `Stream` lives in device-local memory, never in host-visible memory only.
    switch (purpose) {
    case MemoryPurpose::DeviceLocal: return u8"device-local memory";
    case MemoryPurpose::HostVisible: return u8"host-visible memory";
    case MemoryPurpose::Stream: return u8"device-local stream memory";
    }
    return nullptr;
}

struct MemoryAllocator::Impl {
    ///
    /// THE POOL'S LOCK. Every session draws its resources from this one pool, and two frame drivers grow their
    /// rings and build their targets on two threads (S6c-2): a block list mutated by one while the other walks it is
    /// the coarsest possible race. It is never held across a frame, only across one allocation or release.
    mutable std::mutex lock{};

    /**
     * @brief One LIVE range of a block: a resource's bytes, its tiling class and its generation token.
     *
     * @details
     * - LIVE RANGES AND FREE RUNS LIVE IN TWO ORDERED MAPS (`Block::live` / `Block::free_runs`), so allocation walks
     *   only FREE ranges, release finds its live row by offset in O(log R), and neighbouring frees merge through the
     *   map iterator without a linear scan. The ordered maps preserve the original first-fit placement order, so
     *   every offset this pool answers is deterministic.
     */
    struct Range {
        VkDeviceSize size{ 0 };
        MemoryTiling tiling{ MemoryTiling::Optimal };
        std::uint64_t token{ 0 }; ///< Generation of this live range (matches `MemorySlice::token`).
    };

    /**
     * @brief One `VkDeviceMemory`: the allocator's unit of allocation, a resource's unit of binding is a slice of it.
     *
     * @details
     * - A BLOCK'S RANGES ALWAYS ALTERNATE LIVE AND FREE and cover `[0, size)` completely. `live` is keyed by offset
     *   and holds only live ranges; `free_runs` is keyed by offset and holds only free runs (offset -> size). The two
     *   maps are what make placement O(#free runs) instead of O(#ranges) and release O(log R) instead of a scan.
     */
    struct Block {
        std::uint32_t      id{ 0 };           // The allocator's own id (slices carry it; never reused).
        VkDeviceMemory     memory{ VK_NULL_HANDLE };
        std::uint32_t      type_index{ 0 };
        VkDeviceSize       size{ 0 };
        void*              mapped{ nullptr }; // Non-null once the block was mapped (see map).
        /// Live ranges, keyed by offset.
        std::map<VkDeviceSize, Range> live{};
        /// Free runs, keyed by offset (value = bytes). Disjoint from `live`, together they cover the block.
        std::map<VkDeviceSize, VkDeviceSize> free_runs{};
        /// Free-space totals are recomputed on read only after a range change; steady frames pay O(1).
        mutable bool         free_stats_dirty{ true };
        mutable VkDeviceSize free_bytes{ 0 };
        mutable VkDeviceSize largest_free_run{ 0 };

        /**
         * @brief Answers the first byte where @p size bytes with @p alignment fit in a free run, or no placement.
         *
         * @details
         * - Iterates FREE runs in offset order (first fit) and checks the same two constraints the original vector
         *   implementation checked: the resource's alignment, and - only against a neighbour of the OTHER
         *   `MemoryTiling` - `bufferImageGranularity`. A free run's neighbours are the nearest live ranges on each
         *   side; because live and free ranges alternate, those are the only ranges that can share a granularity page.
         *
         * @param size Bytes wanted.
         * @param alignment The resource's alignment.
         * @param tiling The resource's tiling (see MemoryTiling).
         * @param granularity `bufferImageGranularity` (>= 1).
         * @return The offset and the free run it starts in, or nullopt when no free run holds it.
         */
        struct Placement {
            VkDeviceSize offset{ 0 };
            VkDeviceSize run_offset{ 0 };
            VkDeviceSize run_size{ 0 };
        };

        std::optional<Placement> findPlace(const VkDeviceSize size,
                                           const VkDeviceSize alignment,
                                           const MemoryTiling tiling,
                                           const VkDeviceSize granularity,
                                           std::uint64_t&     probes) const noexcept
        {
            for (const auto& [run_offset, run_size] : free_runs) {
                ++probes;
                const auto next_live = live.lower_bound(run_offset);
                const bool before_other = next_live != live.end() && next_live->second.tiling != tiling;
                bool       has_prev     = false;
                VkDeviceSize prev_end   = 0;
                MemoryTiling prev_tiling{ MemoryTiling::Optimal };
                if (next_live != live.begin()) {
                    const auto prev = std::prev(next_live);
                    if (prev->first + prev->second.size == run_offset) {
                        has_prev    = true;
                        prev_end    = prev->first + prev->second.size;
                        prev_tiling = prev->second.tiling;
                    }
                }
                const bool         after_other = has_prev && prev_tiling != tiling;
                const VkDeviceSize after_limit = after_other ? alignedUp(prev_end, granularity) : 0U;
                VkDeviceSize       offset      = alignedUp(std::max(run_offset, after_limit), alignment);
                if (offset < after_limit) {
                    continue; // alignment pushed the start back into the previous range's page
                }
                if (offset + size > run_offset + run_size) {
                    continue;
                }
                if (before_other && alignedUp(offset + size, granularity) > next_live->first) {
                    continue; // the end would share the next range's page
                }
                return Placement{ offset, run_offset, run_size };
            }
            return std::nullopt;
        }

        /**
         * @brief Writes a live range into the free run @p placement names, leaving the remainders free.
         *
         * @param placement The placement `findPlace` answered.
         * @param size      Bytes taken.
         * @param tiling    The resource's tiling.
         * @param token     The generation stamped on the live range.
         */
        void take(const Placement& placement, const VkDeviceSize size, const MemoryTiling tiling, const std::uint64_t token)
        {
            free_runs.erase(placement.run_offset);
            if (placement.offset > placement.run_offset) {
                free_runs.emplace(placement.run_offset, placement.offset - placement.run_offset);
            }
            const VkDeviceSize run_end = placement.run_offset + placement.run_size;
            if (placement.offset + size < run_end) {
                free_runs.emplace(placement.offset + size, run_end - (placement.offset + size));
            }
            live.emplace(placement.offset, Range{ size, tiling, token });
            free_stats_dirty = true;
        }

        /**
         * @brief Gives @p slice back: erases its live row and merges the new free run with any free neighbours.
         *
         * @param offset Slice offset (also the live map key).
         * @param size   Slice size.
         * @param token  Slice generation token.
         * @return true when a matching live range existed and was released.
         */
        bool releaseRange(const VkDeviceSize offset, const VkDeviceSize size, const std::uint64_t token) noexcept
        {
            const auto live_it = live.find(offset);
            if (live_it == live.end() || live_it->second.size != size || live_it->second.token != token) {
                return false;
            }
            live.erase(live_it);
            VkDeviceSize begin = offset;
            VkDeviceSize end   = offset + size;
            const auto   next_free = free_runs.find(end);
            if (next_free != free_runs.end()) {
                end = next_free->first + next_free->second;
                free_runs.erase(next_free);
            }
            auto at_or_after = free_runs.lower_bound(begin);
            if (at_or_after != free_runs.begin()) {
                const auto prev = std::prev(at_or_after);
                if (prev->first + prev->second == begin) {
                    begin = prev->first;
                    free_runs.erase(prev);
                }
            }
            free_runs.emplace(begin, end - begin);
            free_stats_dirty = true;
            return true;
        }

        /** @brief Answers whether the block holds no live range. */
        bool whollyFree() const noexcept
        {
            return live.empty();
        }

        /**
         * @brief Gets the free totals, recomputing them from `free_runs` only after a range change.
         *
         * @param bytes   Receives the block's total free bytes.
         * @param largest Receives the largest free run in the block.
         */
        void freeStats(VkDeviceSize& bytes, VkDeviceSize& largest) const noexcept
        {
            if (free_stats_dirty) {
                free_bytes        = 0U;
                largest_free_run  = 0U;
                for (const auto& [offset, run_size] : free_runs) {
                    (void)offset;
                    free_bytes += run_size;
                    largest_free_run = std::max(largest_free_run, run_size);
                }
                free_stats_dirty = false;
            }
            bytes   = free_bytes;
            largest = largest_free_run;
        }
    };

    const VolkDeviceTable* table{ nullptr };
    VkDevice               device{ VK_NULL_HANDLE };
    /// Immutable facts the pool answers from (copied at open; no borrowed pointer).
    DeviceFacts      facts{};
    MemoryBlockSizes block_sizes{};
    std::vector<std::unique_ptr<Block>> blocks{};
    /// Block lookup by the id a slice carries: map/release/hostVisible find their block in O(1) instead of
    /// walking every block the pool opened.
    std::unordered_map<std::uint32_t, Block*> blocks_by_id{};
    std::uint32_t                            next_block_id{ 1 };
    /// Generation stamped on each live range and carried by its slice.
    std::uint64_t                            next_slice_token_{ 1 };
    /// Free runs inspected by placement, cumulative (see MemoryStats::range_probes).
    std::uint64_t                            range_probes_{ 0 };

    /**
     * @brief Gets the pool's numbers WITH the lock held (the caller owns it; see @c lock).
     */
    MemoryStats statsLocked() const noexcept
    {
        // THE ROOM NUMBERS ARE CACHED PER BLOCK and recomputed only after a range change: a steady frame's report
        // pays O(blocks), not a walk of every live resource. Keeping them updated per split would put bookkeeping
        // on the allocation path for a number read once per frame.
        MemoryStats out = numbers;
        out.range_probes = range_probes_;
        for (const auto& block : blocks) {
            VkDeviceSize free_bytes   = 0U;
            VkDeviceSize largest_free = 0U;
            block->freeStats(free_bytes, largest_free);
            out.free_bytes += free_bytes;
            out.largest_free_run = std::max(out.largest_free_run, largest_free);
        }
        return out;
    }

    /**
     * @brief Answers whether the pool can allocate WITH the lock held (the caller owns it).
     */
    bool openedLocked() const noexcept
    {
        return table != nullptr && device != VK_NULL_HANDLE;
    }

    /// The numbers stats() answers, kept live rather than recomputed (release is the hot path, not this).
    MemoryStats numbers{};

    /**
     * @brief Gets the largest single allocation @p type can ever be served by (0 when the device did not state one).
     *
     * @details
     * - TWO ANSWERS, THE SMALLER WINS: the memory type's heap (a block cannot exceed it - `vkAllocateMemory`'s
     *   `VUID-vkAllocateMemory-pAllocateInfo-01713`) and the device's `maxMemoryAllocationSize` (a platform ceiling that
     *   can sit far below the heap). Either being 0 means "not stated", and a ceiling nobody stated is not a ceiling
     *   of zero - the same reading `heapBytesOf` and the `MemoryBlockSizes` cap already use.
     *
     * @param type The memory type index.
     * @return The ceiling in bytes, or 0 when neither fact names one.
     */
    VkDeviceSize ceilingOf(const std::uint32_t type) const noexcept
    {
        const VkDeviceSize heap    = heapBytesOf(facts.memory, type);
        const VkDeviceSize stated  = facts.max_memory_allocation_size;
        if (heap == 0U) {
            return stated;
        }
        if (stated == 0U) {
            return heap;
        }
        return std::min(heap, stated);
    }

    /// Where every allocation's outcome goes (see setFailureSink); empty keeps the classification in the return value.
    MemoryFailureSink sink{};
    /// How a block's memory is created (see setBlockCreator); empty is `vkAllocateMemory`.
    MemoryBlockCreator creator{};

    /** @brief Finds a block by the id a slice carries (null when this allocator does not own it). */
    Block* blockOf(const std::uint32_t id) noexcept
    {
        const auto found = blocks_by_id.find(id);
        return found != blocks_by_id.end() ? found->second : nullptr;
    }

    /**
     * @brief Creates a block of @p type and @p purpose that can hold @p size bytes, and records it.
     *
     * @param type     The memory type index.
     * @param purpose    What the block is for.
     * @param size     The smallest useful block (a request larger than the base policy).
     * @param refusal  Receives the class of answer when no block could be created.
     * @param driver_result Receives `vkAllocateMemory`'s own answer (or the creator's).
     * @return The new block, or null.
     */
    [[nodiscard]] Block* createBlock(const std::uint32_t type,
                                     const MemoryPurpose   purpose,
                                     const VkDeviceSize  size,
                                     MemoryRefusal&      refusal,
                                     VkResult&           driver_result)
    {
        const VkDeviceSize base = purpose == MemoryPurpose::HostVisible ? block_sizes.host_visible : block_sizes.device_local;
        const VkDeviceSize heap = heapBytesOf(facts.memory, type);
        // THE BASE IS CAPPED AT AN EIGHTH OF THE HEAP: a device with 128 MiB of device-local memory must not see this
        // pool reserve 64 MiB of it for the first small image. A request larger than the cap still gets its block.
        const VkDeviceSize capped = heap > 0U ? std::min(base, heap / 8U) : base;
        VkDeviceSize       wanted = alignedUp(std::max(size, capped), kBlockAlignment);
        // THE ROUNDING MUST NOT CROSS THE DEVICE'S CEILING: `allocate` refused a request above it, but a request just
        // below it rounds up to 64 KiB, and a block past the heap is the spec violation that check exists to prevent.
        // The block keeps its exact size here (it is not required to be a multiple of `kBlockAlignment`).
        const VkDeviceSize ceiling = ceilingOf(type);
        if (ceiling > 0U) {
            wanted = std::min(wanted, ceiling);
        }

        VkMemoryAllocateInfo allocate{};
        allocate.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocate.allocationSize  = wanted;
        allocate.memoryTypeIndex = type;

        auto block        = std::make_unique<Block>();
        const std::uint64_t block_id = next_block_id++;
        block->id         = block_id;
        block->type_index = type;
        block->size       = wanted;
        block->free_runs.emplace(0U, wanted);

        // THE ONE DEVICE CALL THIS UNIT MAKES, AND THE ONLY PLACE IT CAN FAIL: through the injectable creator when a test
        // installed one (see MemoryBlockCreator), through the device table otherwise. Its answer is CLASSIFIED, not
        // collapsed: a lost device and an exhausted heap need different repairs, and the raw result is carried so the
        // sentence can name it (see refusalOf).
        VkDeviceMemory allocated = VK_NULL_HANDLE;
        driver_result            = creator ? creator(device, allocate, &allocated)
                                           : table->vkAllocateMemory(device, &allocate, nullptr, &allocated);
        if (driver_result != VK_SUCCESS) {
            refusal = refusalOf(driver_result);
            return nullptr;
        }
        block->memory = allocated;
        // THE DEVICE ALLOCATION IS LIVE FROM HERE, so a host allocation failure in the two containers below must free
        // it instead of leaving an untracked VkDeviceMemory behind. The block is installed before the id index, and
        // the index entry is rolled back with it.
        bool pushed = false;
        try {
            blocks.push_back(std::move(block));
            pushed = true;
            blocks_by_id.emplace(block_id, blocks.back().get());
        }
        catch (...) {
            if (pushed) {
                blocks.pop_back();
            }
            if (table != nullptr && allocated != VK_NULL_HANDLE) {
                table->vkFreeMemory(device, allocated, nullptr);
            }
            throw;
        }
        Block* const created = blocks.back().get();
        ++numbers.blocks;
        numbers.reserved_bytes += wanted;
        numbers.blocks_live = static_cast<std::uint32_t>(blocks.size());
        return created;
    }
};

MemoryAllocator::MemoryAllocator()
  : impl(std::make_unique<Impl>())
{
}

MemoryAllocator::~MemoryAllocator()
{
    close();
}

bool MemoryAllocator::open(const VolkDeviceTable& table, const VkDevice device, const DeviceFacts& facts, const MemoryBlockSizes block_sizes)
{
    const std::lock_guard<std::mutex> held(impl->lock);
    if (impl->table != nullptr) {
        return false; // a second open would orphan the first session's blocks
    }
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    impl->table  = &table;
    impl->device = device;
    impl->facts  = facts;
    impl->block_sizes    = block_sizes;
    impl->numbers        = MemoryStats{};
    impl->next_block_id  = 1;
    impl->next_slice_token_ = 1;
    impl->range_probes_ = 0;
    return true;
}

bool MemoryAllocator::open(const VolkDeviceTable&                  table,
                           const VkDevice                          device,
                           const VkPhysicalDeviceMemoryProperties& memory,
                           const VkDeviceSize                      max_allocation_bytes,
                           const VkDeviceSize                      max_buffer_bytes,
                           const VkDeviceSize                      granularity,
                           const MemoryBlockSizes                  block_sizes)
{
    if (impl == nullptr) {
        return false;
    }
    const std::lock_guard<std::mutex> held(impl->lock);
    if (impl->table != nullptr) {
        return false;
    }
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    impl->facts = DeviceFacts{};
    impl->facts.memory = memory;
    impl->facts.max_memory_allocation_size = max_allocation_bytes;
    impl->facts.max_buffer_size = max_buffer_bytes;
    impl->facts.buffer_image_granularity = granularity > 1U ? granularity : 1U;
    impl->table = &table;
    impl->device = device;
    impl->block_sizes = block_sizes;
    impl->numbers = MemoryStats{};
    impl->next_block_id = 1;
    impl->next_slice_token_ = 1;
    impl->range_probes_ = 0;
    return true;
}

void MemoryAllocator::close() noexcept
{
    const std::lock_guard<std::mutex> held(impl->lock);
    if (impl->table != nullptr) {
        for (const auto& block : impl->blocks) {
            if (block->mapped != nullptr) {
                impl->table->vkUnmapMemory(impl->device, block->memory);
                block->mapped = nullptr;
            }
            if (block->memory != VK_NULL_HANDLE) {
                impl->table->vkFreeMemory(impl->device, block->memory, nullptr);
                block->memory = VK_NULL_HANDLE;
            }
        }
    }
    impl->blocks.clear();
    impl->blocks_by_id.clear();
    impl->next_block_id = 1;
    impl->next_slice_token_ = 1;
    impl->range_probes_ = 0;
    impl->numbers       = MemoryStats{};
    impl->table         = nullptr;
    impl->device        = VK_NULL_HANDLE;
    impl->facts         = DeviceFacts{};
}

bool MemoryAllocator::opened() const noexcept
{
    const std::lock_guard<std::mutex> held(impl->lock);
    return impl->openedLocked();
}

bool MemoryAllocator::supportsHostVisible() const noexcept
{
    // The properties are the device's own and immutable once open, but `close()` resets them, so the read is taken
    // under the same lock every other accessor uses. No allocation, no device call: this is the answer a readback needs
    // BEFORE it stops the device.
    const std::lock_guard<std::mutex> held(impl->lock);
    return impl->openedLocked() && findMemoryType(impl->facts.memory, ~0U, MemoryPurpose::HostVisible).has_value();
}

bool MemoryAllocator::hostVisible(const MemorySlice& slice) const noexcept
{
    const std::lock_guard<std::mutex> held(impl->lock);
    if (!slice.valid() || impl->table == nullptr) {
        return false;
    }
    const Impl::Block* const block = impl->blockOf(slice.block);
    if (block == nullptr || block->type_index >= impl->facts.memory.memoryTypeCount) {
        return false;
    }
    // THE SAME TEST map() MAKES (see there): the type's own property flags, not the purpose the block was made for -
    // a Block created to serve a device-local type that happens to be host-visible answers true for both.
    const VkMemoryPropertyFlags flags = impl->facts.memory.memoryTypes[block->type_index].propertyFlags;
    return (flags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
           (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
}

bool MemoryAllocator::acceptsBufferSize(const VkDeviceSize bytes, const MemoryPurpose purpose, MemoryRefusal* refusal)
{
    if (refusal != nullptr) {
        *refusal = MemoryRefusal::Ok;
    }
    // THE REPORT A REFUSAL CARRIES is built like `allocate`'s (see MemoryRefusalReport): the buffer's size is a linear
    // resource's, and the memory TYPE is not resolved yet - creation precedes the memory-requirements query.
    MemoryRefusalReport report;
    report.purpose         = purpose;
    report.tiling          = MemoryTiling::Linear;
    report.requested_bytes = bytes;
    MemoryFailureSink sink;
    MemoryRefusal     answer = MemoryRefusal::Ok;
    {
        const std::lock_guard<std::mutex> held(impl->lock);
        if (bytes == 0U) {
            answer = MemoryRefusal::InvalidRequest;
        }
        // A CEILING OF 0 IS "NOT STATED", not "this device allows nothing" - the reading every other ceiling here uses.
        else if (impl->facts.max_buffer_size > 0U && bytes > impl->facts.max_buffer_size) {
            report.limit_bytes = impl->facts.max_buffer_size;
            answer             = MemoryRefusal::BeyondBufferLimit;
        }
        if (answer != MemoryRefusal::Ok) {
            report.refusal = answer;
            report.stats   = impl->statsLocked();
            if (refusal != nullptr) {
                *refusal = answer;
            }
            // THE SINK IS READ UNDER THE LOCK AND CALLED OUTSIDE IT (see the class note): a host sink may call back
            // into the pool or the device, and calling it while the pool's mutex is held deadlocks that re-entry.
            sink = impl->sink;
        }
    }
    if (answer == MemoryRefusal::Ok) {
        return true;
    }
    if (sink) {
        if (active_failure_capture != nullptr) {
            active_failure_capture->push_back(report);
        }
        else {
            sink(report);
        }
    }
    return false;
}

void MemoryAllocator::deliverFailure(const MemoryRefusalReport& report) const
{
    MemoryFailureSink sink;
    {
        const std::lock_guard<std::mutex> held(impl->lock);
        sink = impl->sink;
    }
    if (sink) {
        if (active_failure_capture != nullptr) {
            active_failure_capture->push_back(report);
        }
        else {
            sink(report);
        }
    }
}

void MemoryAllocator::setFailureSink(MemoryFailureSink sink)
{
    const std::lock_guard<std::mutex> held(impl->lock);
    impl->sink = std::move(sink);
}

void MemoryAllocator::setBlockCreator(MemoryBlockCreator creator)
{
    const std::lock_guard<std::mutex> held(impl->lock);
    impl->creator = std::move(creator);
}

MemorySlice MemoryAllocator::allocate(const VkMemoryRequirements& requirements,
                                      const MemoryPurpose           purpose,
                                      const MemoryTiling            tiling,
                                      MemoryRefusal*              refusal_out)
{
    // ONE REPORT PER ALLOCATION, BUILT IN THE LOCKED SECTION AND HANDED TO THE SINK AFTER IT: what was asked, which
    // memory type served it, and the pool's numbers at this moment. It is a stack value - nothing is allocated to
    // report - and nothing is reported unless a sink is installed.
    MemoryRefusalReport report;
    report.purpose         = purpose;
    report.tiling          = tiling;
    report.requested_bytes = requirements.size;
    MemoryFailureSink sink;
    MemorySlice       result;
    {
        const std::lock_guard<std::mutex> held(impl->lock);
        const auto report_and = [this, &report, &sink, refusal_out](const MemoryRefusal refusal, const VkResult driver_result) {
            report.refusal       = refusal;
            report.driver_result = driver_result;
            // THE ROOM NUMBERS ARE WALKED, so they are filled only when something was REFUSED: a success path pays the
            // running counters it already has, and the refusal - the one case a host reads - gets the free/largest-run
            // pair that makes "out of memory" actionable (see MemoryStats).
            report.stats         = refusal == MemoryRefusal::Ok ? impl->numbers : impl->statsLocked();
            if (refusal_out != nullptr) {
                *refusal_out = refusal;
            }
            // THE SINK IS READ UNDER THE LOCK AND CALLED OUTSIDE IT (see the class note): a host sink may call back
            // into the pool or the device, and calling it while the pool's mutex is held deadlocks that re-entry.
            sink = impl->sink;
        };
        const auto refuse = [&report_and](const MemoryRefusal refusal, const VkResult driver_result) -> MemorySlice {
            report_and(refusal, driver_result);
            return MemorySlice{};
        };
        const auto succeed = [&report_and](const MemorySlice& slice) -> MemorySlice {
            report_and(MemoryRefusal::Ok, VK_SUCCESS);
            return slice;
        };

        const auto place = [&]() -> MemorySlice {
            if (!impl->openedLocked()) {
                // A WIRING DEFECT, NOT A DEVICE FACT: saying "out of memory" here would send a host looking for memory to free.
                return refuse(MemoryRefusal::NotOpen, VK_SUCCESS);
            }
            if (requirements.size == 0U) {
                return refuse(MemoryRefusal::InvalidRequest, VK_SUCCESS);
            }

            const std::optional<std::uint32_t> type = findMemoryType(impl->facts.memory, requirements.memoryTypeBits, purpose);
            if (!type.has_value()) {
                return refuse(MemoryRefusal::NoType, VK_SUCCESS);
            }
            report.type_index = *type;

            // THE DEVICE'S CEILING IS A REFUSAL, NOT A DRIVER ANSWER: every block is one `vkAllocateMemory`, so a resource
            // whose own requirement exceeds the type's heap (the spec's `VUID-vkAllocateMemory-pAllocateInfo-01713`) or the
            // device's `maxMemoryAllocationSize` can never be served by any block this pool will create - and asking anyway
            // would either break that rule or come back `VK_ERROR_OUT_OF_DEVICE_MEMORY`, whose repair (release content) is
            // the wrong advice.
            const VkDeviceSize ceiling = impl->ceilingOf(*type);
            if (ceiling > 0U && requirements.size > ceiling) {
                report.limit_bytes = ceiling;
                return refuse(MemoryRefusal::BeyondAllocationLimit, VK_SUCCESS);
            }

            // A BLOCK THAT FITS IS ALWAYS PREFERRED: reaching into one is a few comparisons; creating one is a device call.
            // EACH BLOCK WALKS ONLY ITS FREE RUNS (see Block::findPlace): a live range is never inspected here, so
            // uploading thousands of chunk buffers does not turn into a quadratic walk over every earlier slice.
            for (const auto& candidate : impl->blocks) {
                if (candidate->type_index != *type) {
                    continue;
                }
                const std::optional<Impl::Block::Placement> placement =
                    candidate->findPlace(requirements.size, requirements.alignment, tiling, (impl->facts.buffer_image_granularity > 1U ? impl->facts.buffer_image_granularity : 1U), impl->range_probes_);
                if (!placement.has_value()) {
                    continue;
                }
                const std::uint64_t token = impl->next_slice_token_++;
                candidate->take(*placement, requirements.size, tiling, token);
                ++impl->numbers.allocations;
                impl->numbers.used_bytes += requirements.size;
                impl->numbers.peak_used_bytes = std::max(impl->numbers.peak_used_bytes, impl->numbers.used_bytes);
                return succeed(MemorySlice{ candidate->memory, placement->offset, requirements.size, candidate->id, token });
            }

            MemoryRefusal refusal       = MemoryRefusal::Ok;
            VkResult      driver_result = VK_SUCCESS;
            Impl::Block*  block         = impl->createBlock(*type, purpose, requirements.size, refusal, driver_result);
            if (block == nullptr) {
                return refuse(refusal, driver_result);
            }

            // A FRESH BLOCK HOLDS EXACTLY ONE FREE RUN, so the search has to succeed unless the allocator contradicts itself:
            // a placement at offset 0 satisfies every alignment, and there is no neighbour to share a page with.
            const std::optional<Impl::Block::Placement> fresh_placement =
                block->findPlace(requirements.size, requirements.alignment, tiling, (impl->facts.buffer_image_granularity > 1U ? impl->facts.buffer_image_granularity : 1U), impl->range_probes_);
            if (!fresh_placement.has_value()) {
                return refuse(MemoryRefusal::Internal, VK_SUCCESS);
            }
            const std::uint64_t token = impl->next_slice_token_++;
            block->take(*fresh_placement, requirements.size, tiling, token);
            ++impl->numbers.allocations;
            impl->numbers.used_bytes += requirements.size;
            impl->numbers.peak_used_bytes = std::max(impl->numbers.peak_used_bytes, impl->numbers.used_bytes);
            return succeed(MemorySlice{ block->memory, fresh_placement->offset, requirements.size, block->id, token });
        };
        result = place();
    }
    if (sink) {
        if (active_failure_capture != nullptr) {
            active_failure_capture->push_back(report);
        }
        else {
            sink(report);
        }
    }
    return result;
}

void MemoryAllocator::release(MemorySlice& slice) noexcept
{
    const std::lock_guard<std::mutex> held(impl->lock);
    if (!slice.valid() || impl->table == nullptr) {
        slice = MemorySlice{};
        return;
    }
    Impl::Block* const block = impl->blockOf(slice.block);
    if (block == nullptr) {
        slice = MemorySlice{};
        return;
    }

    // RELEASE BY OFFSET: live ranges are keyed by offset, and a slice names exactly one range with its generation.
    if (!block->releaseRange(slice.offset, slice.size, slice.token)) {
        slice = MemorySlice{};
        return;
    }
    ++impl->numbers.releases;
    impl->numbers.used_bytes -= slice.size;

    // A BLOCK THAT BECAME ENTIRELY FREE IS DESTROYED WHEN ANOTHER OF ITS TYPE REMAINS: what a one-off large resource
    // (a big readback, a texture a host released) reserved does not stay reserved for the rest of the session. The
    // last block of a type stays warm, so "build, release, build" does not allocate twice.
    if (block->whollyFree()) {
        const bool another = std::count_if(impl->blocks.begin(), impl->blocks.end(), [type = block->type_index](const auto& other) {
                                 return other->type_index == type;
                             }) > 1;
        if (another) {
            if (block->mapped != nullptr) {
                impl->table->vkUnmapMemory(impl->device, block->memory);
                block->mapped = nullptr;
            }
            impl->table->vkFreeMemory(impl->device, block->memory, nullptr);
            impl->numbers.reserved_bytes -= block->size;
            const std::uint32_t id       = block->id;
            const auto position = std::find_if(impl->blocks.begin(), impl->blocks.end(), [id](const auto& other) {
                return other->id == id;
            });
            impl->blocks.erase(position);
            impl->blocks_by_id.erase(id);
            impl->numbers.blocks_live = static_cast<std::uint32_t>(impl->blocks.size());
        }
    }

    slice = MemorySlice{};
}

void* MemoryAllocator::map(const MemorySlice& slice) noexcept
{
    const std::lock_guard<std::mutex> held(impl->lock);
    if (!slice.valid() || impl->table == nullptr) {
        return nullptr;
    }
    Impl::Block* const block = impl->blockOf(slice.block);
    if (block == nullptr) {
        return nullptr;
    }
    // THE COHERENCE RULE (see MemoryPurpose): a block is mapped once and NEVER flushed, so only a type that is
    // HOST_VISIBLE | HOST_COHERENT may be handed out here. A device-local type that is host-visible but needs a flush
    // answers null, which is what makes a `Stream` allocation take the staged-copy path instead of writing through a
    // mapping nobody would flush (T67).
    constexpr VkMemoryPropertyFlags kMappable =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (block->type_index >= impl->facts.memory.memoryTypeCount ||
        (impl->facts.memory.memoryTypes[block->type_index].propertyFlags & kMappable) != kMappable) {
        return nullptr;
    }
    if (block->mapped == nullptr) {
        void* mapped = nullptr;
        if (impl->table->vkMapMemory(impl->device, block->memory, 0U, VK_WHOLE_SIZE, 0U, &mapped) != VK_SUCCESS) {
            return nullptr;
        }
        block->mapped = mapped;
    }
    return static_cast<std::byte*>(block->mapped) + slice.offset;
}

MemoryStats MemoryAllocator::stats() const noexcept
{
    const std::lock_guard<std::mutex> held(impl->lock);
    return impl->statsLocked();
}

VN_BACKEND_VK_NS_END
