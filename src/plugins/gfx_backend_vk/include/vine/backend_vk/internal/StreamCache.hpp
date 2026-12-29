#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <variant>
#include <vector>

#include <volk.h>

#include <vine/Buffer.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentBatch.hpp>
#include <vine/backend_vk/internal/ContentPark.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/StreamArena.hpp>
#include <vine/backend_vk/internal/StreamKey.hpp>

VN_BACKEND_VK_NS_BEGIN

struct DeviceFacts;

class ContentUploadBatches;

struct BarrierTally;

/**
 * @brief THE DEVICE'S UPLOADED STREAM BYTES: one `VkBuffer` per `(Buffer, revision)`, shared by every reader, with the
 *        upload batches and retirement books that keep those bytes alive.
 *
 * @details
 * - WHAT IT OWNS: the stream table keyed by `StreamKey`, the per-driver pending upload batches and staging buffers,
 *   device-local/resident byte allocation and upload, release/sweep of those bytes, and the stream progress numbers.
 *   Geometry revisions and their bindings are `ContentGeometry`'s; this unit knows no `GeometryEntry`, only the bytes.
 * - WHY IT IS ONE TABLE (`G1` / `G6`): a vertex channel, a primitive's indices and an instance matrix list all read
 *   bytes somebody had to copy; keeping one entry per `(Buffer, revision)` means a shape edit uploads exactly the
 *   buffers whose identity moved, and two geometries reading one arena share one copy.
 * - THE ENTRY NAMES ITS KEY, IT DOES NOT HOLD IT (`StreamEntry`): the row holds a lease of the buffer, so the
 *   allocator CAN hand the address to a later `Buffer` - and every lookup validates the lease before serving a row
 *   (`C8`), which is what keeps a predecessor's bytes off the new object. Naming instead of holding leaves an
 *   obligation behind: nothing keeps the host's bytes alive for the table, so an entry whose buffer ended - or
 *   moved past its revision - must END (`sweepUnheld`).
 * - MEMORY MODEL (`T67`). Streams live in DEVICE-LOCAL memory (`MemoryPurpose::Stream`): on a discrete GPU a
 *   host-visible type is system memory the vertex fetch would cross PCIe for on EVERY draw, which is the measured
 *   bottleneck a 2.1M-triangle STL hit in MeshStudio. Where the device's device-local type is also host-visible
 *   (integrated, ReBAR) the host writes the stream through `map()` directly; otherwise the bytes go through a
 *   host-visible staging buffer and a `vkCmdCopyBuffer` RECORDED ON THE FRAME'S COMMAND BUFFER at the frame head
 *   (the `ContentImages` shape). A stream is PENDING in its driver's batch until that batch completes
 *   (`batchCompleted`), exactly as a texture is: a frame whose submission failed publishes nothing and the next
 *   frame uploads again. A host-written stream simply records no copy in the batch (no staging buffer, no barrier).
 * - BINDING INVALIDATION IS AN OBSERVER, NOT A DEPENDENCY ON GEOMETRY (`G1` / `G12`): when a stream leaves (release,
 *   stale lookup, sweep, abandoned batch), this unit reports the doomed entry pointers through a
 *   `WithdrawObserver` BEFORE removing its own share, so the binding owner (`ContentGeometry`) can replace the
 *   geometry entries that named them. The observer is set once by the owner and cleared at destroy; it is allowed
 *   to remove its shares, which is exactly what lets the parked `VkBuffer` finally release.
 * - RELEASE IS A TWO-PART ANSWER. An announced release forgets the entry NOW (so residency numbers answer the
 *   question they are asked and the next frame uploads again) while the Vulkan objects park on the device's
 *   completion watermark (`setRetirement`) AND on the entry's own share count: every frame that resolved the entry
 *   holds a share (`FrameAdmissions::borrow`), so a release announced while another driver records destroys
 *   nothing that driver is about to submit. Without a park seam they are destroyed immediately, which is correct
 *   before `initialize()` and during `shutdown()` (both sit on an idle queue).
 *
 * @warning Not thread-safe as an object: every verb is called under `ContentGeometry`'s `ContentLock`, and
 *          @ref destroy runs only at teardown after the device has idled its queue.
 */
