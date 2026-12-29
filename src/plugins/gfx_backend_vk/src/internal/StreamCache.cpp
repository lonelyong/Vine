#include <vine/backend_vk/internal/StreamCache.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/ContentUploadBatch.hpp>
#include <vine/backend_vk/internal/HostBuffer.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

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

struct StreamCache::Impl {
    const VolkDeviceTable* table{ nullptr };
    VkDevice               device{ VK_NULL_HANDLE };
    /// The device's memory pool (borrowed: the device owns it and outlives this cache).
    MemoryAllocator* allocator{ nullptr };

    /**
     * @brief What the device does with an object a frame may still name (see ContentRetirement).
     *
     * @details
     * - EMPTY DESTROYS AT ONCE, which is correct at both ends of a session: before `initialize` nothing has been
     *   submitted, and during `shutdown` the device has already idled its queue and flushed it.
     */
    ContentRetirement retirement{};
    /// The binding owner's invalidation hook (see `WithdrawObserver`); empty only when no geometry owns this cache.
    WithdrawObserver on_withdraw_{};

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
     *   moved past its revision - must END (`sweepUnheld`).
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
    struct StreamBatch final : detail::UploadBatch<StreamKey, StreamEntry, StreamKeyHash> {};
    std::unordered_map<ContentBatchId, StreamBatch> batches;
    /// Driver batch books created, cumulative (see Progress::batch_books): a persistent book is reused across frames.
    std::uint64_t batch_books_{ 0 };

    /** @brief Gets the driver's book, creating it on the first upload (the book then survives every frame until closeBatch). */
    StreamBatch& batchBook(const ContentBatchId batch)
    {
        const auto inserted = batches.try_emplace(batch);
        if (inserted.second) {
            ++batch_books_;
        }
        return inserted.first->second;
    }

    /// The books (see Progress): cumulative builds and releases, plus the live totals maintained at the one place an
    /// entry enters or leaves `streams` - so `progress()` is O(1) rather than a walk of every uploaded buffer on
    /// every frame's `contentNumbers()`.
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
     * @brief Tells the binding owner that @p withdrawn are about to leave the table.
     *
     * @param withdrawn The entries whose bindings must be re-pointed at holes before their share is erased.
     */
    void notifyWithdrawn(const std::span<const StreamEntry* const> withdrawn) const
    {
        if (!on_withdraw_ || withdrawn.empty()) {
            return;
        }
        on_withdraw_(withdrawn);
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
                                     BarrierTally*             tally,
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
        batchBook(batch).staging.emplace_back(staging_buffer, staging_memory);
        return UploadState::Copied;
    }

    /**
     * @brief Gets (or uploads) one buffer's bytes at its current revision, copying the WHOLE buffer in on a miss.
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
     *   one allocation attempt, one copy and one report - not one per frame (`G11`). A new revision is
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
                                                                  BarrierTally*                         tally)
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
        StreamBatch& book = batchBook(batch);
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
     *   staleness sweep (`sweepUnheld`) all say "this entry is not ours to keep", so all run this - a second
     *   withdrawal body would be a second answer to when an entry ends.
     * - EVERY BINDING TO IT BECOMES A HOLE FIRST: a geometry still naming `doomed` would keep the parked VkBuffer alive
     *   forever (the park waits on every share), and a geometry nobody draws again would never re-resolve it. The
     *   binding is replaced copy-on-write (through the owner's observer), because another frame may still be recording
     *   from the entry it resolved.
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
        const StreamEntry* listed[1]{ doomed.get() };
        notifyWithdrawn(listed);
        return eraseStream(entry);
    }

    /**
     * @brief Removes one stream entry whose bindings have ALREADY been cleared, updates the books and parks its buffer.
     *
     * @details
     * - THE SECOND HALF OF `withdrawStream`, split out so the bulk paths (`releaseBuffers` and `sweepUnheld`) clear
     *   every affected binding in ONE pass over the geometries and then erase each entry without rescanning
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
        retirement.releaseLater(named, [target = this, entry = std::move(doomed)]() { target->destroyBuffer(entry->buffer, entry->memory); });
        return true;
    }

    /**
     * @brief Retires one PENDING stream entry that will not enter the table: its bindings become holes and its buffer
     *        is parked (fence waited or not - a failed submit may still have run part of the command buffer).
     *
     * @details
     * - THE BINDINGS GO FIRST (through the observer): the geometry entry that named this pending entry must re-resolve
     *   it on the next frame, or a draw would name a buffer this call is retiring. A copy-on-write replacement, like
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
        const StreamEntry* listed[1]{ doomed.get() };
        notifyWithdrawn(listed);
        parkDiscarded(doomed);
    }

    /**
     * @brief Parks one pending entry whose bindings were ALREADY cleared (the bulk release path).
     *
     * @param doomed The pending entry (null or bufferless entries are ignored).
     */
    void parkDiscarded(const std::shared_ptr<StreamEntry>& doomed)
    {
        if (doomed == nullptr || doomed->buffer == VK_NULL_HANDLE) {
            return;
        }
        const std::weak_ptr<const void> named = doomed;
        retirement.releaseLater(named, [target = this, entry = doomed]() { target->destroyBuffer(entry->buffer, entry->memory); });
    }

