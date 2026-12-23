#include <vine/backend_vk/internal/ContentGeometry.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/ContentBatch.hpp>
#include <vine/backend_vk/internal/FrameAdmissions.hpp>
#include <vine/backend_vk/internal/HostBuffer.hpp>
#include <vine/backend_vk/internal/StreamKey.hpp>
#include <vine/graphics/Geometry.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

using detail::vertexFormatOf;

/**
 * @brief Which usage one buffer kind is uploaded for: a `float` buffer is read as vertex/instance data, a
 *        `std::uint32_t` buffer as indices.
 *
 * @details
 * - THE ELEMENT TYPE IS THE ONLY THING THAT DECIDES, so it is the only place it is decided. A `Buffer<float>` can never
 *   be an index stream (`Primitive::IndexSpan` is a `BufferSlice<std::uint32_t>`) and a `Buffer<std::uint32_t>` can
 *   never be a channel or an instance stream (`AttributeChannel`, `BufferSlice<float>`), so a `usage` parameter would be
 *   a second answer to a question the signature already answers (`G1` / `G4`).
 * - VULKAN DECIDES THIS AT CREATION ONLY, which is why it can never be ORed in later: one buffer is one entry, built for
 *   one usage.
 * - `TRANSFER_DST` IS CARRIED BECAUSE A STREAM IS FILLED THROUGH A COPY ON A DEVICE WHOSE STREAM MEMORY IS NOT
 *   HOST-VISIBLE (see `upload`): a usage flag costs nothing and keeps one creation site for the direct-write and the
 *   staged paths alike.
 */
template <typename T>
struct StreamUsage;

template <>
struct StreamUsage<float> {
    static constexpr VkBufferUsageFlags value = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
};

template <>
struct StreamUsage<std::uint32_t> {
    static constexpr VkBufferUsageFlags value = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
};

/**
 * @brief Where one upload's bytes went: written through the mapping (host-visible stream memory) or recorded to be
 *        copied (a device-local buffer a transfer fills).
 */
enum class UploadState : std::uint8_t
{
    Failed, ///< Nothing was created.
    Mapped, ///< The host wrote the stream directly: the bytes exist now.
    Copied, ///< A copy was recorded on the frame's command buffer: the bytes exist when that batch completed.
};

} // namespace

struct ContentGeometry::Impl {
    const VolkDeviceTable* table{ nullptr };
    /// The table `residency()` / `progress()` answer before `create` (and after `destroy`).
    VolkDeviceTable empty_table{};
    VkDevice        device{ VK_NULL_HANDLE };
    /// The device's memory pool (borrowed: the device owns it and outlives this recorder).
    MemoryAllocator* allocator{ nullptr };

    /**
     * @brief What the device does with an object a frame may still name (see ContentParkFn).
     *
     * @details
     * - EMPTY DESTROYS AT ONCE, which is correct at both ends of a session: before `initialize` nothing has been
     *   submitted, and during `shutdown` the device has already idled its queue and flushed it.
     */
    ContentParkFn park{};

    /// One entry per geometry IDENTITY (`ContentRef`: the geometry's id and the revision its shape was read at); the
    /// entry NAMES the description it was built from (a lease, see GeometryEntry / C8).
    using GeometryTable = std::unordered_map<vn::graphics::ContentRef, std::shared_ptr<GeometryEntry>>;
    GeometryTable geometries;
    /**
     * @brief THE UPLOADED BYTES: one entry per `(Buffer, revision)`, shared by every reader of them.
     *
     * @details
     * - ONE TABLE, ONE UPLOAD PATH (`G1` / `G6`). A vertex channel, a primitive's indices and an instance matrix list
     *   all read bytes somebody had to copy; this is the one place those copies live, and `ensureStream` is the one
     *   place they are made. A shape edit then uploads exactly the buffers whose identity moved, and two geometries
     *   reading one arena share one copy.
     * - THE ENTRY NAMES ITS KEY, IT DOES NOT HOLD IT (`StreamEntry`): the row holds a lease of the buffer, so the
     *   allocator CAN hand the address to a later `Buffer` - and every lookup validates the lease before serving a row
     *   (`C8`), which is what keeps a predecessor's bytes off the new object. Naming instead of holding leaves an
     *   obligation behind: nothing keeps the host's bytes alive for the table, so an entry whose buffer ended - or
     *   moved past its revision - must END (`sweepUnheldStreams`).
     * - NO ADMISSION TABLE OF ITS OWN (`G8`). A stream is built inside a geometry build, and the geometry key is
     *   already admitted by `ResidencyClaims`; a second geometry reading the same buffer in the same frame finds the
     *   key absent at worst twice, uploads identical bytes twice, and the table keeps the second (`insert_or_assign`
     *   semantics of `emplace` on a miss is enough: equal keys mean equal bytes, so nothing can disagree).
     */
    using StreamTable = std::unordered_map<StreamKey, std::shared_ptr<StreamEntry>, StreamKeyHash>;
    StreamTable streams;

    /**
     * @brief ONE DRIVER'S STREAM UPLOADS NOT YET PROVEN: the entries a copy was recorded for, and the staging buffers
     *        that copy reads (see `batchCompleted` / `batchAbandoned`).
     *
     * @details
     * - THE `ContentImages::Batch` SHAPE, for streams (`G6`): a device-local stream is filled by a copy the GPU runs,
     *   so between "recorded" and "the fence reported" its bytes are not there and no draw may rely on them. The entry
     *   lives here until its batch completes, and a failed batch discards it.
     * - THE STAGING BUFFERS GO WITH THE BATCH that recorded them: a frame and its warm-up are one driver, and another
     *   driver's command buffer never named them - so the driver that completes frees only its own.
     */
    struct StreamBatch {
        /// Pending copies keyed by the bytes' identity: a frame that reads one buffer twice finds its own copy in
        /// O(1) instead of walking every upload the batch recorded (review 55).
        std::unordered_map<StreamKey, std::shared_ptr<StreamEntry>, StreamKeyHash> pending;
        std::vector<std::pair<VkBuffer, MemorySlice>> staging;
    };
    std::unordered_map<ContentBatchId, StreamBatch> batches;
    /**
     * @brief WHO MAY BUILD a geometry: the device table two frame drivers share (F4, see `ResidencyClaims`).
     *
     * @details
     * - IT AGREES WITH @c geometries AT ALL TIMES: an entry exists there while its key is `Resident` (published), and
     *   a key leaves the table when its entry does (`releaseGeometry` forgets, `destroyAll` clears). The map stays the
     *   TRUTH - a table that names a key this map does not hold is repaired, never trusted (see `ensureGeometry`).
     * - ITS OWN LOCK, SO THE ADMISSION DOES NOT NEED THIS CACHE'S: a competitor asks before it needs the tables. The
     *   order is always cache-lock-then-table-lock (see the class note).
     */
    ResidencyClaims residency;

    /// The books (see Progress): cumulative builds and releases, plus the live totals maintained at the one place an
    /// entry enters or leaves `streams` - so `progressLocked` is O(1) rather than a walk of every uploaded buffer on
    /// every frame's `contentNumbers()` (review 55).
    std::uint64_t stream_builds_{ 0 };
    std::uint64_t stream_bytes_{ 0 };
    std::uint64_t stream_releases_{ 0 };
    std::uint32_t streams_live_{ 0 };
    std::uint64_t stream_bytes_live_{ 0 };

    void destroyBuffer(VkBuffer& buffer, MemorySlice& memory) const noexcept
    {
        detail::destroyBuffer(*table, device, *allocator, buffer, memory);
    }

    /**
     * @brief Runs @p destroy now, or parks it with the device until no submitted frame can still name the object.
     *
     * @details
     * - THE DEVICE DECIDES *WHEN*; THIS RECORDER ONLY SAYS *WHAT*. A released entry leaves the table immediately, so
     *   the residency numbers keep answering the question they are asked ("is this content resident?"), while the
     *   Vulkan objects behind it live until the device's completion watermark has passed the frame that could still
     *   read them.
     * - WITHOUT A QUEUE IT RUNS AT ONCE, which is correct at both ends of a session: before `initialize` nothing has
     *   been submitted, and during `shutdown` the device has already idled its queue and flushed it (see
     *   Device::shutdown).
     *
     * @param named   The entry whose objects @p destroy will release (the park's share probe; empty = nobody else can
     *                hold it - a frame-owned copy, say).
     * @param destroy What to run when the object may go. It keeps the entry alive, which is what the probe counts.
     */
    void releaseLater(std::weak_ptr<const void> named, std::function<void()> destroy)
    {
        if (park) {
            park(std::move(named), std::move(destroy));
            return;
        }
        destroy();
    }