class VN_BACKEND_VK_API StreamCache final {
  public:
    /**
     * @brief ONE UPLOADED COPY OF A BUFFER'S BYTES: one `VkBuffer` per `(source, revision)`, shared by every reader.
     *
     * @details
     * - THE UNIT OF RESIDENCY IS THE BYTES, NOT THE READER (`G1`). A geometry used to own one stream per channel, so a
     *   shape edit re-uploaded every channel and two geometries reading one arena uploaded it twice. The table that
     *   holds these entries is keyed by `StreamKey`, so the same bytes are copied once however many readers slice them;
     *   what a reader decides (location, bind offset, index span) lives on its binding, not here.
     * - IT HOLDS A WEAK HANDLE, NOT THE BUFFER (`N11` superseded). An entry has to learn that the host dropped the buffer,
     *   and a share held here would keep that buffer alive for as long as the entry exists - so the answer could never
     *   be "gone". The weak handle names the buffer without owning it: `sourceIsStale()` locks it, and the strong count
     *   lives in the buffer's monitor header so the answer is one atomic load.
     * - WHAT REPLACES THE PINNED ADDRESS: the key still carries `(address, revision)`, and every lookup AND the sweep ask
     *   the weak handle first (`C8`), so a row whose buffer ended is never served - even when a later `Buffer` is
     *   allocated at the same address. A LIVE weak handle still proves the address belongs to that very object,
     *   because a live object cannot share its address with another one.
     * - THE HOLD IS TYPED ON PURPOSE (`G4`). `sptr<Derived>` is per-type and has no common base, so the honest
     *   spelling of "a weak handle of one of the two buffer kinds" is a variant of the two typed weak handles - not a
     *   type-erased pointer that would have to be cast back at every use.
     * - A REFUSED UPLOAD IS REMEMBERED (@ref failed), keyed by the revision it failed at: a broken upload costs one
     *   report, and a NEW revision is new bytes and therefore retries.
     */
    struct StreamEntry {
        /// The buffer the bytes came from, as a WEAK HANDLE: the entry names it and never keeps it alive (see the type's
        /// note). A hold here would answer "the buffer is alive" for as long as the entry exists, so the entry
        /// could never learn that the host dropped it.
        std::variant<vn::wptr<const vn::Buffer<float>>, vn::wptr<const vn::Buffer<std::uint32_t>>> source;
        /// The address the bytes came from, captured live at creation (kept for key/drop lookups after death).
        const void*   source_address{ nullptr };
        StreamSlice   slice{};
        std::uint64_t revision{ 0 }; ///< The `source` revision these bytes are (see `StreamKey`).
        std::uint64_t bytes{ 0 };    ///< Bytes copied in (the entry's residency weight).
        bool          failed{ false };

        /** @brief Gets the address of the buffer these bytes came from (its key's source). */
        const void* sourceAddress() const noexcept
        {
            return source_address;
        }

        /** @brief Gets whether nothing can ask for these bytes again - the buffer ended, or it moved past this revision. */
        bool sourceIsStale() const noexcept
        {
            return std::visit(
                [this](const auto& leased) {
                    const auto buffer = leased.lock();
                    return buffer == nullptr || buffer->revision() != revision;
                },
                source);
        }

        /** @brief Gets the identity these bytes were uploaded for (see `StreamKey`). */
        StreamKey key() const noexcept
        {
            return StreamKey{ sourceAddress(), revision };
        }
    };

