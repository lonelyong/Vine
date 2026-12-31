#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <volk.h>

#include <vine/Buffer.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentBatch.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/ContentPark.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/ResidencyClaims.hpp>
#include <vine/backend_vk/internal/StreamCache.hpp>
#include <vine/graphics/Geometry.hpp>

VN_BACKEND_VK_NS_BEGIN

struct DeviceFacts;

class ContentUploadBatches;

class FrameAdmissions;
struct BarrierTally;

/**
 * @brief THE DEVICE'S GEOMETRY RESIDENCY: geometry revisions and the shared upload bindings their channels and
 *        primitives read, with the admission table that says which driver may build one; the uploaded bytes
 *        themselves are `StreamCache`'s.
 *
 * @details
 * - WHY THIS IS THE DEVICE'S. Everything here is keyed by an identity the host owns (a geometry's `ContentRef`, a
 *   `Buffer`'s address + revision) and costs real time to upload, so a second frame driver must FIND it rather
 *   than copy it: one upload per `Buffer` revision, one geometry entry per revision, shared by every driver that
 *   draws it.
 * - WHO MAY BUILD A GEOMETRY IS THIS UNIT'S TABLE (`ResidencyClaims`, F4): `ensureGeometry` asks `admit` before it
 *   uploads a stream. A key this driver may build is uploaded into the cache's entry and PUBLISHED when the frame
 *   is proven complete (`FrameAdmissions::publishAll`); a key another driver is building is COPIED for this frame and
 *   thrown away with it; a resident key is used. So a driver never waits for another driver's FRAME over one
 *   geometry, and the copies are bounded: at most one per competitor, only on the frame in which two drivers
 *   first draw the same thing (`.ai/design/graphics-sessions.md` §2.4).
 * - THE TABLE AGREES WITH `geometries` AT ALL TIMES: an entry exists there while its key is `Resident`, and a
 *   key leaves the table when its entry does (`releaseGeometry` forgets, `destroy` clears). The geometry table stays the
 *   TRUTH - a residency row that names a key this table does not hold is repaired, never trusted (see `ensureGeometry`).
 * - TWO OWNERS, ONE BINDING (`G1` / `G5`): `StreamCache` owns the uploaded bytes (`VkBuffer`s, upload batches,
 *   release/sweep and stream progress), while this unit owns geometry revisions, their channel/index bindings and the
 *   admission table that decides who may build a geometry. A binding names a `StreamCache::StreamEntry`; when that
 *   cache withdraws an upload it reports the doomed entries through its observer, and this unit re-points every
 *   binding naming one at a hole copy-on-write (`clearBindings`) before the bytes can be parked and destroyed.
 * - RELEASE IS A TWO-PART ANSWER (`G4` / `G10`): an announced geometry release forgets this unit's entry NOW while
 *   its bindings and bytes follow the stream cache's release/sweep rules. A frame that resolved an entry keeps a
 *   share (`FrameAdmissions::borrow`), so a release announced while another driver records destroys nothing it is
 *   about to submit; the geometry entry owns no Vulkan object itself, only shares of the stream cache's uploads.
 * - ONE LOCK, ONE PROOF. Every verb that reads or writes the tables takes the content lock's `ContentLock::Lock`
 *   proof (the lock itself belongs to `ContentCaches` and is taken once at a frame head).
 *
 * @warning The lock is NOT recursive, and `destroy()` is teardown only (the device is idle; no frame can name
 *          anything). Where a verb runs with the content lock held and asks the residency table, the order is
 *          always content-then-table; nothing holds the table's lock and asks this unit.
 *
 * @note `FrameAdmissions::publishAll` takes only the residency table's lock, and its destructor takes no lock of this
 *       unit, so the order is a property of the code and not of a comment a later edit may contradict.
 *
 * @see `ContentPlanner` (the frame-head resolver), `ContentPrograms` (compiled programs and pipelines),
 *      `ContentImages` (textures and samplers), `FrameAdmissions` (one frame's admissions and the copies it owns).
 */