    /**
     * @brief Records the copy of a staging buffer into a stream buffer (see @ref upload): two buffer barriers around
     *        one `vkCmdCopyBuffer`, the copy written by the transfer stage and read from the vertex-input stage.
     *
     * @param staging  The host-visible source.
     * @param target   The device-local destination.
     * @param bytes    How many bytes the copy moves.
     * @param commands The frame's command buffer (recording, outside any rendering instance).
     * @param tally    Receives the barriers this records, or null.
     */
    void recordCopy(const VkBuffer staging, const VkBuffer target, const VkDeviceSize bytes, const VkCommandBuffer commands, BarrierTally* tally) const noexcept
    {
        const BufferState no_access{ VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0 };
        recordBufferBarrier(*table, commands, bufferBarrierBetween(target, 0U, VK_WHOLE_SIZE, no_access, bufferWriteAfterTransfer()), tally);
        VkBufferCopy region{};
        region.srcOffset = 0U;
        region.dstOffset = 0U;
        region.size      = bytes;
        table->vkCmdCopyBuffer(commands, staging, target, 1U, &region);
        recordBufferBarrier(*table, commands, bufferBarrierBetween(target, 0U, VK_WHOLE_SIZE, bufferWriteAfterTransfer(), bufferVertexInputRead()), tally);
    }

    /**
     * @brief Creates a stream's buffer and fills it: through `map()` when the stream's memory type is host-visible
     *        (integrated / ReBAR), otherwise through a host-visible staging buffer and a copy RECORDED on @p commands.
     *
     * @details
     * - THE MEMORY IS `MemoryPurpose::Stream` (DEVICE_LOCAL, host-writable where the device offers one type that is
     *   both): on a discrete GPU a host-visible stream is system memory the vertex fetch crosses PCIe for on every draw
     *   (`T67`). The direct write is tried first because on an integrated device the mapped type IS the device-local
     *   one, so no copy is owed at all.
     * - PREPARED, THEN RECORDED (the `ContentImages` rule): every allocation happens before the first command, so a
     *   refusal destroys only objects no command buffer names yet.
     * - THE STAGING BUFFER BECOMES THE BATCH'S HERE: only the driver recording @p commands will name it, so
     *   `batchCompleted` destroys it and `batchAbandoned` parks it.
     *
     * @param bytes    Bytes to upload (must be non-empty).
     * @param usage    Buffer usage flags (carries TRANSFER_DST for the copy path).
     * @param commands The frame's command buffer the copy is recorded on; null refuses the copy path.
     * @param batch    The driver recording the copy (see ContentBatchId).
     * @param tally    Receives the barriers the copy recorded, or null.
     * @param buffer   Receives the stream buffer.
     * @param memory   Receives the pool range it is bound into.
     * @return Whether the bytes were written directly, copied, or not placed.
     */
    [[nodiscard]] UploadState upload(std::span<const std::byte> bytes,
                                     const VkBufferUsageFlags  usage,
                                     const VkCommandBuffer     commands,
                                     const ContentBatchId      batch,
                                     BarrierTally*           tally,
                                     VkBuffer&                 buffer,
                                     MemorySlice&              memory)
    {
        if (bytes.empty()) {
            return UploadState::Failed;
        }
        if (!detail::createBuffer(*table, device, *allocator, static_cast<VkDeviceSize>(bytes.size()), usage, MemoryPurpose::Stream, buffer, memory)) {
            return UploadState::Failed;
        }
        // A HOST-WRITABLE STREAM IS THE WHOLE UPLOAD: the mapping IS the device-local memory on an integrated or ReBAR
        // device, and the pool's mapping is persistent (coherent memory needs no flush).
        if (void* const mapped = allocator->map(memory); mapped != nullptr) {
            std::memcpy(mapped, bytes.data(), bytes.size());
            return UploadState::Mapped;
        }
        // A PLAIN DEVICE-LOCAL STREAM CANNOT BE MAPPED: its bytes come from a staging buffer, copied by the frame's own
        // command buffer at its head (a copy may not be recorded inside a rendering instance).
        if (commands == VK_NULL_HANDLE) {
            destroyBuffer(buffer, memory);
            return UploadState::Failed;
        }
        VkBuffer    staging_buffer = VK_NULL_HANDLE;
        MemorySlice staging_memory{};
        if (!detail::createHostBuffer(*table, device, *allocator, static_cast<VkDeviceSize>(bytes.size()), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging_buffer, staging_memory)) {
            destroyBuffer(buffer, memory);
            return UploadState::Failed;
        }
        void* const mapped = allocator->map(staging_memory);
        if (mapped == nullptr) {
            destroyBuffer(staging_buffer, staging_memory);
            destroyBuffer(buffer, memory);
            return UploadState::Failed;
        }
        std::memcpy(mapped, bytes.data(), bytes.size());
        recordCopy(staging_buffer, buffer, static_cast<VkDeviceSize>(bytes.size()), commands, tally);
        batches[batch].staging.emplace_back(staging_buffer, staging_memory);
        return UploadState::Copied;
    }

    /**
     * @brief Gets the upload of @p source's bytes at its current revision, copying the WHOLE buffer in on a miss.
     *
     * @details
     * - ONE UPLOAD PER `(source, revision)`, SHARED BY EVERY READER (`T74`): the key is the buffer's identity (see
     *   `StreamKey`), so two channels slicing one arena, two geometries reading one buffer, or a buffer read again at
     *   the same revision all alias ONE `VkBuffer`. A shape edit therefore uploads exactly the buffers whose identity
     *   moved, and it is returned to every caller that asks for the same bytes.
     * - ONE OBSERVATION, MADE HERE: the revision is read BEFORE the bytes (`Buffer`'s publish rule), and this function
     *   is the only writer of a `StreamEntry` (C1) - the bytes are immutable for the key's life.
     * - AN EMPTY BUFFER NAMES NOTHING and answers null without creating an entry: whether "no bytes yet" is a hole (a
     *   channel segment the host has not filled) or a refusal (an instance list with no transforms) is the READER's
     *   decision, and it is the only one that can state it.
     * - A REFUSED UPLOAD IS REMEMBERED (@c StreamEntry::failed) at the revision it failed at, so a broken upload costs
     *   one allocation attempt, one copy and one report - not one per frame (`G11`, review 19 `Z13`). A new revision is
     *   new bytes and therefore a new key: it retries.
     *
     * @param source   The buffer whose bytes are read (its lease is captured when an entry is created).
     * @param commands The frame's command buffer a non-mappable stream is copied on (see `upload`).
     * @param batch    The driver recording the uploads (see ContentBatchId).
     * @param tally    Receives the barriers the copy recorded, or null.
     * @return The shared upload, or null when there are no bytes or the bytes could not be uploaded.
     */
    template <typename T>
    [[nodiscard]] std::shared_ptr<const StreamEntry> ensureStream(const vn::sptr<const vn::Buffer<T>>& source,
                                                                  const VkCommandBuffer                 commands,
                                                                  const ContentBatchId                  batch,
                                                                  BarrierTally*                       tally)
    {
        if (source == nullptr) {
            return nullptr;
        }
        const StreamKey                  key   = streamKeyOf(source.get()); // the revision BEFORE the bytes (see Buffer)
        const std::span<const std::byte> bytes = source->bytes();
        if (bytes.empty()) {
            return nullptr;
        }
        const auto found = streams.find(key);
        if (found != streams.end()) {
            if (found->second == nullptr || found->second->sourceIsStale()) {
                // A STALE ROW: the buffer it named ended (or moved past its revision), and another object may now be
                // allocated at the same address - so the bytes leave, and every binding naming them becomes a hole,
                // before this key is filed again (see StreamEntry and withdrawStream).
                (void)withdrawStream(found);
            }
            else {
                return found->second->failed ? nullptr : found->second;
            }
        }
        // A COPY THIS BATCH ALREADY RECORDED IS ITS OWN, though it is not yet anyone else's (see batchCompleted): a
        // frame that reads one buffer twice must not copy it twice, and another driver must not see it before the
        // copy is proven.
        StreamBatch& book = batches[batch];
        if (const auto pending = book.pending.find(key); pending != book.pending.end()) {
            if (pending->second != nullptr && !pending->second->sourceIsStale()) {
                return pending->second;
            }
            // A STALE PENDING COPY UNDER THIS KEY: retire it before filing the new copy under the same key, so the
            // old entry's buffer is parked rather than dropped with the map node.
            const std::shared_ptr<StreamEntry> stale = pending->second;
            book.pending.erase(pending);
            discardPending(stale);
        }
        // THE ENTRY IS PUBLISHED EVEN WHEN THE UPLOAD FAILS: remembering the refusal is what makes the next frame pay
        // nothing, and `failed` is what keeps it from being handed to a reader.
        auto              entry  = std::make_shared<StreamEntry>();
        entry->source            = vn::wptr<const vn::Buffer<T>>(source);
        entry->source_address    = source.get();
        entry->revision          = key.revision;
        const UploadState state  = upload(bytes, StreamUsage<T>::value, commands, batch, tally, entry->buffer, entry->memory);
        if (state == UploadState::Failed) {
            entry->failed = true;
            streams.emplace(key, std::move(entry));
            return nullptr;
        }
        entry->bytes = static_cast<std::uint64_t>(bytes.size());
        ++stream_builds_;
        stream_bytes_ += entry->bytes;
        // PENDING IN THIS BATCH UNTIL ITS FENCE WAS WAITED (see batchCompleted / batchAbandoned): ONE publication rule
        // for a host-written stream and a copied one alike (`G6`) - a frame whose submission failed publishes nothing,
        // and the next frame uploads again. A mapped stream adds no staging buffer to the batch, only this entry.
        const std::shared_ptr<StreamEntry> recorded = entry;
        book.pending.emplace(key, std::move(entry));
        return recorded;
    }