    /**
     * @brief What this cache has uploaded, what it let go and what it holds now (see `ContentCaches::Numbers`).
     *
     * @details
     * - CUMULATIVE, EXCEPT THE TWO `live` FIELDS: a frame's own numbers are the difference of two cumulative ones
     *   (see FrameUploads), while residency is a question about NOW (see ResidencyLedger).
     * - `streams_live` / `stream_bytes_live` count DISTINCT UPLOADED BUFFERS, not geometries and not readers: two
     *   geometries reading one arena, and two channels slicing it, are one entry and one row of bytes. A released
     *   `Buffer` takes its entry and nothing else - the geometries that read it keep their other bindings. The live
     *   totals are maintained incrementally where the stream table changes, so reading them is O(1), not
     *   a walk of every resident upload on each frame's `contentNumbers()`.
     * - A COMPETITOR'S TEMPORARY COPY COUNTS IN THE CUMULATIVE FIELDS ONLY: it was a real upload (`stream_builds` /
     *   `stream_bytes`), but it never enters these tables, so it is not live - and disposing it is not a release
     *   announcement, so `stream_releases` stays unmoved (see `FrameAdmissions`).
     */
    struct Progress {
        std::uint64_t stream_builds{ 0 };   ///< Uploaded vertex/index buffers, cumulative.
        std::uint64_t stream_bytes{ 0 };    ///< Bytes those buffers copied, cumulative.
        std::uint64_t stream_releases{ 0 }; ///< Stream buffers a release let go, cumulative.
        std::uint32_t streams_live{ 0 };    ///< Uploaded buffers resident NOW.
        std::uint64_t stream_bytes_live{ 0 };
        /// Driver batch books created, cumulative: one per driver until @ref closeBatch, reused across its frames.
        std::uint64_t batch_books{ 0 };
        /// Stream arena blocks/slices and batch staging blocks/copies.
        std::uint64_t arena_blocks{ 0 };
        std::uint64_t arena_slices{ 0 };
        std::uint64_t staging_blocks{ 0 };
        std::uint64_t staged_copies{ 0 };
        std::uint64_t copy_barriers{ 0 };
    };

    /**
     * @brief Called with every stream entry that is ABOUT TO LEAVE the table, before its own share is erased.
     *
     * @details
     * - THE BINDING OWNER'S ONE HOOK: `ContentGeometry` clears every geometry binding naming one of these entries
     *   before the stream's `VkBuffer` is handed to retirement, so the parked object's `use_count` can reach one and
     *   the next frame re-uploads exactly the missing bytes. The observer must not keep the entries alive.
     */
    using WithdrawObserver = std::function<void(std::span<const StreamEntry* const>)>;

  public:
    /** @brief Builds an empty stream cache; nothing exists until @ref create. */
    StreamCache();

    /** @brief Destroys every stream buffer, pending batch and staging buffer (see @ref destroy). */
    ~StreamCache();

    StreamCache(const StreamCache&)            = delete;
    StreamCache& operator=(const StreamCache&) = delete;

  public:
    /**
     * @brief Binds the cache to the device's entry points, logical device and memory pool.
     *
     * @param table     The device's entry points (volk table).
     * @param device    The logical device.
     * @param allocator The device's memory pool (every stream and staging buffer is a slice of it).
     * @return true when the device and entry points exist; false resets the cache.
     */
    [[nodiscard]] bool create(const VolkDeviceTable& table, VkDevice device, MemoryAllocator& allocator, const DeviceFacts& facts);

    /** @brief Destroys every stream and staging buffer and blanks the books (idempotent; teardown only). */
    void destroy() noexcept;

    /**
     * @brief Hands this cache the device's park seam, so a released stream buffer can be deferred.
     *
     * @param park What to do with an object a frame may still name (empty destroys immediately).
     */
    void setRetirement(ContentParkFn park);

    /**
     * @brief Installs the owner's binding-invalidation observer (see @ref WithdrawObserver).
     *
     * @param observer The callback called with doomed entries before they leave; empty clears it.
     */
    void setWithdrawObserver(WithdrawObserver observer);

