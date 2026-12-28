#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include <vine/backend_vk/backend_vk_global.hpp>

#include <volk.h>

#include <vine/String.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief What a slice of device memory is FOR: the one fact the allocator turns into a Vulkan memory TYPE.
 *
 * @details
 * - A CALLER STATES A PURPOSE, NOT PROPERTY FLAGS. Every allocation site in this backend used to search
 *   `VkPhysicalDeviceMemoryProperties` for its own set of bits (`DEVICE_LOCAL`, or `HOST_VISIBLE|HOST_COHERENT`),
 *   which put the same rule in five files and let them drift. The purpose is what the code actually knows; the type
 *   that serves it is the device's answer (see MemoryAllocator::open).
 * - `HostVisible` additionally REQUIRES `HOST_COHERENT`: this backend never flushes or invalidates a range, so a
 *   memory type that needs either is not a type it can use (the search says so instead of silently picking one).
 */
enum class MemoryPurpose : std::uint8_t
{
    DeviceLocal, ///< Read and written by the GPU: render-target attachments, texture images, uniform buffers.
    HostVisible, ///< Also written (or read) by the host: staging buffers, the uniform ring, a readback's bytes.
    Stream,      ///< Vertex and index bytes the GPU reads every draw: in the device's LARGEST device-local heap, and
                 ///< host-writable when that heap offers a HOST_VISIBLE | HOST_COHERENT type (integrated / unified).
};

/**
 * @brief Whether a resource a slice holds is linearly or optimally tiled.
 *
 * @details
 * - THIS EXISTS FOR ONE RULE. Vulkan's `bufferImageGranularity` forbids a LINEAR resource (a buffer) and a NON-LINEAR
 *   one (an optimally tiled image) from sharing a granularity-sized page of the same `VkDeviceMemory`, so an allocator
 *   that packs both tilings into one block has to know which is which (see MemoryAllocator::allocate). It is the
 *   whole of what the allocator needs to know about a resource beyond its `VkMemoryRequirements`.
 * - `Linear` is also the right spelling for a linearly tiled image. This backend creates none today; a future one
 *   states `Linear`, which is what the rule asks about.
 */
enum class MemoryTiling : std::uint8_t
{
    Linear,  ///< A buffer (or a linearly tiled image).
    Optimal, ///< A resource with an implementation-defined layout: every image this backend creates is optimal-tiled.
};

/** @brief Why a size the backend asked the device for was refused (see MemoryAllocator::allocate / acceptsBufferSize). */
enum class MemoryRefusal : std::uint8_t
{
    Ok,                    ///< The slice exists / the size may be created.
    NoType,                ///< No memory type the resource allows serves the requested purpose - this device cannot host it.
    DeviceLost,            ///< `VK_ERROR_DEVICE_LOST`: the session is over (the device's ONE classification point handles it).
    OutOfMemory,           ///< `VK_ERROR_OUT_OF_DEVICE_MEMORY` / `VK_ERROR_OUT_OF_HOST_MEMORY`: releasing content may help.
    BeyondAllocationLimit, ///< Larger than any single allocation this device creates (its heap, or `maxMemoryAllocationSize`): the resource must shrink; releasing cannot help.
    BeyondBufferLimit,     ///< Larger than any buffer this device creates (`maxBufferSize`): the buffer must shrink; releasing cannot help, and no allocation was ever asked for.
    DriverRefused,         ///< Any other `VkResult` from `vkAllocateMemory`: a device limit, a bad handle, a driver bug.
    InvalidRequest,        ///< The request itself is unusable (a zero-byte resource or buffer): a defect in the caller.
    NotOpen,               ///< `allocate` ran before `open`: a wiring defect, not a device fact.
    Internal,              ///< The pool contradicted its own invariant (a placement failed in a block it had just made).
    Count,                 ///< Not a refusal: the number of causes, so tables indexed by a cause grow with it.
};