class VN_BACKEND_VK_API ContentGeometry final {
  public:
    /// The stream cache's uploaded-buffer entry (see `StreamCache::StreamEntry`); the cache owns the bytes.
    using StreamEntry = StreamCache::StreamEntry;

    /**
     * @brief HOW ONE CHANNEL READS AN UPLOAD: which shared stream, where, and how many vertices.
     *
     * @details
     * - THE BINDING BELONGS TO THE READER (`G4` / `G12`): "where the bytes are" and "how this draw reads them" change
     *   independently, so they are two values. A null @ref upload is a HOLE - "not resident" - and the next resolve
     *   fills exactly the holes, which is what makes releasing one `Buffer` cost one upload.
     * - @ref offset IS THE BIND OFFSET, in bytes from the upload's start (`first_scalar * sizeof(float)`, element
     *   aligned by construction). The recorder hands it to `vkCmdBindVertexBuffers`, so a channel that is a segment of
     *   a shared arena binds at its own offset while the attribute's own offset stays 0.
     * - @ref vertex_count IS THIS CHANNEL'S, computed when the binding was resolved from the slice and the uploaded
     *   length - never re-read from the live buffer later, which is what keeps a concurrent append from moving the
     *   count between that read and the copy (`G10`).
     */
    struct ChannelBinding {
        std::shared_ptr<const StreamEntry> upload{}; ///< The shared upload this channel reads, or null (a hole).
        std::uint64_t                      offset{ 0 };
        std::uint32_t                      vertex_count{ 0 };
    };

    /**
     * @brief HOW ONE PRIMITIVE READS AN UPLOAD: the shared index stream, the first index, and how many.
     *
     * @details
     * - `first_index` IS A DRAW ARGUMENT, not a bind offset: the shared upload starts at the buffer's own first
     *   element, so `vkCmdDrawIndexed`'s `firstIndex` says where this primitive begins - one buffer, N primitives, no
     *   re-upload when one of them moves.
     */
    struct IndexBinding {
        std::shared_ptr<const StreamEntry> upload{}; ///< The shared upload this primitive reads, or null (a hole).
        VkDeviceSize                       offset{ 0 }; ///< Bind offset of the upload slice inside its arena block.
        std::uint32_t                      first_index{ 0 };
        std::uint32_t                      count{ 0 };
    };

    /**
     * @brief One geometry revision: WHICH SHARED UPLOAD each channel and primitive reads.
     *
     * @details
     * - IT OWNS NO GPU MEMORY ANY MORE (see `StreamEntry`): it holds shares, so a shape edit that changes one channel
     *   leaves every unchanged buffer's upload alone and the superseded shape's entry costs a few refcounts, not bytes.
     * - IT NAMES THE SHAPE IT WAS BUILT FOR, IT DOES NOT HOLD IT: `source` is a weak handle, so a description nobody
     *   holds any more is visible to the frame-end sweep instead of being kept alive by this row (`sweepUnheldGeometries`).
     *   Its KEY is the same value's identity (`ContentRef`, see `GeometryDescription::ref()`), never an address.
     * - A PUBLISHED ENTRY IS NEVER MUTATED, it is REPLACED. A frame of another driver records from the entry it resolved
     *   at its head, so a binding may only be changed by publishing a new entry and letting the old one live until every
     *   frame that named it has ended - the same discipline `releaseStreams` follows for the announced release.
     */
    struct GeometryEntry {
        vn::wptr<const vn::graphics::GeometryDescription> source;
        /// Raw address mirrored from `source` while the lease is live, so a steady frame's same-value reuse skips
        /// rewriting the weak handle (an expired lease still refreshes it, see `adoptSource` in ContentGeometry.cpp).
        const vn::graphics::GeometryDescription*          source_address{ nullptr };
        std::vector<ChannelBinding>                       streams;
        std::vector<IndexBinding>                         indices;
        std::uint32_t                                     vertex_count{ 0 };
        bool                                              failed{ false };
        /// The refusal sentence when `failed` is true, so a later frame gets the same reason instead of a generic one.
        vn::String failure{};
    };