    /**
     * @brief Ends ONE uploaded stream: the table's entry leaves now, its VkBuffer follows when the device says it may.
     *
     * @details
     * - EVERY TRIGGER, ONE BODY: a host's announcement (`releaseStreams`), a stale lookup (`ensureStream`) and the
     *   staleness sweep (`sweepUnheldStreams`) all say "this entry is not ours to keep", so all run this - a second
     *   withdrawal body would be a second answer to when an entry ends.
     * - EVERY BINDING TO IT BECOMES A HOLE FIRST: a geometry still naming `doomed` would keep the parked VkBuffer alive
     *   forever (the park waits on every share), and a geometry nobody draws again would never re-resolve it. The
     *   binding is replaced copy-on-write (see `clearBindings`), because another frame may still be recording from the
     *   entry it resolved.
     * - THE PARK STILL NAMES THE ENTRY. A frame that resolved a geometry binds this `StreamEntry` through it, and a
     *   submitted command buffer may still read the VkBuffer; the parked act's own share is what the park's
     *   `use_count` probe counts, so the entry has to travel with it.
     *
     * @param entry The table iterator for the entry this withdraws (erased by this call).
     * @return true when a live stream was withdrawn; false when the entry held no uploaded buffer.
     */
    bool withdrawStream(StreamTable::iterator entry)
    {
        const std::shared_ptr<StreamEntry> doomed = entry->second;
        if (doomed == nullptr) {
            streams.erase(entry);
            return false;
        }
        clearBindings([&doomed](const std::shared_ptr<const StreamEntry>& named) { return named == doomed; });
        return eraseStream(entry);
    }

    /**
     * @brief Removes one stream entry whose bindings have ALREADY been cleared, updates the books and parks its buffer.
     *
     * @details
     * - THE SECOND HALF OF `withdrawStream`, split out so the bulk paths (`dropUploads` and `sweepUnheldStreams`, review
     *   56) clear every affected binding in ONE pass over the geometries and then erase each entry without rescanning
     *   every geometry per stream.
     *
     * @param entry The table iterator for the entry to erase (its readers were re-pointed by the caller).
     * @return true when a live stream buffer was withdrawn.
     */
    bool eraseStream(StreamTable::iterator entry)
    {
        const std::shared_ptr<StreamEntry> doomed = std::move(entry->second);
        streams.erase(entry);
        if (doomed == nullptr || doomed->buffer == VK_NULL_HANDLE) {
            return false;
        }
        ++stream_releases_;
        if (streams_live_ > 0U) {
            --streams_live_;
        }
        stream_bytes_live_ = doomed->bytes <= stream_bytes_live_ ? stream_bytes_live_ - doomed->bytes : 0U;
        const std::weak_ptr<const void> named = doomed;
        releaseLater(named, [target = this, entry = std::move(doomed)]() { target->destroyBuffer(entry->buffer, entry->memory); });
        return true;
    }

    /**
     * @brief Retires one PENDING stream entry that will not enter the table: its bindings become holes and its buffer
     *        is parked (fence waited or not - a failed submit may still have run part of the command buffer).
     *
     * @details
     * - THE BINDINGS GO FIRST (`clearBindings`): the geometry entry that named this pending entry must re-resolve it on
     *   the next frame, or a draw would name a buffer this call is retiring. A copy-on-write replacement, like
     *   `withdrawStream`, because another frame may still be recording from the entry it resolved.
     * - NOT A RELEASE ANNOUNCEMENT, so `stream_releases_` does not move: the host released nothing, the copy never
     *   became resident.
     *
     * @param doomed The pending entry (null is ignored).
     */
    void discardPending(const std::shared_ptr<StreamEntry>& doomed)
    {
        if (doomed == nullptr) {
            return;
        }
        clearBindings([&doomed](const std::shared_ptr<const StreamEntry>& named) { return named == doomed; });
        parkDiscarded(doomed);
    }

    /**
     * @brief Parks one pending entry whose bindings were ALREADY cleared (the bulk release path, review 57).
     *
     * @param doomed The pending entry (null or bufferless entries are ignored).
     */
    void parkDiscarded(const std::shared_ptr<StreamEntry>& doomed)
    {
        if (doomed == nullptr || doomed->buffer == VK_NULL_HANDLE) {
            return;
        }
        const std::weak_ptr<const void> named = doomed;
        releaseLater(named, [target = this, entry = doomed]() { target->destroyBuffer(entry->buffer, entry->memory); });
    }

    /**
     * @brief Marks one driver's stream-upload batch COMPLETE: the copies its command buffer recorded are provable now.
     *
     * @details
     * - THE SAME PUBLICATION RULE AS `ContentImages::batchCompleted` (`G6`): a copied stream enters the table HERE, not
     *   when the copy was recorded. An entry whose buffer ended or moved past its revision is discarded instead; a key
     *   that already has a live row (a competitor's copy, or a host-written one - equal keys are equal bytes) keeps it
     *   and this copy is retired.
     * - THE STAGING BUFFERS MAY GO NOW: only THIS driver's command buffer named them and its fence has been waited.
     *
     * @param batch The driver whose submission completed (see ContentBatchId).
     */
    void batchCompleted(const ContentBatchId batch) noexcept
    {
        const auto found = batches.find(batch);
        if (found == batches.end()) {
            return;
        }
        StreamBatch& book = found->second;
        for (auto& [key, entry] : book.pending) {
            if (entry == nullptr) {
                continue;
            }
            if (entry->sourceIsStale()) {
                discardPending(entry);
                continue;
            }
            const auto existing = streams.find(key);
            if (existing != streams.end()) {
                if (existing->second != nullptr && !existing->second->failed && !existing->second->sourceIsStale()) {
                    discardPending(entry); // a live row with these bytes is there already
                    continue;
                }
                (void)withdrawStream(existing); // a stale or failed row: this copy replaces it
            }
            const std::shared_ptr<StreamEntry> published = entry;
            streams.emplace(key, published);
            ++streams_live_;
            stream_bytes_live_ += published->bytes;
        }
        book.pending.clear();
        for (auto& [buffer, memory] : book.staging) {
            destroyBuffer(buffer, memory);
        }
        book.staging.clear();
        batches.erase(found);
    }

    /**
     * @brief Marks one driver's stream-upload batch ABANDONED: nothing its command buffer copied is published.
     *
     * @details
     * - THE PENDING ENTRIES ARE DISCARDED (bindings become holes, buffers parked) so the next frame uploads again: a
     *   frame that never reached the queue left its device-local streams unwritten (`T66`'s rule, for streams).
     * - THE STAGING IS PARKED, NOT DESTROYED: a submit that failed may still have executed part of the command buffer.
     *
     * @param batch The driver whose submission did not complete (see ContentBatchId).
     */
    void batchAbandoned(const ContentBatchId batch) noexcept
    {
        const auto found = batches.find(batch);
        if (found == batches.end()) {
            return;
        }
        StreamBatch& book = found->second;
        for (auto& [key, entry] : book.pending) {
            (void)key;
            discardPending(entry);
        }
        book.pending.clear();
        for (auto& [buffer, memory] : book.staging) {
            releaseLater(std::weak_ptr<const void>{}, [target = this, buffer, memory]() mutable { target->destroyBuffer(buffer, memory); });
        }
        book.staging.clear();
        batches.erase(found);
    }