    /**
     * @brief Marks one driver's stream-upload batch COMPLETE: the copies its command buffer recorded are provable now.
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
        book.destroyStaging([this](VkBuffer& buffer, MemorySlice& memory) { destroyBuffer(buffer, memory); });
    }

    /**
     * @brief Marks one driver's stream-upload batch ABANDONED: nothing its command buffer copied is published.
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
        book.parkStaging([this](VkBuffer buffer, MemorySlice memory) {
            retirement.releaseLater(std::weak_ptr<const void>{}, [target = this, buffer, memory]() mutable { target->destroyBuffer(buffer, memory); });
        });
    }

    /** @brief Drops one driver's book; any unproven work is abandoned first so nothing it recorded is leaked. */
    void closeBatch(const ContentBatchId batch) noexcept
    {
        if (device != VK_NULL_HANDLE && table != nullptr) {
            batchAbandoned(batch);
        }
        batches.erase(batch);
    }

    /**
     * @brief Whether @p batch has a stream copy recorded and not proven yet.
     */
    bool hasPendingUploads(const ContentBatchId batch) const noexcept
    {
        const auto found = batches.find(batch);
        return found != batches.end() && !found->second.empty();
    }

    /**
     * @brief Ends every uploaded stream whose bytes cannot be asked for any more, and tells the owner to clear its
     *        bindings for all of them in one pass.
     */
    void sweepUnheld()
    {
        // COLLECT FIRST, CLEAR BINDINGS ONCE: withdrawing one stream at a time walked every geometry per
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
        std::vector<const StreamEntry*> doomed;
        doomed.reserve(stale.size());
        for (const StreamTable::iterator entry : stale) {
            doomed.push_back(entry->second.get());
        }
        notifyWithdrawn(doomed);
        for (const StreamTable::iterator entry : stale) {
            (void)eraseStream(entry);
        }
    }

    /**
     * @brief Drops every upload of any buffer in @p buffers: the owner is notified once, then entries are erased and
     *        their buffers parked.
     */
    std::size_t dropUploads(const std::span<const void*> buffers)
    {
        if (buffers.empty()) {
            return 0;
        }
        const auto listed = [buffers](const void* address) {
            return address != nullptr && std::find(buffers.begin(), buffers.end(), address) != buffers.end();
        };
        std::vector<const StreamEntry*> doomed;
        for (const auto& [key, entry] : streams) {
            (void)key;
            if (entry != nullptr && listed(entry->sourceAddress())) {
                doomed.push_back(entry.get());
            }
        }
        for (const auto& [batch, book] : batches) {
            (void)batch;
            for (const auto& [key, entry] : book.pending) {
                (void)key;
                if (entry != nullptr && listed(entry->sourceAddress())) {
                    doomed.push_back(entry.get());
                }
            }
        }
        notifyWithdrawn(doomed);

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
                const std::shared_ptr<StreamEntry> discarded = std::move(pending->second);
                pending                                       = book.pending.erase(pending);
                if (discarded->buffer != VK_NULL_HANDLE) {
                    ++stream_releases_;
                    ++dropped;
                }
                parkDiscarded(discarded);
            }
        }
        return dropped;
    }

    /**
     * @brief Resolves an instance stream (see `StreamCache::resolveInstanceStream`).
     */
    std::shared_ptr<const StreamEntry> resolveInstanceStream(const vn::BufferSlice<float>& transforms,
                                                             const VkCommandBuffer         commands,
                                                             const ContentBatchId          batch,
                                                             BarrierTally*                 tally,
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
            book.destroyStaging([this](VkBuffer& buffer, MemorySlice& memory) { destroyBuffer(buffer, memory); });
        }
        batches.clear();
    }

    /**
     * @brief Destroys every Vulkan object and blanks the books (the body of the public destroy, called with the lock).
     */
    void destroyAll() noexcept
    {
        // A TEARDOWN DESTROYS, IT DOES NOT PARK: the device has idled its queue before calling this, so nothing can
        // still name what is about to go - and a park here would outlive the queue that would have run it.
        retirement.clear();
        on_withdraw_ = {};
        if (device != VK_NULL_HANDLE && table != nullptr) {
            destroyBatches();
            destroyStreams();
        }
        streams.clear();
        batches.clear();
        table              = nullptr;
        device             = VK_NULL_HANDLE;
        allocator          = nullptr;
        stream_builds_     = 0;
        stream_bytes_      = 0;
        stream_releases_   = 0;
        streams_live_      = 0;
        stream_bytes_live_ = 0;
        batch_books_       = 0;
    }
};