/**
 * @brief Gets the clause a memory refusal leads with: the words a host reads, one per cause.
 *
 * @details
 * - EACH CAUSE HAS ONE CLAUSE, for the same reason a surface refusal has one sentence: the words belong to the value,
 *   and the numbers (the requested bytes, the ceiling, the pool's room) are added by the party that holds them (see
 *   MemoryRefusalReport and `DeviceCore::noteMemoryRefusal`). A new cause that is added without its clause fails the unit
 *   test that walks this vocabulary, which is the only place that walk can be written down.
 * - `Ok` has none: a success is not a refusal, so a caller asking for its clause is misreading its own report.
 *
 * @param refusal The refusal a report carries.
 * @return The clause, or null for `Ok`.
 */
const char8_t* memoryRefusalClause(MemoryRefusal refusal) noexcept;

/**
 * @brief Gets the phrase that names @p purpose in a refusal sentence: what the range was asked to hold.
 *
 * @details
 * - ONE PHRASE PER PURPOSE, so a refusal cannot name `Stream` (which is device-local) as host-visible memory: the
 *   sentence carries the same words the device-independent vocabulary test walks, and a purpose added without a
 *   phrase fails that walk.
 *
 * @param purpose The purpose the caller stated.
 * @return The phrase, never null.
 */
const char8_t* memoryPurposeClause(MemoryPurpose purpose) noexcept;

/** @brief The memory type a request resolved to when it resolved to none (see MemoryRefusalReport). */
inline constexpr std::uint32_t kNoMemoryType = ~0U;

/**
 * @brief A resource's own piece of device memory: an OFFSET into a block the allocator owns.
 *
 * @details
 * - WHAT IT REPLACES. Every resource in this backend used to own a whole `VkDeviceMemory` and bind it at offset 0.
 *   The slice is the same idea one level down: the resource owns a RANGE, the allocator owns the allocation. Binding
 *   is `vkBind*Memory(handle, slice.memory, slice.offset)` - the offset is not decoration, it is the fix.
 * - `memory` AND `block` IDENTIFY THE OWNER. `memory` is what Vulkan is handed; `block` is the allocator's own id for
 *   the block, which is what `release` needs and Vulkan does not have a word for.
 * - A SLICE IS SINGLE-OWNER, like the handle it replaces: one `release` per slice, and `release` clears it (see
 *   MemoryAllocator::release). Copying a slice does not create a second allocation - and releasing both is a
 *   double-free the allocator refuses by refusing the second one.
 * - `valid()` answers whether it names memory; `size` is the allocation the block carved, which may exceed a
 *   resource's own `VkMemoryRequirements::size` only by the alignment the block had to honour.
 */
struct MemorySlice
{
    VkDeviceMemory memory{ VK_NULL_HANDLE }; ///< The block's memory object (owned by the allocator, valid until close).
    VkDeviceSize   offset{ 0 };              ///< Where the range starts inside that block.
    VkDeviceSize   size{ 0 };                ///< How many bytes the range is.
    std::uint32_t  block{ 0 };               ///< The allocator's id of the block (see MemoryAllocator::release).
    /// The generation of the live range this slice names: releasing a stale COPY after the range was
    /// released and the same block range reallocated must not free the new owner's bytes.
    std::uint64_t  token{ 0 };

    /** @brief Answers whether this slice names memory (a cleared slice, or one a refused allocate returned, does not). */
    bool valid() const noexcept
    {
        return memory != VK_NULL_HANDLE;
    }
};

/**
 * @brief What the allocator did: the witness a test reads instead of counting driver calls from outside.
 *
 * @details
 * - CUMULATIVE VERSUS LIVE, the same split `ContentImages::Progress` follows: `blocks` / `allocations` / `releases`
 *   describe the session, `blocks_live` / `reserved_bytes` / `used_bytes` describe NOW.
 * - THE TWO NUMBERS THAT SAY "SUBALLOCATION WORKS" ARE `allocations` AND `blocks`: a scene that builds a thousand
 *   resources asks for a thousand allocations and must not create a thousand blocks. `maxMemoryAllocationCount` is a
 *   per-device limit (the spec's floor is 4096), so the count of BLOCKS is the number that has to stay small.
 * - `reserved_bytes - used_bytes` is what the pool holds beyond what resources need: alignment rounding, the tail of
 *   a block nobody has reached yet, and blocks kept warm after a release. It is a real cost, not a leak - `used_bytes`
 *   answers 0 once everything was released.
 */