    /// The stream cache's uploaded-bytes numbers (see `StreamCache::Progress`).
    using Progress = StreamCache::Progress;

  public:
    /** @brief Builds empty geometry residency; nothing exists until @ref create. */
    ContentGeometry();

    /** @brief Releases every Vulkan object this unit owns (see @ref destroy). */
    ~ContentGeometry();

    ContentGeometry(const ContentGeometry&)            = delete;
    ContentGeometry& operator=(const ContentGeometry&) = delete;

  public:
    /**
     * @brief Binds the unit to the device's entry points, logical device and memory pool.
     *
     * @param table     The device's entry points (volk table).
     * @param device    The logical device.
     * @param allocator The device's memory pool (every stream is a slice of it).
     * @param held      The content lock proof (the caller holds the caches' lock).
     * @return true when the entry points and device exist; on failure nothing is left behind.
     */
    [[nodiscard]] bool create(const VolkDeviceTable& table,
                              VkDevice device,
                              MemoryAllocator& allocator,
                              const DeviceFacts& facts,
                              const ContentLock::Lock& held);

    /** @brief Destroys every buffer and entry this unit owns (idempotent; teardown only, the device is idle). */
    void destroy() noexcept;

    /**
     * @brief Hands this unit the device's park seam, so a released stream or entry can be deferred.
     *
     * @param park What to do with an object a frame may still name (empty destroys immediately).
     * @param held The content lock proof (the caller holds the caches' lock).
     */
    void setRetirement(ContentParkFn park, const ContentLock::Lock& held);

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
     * - A REFUSED BUILD IS REMEMBERED WITH ITS CAUSE: an entry that could not be uploaded answers null and the same
     *   sentence from then on, so a broken geometry is reported once instead of failing the same way every frame. Its
     *   claim is NOT published - `Resident` has to mean "usable" - so the key returns to `Absent` and the next frame may
     *   claim it again (it then finds the remembered refusal and answers null without uploading). `FrameAdmissions`
     *   caches that refusal per head too, so repeated commands of a broken geometry do not ask the cache again.
     * - THE FRAME ASKS ONCE per description: `admissions` answers every later command of the same frame, so a frame with
     *   a thousand draws of one geometry costs one admission, not a thousand.
     *
     * @param description The geometry's shape as a value (the entry only NAMES it: see `GeometryEntry`).
     * @param admissions  This frame's admissions (see `FrameAdmissions`).
     * @param commands    The frame's command buffer: a stream that is not host-writable is copied here, at the frame
     *                    head (outside any rendering instance). Null refuses a stream that would need a copy.
     * @param batch       The driver recording the uploads (see `ContentBatchId`): the pending copies and the staging
     *                    buffers are this batch's.
     * @param why         Receives the first failure's reason.
     * @param held        The content lock proof (the caller holds the caches' lock).
     * @param tally       Receives the barriers the copies recorded (see `BarrierTally`), or null.
     * @return The entry this frame names (the cache's, or this frame's temporary copy), or null when a stream could
     *         not be uploaded.
     */
    [[nodiscard]] GeometryEntry*
    ensureGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description,
                   FrameAdmissions&                                         admissions,
                   VkCommandBuffer                                          commands,
                   ContentBatchId                                           batch,
                   vn::String&                                              why,
                   const ContentLock::Lock&                                 held,
                   BarrierTally*                                          tally = nullptr);