    /**
     * @brief Whether @p batch has a stream copy recorded and not proven yet.
     *
     * @param batch The driver to ask about (see ContentBatchId).
     * @return true when a pending copy or its staging buffer is alive in this batch.
     */
    bool hasPendingUploads(const ContentBatchId batch) const noexcept
    {
        const auto found = batches.find(batch);
        return found != batches.end() && (!found->second.pending.empty() || !found->second.staging.empty());
    }

    /**
     * @brief Re-points at a hole every binding whose upload @p stale accepts, by PUBLISHING a replacement entry.
     *
     * @details
     * - COPY-ON-WRITE, NEVER IN PLACE (see `GeometryEntry`): a frame of another driver records from the entry it resolved
     *   at its head, so a binding changes only by publishing a new entry and letting the old one live until every frame
     *   that named it has ended.
     * - ONE BODY FOR BOTH CALLERS (`G6`): a host's announcement clears the bindings of ONE buffer (`dropUploads`), and
     *   the frame-end sweep clears the bindings of an upload whose bytes can no longer be asked for
     *   (`sweepUnheldStreams`). Both say "this upload is nobody's to read any more", so both run this.
     * - A CLEARED BINDING IS A HOLE, and `bindingsCurrent` is false for it, so the next frame that needs the bytes
     *   resolves - and uploads - them again (see `republish`).
     *
     * @param stale Answers whether one binding's upload is one of those leaving.
     */
    template <typename Stale>
    void clearBindings(Stale&& stale)
    {
        for (auto& [description, entry] : geometries) {
            (void)description;
            const auto names = [&stale](const auto& binding) { return binding.upload != nullptr && stale(binding.upload); };
            const bool binds =
                std::any_of(entry->streams.begin(), entry->streams.end(), names) || std::any_of(entry->indices.begin(), entry->indices.end(), names);
            if (!binds) {
                continue;
            }
            auto replacement = std::make_shared<GeometryEntry>(*entry);
            for (ChannelBinding& binding : replacement->streams) {
                if (names(binding)) {
                    binding = ChannelBinding{}; // a hole: the next frame that needs it uploads once (see fillStreams)
                }
            }
            for (IndexBinding& binding : replacement->indices) {
                if (names(binding)) {
                    binding = IndexBinding{}; // the same hole, on the index side
                }
            }
            entry = std::move(replacement);
        }
    }

    /**
     * @brief Ends every uploaded stream whose bytes cannot be asked for any more, and clears the bindings that name it.
     *
     * @details
     * - ONE QUESTION, ASKED OF THE BYTES (`G1`): `StreamEntry::sourceIsStale` - the buffer ended, or it moved past this
     *   entry's revision. A binding that still names such an entry can only read the PREVIOUS revision, and every lookup
     *   refuses it too (`bindingsCurrent` re-resolves it on the next draw), so it is not a reader of these bytes: the
     *   sweep clears it copy-on-write and ends the entry in the SAME frame end. That is what makes a host that edits a
     *   buffer and never draws the geometry again leave no VkBuffer behind.
     * - A REFCOUNT IS NOT A LIVENESS ANSWER (review 43 `F1`): the entry holds a LEASE of the buffer (`StreamEntry`), not
     *   a share, so the host dropping its own bytes is visible here. What the entry's share count still answers is "does
     *   a FRAME name this entry" - and withdrawing parks the VkBuffer behind exactly that share (`withdrawStream`), so
     *   the frame that resolved these bytes keeps them until its watermark passes.
     * - WHY THE CACHE MUST ASK AT ALL: without this sweep an entry would keep a VkBuffer for the session's life once
     *   the host was done with the bytes. The announcement (`releaseContent(Buffer)`, `releaseContent(Geometry)`)
     *   ends an entry at once and remains how a host that KEEPS the buffer says "not resident"; this is the arm for
     *   the host that dropped it or moved it on - the shape of a host that rebuilds one every frame, and has no verb to
     *   announce.
     * - WHERE: a frame's end, once, AFTER the geometry sweep (`ContentCaches::endFrame`): withdrawing a geometry entry
     *   drops its bindings, which is what lets an upload whose only reader left be collected in the same frame end.
     * - WHAT IT DOES NOT COVER: this backend's OTHER tables, each of which has its own sweep for its own key (a
     *   geometry entry holds its shape, a program entry its revision, an image entry its texture).
     */
    void sweepUnheldStreams()
    {
        // COLLECT FIRST, CLEAR BINDINGS ONCE (review 56): withdrawing one stream at a time walked every geometry per
        // stale upload, so a frame end that collected many deleted buffers was quadratic. One pass clears every reader
        // of every stale entry; the second pass erases and parks them.
        std::vector<StreamTable::iterator> stale;
        for (auto entry = streams.begin(); entry != streams.end(); ++entry) {
            if (entry->second != nullptr && entry->second->sourceIsStale()) {
                stale.push_back(entry);
            }
        }
        if (stale.empty()) {
            return;
        }
        std::unordered_set<const StreamEntry*> doomed;
        doomed.reserve(stale.size());
        for (const StreamTable::iterator entry : stale) {
            (void)doomed.insert(entry->second.get());
        }
        clearBindings([&doomed](const std::shared_ptr<const StreamEntry>& named) {
            return doomed.find(named.get()) != doomed.end();
        });
        for (const StreamTable::iterator entry : stale) {
            (void)eraseStream(entry);
        }
    }

    /**
     * @brief Drops every upload of @p buffer: the entries leave now and every reader is re-pointed at a hole.
     *
     * @details
     * - THE READERS FIRST, THE TABLE SECOND - AND THAT ORDER IS THE LIFETIME RULE (see `GeometryEntry`): a frame of
     *   another driver records from the entry it resolved at its head, so an entry that binds these bytes is REPLACED -
     *   the old object keeps the uploads it named alive through that frame - and only then may the table forget them.
     * - EVERY REVISION GOES: an announcement names the OBJECT, not one version of it, so a refused or superseded
     *   entry for the same buffer leaves too (which is also what lets the next frame try the bytes again).
     * - THE CALLER OWNS THE LOCK and decides what else the announcement means; both `releaseContent(Buffer)` and
     *   `releaseContent(Geometry)` reach this, because in both cases the host named BYTES.
     *
     * @param buffer The buffer's identity (see `StreamKey`).
     * @return Uploaded streams dropped (0 when no upload read it - already released).
     */
    std::size_t dropUploads(const void* buffer)
    {
        const void*        listed[1]{ buffer };
        const std::span<const void*> buffers{ listed, 1U };
        return dropUploads(buffers);
    }

    /**
     * @brief Drops every upload of any buffer in @p buffers: readers are cleared in one pass, then the entries are
     *        erased and their buffers parked.
     *
     * @details
     * - ONE PASS PER TABLE, NOT ONE PER BUFFER (review 56): a geometry release names every channel, primitive index
     *   and primitive instance buffer of its shape, so clearing and erasing once per buffer walked every geometry and
     *   stream once per shape buffer.
     * - THE PENDING COPIES ARE THIS TABLE'S TOO (review 57): a release announced while a frame has recorded an upload
     *   but not yet proven it cancels that copy as well. Leaving it in the batch would let the next `batchCompleted`
     *   publish the bytes the host just released - the next frame would find them resident again.
     *
     * @param buffers Buffer addresses to drop (null entries are ignored).
     * @return Uploaded streams dropped (resident rows and pending copies).
     */
    std::size_t dropUploads(const std::span<const void*> buffers)
    {
        if (buffers.empty()) {
            return 0;
        }
        const auto listed = [buffers](const void* address) {
            return address != nullptr && std::find(buffers.begin(), buffers.end(), address) != buffers.end();
        };
        clearBindings([&listed](const std::shared_ptr<const StreamEntry>& upload) { return listed(upload->sourceAddress()); });
        std::size_t dropped = 0;
        for (auto it = streams.begin(); it != streams.end();) {
            auto next = it;
            ++next;
            if (it->second != nullptr && listed(it->second->sourceAddress()) && eraseStream(it)) {
                ++dropped;
            }
            it = next;
        }
        for (auto& [batch, book] : batches) {
            (void)batch;
            for (auto pending = book.pending.begin(); pending != book.pending.end();) {
                const std::shared_ptr<StreamEntry>& entry = pending->second;
                if (entry == nullptr || !listed(entry->sourceAddress())) {
                    ++pending;
                    continue;
                }
                const std::shared_ptr<StreamEntry> doomed = std::move(pending->second);
                pending                                   = book.pending.erase(pending);
                if (doomed->buffer != VK_NULL_HANDLE) {
                    ++stream_releases_;
                    ++dropped;
                }
                parkDiscarded(doomed);
            }
        }
        return dropped;
    }