struct MemoryStats
{
    std::uint64_t blocks{ 0 };          ///< Blocks created over this allocator's lifetime.
    std::uint32_t blocks_live{ 0 };     ///< Blocks owned NOW.
    std::uint64_t reserved_bytes{ 0 };  ///< Bytes those blocks hold NOW.
    std::uint64_t used_bytes{ 0 };      ///< Bytes handed out and not released NOW.
    std::uint64_t peak_used_bytes{ 0 }; ///< The high-water mark of `used_bytes`.
    std::uint64_t allocations{ 0 };     ///< Slices handed out over this allocator's lifetime.
    std::uint64_t releases{ 0 };        ///< Slices released over this allocator's lifetime.
    std::uint64_t range_probes{ 0 };    ///< Free runs inspected by placement over this allocator's lifetime.

    ///
    /// ROOM THE POOL STILL HAS, and the answer an "out of memory" report needs to be actionable: `free_bytes` is
    /// every free range summed, `largest_free_run` the biggest single one. When the heap refuses a NEW block while
    /// these are non-zero, the pool has room that is too SHREDDED to use - a host reading that knows releasing a big
    /// resource helps and releasing small ones may not.
    std::uint64_t free_bytes{ 0 };
    std::uint64_t largest_free_run{ 0 };
};

/**
 * @brief What one allocation asks the REPORTING layer to say, in numbers (see MemoryAllocator::setFailureSink).
 *
 * @details
 * - WHY THIS IS NOT THE RETURN VALUE. The returned slice answers "may I use this range" - control flow. This value
 *   answers "why not, and with which numbers" - reporting. They have different consumers, and the defect this split
 *   removes is real: five allocation sites used to be handed a reason and threw it away, so a **lost device read as
 *   out of memory** all the way to the host. A report that travels to a sink cannot be forgotten by a call site,
 *   because no call site sees it.
 * - `Ok` IS REPORTED TOO: it is how the sink learns that the condition ended and re-arms its episodes, which is the
 *   repository's rule for `ReportOnce` (re-arm where the condition ends, not at shutdown).
 * - IT IS A STACK VALUE, built per allocation and only read when a sink is installed: no allocation, no virtual call
 *   on the success path beyond the sink itself (see the class note's cost model).
 */
struct MemoryRefusalReport
{
    MemoryRefusal refusal{ MemoryRefusal::Ok };          ///< What kind of answer this is.
    VkResult      driver_result{ VK_SUCCESS };           ///< `vkAllocateMemory`'s own answer when a block was attempted.
    MemoryPurpose purpose{ MemoryPurpose::DeviceLocal }; ///< The purpose the caller stated.
    MemoryTiling  tiling{ MemoryTiling::Optimal };       ///< The tiling the caller stated.
    VkDeviceSize  requested_bytes{ 0 };                  ///< The resource's `VkMemoryRequirements::size` (or the buffer's `VkBufferCreateInfo::size`).
    VkDeviceSize  limit_bytes{ 0 };                      ///< The ceiling a `BeyondAllocationLimit` / `BeyondBufferLimit` refusal applied; 0 means no ceiling refused it.
    std::uint32_t type_index{ kNoMemoryType };           ///< The memory type it resolved to, or `kNoMemoryType`.
    MemoryStats   stats{};                               ///< The pool's numbers AT this refusal (see MemoryStats).
};

/** @brief Receives every allocation's outcome: the ONE place a refusal becomes a sentence (see MemoryAllocator). */
using MemoryFailureSink = std::function<void(const MemoryRefusalReport&)>;