    /**
     * @brief Admits a batch of unique geometry descriptions with ONE residency-table lock acquisition.
     *
     * @details
     * - Each description's resolution is stored in @p admissions (entry or refusal), exactly like @ref ensureGeometry.
     *   The caller deduplicates the list; duplicates already resolved in @p admissions are skipped.
     * - A geometry that resolves is borrowed for the frame; a Build claim is kept in @p admissions for publishAll at
     *   completion evidence; a refusal is remembered in @p admissions.
     *
     * @param descriptions Unique geometry descriptions of the batch (borrowed).
     * @param admissions   This frame's admissions memo.
     * @param commands     The frame's command buffer for any stream upload.
     * @param batch        The driver's upload batch.
     * @param held         The content lock proof.
     * @param tally        Receives the barriers any copies recorded, or null.
     */
    void ensureGeometryBatch(std::span<const vn::sptr<const vn::graphics::GeometryDescription>> descriptions,
                             FrameAdmissions&                                                   admissions,
                             VkCommandBuffer                                                    commands,
                             ContentBatchId                                                     batch,
                             const ContentLock::Lock&                                           held,
                             BarrierTally*                                                      tally = nullptr);

    /**
     * @brief Resolves an INSTANCE stream: the per-instance model matrices a command reads at locations 12-15.
     *
     * @details
     * - IT IS ONE MORE READER OF UPLOADED BYTES (`StreamEntry`), not a second mechanism (`G1` / `G6`): its key is
     *   already `(buffer, revision)`, its bytes are already the WHOLE buffer, and `first_instance` / `instance_count`
     *   are DRAW arguments - so one upload serves every draw that reads the buffer.
     * - AN EMPTY TRANSFORM LIST IS A REFUSAL, NOT A HOLE: a command that says "draw instanced" and carries no matrix
     *   cannot be drawn, while an empty CHANNEL is a segment the host has not filled yet (see `fillStreams`).
     * - A REFUSED UPLOAD IS REMEMBERED BY `ensureStream` at the revision it failed at (`G11`), so a
     *   broken stream costs one allocation attempt and one report per revision rather than one per frame.
     *
     * @param transforms The instance segment the command reads (its buffer is not null: only an instanced command
     *                   reaches this, see `ContentPlanner::planCommand`).
     * @param commands   The frame's command buffer the copy is recorded on (see @ref ensureGeometry).
     * @param batch      The driver recording the uploads (see `ContentBatchId`).
     * @param why        Receives the reason when the bytes could not be uploaded.
     * @param held       The content lock proof (the caller holds the caches' lock).
     * @param tally      Receives the barriers the copy recorded, or null.
     * @return The shared upload, or null when it could not be built.
     */
    [[nodiscard]] std::shared_ptr<const StreamEntry>
    resolveInstanceStream(const vn::BufferSlice<float>& transforms,
                          VkCommandBuffer               commands,
                          ContentBatchId                batch,
                          vn::String&                   why,
                          const ContentLock::Lock&      held,
                          BarrierTally*               tally = nullptr);

    /**
     * @brief Marks one driver's stream-upload batch COMPLETE: its pending copies are provable now (the fence was waited).
     *
     * @details
     * - THE SAME PUBLICATION RULE AS `ContentImages::batchCompleted` (`G6`): a copied stream enters the table here, not
     *   when its copy was recorded. An entry whose `Buffer` ended or moved past its revision in the meantime is not
     *   published; a key another driver (or a host-written copy) filled first keeps the row it has, since equal keys
     *   are equal bytes.
     * - THE STAGING BUFFERS MAY GO NOW: only THIS driver's command buffer named them and its fence has been waited.
     *
     * @param batch The driver whose submission completed (see `ContentBatchId`).
     * @param held  The content lock proof (the caller holds the caches' lock).
     */
    void batchCompleted(ContentBatchId batch, const ContentLock::Lock& held) noexcept;