    /**
     * @brief Resolves an INSTANCE stream: the per-instance model matrices a command reads at locations 12-15.
     *
     * @details
     * - IT IS ONE MORE READER OF UPLOADED BYTES (`StreamEntry`), not a second mechanism (`G1` / `G6`): its key is
     *   already `(buffer, revision)`, its bytes are already the WHOLE buffer, and `first_instance` / `instance_count`
     *   are DRAW arguments - so one upload serves every draw that reads the buffer. The table it used to have stated the
     *   same rule a second time, and `T74` is the report that the other two readers needed exactly that rule.
     * - AN EMPTY TRANSFORM LIST IS A REFUSAL, NOT A HOLE: a command that says "draw instanced" and carries no matrix
     *   cannot be drawn, while an empty CHANNEL is a segment the host has not filled yet (see `fillStreams`).
     * - A REFUSED UPLOAD IS REMEMBERED BY `ensureStream` at the revision it failed at (`G11`, review 19 `Z13`), so a
     *   broken stream costs one allocation attempt and one report per revision rather than one per frame.
     *
     * @param transforms The instance segment the command reads (its buffer is not null: only an instanced command
     *                   reaches this, see `ContentPlanner::planCommand`).
     * @param commands   The frame's command buffer the copy is recorded on (see @ref upload).
     * @param batch      The driver recording the uploads (see ContentBatchId).
     * @param tally      Receives the barriers the copy recorded, or null.
     * @param why        Receives the reason when the bytes could not be uploaded.
     * @return The shared upload, or null when it could not be built.
     */
    [[nodiscard]] std::shared_ptr<const StreamEntry> resolveInstanceStream(const vn::BufferSlice<float>& transforms,
                                                                           const VkCommandBuffer         commands,
                                                                           const ContentBatchId          batch,
                                                                           BarrierTally*               tally,
                                                                           vn::String&                   why)
    {
        if (transforms.values == nullptr || transforms.values->empty()) {
            why = vn::String(u8"vk: an instance stream carries no transforms");
            return nullptr;
        }
        const std::shared_ptr<const StreamEntry> upload = ensureStream(transforms.values, commands, batch, tally);
        if (upload == nullptr) {
            why = vn::String(u8"vk: an instance stream could not be uploaded");
        }
        return upload;
    }

    /**
     * @brief Withdraws ONE geometry entry: the table's share leaves now, and the uploads it named are the stream
     *        sweep's business.
     *
     * @details
     * - TWO TRIGGERS, ONE BODY: the host's announcement (`ContentGeometry::releaseGeometry`) and the frame-end sweep
     *   that ends an entry whose SHAPE nobody but this cache names (`sweepUnheldGeometries`) - the division
     *   `withdrawStream` states for the same reason, because a second withdrawal body would be a second answer to when
     *   an entry ends.
     * - THE CLAIM IS FORGOTTEN FIRST, so after the withdrawal the table agrees with this cache (F4): a claim still in
     *   flight over the key becomes STALE and cannot resurrect what nobody names any more (see
     *   `ResidencyClaims::forget`), and the next frame finds `Absent` instead of a key this map does not hold.
     * - NOTHING IS PARKED, BECAUSE THIS ENTRY OWNS NO VULKAN OBJECT (`GeometryEntry`): it holds shares of uploads that
     *   live in their own table, so a frame that resolved it keeps exactly what it resolved, and the bytes leave only
     *   when the stream sweep finds them unheld - which can be this same frame end.
     *
     * @param entry The table iterator for the entry this withdraws (erased by this call).
     */
    void withdrawGeometry(GeometryTable::iterator entry)
    {
        (void)residency.forget(entry->first);
        geometries.erase(entry);
    }

    /**
     * @brief Ends every geometry entry whose SHAPE this cache is the last holder of.
     *
     * @details
     * - WHAT SAYS "NOBODY CAN ASK FOR THESE BYTES AGAIN": the description's own lease. A geometry holds the value for
     *   the revision it is ON (`Geometry::description()` caches exactly one), a frame that is still recording holds
     *   whatever its commands were built with, and a collection memo or a host-held command list holds whatever it may
     *   draw again - so when the value ends, nothing can ever name its key again. The row does NOT hold the value (see
     *   `GeometryEntry`), which is what makes the end observable at all.
     * - WHY THE TABLE HAS TO ASK. A SHAPE REVISION IS A NEW IDENTITY (`Geometry::bumpRevision` -> a new description),
     *   and `releaseContent(Geometry)` can only name the CURRENT one - the superseded description is unreachable from
     *   the host, so without this sweep every regeneration keeps one entry's streams for the session's life. The in-tree
     *   host that does this is `FpsOverlay::writePattern` (a fresh positions buffer plus `bumpRevision()` per published
     *   rate).
     * - WHAT IT DOES NOT COVER: culling or hiding. Those do not move the revision, so the geometry still holds its
     *   description and the entry stays - which is F27 / F28's promise (becoming visible again retransmits nothing).
     * - WHERE: a frame's end, once, BEFORE the stream sweep (`ContentCaches::endFrame`): dropping this entry drops its
     *   bindings, which is what lets an upload whose only reader left be collected in the same frame end. The cost is
     *   O(#resident entries) - one lease read per entry, never a walk over content rows (the criterion `I4` states).
     *
     * @return How many entries were withdrawn.
     */
    std::uint32_t sweepUnheldGeometries()
    {
        std::uint32_t withdrawn = 0;
        for (auto entry = geometries.begin(); entry != geometries.end();) {
            auto next = entry;
            ++next;
            // THE LEASE IS THE WHOLE PROBE (see the note above): every table row is built by `make_shared`, so the
            // cache's share is never null.
            if (entry->second->source.expired()) {
                withdrawGeometry(entry);
                ++withdrawn;
            }
            entry = next;
        }
        return withdrawn;
    }

    /// The stream uploads are made inside a geometry fill, and every one of them needs the same three things: the
    /// frame's command buffer (a device-local stream is copied on it), the driver's batch and the recording tally.
    struct StreamRecord {
        VkCommandBuffer commands{ VK_NULL_HANDLE }; ///< The frame's command buffer (see `upload`).
        ContentBatchId  batch{ 0 };                 ///< The driver's upload batch (see `ContentBatchId`).
        BarrierTally* tally{ nullptr };           ///< Receives the barriers the copies recorded, or null.
    };