/**
 * @brief Captures allocation reports on THIS THREAD instead of invoking the installed sink, until the guard dies.
 *
 * @details
 * - WHY: `TargetTable::ensure` builds a target under its map lock, and an allocation failure inside that build reaches
 *   the device's diagnostic sink synchronously; a host sink may call back into the target table (`peek` / `release`),
 *   which would deadlock on the non-recursive map lock. The target table opens one of these around the locked build,
 *   delivers the captured reports after releasing the lock, and the sink re-enters cleanly.
 * - A THREAD'S OWN CAPTURE ONLY: another driver's allocation on another thread keeps its sink untouched.
 * - NESTED GUARDS restore the previous capture, so an outer scope receives everything the inner one did not consume.
 */
class VN_BACKEND_VK_API MemoryFailureBatch final {
  public:
    /** @brief Starts capturing this thread's reports into @p captured (previous capture saved). */
    explicit MemoryFailureBatch(std::vector<MemoryRefusalReport>& captured) noexcept;

    /** @brief Restores the previous thread capture. */
    ~MemoryFailureBatch();

    MemoryFailureBatch(const MemoryFailureBatch&)            = delete;
    MemoryFailureBatch& operator=(const MemoryFailureBatch&) = delete;

  private:
    std::vector<MemoryRefusalReport>* previous_{ nullptr };
};

/**
 * @brief Creates one block's `VkDeviceMemory`: the ONE device call this unit makes, as an injectable seam.
 *
 * @details
 * - WHY IT EXISTS. Every failure class of this unit - a lost device, an exhausted heap, a driver that refuses for its
 *   own reason - is UNREACHABLE on a healthy machine, so the tests that prove the classification cannot exist without
 *   a way to make the call fail. An empty creator is the production path (`vkAllocateMemory` through the device
 *   table); a test installs one that answers the result it wants to see classified.
 * - IT IS THE SAME SHAPE AS THE `VkDevice` HANDLE THIS UNIT ALREADY HOLDS: a borrowed capability, not an owned
 *   dependency. It costs one indirect call per BLOCK (not per resource), which is a handful per session.
 */
using MemoryBlockCreator = std::function<VkResult(VkDevice, const VkMemoryAllocateInfo&, VkDeviceMemory*)>;

/**
 * @brief The starting size of a block, per purpose.
 *
 * @details
 * - A BLOCK IS A CACHE, and these are its first-fill amounts: large enough that a scene of hundreds of small
 *   resources reaches the pool a handful of times, small enough that an idle session does not reserve memory it
 *   never uses. `open` caps each at an eighth of the heap the memory type belongs to.
 * - A request larger than its base gets a block sized to the request, so a 256 MiB target does not force every
 *   later block of that purpose to be 256 MiB.
 */
struct MemoryBlockSizes
{
    VkDeviceSize device_local{ 64U * 1024U * 1024U }; ///< The first device-local block.
    VkDeviceSize host_visible{ 16U * 1024U * 1024U }; ///< The first host-visible block.
};