    /**
     * @brief Marks one driver's stream-upload batch ABANDONED: nothing it copied is published.
     *
     * @details
     * - A FRAME THAT NEVER REACHED THE QUEUE COPIED NOTHING: its pending entries are discarded (bindings naming them
     *   become holes, the buffers are parked) so the next frame uploads again - the geometry counterpart of
     *   `ContentImages::batchAbandoned`.
     * - THE STAGING IS PARKED, NOT DESTROYED: a submit that failed may still have executed part of the command buffer.
     *
     * @param batch The driver whose submission did not complete (see `ContentBatchId`).
     * @param held  The content lock proof (the caller holds the caches' lock).
     */
    void batchAbandoned(ContentBatchId batch, const ContentLock::Lock& held) noexcept;

    /** @brief Marks a batch REFUSED before queue admission: staging is destroyed immediately. */
    void batchRefused(ContentBatchId batch, const ContentLock::Lock& held) noexcept;

    /** @brief Marks a batch UNPROVEN: staging is quarantined under the device coordinator. */
    void batchUnproven(ContentBatchId batch, const ContentLock::Lock& held, ContentUploadBatches& coordinator) noexcept;

    /**
     * @brief Drops @p batch's stream-upload book when its driver goes away (see `StreamCache::closeBatch`).
     *
     * @param batch The driver's batch id.
     * @param held  The content lock proof (the caller holds the caches' lock).
     */
    void closeBatch(ContentBatchId batch, const ContentLock::Lock& held) noexcept;

    /**
     * @brief Gets whether this unit has a stream copy recorded into a command buffer that has not been waited for yet.
     *
     * @details
     * - THE COMPLEMENT OF `ContentImages::hasPendingUploads`, for the frame head: a warm-up whose only work was a
     *   stream copy has to submit its transfer batch too.
     *
     * @param batch The driver to ask about (see `ContentBatchId`).
     * @param held  The content lock proof (the caller holds the caches' lock).
     * @return true when a recorded stream copy has not been published yet.
     */
    bool hasPendingUploads(ContentBatchId batch, const ContentLock::Lock& held) const noexcept;

    /** @brief Records one batch barrier covering every touched stream arena block (both frame and warm-up paths). */
    void finishFrameHeadUploads(VkCommandBuffer commands, ContentBatchId batch, const ContentLock::Lock& held, BarrierTally* tally = nullptr) noexcept;