    /**
     * @brief Gets (or uploads) one geometry revision's streams, ASKING THE RESIDENCY TABLE WHO MAY BUILD IT (F4).
     *
     * @details
     * - THREE ANSWERS, THREE FILLS (see `ResidencyClaims::admit`). `Use` returns the resident entry. `Build` fills the
     *   cache's entry and keeps the claim for the frame to publish. `Copy` fills a DETACHED entry the caller's frame
     *   owns and throws away - another driver is building this key, and waiting is the one shape in which two drivers
     *   can deadlock each other (`P2`).
     * - A REPEAT CALL PAYS NOTHING when every stream is resident, and repairs the HOLES a host release left: a
     *   release drops the buffer of the streams it named while the entry - and its other streams - stay, so the
     *   next frame uploads exactly what left (`RenderDevice::releaseContent(Buffer)`).
     * - A REFUSED BUILD IS REMEMBERED: an entry that could not be uploaded answers null from then on, so a broken
     *   geometry is reported once instead of failing the same way every frame. Its claim is NOT published - `Resident`
     *   has to mean "usable" - so the key returns to `Absent` and the next frame may claim it again (it then finds the
     *   remembered refusal and answers null without uploading).
     * - THE FRAME ASKS ONCE per description: `admissions` answers every later command of the same frame, so a frame with
     *   a thousand draws of one geometry costs one admission, not a thousand.
     *
     * @param description The geometry's shape as a value (the entry only NAMES it: see `GeometryEntry`).
     * @param admissions  This frame's admissions (see `FrameAdmissions`).
     * @param why         Receives the first failure's reason.
     * @return The entry this frame names (the cache's, or this frame's temporary copy), or null when a stream could not
     *         be uploaded.
     */
    [[nodiscard]] GeometryEntry* ensureGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description,
                                                FrameAdmissions&                                         admissions,
                                                const StreamRecord&                                      record,
                                                vn::String&                                              why)
    {
        // ONE IDENTITY FOR THE WHOLE CALL (`ref()`): the frame's memo, the residency table and this cache's table are
        // asked the same key, so no two of them can disagree about which value is being resolved (`G1`).
        const vn::graphics::ContentRef ref = description->ref();
        if (GeometryEntry* const known = admissions.entryOf(ref)) {
            return known;
        }

        ResidencyClaims::Decision decision = residency.admit(ref, admissions.session());
        if (decision.kind == ResidencyClaims::Decision::Kind::Use) {
            const auto found = geometries.find(ref);
            if (found != geometries.end() && !found->second->failed) {
                // THE KEY IS THE IDENTITY (`C8`), so a hit needs no identity comparison: the row found under this ref is
                // this value's row, whatever address the value that built it lived at. The lease is re-stated for the
                // live value, so the frame-end sweep does not end a row this frame just used when a host re-described
                // one identity (a revision set back).
                found->second->source = description;
                // A RESIDENT ENTRY IS DRAWN AS IT STANDS, unless it is not this description's row: a binding that
                // stopped naming the upload of the bytes it reads (a byte edit, an announced release, a segment that
                // filled), or a SHAPE the row was not built for. One comparison per binding, nothing allocated, so a
                // steady frame pays nothing here (see `bindingsCurrent`).
                if (!bindingsCurrent(*found->second, description) && republish(found->second, description, record, why) == nullptr) {
                    // The failed republish left a failed cache row; the residency key must not remain Resident over it
                    // (review 57), or no later frame could not re-admit the key and observe the remembered refusal.
                    (void)residency.forget(ref);
                    return nullptr;
                }
                admissions.noteUsed(ref, *found->second);
                admissions.borrow(found->second);
                return found->second.get();
            }
            // THE TABLE AND THE TABLES DISAGREE: a key the table called usable that this cache does not hold cannot be
            // used, and refusing the draw would charge the host for a bookkeeping slip. The cache is the truth, so
            // the key is forgotten and asked again - one turn, which answers Build and builds it.
            (void)residency.forget(ref);
            return ensureGeometry(description, admissions, record, why);
        }

        if (decision.kind == ResidencyClaims::Decision::Kind::Build) {
            auto found = geometries.find(ref);
            if (found != geometries.end() && found->second->failed) {
                // THE REFUSAL WAS REPORTED WHEN IT HAPPENED: the claim is left to `decision`, whose destructor returns
                // the key to Absent, so the answer is "broken" without pretending the key is resident.
                return nullptr;
            }
            // THE ENTRY IS A SHARED OBJECT FROM THE MOMENT IT IS PUBLISHABLE (see borrow): a frame that resolves it
            // keeps it alive while a host may already be releasing it. The empty placeholder is filed for this key
            // BEFORE the fill so `republish` can replace it; the replacement is the one that carries the shape.
            if (found == geometries.end()) {
                found = geometries.emplace(ref, std::make_shared<GeometryEntry>()).first;
            }
            std::shared_ptr<GeometryEntry>& slot = found->second;
            // THE FILL IS THE CLAIM'S. A failure here leaves `decision` owning the ticket, so the key returns to
            // Absent at once - the next frame may try again instead of finding it Uploading forever (`P1`, `R4`).
            if (republish(slot, description, record, why) == nullptr) {
                return nullptr;
            }
            admissions.noteUsed(ref, *slot);
            admissions.borrow(slot);
            admissions.noteClaim(std::move(decision.claim));
            return slot.get();
        }

        // COPY: another driver is building this key, so this frame gets its own bindings and keeps none of them (see
        // the class note and `FrameAdmissions`). The copy is NOT inserted into the tables: a second entry under one key
        // would be a second thing every later frame could find. ITS UPLOADS ARE THE TABLE'S, though (see `ensureStream`),
        // so a copy that fills a missing upload hands every later reader the same bytes.
        GeometryEntry copy = shapedFor(description);
        if (!fillStreams(copy, description, record, why)) {
            return nullptr; // the copy dies with this call: no table row remembers a frame-owned refusal
        }
        return admissions.noteCopy(ref, std::move(copy));
    }

    /**
     * @brief Whether @p entry answers for @p description as it stands: false means the row must be re-resolved.
     *
     * @details
     * - ONE QUESTION, ASKED OF THE KEY AND THE LEASE: every binding must name a LIVE upload of the bytes the description
     *   reads now - `(source, revision)`, the identity of one uploaded copy (`StreamKey`) - and the entry's lease must
     *   still name the buffer (a recycled address with the same revision number is a different object, see
     *   `StreamEntry::sourceIsStale`). A byte edit, an announced release (the binding was left a hole) and a hole whose
     *   buffer has moved on are all "not current", and nothing else is.
     * - IT DOES NOT COMPARE THE DECLARATION OR THE SHAPE, on purpose. A ref names ONE value: a host that reports an old
     *   revision again (`Geometry::setRevision`, the hazard the SDK warns about and cannot detect) describes that
     *   identity with another value, and every table in this backend then answers with the row the ref first named.
     *   Comparing the declaration here was tried and rejected (`vk-backend.md` 2.5, `D16`): it cannot cover the VALUE
     *   half (a program's text and a buffer's contents are compared nowhere), so it would answer one contract two ways,
     *   at one live read per binding per frame. The obligation is the SDK's to make impossible, not a table's to guess.
     * - THE BOUNDS ARE THE ONE THING IT CHECKS ITSELF: a description with more channel slots than the row holds cannot
     *   be indexed by it, so the answer is "resolve", never an out-of-range read.
     *
     * @param entry       The candidate entry.
     * @param description The shape the frame names.
     * @return true when every binding names the bytes this description reads right now.
     */
    static bool bindingsCurrent(const GeometryEntry& entry, const vn::sptr<const vn::graphics::GeometryDescription>& description) noexcept
    {
        std::size_t slot = 0;
        for (const vn::graphics::GeometryChannel& channel : description->channels()) {
            if (channel.channel.empty()) {
                continue; // an empty channel has no slot (see shapedFor) and feeds nothing
            }
            if (slot >= entry.streams.size()) {
                return false; // this description cannot be indexed by the row (see the note)
            }
            const ChannelBinding& binding = entry.streams[slot++];
            if (binding.upload == nullptr || binding.upload->sourceIsStale() || binding.upload->key() != streamKeyOf(channel.channel.values.get())) {
                return false;
            }
        }
        const std::span<const vn::graphics::Primitive> primitives = description->primitives();
        if (slot != entry.streams.size() || primitives.size() != entry.indices.size()) {
            return false; // the same bounds, counted on the other side
        }
        for (std::size_t index = 0; index < primitives.size(); ++index) {
            const vn::BufferSlice<std::uint32_t>& slice   = primitives[index].indices;
            const IndexBinding&                   binding = entry.indices[index];
            if (slice.empty()) {
                if (binding.upload != nullptr) {
                    return false; // the primitive stopped naming indices: its binding is a hole now
                }
                continue;
            }
            if (binding.upload == nullptr || binding.upload->sourceIsStale() || binding.upload->key() != streamKeyOf(slice.values.get())) {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Re-resolves @p slot for @p description by PUBLISHING a replacement (see `GeometryEntry`).
     *
     * @details
     * - THE REPLACEMENT IS SHAPED FROM THE DESCRIPTION, never copied from the row it replaces (`G1`): the row's shape
     *   is the description's, and inheriting the old one is exactly what `bindingsCurrent` said is not current. It also
     *   re-states the lease for the LIVE value, so the frame-end sweep does not end a row this frame just used because
     *   the value that first built it ended.
     * - THE OLD ENTRY IS NOT MUTATED, IT IS DROPPED. A frame of another driver records from the entry it resolved at
     *   its head (`FrameAdmissions::borrow`), so replacing a binding in place would take away the share that keeps an
     *   upload alive under a command buffer that already names it. Publishing a new object leaves the old one - and
     *   every share it holds - to exactly the frames that borrowed it.
     * - NOTHING IS PARKED HERE, because a geometry entry owns no Vulkan object (see `withdrawGeometry`).
     *
     * @param slot        The table's share of the entry (replaced).
     * @param description The geometry's shape.
     * @param why         Receives the first failure's reason.
     * @return The entry this frame may use, or null when a stream could not be resolved (the slot is then a shaped,
     *         failed entry so the refusal is remembered rather than paid again).
     */
    GeometryEntry* republish(std::shared_ptr<GeometryEntry>& slot,
                             const vn::sptr<const vn::graphics::GeometryDescription>& description,
                             const StreamRecord&                                      record,
                             vn::String&                                              why)
    {
        auto replacement = std::make_shared<GeometryEntry>(shapedFor(description));
        if (!fillStreams(*replacement, description, record, why)) {
            return failGeometry(slot, description);
        }
        slot = std::move(replacement);
        return slot.get();
    }

    /**
     * @brief Builds one entry's SLOT SHAPE: a stream per non-empty channel (binding order) and a slot per primitive.
     *
     * @param description The geometry's shape.
     * @return The entry with every stream still missing (a null buffer) and its source leased.
     */
    static GeometryEntry shapedFor(const vn::sptr<const vn::graphics::GeometryDescription>& description)
    {
        GeometryEntry fresh;
        fresh.source = description;
        // One slot per NON-EMPTY channel, in channel order: that is the vertex-input binding order the pipeline
        // states, so a hole and its binding stay aligned.
        for (const vn::graphics::GeometryChannel& channel : description->channels()) {
            if (!channel.channel.empty()) {
                fresh.streams.emplace_back();
            }
        }
        fresh.indices.resize(description->primitives().size());
        return fresh;
    }

    /**
     * @brief Resolves every binding of @p entry against the cache's uploads, building the ones whose bytes are absent.
     *
     * @details
     * - WHAT IS UPLOADED IS THE WHOLE BUFFER, once per `(source, revision)` (see `ensureStream`): two channels that slice
     *   one arena, and two geometries that read one buffer, share the copy. The SLICE is the reader's, so it lives on the
     *   binding (`ChannelBinding::offset`, `IndexBinding::first_index`).
     * - ONE OBSERVATION OF EACH SLICE: the length and the first element are read from the buffer the writer announced
     *   (`BufferSlice::resolvedLength`), never re-read after the copy - which is what keeps a concurrent append from
     *   moving the count between the read and the upload (`G10`).
     * - A CHANNEL WITH NO SCALARS IS A HOLE, not a failure: the segment covers nothing yet and a later revision fills it.
     *   A binding whose bytes CANNOT be uploaded is a failure, and `failGeometry` settles it.
     * - THE DRAW COUNT IS THE SMALLEST BINDING'S: a vertex index in range for one attribute and out of range for another
     *   is undefined behaviour, so the count names what every channel really holds.
     * - THE ENTRY IS ALREADY SHAPED FOR THIS DESCRIPTION, and that is a PRECONDITION, not something this function
     *   repairs: it fills slot N from channel N, so a row shaped for another shape is a caller's bug (`G4`). Every
     *   caller builds the row with `shapedFor` first - one shape source, and no second place that could disagree.
     *
     * @param entry       The entry to fill (its slot shape must already match @p description: see `shapedFor`).
     * @param description The geometry's shape.
     * @param why         Receives the first failure's reason.
     * @return true when every named binding is resolved.
     */
    [[nodiscard]] bool fillStreams(GeometryEntry&                                           entry,
                                   const vn::sptr<const vn::graphics::GeometryDescription>& description,
                                   const StreamRecord&                                      record,
                                   vn::String&                                              why)
    {
        std::size_t   slot     = 0;
        std::uint32_t smallest = std::numeric_limits<std::uint32_t>::max();
        for (const vn::graphics::GeometryChannel& channel : description->channels()) {
            if (channel.channel.empty()) {
                continue; // an empty channel has no slot (see shapedFor) and feeds nothing
            }
            ChannelBinding&                       binding = entry.streams[slot++];
            const vn::graphics::AttributeChannel& source  = channel.channel;
            if (vertexFormatOf(source.components) == VK_FORMAT_UNDEFINED) {
                why = vn::String(u8"vk: an attribute channel states a component count Vulkan has no format for");
                return false;
            }
            const std::size_t length  = source.values != nullptr ? source.values->size() : 0U;
            const std::size_t scalars = vn::BufferSlice<float>::resolvedLength(length, source.offset, source.scalarCount);
            if (scalars == 0U) {
                binding = ChannelBinding{}; // a hole: the segment covers nothing yet
                continue;
            }
            const std::shared_ptr<const StreamEntry> upload = ensureStream(source.values, record.commands, record.batch, record.tally);
            if (upload == nullptr) {
                why = vn::String(u8"vk: a vertex channel's buffer could not be uploaded");
                return false;
            }
            binding = ChannelBinding{
                .upload       = upload,
                .offset       = static_cast<std::uint64_t>(std::min(source.offset, length)) * sizeof(float),
                .vertex_count = static_cast<std::uint32_t>(std::min<std::size_t>(scalars / source.components, std::numeric_limits<std::uint32_t>::max())),
            };
            smallest = std::min(smallest, binding.vertex_count);
        }
        entry.vertex_count = smallest == std::numeric_limits<std::uint32_t>::max() ? 0U : smallest;

        const std::span<const vn::graphics::Primitive> primitives = description->primitives();
        for (std::size_t index = 0; index < primitives.size(); ++index) {
            IndexBinding&                         binding = entry.indices[index];
            const vn::BufferSlice<std::uint32_t>& slice   = primitives[index].indices;
            if (slice.empty()) {
                binding = IndexBinding{}; // a hole: the segment covers nothing yet
                continue;
            }
            const std::shared_ptr<const StreamEntry> upload = ensureStream(slice.values, record.commands, record.batch, record.tally);
            if (upload == nullptr) {
                why = vn::String(u8"vk: an index stream could not be uploaded");
                return false;
            }
            binding = IndexBinding{
                .upload      = upload,
                .first_index = static_cast<std::uint32_t>(std::min<std::size_t>(slice.begin(), std::numeric_limits<std::uint32_t>::max())),
                .count       = static_cast<std::uint32_t>(std::min<std::size_t>(slice.size(), std::numeric_limits<std::uint32_t>::max())),
            };
        }
        return true;
    }

    /**
     * @brief Marks one geometry entry refused: the cache keeps a broken SHAPED entry, so the refusal is not paid again.
     *
     * @details
     * - THE ENTRY IS REPLACED, NOT MUTATED. `bindingsCurrent` is false for a failed entry (every binding is a hole), so
     *   a replacement is what makes the next frame stop re-resolving it; and a frame that borrowed the old entry keeps
     *   exactly what it resolved (see `GeometryEntry`).
     * - NO OBJECT IS RELEASED HERE: the uploads the entry named are the stream table's, and they stay resident - a
     *   build that failed on ONE channel must not throw away the bytes another geometry is already drawing with.
     * - THE REASON STAYS THE CALLER'S, which is why it is not a parameter (`G4` / `G11`): a by-value copy would be
     *   MOVED OUT of the caller and never read, so the refusal would reach the host with an empty sentence - the exact
     *   silence a diagnostic exists to break.
     *
     * @param slot        The table's slot (replaced by a shaped, failed entry).
     * @param description The geometry's shape (what the replacement is shaped for).
     * @return Always null, so a caller can write `return failGeometry(...)` with its `why` still populated.
     */
    GeometryEntry* failGeometry(std::shared_ptr<GeometryEntry>& slot, const vn::sptr<const vn::graphics::GeometryDescription>& description)
    {
        auto broken    = std::make_shared<GeometryEntry>(shapedFor(description));
        broken->failed = true;
        slot           = std::move(broken);
        return nullptr;
    }

    /** @brief Forgets every geometry entry (the uploads it named are `destroyStreams`'). */
    void destroyGeometries() noexcept
    {
        geometries.clear();
    }

    /** @brief Destroys every uploaded stream buffer (a teardown is not a release: it moves no counter). */
    void destroyStreams() noexcept
    {
        for (auto& [key, entry] : streams) {
            (void)key;
            if (entry != nullptr) {
                destroyBuffer(entry->buffer, entry->memory);
            }
        }
        streams.clear();
        streams_live_      = 0;
        stream_bytes_live_ = 0;
    }

    /** @brief Destroys every unproven stream copy and its staging buffer (teardown only: the device is idle). */
    void destroyBatches() noexcept
    {
        for (auto& [batch, book] : batches) {
            (void)batch;
            for (auto& [key, entry] : book.pending) {
                (void)key;
                if (entry != nullptr) {
                    destroyBuffer(entry->buffer, entry->memory);
                }
            }
            for (auto& [buffer, memory] : book.staging) {
                destroyBuffer(buffer, memory);
            }
        }
        batches.clear();
    }

    /**
     * @brief The uploaded-bytes numbers, computed WITH the lock held (the caller owns it).
     *
     * @return The numbers (see Progress).
     */
    Progress progressLocked() const noexcept
    {
        Progress out;
        out.stream_builds     = stream_builds_;
        out.stream_bytes      = stream_bytes_;
        out.stream_releases   = stream_releases_;
        // LIVE, FROM THE INCREMENTAL BOOKS: ONE ROW PER UPLOADED BUFFER, so two geometries (or two channels) that share
        // an arena count once - which is the number the residency question is actually about, and the number a release
        // of one `Buffer` moves. Maintained where `streams` changes, so a frame's report costs O(1), not O(streams).
        out.streams_live      = streams_live_;
        out.stream_bytes_live = stream_bytes_live_;
        // The uploads are streams too: a command that read one paid for its bytes and fills a row of the same ledger
        // (see ResidencyKind::Geometry), so a host release that drops one is visible there like any other.
        return out;
    }

    /**
     * @brief Destroys every Vulkan object and blanks the books (the body of the public destroy, called with the lock).
     *
     * @details
     * - ONE IMPLEMENTATION, TWO CALLERS: `create` needs the same teardown at its start and on every failed step, and it
     *   already holds the lock - calling the public verb there would deadlock a non-recursive mutex.
     */
    void destroyAll() noexcept
    {
        // A TEARDOWN DESTROYS, IT DOES NOT PARK: the device has idled its queue before calling this, so nothing can
        // still name what is about to go - and a park here would outlive the queue that would have run it.
        park = {};
        // THE RESIDENCY TABLE GOES WITH THE ENTRIES: nothing is resident after a teardown, and a claim that outlives
        // one (a frame destroyed with the device) becomes stale rather than resurrecting what the device let go.
        residency.clear();
        if (device != VK_NULL_HANDLE && table != nullptr) {
            destroyGeometries();
            destroyBatches();
            destroyStreams();
        }
        table            = nullptr;
        device           = VK_NULL_HANDLE;
        allocator        = nullptr;
        stream_builds_     = 0;
        stream_bytes_      = 0;
        stream_releases_   = 0;
        streams_live_      = 0;
        stream_bytes_live_ = 0;
    }
};

ContentGeometry::ContentGeometry()
  : impl(std::make_unique<Impl>())
{}

ContentGeometry::~ContentGeometry()
{
    destroy();
}

bool ContentGeometry::create(const VolkDeviceTable& table, const VkDevice device, MemoryAllocator& allocator, const ContentLock::Lock& held)
{
    (void)held; // the type is the proof; an unheld lock cannot be built outside ContentLock (see `ContentLock`)
    impl->destroyAll();
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    impl->table     = &table;
    impl->device    = device;
    impl->allocator = &allocator;
    return true;
}

void ContentGeometry::destroy() noexcept
{
    impl->destroyAll();
}

void ContentGeometry::setRetirement(ContentParkFn park, const ContentLock::Lock& held)
{
    (void)held;
    impl->park = std::move(park);
}

ContentGeometry::GeometryEntry* ContentGeometry::ensureGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description,
                                                                FrameAdmissions&                                         admissions,
                                                                const VkCommandBuffer                                    commands,
                                                                const ContentBatchId                                     batch,
                                                                vn::String&                                              why,
                                                                const ContentLock::Lock&                                 held,
                                                                BarrierTally* const                                    tally)
{
    (void)held;
    const Impl::StreamRecord record{ commands, batch, tally };
    return impl->ensureGeometry(description, admissions, record, why);
}

std::shared_ptr<const ContentGeometry::StreamEntry>
ContentGeometry::resolveInstanceStream(const vn::BufferSlice<float>& transforms,
                                       const VkCommandBuffer         commands,
                                       const ContentBatchId          batch,
                                       vn::String&                   why,
                                       const ContentLock::Lock&      held,
                                       BarrierTally* const         tally)
{
    (void)held;
    return impl->resolveInstanceStream(transforms, commands, batch, tally, why);
}

void ContentGeometry::batchCompleted(const ContentBatchId batch, const ContentLock::Lock& held) noexcept
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return;
    }
    impl->batchCompleted(batch);
}