/**
 * @brief Device memory as a DEVICE-LEVEL POOL: one owner that creates `VkDeviceMemory` blocks and carves slices out of
 *        them.
 *
 * @details
 * - WHY THIS TYPE EXISTS. `vkAllocateMemory` is not free of limits: the spec's floor for `maxMemoryAllocationCount`
 *   is 4096, and the failure a renderer meets when it reaches that number is `VK_ERROR_OUT_OF_DEVICE_MEMORY` - which
 *   reads as "the GPU is full" while the GPU may be nearly empty. A resource per allocation makes the count scale
 *   with the SCENE (the exact thing a scene is allowed to grow); a block per pool makes it scale with the number of
 *   (memory type, purpose) combinations a session actually uses, which is a handful.
 * - WHAT IT OWNS. Every `VkDeviceMemory` it created, the free ranges inside each block, and the mappings of the
 *   host-visible blocks. What a caller owns is a MemorySlice: `release` gives the range back to the pool, `close`
 *   destroys the memory itself.
 * - PLACEMENT IS A RULE, NOT A SEARCH TUNED FOR SPEED. Each block keeps live ranges keyed by offset and free runs
 *   keyed by offset (the two always alternate and cover the block), so release finds its live row and merges with
 *   its free neighbours in O(log R), and allocation walks only FREE runs in offset order (O(#free runs), not every
 *   live slice) while respecting the resource's `alignment` and - between ranges of different `MemoryTiling` - the
 *   device's `bufferImageGranularity`. That is the whole algorithm; it is deterministic, and a test can predict every
 *   offset it produces. `MemoryStats::range_probes` counts the free runs inspected as the cost witness.
 * - HOST-VISIBLE MEMORY IS MAPPED ONCE PER BLOCK, not once per slice (see @ref map): the blocks of that purpose must be
 *   `HOST_COHERENT` (see MemoryPurpose), so a mapping needs no flush and no invalidation, and the one mapping is the
 *   pointer every slice of that block is reached through.
 * - BLOCK SIZES ARE A POLICY, not a rule. A block is the larger of the caller's stated `BlockSizes` entry and what
 *   the request needs (a single request larger than the base gets a block of its own), rounded to 64 KiB; the base is
 *   capped at an eighth of the memory type's heap so a small device does not see a block it can never fill. A block
 *   that becomes entirely free is destroyed when another block of its type is left, which bounds what a one-off
 *   large resource (a big readback) keeps reserved for the rest of the session.
 * - EVERY BLOCK STAYS INSIDE THE TWO CEILINGS A SINGLE ALLOCATION HAS: the memory type's heap (`vkAllocateMemory`
 *   requires `allocationSize` to be at most it - `VUID-vkAllocateMemory-pAllocateInfo-01713`) and the device's
 *   `maxMemoryAllocationSize` (a platform ceiling that can sit far below the heap, with a spec floor of 1 GiB). A
 *   request above either is refused as `BeyondAllocationLimit` BEFORE the driver is asked, because that call would
 *   be a spec violation or an `VK_ERROR_OUT_OF_DEVICE_MEMORY` a host would read as "release something".
 * - THE SINGLE-BUFFER CEILING IS THE THIRD SIZE ANSWER IT KEEPS (see @ref acceptsBufferSize): `maxBufferSize` is not
 *   a memory fact - a buffer above it cannot be CREATED (`VUID-VkBufferCreateInfo-size-06409`), so the failure happens
 *   before any allocation - but it is the same kind of fact as the other two (one resource size the device states,
 *   read once at initialize), and the one buffer factory asks it here so the answer, the refusal and the sentence
 *   live in one place instead of in each caller.
 *
 * @warning
 * - Thread-safe through one internal lock: two frame drivers may allocate, release, map and read the books on two
 *   threads, so every verb guards the block list, and the lock is never held across a frame or a fence wait.
 * - THE FAILURE SINK IS CALLED OUTSIDE THAT LOCK: a host sink may call back into the pool (stats / map / release) or
 *   into the device (a release chosen from a diagnostic), and invoking it under the pool's mutex would deadlock that
 *   re-entry. The report is built under the lock and handed over after it is released (see @ref setFailureSink).
 * - A slice must be released before @ref close; close frees the blocks regardless, so a missed release is a leak the
 *   validation layer reports at device destruction.
 */
class VN_BACKEND_VK_API MemoryAllocator final
{
  public:
    /** @brief Builds a closed allocator: no block exists until @ref open. */
    MemoryAllocator();

    /** @brief Releases everything @ref close would (see @ref close). */
    ~MemoryAllocator();

    MemoryAllocator(const MemoryAllocator&)            = delete;
    MemoryAllocator& operator=(const MemoryAllocator&) = delete;
    MemoryAllocator(MemoryAllocator&&)                 = delete;
    MemoryAllocator& operator=(MemoryAllocator&&)      = delete;