    /**
     * @brief Gets (or uploads) the whole bytes of a `float` buffer at its current revision.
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
     * @param commands The frame's command buffer a non-mappable stream is copied on (see @ref upload).
     * @param batch    The driver recording the uploads (see ContentBatchId).
     * @param tally    Receives the barriers the copy recorded, or null.
     * @return The shared upload, or null when there are no bytes or the bytes could not be uploaded.
     */
    [[nodiscard]] std::shared_ptr<const StreamEntry> ensureStream(const vn::sptr<const vn::Buffer<float>>& source,
                                                                  VkCommandBuffer                         commands,
                                                                  ContentBatchId                          batch,
                                                                  BarrierTally*                           tally = nullptr);

    /** @brief Gets (or uploads) the whole bytes of a `std::uint32_t` buffer at its current revision (see the float overload). */
    [[nodiscard]] std::shared_ptr<const StreamEntry> ensureStream(const vn::sptr<const vn::Buffer<std::uint32_t>>& source,
                                                                  VkCommandBuffer                                   commands,
                                                                  ContentBatchId                                    batch,
                                                                  BarrierTally*                                     tally = nullptr);

    /**
     * @brief Resolves an INSTANCE stream: the per-instance model matrices a command reads at locations 12-15.
     *
     * @details
     * - IT IS ONE MORE READER OF UPLOADED BYTES (`StreamEntry`), not a second mechanism (`G1` / `G6`): its key is
     *   already `(buffer, revision)`, its bytes are already the WHOLE buffer, and `first_instance` / `instance_count`
     *   are DRAW arguments - so one upload serves every draw that reads the buffer.
     * - AN EMPTY TRANSFORM LIST IS A REFUSAL, NOT A HOLE: a command that says "draw instanced" and carries no matrix
     *   cannot be drawn, while an empty CHANNEL is a segment the host has not filled yet (see `ContentGeometry::fillStreams`).
     * - A REFUSED UPLOAD IS REMEMBERED BY `ensureStream` at the revision it failed at (`G11`), so a
     *   broken stream costs one allocation attempt and one report per revision rather than one per frame.
     *
     * @param transforms The instance segment the command reads (its buffer is not null: only an instanced command
     *                   reaches this, see `ContentPlanner::planCommand`).
     * @param commands   The frame's command buffer the copy is recorded on.
     * @param batch      The driver recording the uploads (see ContentBatchId).
     * @param tally      Receives the barriers the copy recorded, or null.
     * @param why        Receives the reason when the bytes could not be uploaded.
     * @return The shared upload, or null when it could not be built.
     */
    [[nodiscard]] std::shared_ptr<const StreamEntry> resolveInstanceStream(const vn::BufferSlice<float>& transforms,
                                                                           VkCommandBuffer               commands,
                                                                           ContentBatchId                batch,
                                                                           BarrierTally*                 tally,
                                                                           vn::String&                   why);

    /**
     * @brief Marks one driver's stream-upload batch COMPLETE: the copies its command buffer recorded are provable now.
     *
     * @details
     * - THE SAME PUBLICATION RULE AS `ContentImages::batchCompleted` (`G6`): a copied stream enters the table HERE, not
     *   when the copy was recorded. An entry whose buffer ended or moved past its revision is discarded instead; a key
     *   that already has a live row (a competitor's copy, or a host-written one - equal keys are equal bytes) keeps it
     *   and this copy is retired.
     * - THE STAGING BUFFERS MAY GO NOW: only THIS driver's command buffer named them and its fence has been waited.
     *   The driver's book itself is kept (empty) for its next frame and dropped only by @ref closeBatch.
     *
     * @param batch The driver whose submission completed (see ContentBatchId).
     */
    void batchCompleted(ContentBatchId batch) noexcept;

    /**
     * @brief Marks one driver's stream-upload batch ABANDONED: nothing its command buffer copied is published.
     *
     * @details
     * - THE PENDING ENTRIES ARE DISCARDED (bindings become holes, buffers parked) so the next frame uploads again: a
     *   frame that never reached the queue left its device-local streams unwritten (`T66`'s rule, for streams).
     * - THE STAGING IS PARKED, NOT DESTROYED: a submit that failed may still have executed part of the command buffer.
     *   The driver's book itself is kept (empty) for its next frame and dropped only by @ref closeBatch.
     *
     * @param batch The driver whose submission did not complete (see ContentBatchId).
     */
    void batchAbandoned(ContentBatchId batch) noexcept;