StreamCache::StreamCache()
  : impl(std::make_unique<Impl>())
{
}

StreamCache::~StreamCache()
{
    destroy();
}

bool StreamCache::create(const VolkDeviceTable& device_table, const VkDevice device, MemoryAllocator& allocator)
{
    destroy();
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    impl->table     = &device_table;
    impl->device    = device;
    impl->allocator = &allocator;
    return true;
}

void StreamCache::destroy() noexcept
{
    impl->destroyAll();
}

void StreamCache::setRetirement(ContentParkFn park)
{
    impl->retirement.set(std::move(park));
}

void StreamCache::setWithdrawObserver(WithdrawObserver observer)
{
    impl->on_withdraw_ = std::move(observer);
}

std::shared_ptr<const StreamCache::StreamEntry> StreamCache::ensureStream(const vn::sptr<const vn::Buffer<float>>& source,
                                                                          const VkCommandBuffer                   commands,
                                                                          const ContentBatchId                    batch,
                                                                          BarrierTally*                           tally)
{
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return nullptr;
    }
    return impl->ensureStream(source, commands, batch, tally);
}

std::shared_ptr<const StreamCache::StreamEntry> StreamCache::ensureStream(const vn::sptr<const vn::Buffer<std::uint32_t>>& source,
                                                                          const VkCommandBuffer                             commands,
                                                                          const ContentBatchId                              batch,
                                                                          BarrierTally*                                     tally)
{
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return nullptr;
    }
    return impl->ensureStream(source, commands, batch, tally);
}

std::shared_ptr<const StreamCache::StreamEntry> StreamCache::resolveInstanceStream(const vn::BufferSlice<float>& transforms,
                                                                                   const VkCommandBuffer         commands,
                                                                                   const ContentBatchId          batch,
                                                                                   BarrierTally*                 tally,
                                                                                   vn::String&                   why)
{
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return nullptr;
    }
    return impl->resolveInstanceStream(transforms, commands, batch, tally, why);
}

void StreamCache::batchCompleted(const ContentBatchId batch) noexcept
{
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return;
    }
    impl->batchCompleted(batch);
}

void StreamCache::batchAbandoned(const ContentBatchId batch) noexcept
{
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return;
    }
    impl->batchAbandoned(batch);
}

void StreamCache::closeBatch(const ContentBatchId batch) noexcept
{
    impl->closeBatch(batch);
}

bool StreamCache::hasPendingUploads(const ContentBatchId batch) const noexcept
{
    return impl->hasPendingUploads(batch);
}

std::size_t StreamCache::releaseBuffer(const void* buffer)
{
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr || buffer == nullptr) {
        return 0;
    }
    const void* listed[1]{ buffer };
    return impl->dropUploads(std::span<const void*>(listed, 1U));
}

std::size_t StreamCache::releaseBuffers(const std::span<const void*> buffers)
{
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return 0;
    }
    return impl->dropUploads(buffers);
}

void StreamCache::sweepUnheld()
{
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return;
    }
    impl->sweepUnheld();
}

StreamCache::Progress StreamCache::progress() const noexcept
{
    Progress out;
    out.stream_builds     = impl->stream_builds_;
    out.stream_bytes      = impl->stream_bytes_;
    out.stream_releases   = impl->stream_releases_;
    // LIVE, FROM THE INCREMENTAL BOOKS: ONE ROW PER UPLOADED BUFFER, so two geometries (or two channels) that share
    // an arena count once - which is the number the residency question is actually about, and the number a release
    // of one `Buffer` moves. Maintained where `streams` changes, so a frame's report costs O(1), not O(streams).
    out.streams_live      = impl->streams_live_;
    out.stream_bytes_live = impl->stream_bytes_live_;
    out.batch_books       = impl->batch_books_;
    return out;
}

VN_BACKEND_VK_NS_END