  public:
    /**
     * @brief Binds the allocator to a logical device; blocks are created lazily by @ref allocate.
     *
     * @details
     * - THE DEVICE FACTS IT KEEPS are the entry points, the handle, the memory properties (to answer which type serves
     *   a purpose, and how large that type's heap is), the device's largest single allocation and
     *   `bufferImageGranularity` (the placement rule). None of them is owned: the allocator must be closed before the
     *   device is destroyed.
     * - A SECOND `open` WITHOUT `close` is refused (it would orphan the blocks of the first).
     * - THE HEAP AND `maxMemoryAllocationSize` ARE THE TWO CEILINGS A BLOCK RESPECTS (see the class note): the first
     *   is carried by @p memory, the second is stated here because it names a different fact - a platform may refuse a
     *   single allocation at 1 GiB while its heap is many times that.
     * - THE SINGLE-BUFFER CEILING SITS HERE FOR THE SAME REASON, one step earlier in a resource's life: it gates
     *   buffer CREATION, not allocation, but it is the same device fact about one resource's size, it is read from the
     *   same properties query, and its one consumer (the buffer factory) already borrows this pool.
     *
     * @param table               The device's entry points (volk table, borrowed).
     * @param device              The logical device (borrowed).
     * @param memory              The device's memory properties.
     * @param max_allocation_bytes `VkPhysicalDeviceMaintenance3Properties::maxMemoryAllocationSize`; 0 means the
     *                            answer was not read (not "this device allows nothing").
     * @param max_buffer_bytes    `VkPhysicalDeviceMaintenance4Properties::maxBufferSize`; 0 means the answer was not
     *                            read (see @ref acceptsBufferSize).
     * @param granularity         `VkPhysicalDeviceLimits::bufferImageGranularity`; 0 is read as 1.
     * @param block_sizes         The first-fill sizes per purpose (see MemoryBlockSizes).
     * @return true when the allocator is open; false when it already was, or the device is null.
     */
    [[nodiscard]] bool open(const VolkDeviceTable&                  table,
                            VkDevice                               device,
                            const VkPhysicalDeviceMemoryProperties& memory,
                            VkDeviceSize                            max_allocation_bytes,
                            VkDeviceSize                            max_buffer_bytes,
                            VkDeviceSize                            granularity,
                            MemoryBlockSizes                        block_sizes = MemoryBlockSizes{});

    /**
     * @brief Unmaps and frees every block, leaving the allocator closed (idempotent).
     *
     * @warning
     * - Every slice must have been released: the memory goes away here whatever the resources still name.
     */
    void close() noexcept;

    /** @brief Answers whether @ref open has succeeded and @ref close has not run since. */
    bool opened() const noexcept;

    /**
     * @brief Answers whether any memory type serves a host-visible, coherent allocation (no allocation, no device call).
     *
     * @details
     * - THE CHEAP FORM OF "CAN THIS DEVICE COPY TO THE HOST": it reads the memory properties the allocator already
     *   holds, so a caller that must know BEFORE it does other device work - a readback that would otherwise stop the
     *   device first - can ask here instead. `allocate` remains the authority, because it also honours the resource's
     *   own type bits: a `true` here means the device HAS such a type, not that every request will be served.
     * - False while the allocator is closed: there is no device to ask.
     *
     * @return true when a memory type carries `HOST_VISIBLE | HOST_COHERENT`.
     */
    bool supportsHostVisible() const noexcept;

    /**
     * @brief Answers whether @p slice's memory type is `HOST_VISIBLE | HOST_COHERENT`, i.e. whether @ref map can write it.
     *
     * @details
     * - THE QUESTION A `Stream` ALLOCATION ASKS (see MemoryPurpose): a type that is both device-local and host-visible
     *   (integrated, ReBAR) lets the host write the stream directly; any other host-visible type is a staging buffer for
     *   a copy; a plain device-local type is the copy's destination and cannot be mapped.
     * - A slice the allocator does not own, or one it cannot answer for, is `false`: a caller reading `true` may map,
     *   and a caller reading `false` must not.
     *
     * @param slice The slice to ask about.
     * @return true when @ref map may be handed @p slice.
     */
    bool hostVisible(const MemorySlice& slice) const noexcept;