void ContentGeometry::batchAbandoned(const ContentBatchId batch, const ContentLock::Lock& held) noexcept
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return;
    }
    impl->batchAbandoned(batch);
}

bool ContentGeometry::hasPendingUploads(const ContentBatchId batch, const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->hasPendingUploads(batch);
}

std::size_t ContentGeometry::releaseGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description, const ContentLock::Lock& held)
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr || description == nullptr) {
        return 0;
    }
    // THE KEY IS THE VALUE'S OWN IDENTITY (`ref()`), read from the LIVE description the host named: the release answers
    // for what the object left, not for what it moved on to (see `cachedDescription()`, `D8`).
    const vn::graphics::ContentRef ref   = description->ref();
    const auto                     found = impl->geometries.find(ref);
    if (found == impl->geometries.end()) {
        // THE KEY IS FORGOTTEN EVEN WHEN NOTHING WAS RESIDENT (F4): after an announcement the table must agree with the
        // cache, or the next frame would find a key it may not claim. A claim still in flight over it becomes stale and
        // cannot resurrect what the host let go (see ResidencyClaims::forget).
        (void)impl->residency.forget(ref);
        return 0; // nothing was resident: already released
    }
    // A GEOMETRY RELEASE NAMES BYTES TOO (see `dropUploads`): the shape's channels and primitives ARE the buffers this
    // content reads, so the announcement takes those uploads away and every OTHER geometry that shares them is
    // re-pointed at a hole - which is what lets the residency row drop now and the next frame upload exactly what left.
    // A frame still recording keeps what it resolved (the replaced entries keep the shares).
    std::vector<const void*> named_buffers;
    named_buffers.reserve(description->channels().size() + description->primitives().size() * 2U);
    for (const vn::graphics::GeometryChannel& channel : description->channels()) {
        if (channel.channel.values != nullptr) {
            named_buffers.push_back(channel.channel.values.get());
        }
    }
    for (const vn::graphics::Primitive& primitive : description->primitives()) {
        if (primitive.indices.values != nullptr) {
            named_buffers.push_back(primitive.indices.values.get());
        }
        // A PRIMITIVE'S OWN INSTANCE SLICE IS ONE OF THE SHAPE'S BUFFERS (`Primitive::instance_transforms`; the engine
        // copies it onto each draw, see DrawListBake). A slice a DRAW carries instead is a draw argument and stays -
        // the division `vk-backend.md` 2.5 states for every upload, and the reason this loop names the shape and not
        // the commands a frame happened to record.
        if (primitive.instance_transforms.values != nullptr) {
            named_buffers.push_back(primitive.instance_transforms.values.get());
        }
    }
    (void)impl->dropUploads(named_buffers);
    // THE ENTRY LEAVES LAST, so nothing this call did is undone by its own withdrawal.
    (void)impl->withdrawGeometry(found);
    return 1;
}

std::size_t ContentGeometry::releaseStreams(const void* buffer, const ContentLock::Lock& held)
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr || buffer == nullptr) {
        return 0;
    }
    // THE HOST NAMED BYTES: every upload of this buffer leaves, and every geometry that binds one is re-pointed at a
    // hole (see dropUploads). A frame still recording keeps what it resolved.
    return impl->dropUploads(buffer);
}

std::uint32_t ContentGeometry::sweepUnheldGeometries(const ContentLock::Lock& held)
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return 0;
    }
    // GEOMETRIES BEFORE STREAMS, because withdrawing a geometry entry drops the bindings that keep its uploads alive:
    // doing it in this order lets a stream whose only reader left be collected in THIS frame end (the report a host
    // reads after the frame then says what it means).
    const std::uint32_t withdrawn = impl->sweepUnheldGeometries();
    impl->sweepUnheldStreams();
    return withdrawn;
}

ContentGeometry::Progress ContentGeometry::progress(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->progressLocked();
}

ResidencyClaims& ContentGeometry::residency() noexcept
{
    return impl->residency;
}

const ResidencyClaims& ContentGeometry::residency() const noexcept
{
    return impl->residency;
}

VN_BACKEND_VK_NS_END