    /**
     * @brief Drops @p description's entry, and every upload nothing else names, so a later frame resolves them again.
     *
     * @details
     * - The pipelines stay with `ContentPrograms`: they are keyed by the program, the target's compatibility and the
     *   vertex LAYOUT - never by the geometry's identity - so a geometry coming back uploads its streams and reuses
     *   what it compiled.
     * - THE UPLOADS ARE SHARED, SO A GEOMETRY RELEASE NAMES ITS BUFFERS (`StreamEntry`): the shape's channels and
     *   primitives are dropped as `releaseStreams` drops them, and every other geometry that shares them is
     *   re-pointed at a hole - so the residency row falls now and the next frame uploads exactly what left.
     * - A REMEMBERED REFUSAL IS FORGOTTEN TOO: after an announcement the next frame must be free to try the bytes again
     *   (see `StreamEntry::failed`).
     * - THE RESIDENCY KEY IS FORGOTTEN AS WELL (F4): the next frame may claim and build the key again, and a claim
     *   still in flight over it becomes stale and cannot resurrect what the host let go (see `ResidencyClaims::forget`).
     *
     * @param description The geometry's shape as the frame named it (the same value a released `Geometry` answers).
     * @param held        The content lock proof (the caller holds the caches' lock).
     * @return Entries dropped: 1 when a cache entry left, 0 when nothing was resident (already released).
     */
    std::size_t releaseGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description, const ContentLock::Lock& held);

    /**
     * @brief Drops every upload of @p buffer (its identity, not its bytes) that this unit still holds.
     *
     * @details
     * - PER BUFFER, NOT PER GEOMETRY: a geometry that reads three buffers keeps the two nobody released, and the
     *   next frame re-uploads only the missing one. The geometry's entry stays (it is still live content) and is
     *   REPLACED by one whose bindings to @p buffer are holes - a frame still recording from the old entry keeps what it
     *   resolved (see `GeometryEntry`).
     * - THE ANNOUNCEMENT IS NOT A LIFETIME FACT (see `StreamEntry`): the table entry leaves now, so the residency
     *   numbers answer the question they are asked, while every VkBuffer a frame may still name is parked on the
     *   device's watermark.
     *
     * @param buffer The buffer's address, as `vn::Buffer` identity spells it.
     * @param held   The content lock proof (the caller holds the caches' lock).
     * @return Uploaded streams dropped (0 when no upload reads it - already released).
     */
    std::size_t releaseStreams(const void* buffer, const ContentLock::Lock& held);


    /**
     * @brief Ends every geometry entry and stream upload whose value nobody holds any more: the geometry half of the
     *        frame-end ownership sweep.
     *
     * @details
     * - GEOMETRIES BEFORE STREAMS, because withdrawing a geometry entry drops the bindings that keep its uploads
     *   alive: doing it in this order lets a stream whose only reader left be collected in THIS frame end (the
     *   report a host reads after the frame then says what it means).
     * - WHAT SAYS "NOBODY CAN ASK FOR THESE BYTES AGAIN": the entry's own weak handle lease. A geometry holds the value
     *   for the revision it is ON (`Geometry::description()` caches exactly one), a frame that is still recording
     *   holds whatever its commands were built with, and a collection memo or a host-held command list holds whatever
     *   it may draw again - so when the value ends, nothing can ever name its key again. The row does NOT hold the
     *   value (see `GeometryEntry`), which is what makes the end observable at all.
     * - A shape revision is a NEW IDENTITY (`Geometry::revision()` moves, the next `description()` builds the next
     *   value, `DescriptionCache` keeps one), so `releaseContent(Geometry)` can only ever name the CURRENT revision - a superseded one is
     *   unreachable from the host, and a dropped geometry has no object left to hand the verb at all. Ending them by
     *   holdings is the only spelling that a host does not have to participate in; without it, a host that regenerates
     *   a shape (`FpsOverlay::writePattern`) keeps one entry's streams and its own buffers per regeneration for the
     *   session's life.
     * - WHAT IT DELIBERATELY DOES NOT COVER: culling or hiding. Those do not move the revision, so the geometry still
     *   holds its description and the entry stays (F27 / F28 - becoming visible again retransmits nothing).
     * - WHERE AND WHY IT COSTS O(#resident entries): the frame's end, once; the cost is one lease read per entry,
     *   never a walk over content rows.
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return How many geometry entries were withdrawn (the stream sweep's count is not included).
     */
    std::uint32_t sweepUnheldGeometries(const ContentLock::Lock& held);

    /**
     * @brief Gets the uploaded-bytes numbers (see Progress).
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return The numbers at this moment.
     */
    Progress progress(const ContentLock::Lock& held) const noexcept;

    /**
     * @brief Gets the device's RESIDENCY TABLE: who may build a geometry, who may use it, and who has to copy it.
     *
     * @details
     * - THE DEVICE-LEVEL FACT TWO DRIVERS SHARE, exposed for the same reason `Device::targetTable()` is: a claim is
     *   about the DEVICE, not one frame, and a test that plays "the other driver" must be able to hold one (see
     *   `.ai/design/graphics-sessions.md` §3.1.4). The frame path asks it through `FrameAdmissions`; nothing outside this
     *   backend is promised this shape.
     *
     * @return The table (empty before `create`, cleared by `destroy`).
     */
    ResidencyClaims& residency() noexcept;
    /** @brief Gets the residency table for a reader that only reports on it (see the mutable overload). */
    const ResidencyClaims& residency() const noexcept;

  private:
    struct Impl;

    std::unique_ptr<Impl> impl;
};

VN_BACKEND_VK_NS_END