    /**
     * @brief Answers whether one buffer of @p bytes can be CREATED here, reporting the answer when it cannot.
     *
     * @details
     * - THE CREATION CEILING, ASKED BEFORE THE DRIVER: `VUID-VkBufferCreateInfo-size-06409` requires a buffer's size
     *   to be at most `VkPhysicalDeviceMaintenance4Properties::maxBufferSize` (the spec's floor is 1 GiB), so a larger
     *   request is an invalid call, not a failed one - there is no `VkResult` at that point a host could act on.
     * - IT IS A COMMAND, NOT AN ACCESSOR: a refusal is REPORTED through the failure sink exactly like an allocation's
     *   (`vk.memory.beyond_buffer_limit`, carrying the ceiling in `limit_bytes`), because a caller's own sentence
     *   ("the stream could not be uploaded") cannot tell "shrink it" from "the device is full". The sink is called
     *   AFTER the pool's lock is released (see @ref setFailureSink).
     * - A SIZE OF ZERO IS NOT A BUFFER (`VUID-VkBufferCreateInfo-size-00912`) and is refused as `InvalidRequest`.
     * - A SUCCESS REPORTS NOTHING: no memory changed hands, so there is no episode to re-arm - the allocation that
     *   follows a successful creation reports its own `Ok`.
     *
     * @param bytes The `VkBufferCreateInfo::size` the caller intends to state.
     * @param purpose What the buffer will hold (recorded in a refusal's report; the creation ceiling does not depend on
     *                it).
     * @param refusal Receives the answer when it is not `Ok`, or null when the caller does not branch on it.
     * @return true when the size may be handed to `vkCreateBuffer`.
     */
    bool acceptsBufferSize(VkDeviceSize bytes, MemoryPurpose purpose, MemoryRefusal* refusal = nullptr) noexcept;

    /**
     * @brief Carves a range that satisfies @p requirements out of a block, creating a block when none fits.
     *
     * @details
     * - THE SEARCH, IN ORDER: a block of the memory type the purpose resolves to that has a free range the request fits
     *   in (first fit, honouring alignment and - between different kinds - `bufferImageGranularity`); otherwise a new
     *   block, which is then guaranteed to fit. A block that fits is always preferred, because creating one is a
     *   device call and reaching into one is not.
     * - A request larger than the purpose's base size gets a block sized to the request, so one huge resource does not
     *   change the policy for the next small one.
     * - THE DEVICE'S CEILING IS CHECKED FIRST (see `BeyondAllocationLimit`): a resource larger than any block this
     *   device can ever create is refused before a driver call, and the report carries the ceiling it broke. The
     *   second check in `createBlock` keeps a 64 KiB rounding from pushing an otherwise valid block past it.
     *
     * @param requirements What Vulkan said the resource needs (size, alignment, allowed type bits).
     * @param purpose      What the memory is for (decides the memory type).
     * @param tiling       Whether the resource is linear or optimally tiled (decides the granularity rule).
     * @param refusal      Receives why the answer is empty, or null when the caller does not branch on the reason.
     * @return The slice, or an invalid one (`valid()` is false).
     *
     * @note
     * - THE REASON IS ALSO SENT TO THE FAILURE SINK (see setFailureSink), which is where it becomes a diagnostic. A
     *   caller that passes @p refusal branches on it; a caller that does not still cannot lose it.
     * - THE SINK RUNS AFTER THIS CALL HAS RELEASED THE POOL'S LOCK (see setFailureSink): a refusal reaches its
     *   observer beside the allocator's state, not inside its mutex.
     */
    [[nodiscard]] MemorySlice allocate(const VkMemoryRequirements& requirements,
                                       MemoryPurpose                 purpose,
                                       MemoryTiling                  tiling,
                                       MemoryRefusal*                refusal = nullptr);