    /** @brief Marks a batch REFUSED before the queue admitted it: staging is safe to destroy immediately. */
    void batchRefused(ContentBatchId batch) noexcept;

    /** @brief Marks a batch UNPROVEN (accepted submit, failed wait): staging is quarantined past driver teardown. */
    void batchUnproven(ContentBatchId batch, ContentUploadBatches& coordinator) noexcept;

    /**
     * @brief Drops @p batch's own book when its driver goes away.
     *
     * @details
     * - THE BOOK PERSISTS ACROSS FRAMES: `batchCompleted` / `batchAbandoned` clear the pending copies and staging
     *   buffers while keeping the book's storage; this removes the book itself when the driver's scratch is destroyed.
     * - Any unproven copy still in the book is abandoned first, so no recorded staging or device buffer leaks.
     *
     * @param batch The driver's batch id (see ContentBatchId).
     */
    void closeBatch(ContentBatchId batch) noexcept;

    /**
     * @brief Gets whether @p batch has a stream copy recorded and not proven yet.
     *
     * @param batch The driver to ask about (see ContentBatchId).
     * @return true when a pending copy or its staging buffer is alive in this batch.
     */
    bool hasPendingUploads(ContentBatchId batch) const noexcept;

    /** @brief Records one batch-level barrier making every staged copy in @p batch visible to vertex/index input. */
    void finishFrameHeadUploads(VkCommandBuffer commands, ContentBatchId batch, BarrierTally* tally = nullptr) noexcept;

    /**
     * @brief Drops every upload of @p buffer: the entries leave now and the owner is told which bindings to clear.
     *
     * @details
     * - EVERY REVISION GOES: an announcement names the OBJECT, not one version of it, so a refused or superseded entry
     *   for the same buffer leaves too (which is also what lets the next frame try the bytes again).
     * - THE PENDING COPIES ARE THIS TABLE'S TOO: a release announced while a frame has recorded an upload but not yet
     *   proven it cancels that copy as well. Leaving it in the batch would let the next `batchCompleted` publish the
     *   bytes the host just released.
     *
     * @param buffer The buffer's identity (see StreamKey); null changes nothing.
     * @return Uploaded streams dropped (resident rows and pending copies).
     */
    std::size_t releaseBuffer(const void* buffer);

    /**
     * @brief Drops every upload of any buffer in @p buffers: the owner is notified once, then the entries are erased
     *        and their buffers parked.
     *
     * @details
     * - ONE PASS PER TABLE, NOT ONE PER BUFFER: a geometry release names every channel, primitive index
     *   and primitive instance buffer of its shape, so clearing and erasing once per buffer walked every geometry and
     *   stream once per shape buffer.
     *
     * @param buffers Buffer addresses to drop (null entries are ignored).
     * @return Uploaded streams dropped (resident rows and pending copies).
     */
    std::size_t releaseBuffers(std::span<const void*> buffers);

    /**
     * @brief Ends every uploaded stream whose bytes cannot be asked for any more, and tells the owner to clear its
     *        bindings for the entries in one pass.
     *
     * @details
     * - ONE QUESTION, ASKED OF THE BYTES (`G1`): `StreamEntry::sourceIsStale` - the buffer ended, or it moved past this
     *   entry's revision. A binding that still names such an entry can only read the PREVIOUS revision; the observer
     *   clears it copy-on-write and the entry is erased in the SAME frame end.
     * - WHERE: a frame's end, once, AFTER the geometry sweep (`ContentGeometry::sweepUnheldGeometries`).
     */
    void sweepUnheld();

    /**
     * @brief Gets this cache's numbers (see @ref Progress).
     *
     * @return The numbers at this moment.
     */
    Progress progress() const noexcept;

  private:
    struct Impl;

    std::unique_ptr<Impl> impl;
};

VN_BACKEND_VK_NS_END