    /**
     * @brief Returns @p slice to its block, merging it with free neighbours; clears the slice (idempotent).
     *
     * @details
     * - A SLICE THAT IS ALREADY CLEAR IS NOT AN ERROR: destructors and failure paths may release unconditionally, and
     *   `valid()` is exactly the test they make. A slice naming a block this allocator does not own is ignored too -
     *   it can only come from a copy released twice, and refusing it loudly would be a new crash path in teardown.
     * - A BLOCK THAT BECOMES ENTIRELY FREE is destroyed when the pool keeps another block of the same memory type; the
     *   last one of its type stays, so the common "build, release, build" cycle does not allocate memory twice.
     *
     * @param slice The slice to release (cleared before this returns).
     */
    void release(MemorySlice& slice) noexcept;

    /**
     * @brief Gets the host address @p slice starts at, mapping its block on first use.
     *
     * @details
     * - THE WHOLE BLOCK IS MAPPED, ONCE (see the class note): a `HOST_COHERENT` mapping needs no flush, so one mapping
     *   per block serves every slice of it, and callers never see an offset - they get the address of their own bytes.
     * - A mapping that fails is answered as null and not retried on this call path: the next call tries again, because
     *   "the driver was busy" is a real answer and a permanently poisoned block would be worse.
     *
     * @param slice The slice to reach (must be memory this allocator owns, of a `HOST_VISIBLE | HOST_COHERENT` type).
     * @return The address of the slice's first byte, or null when the slice's type is not coherently host-visible or the
     *         map failed.
     */
    void* map(const MemorySlice& slice) noexcept;

    /** @brief Gets the pool's numbers (see MemoryStats); zeros once closed. */
    MemoryStats stats() const noexcept;

    /**
     * @brief Installs the one consumer of every allocation's outcome: the reporting layer (see MemoryRefusalReport).
     *
     * @details
     * - WHY THE POOL REPORTS INSTEAD OF RETURNING A REASON TO EACH CALLER. `allocate` has six call sites and five of
     *   them only need "did it work"; handing the reason back made "why" something each site had to remember to use,
     *   and they did not - a device lost during an allocation was reported as an out-of-memory, or not at all. With a
     *   sink the reason has exactly one consumer, the device, which is the only party that knows what a lost device
     *   means (see `DeviceCore::noteDeviceLost`).
     * - IT IS CALLED FOR EVERY ALLOCATION, `Ok` included: that is how the consumer re-arms an episode when the
     *   condition ends. The cost is one indirect call per allocation, and allocations are a miss-path event (a steady
     *   frame allocates nothing - see `R24`).
     * - IT IS CALLED AFTER THE POOL'S LOCK IS RELEASED: the sink is an observer that may re-enter the allocator or the
     *   device (a host diagnostic route can), so it runs beside the pool's state, never inside the pool's lock. The
     *   callback itself is copied under the lock, so replacing it later cannot race the call.
     * - The sink is borrowed and must outlive this allocator's allocations; an empty sink keeps the classification in
     *   the return value only.
     *
     * @param sink Consumer of every report, or empty to clear.
     */
    void setFailureSink(MemoryFailureSink sink);

    /**
     * @brief Delivers one captured rejection report through the currently installed sink, outside the pool's lock.
     *
     * @details
     * - Used by a caller that deferred reports across a lock it could not report under (see @ref MemoryFailureBatch).
     *   The sink is copied under the pool's lock and invoked after releasing it, exactly like a live report.
     *
     * @param report The captured report.
     */
    void deliverFailure(const MemoryRefusalReport& report) const noexcept;

    /**
     * @brief Installs the seam that creates a block's memory (see MemoryBlockCreator).
     *
     * @details
     * - Empty is the production path. A test installs one to reach the failure classes this unit classifies - a lost
     *   device, an exhausted heap, a refused driver call - which a healthy machine never produces.
     * - It is read when a BLOCK is created, so it may be installed after @ref open and before the first resource.
     *
     * @param creator The block creator, or empty for `vkAllocateMemory`.
     */
    void setBlockCreator(MemoryBlockCreator creator);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

VN_BACKEND_VK_NS_END
