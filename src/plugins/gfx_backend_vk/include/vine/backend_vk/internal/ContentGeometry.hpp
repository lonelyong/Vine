#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <variant>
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
#include <vine/backend_vk/internal/StreamKey.hpp>
#include <vine/graphics/Geometry.hpp>

VN_BACKEND_VK_NS_BEGIN

class FrameAdmissions;
struct BarrierTally;

/**
 * @brief THE DEVICE'S GEOMETRY RESIDENCY: geometry revisions, the uploaded stream bytes their channels and
 *        primitives read, and the admission table that says which driver may build one.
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
 *   key leaves the table when its entry does (`releaseGeometry` forgets, `destroy` clears). The map stays the
 *   TRUTH - a table that names a key this map does not hold is repaired, never trusted (see `ensureGeometry`).
 * - MEMORY MODEL (`T67`). Streams live in DEVICE-LOCAL memory (`MemoryPurpose::Stream`): on a discrete GPU a
 *   host-visible type is system memory the vertex fetch would cross PCIe for on EVERY draw, which is the measured
 *   bottleneck a 2.1M-triangle STL hit in MeshStudio. Where the device's device-local type is also host-visible
 *   (integrated, ReBAR) the host writes the stream through `map()` directly; otherwise the bytes go through a
 *   host-visible staging buffer and a `vkCmdCopyBuffer` RECORDED ON THE FRAME'S COMMAND BUFFER at the frame head
 *   (the `ContentImages` shape). A stream is PENDING in its driver's batch until that batch completes
 *   (`batchCompleted`), exactly as a texture is: a frame whose submission failed publishes nothing and the next
 *   frame uploads again. A host-written stream simply records no copy in the batch (no staging buffer, no barrier).
 * - RELEASE IS A TWO-PART ANSWER. An announced release forgets the entry NOW (so residency numbers answer the
 *   question they are asked and the next frame uploads again) while the Vulkan objects park on the device's
 *   completion watermark (`setRetirement`) AND on the entry's own share count: every frame that resolved the entry
 *   holds a share (see `FrameAdmissions::borrow`), so a release announced while another driver records destroys
 *   nothing that driver is about to submit. Without a park seam they are destroyed immediately, which is correct
 *   before `initialize()` and during `shutdown` (both sit on an idle queue).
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
        VkBuffer      buffer{ VK_NULL_HANDLE };
        MemorySlice   memory{};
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
        std::vector<ChannelBinding>                       streams;
        std::vector<IndexBinding>                         indices;
        std::uint32_t                                     vertex_count{ 0 };
        bool                                              failed{ false };
    };

    /**
     * @brief What this unit has uploaded, what it let go and what it holds now (see `ContentCaches::Numbers`).
     *
     * @details
     * - CUMULATIVE, EXCEPT THE TWO `live` FIELDS: a frame's own numbers are the difference of two cumulative ones
     *   (see FrameUploads), while residency is a question about NOW (see ResidencyLedger).
     * - `streams_live` / `stream_bytes_live` count DISTINCT UPLOADED BUFFERS, not geometries and not readers: two
     *   geometries reading one arena, and two channels slicing it, are one entry and one row of bytes. A released
     *   `Buffer` takes its entry and nothing else - the geometries that read it keep their other bindings. The live
     *   totals are maintained incrementally where the stream table changes (review 55), so reading them is O(1), not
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
    };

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
    [[nodiscard]] bool create(const VolkDeviceTable& table, VkDevice device, MemoryAllocator& allocator, const ContentLock::Lock& held);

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
     * - A REFUSED BUILD IS REMEMBERED: an entry that could not be uploaded answers null from then on, so a broken
     *   geometry is reported once instead of failing the same way every frame. Its claim is NOT published - `Resident`
     *   has to mean "usable" - so the key returns to `Absent` and the next frame may claim it again (it then finds the
     *   remembered refusal and answers null without uploading).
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
     * @brief Resolves an INSTANCE stream: the per-instance model matrices a command reads at locations 12-15.
     *
     * @details
     * - IT IS ONE MORE READER OF UPLOADED BYTES (`StreamEntry`), not a second mechanism (`G1` / `G6`): its key is
     *   already `(buffer, revision)`, its bytes are already the WHOLE buffer, and `first_instance` / `instance_count`
     *   are DRAW arguments - so one upload serves every draw that reads the buffer.
     * - AN EMPTY TRANSFORM LIST IS A REFUSAL, NOT A HOLE: a command that says "draw instanced" and carries no matrix
     *   cannot be drawn, while an empty CHANNEL is a segment the host has not filled yet (see `fillStreams`).
     * - A REFUSED UPLOAD IS REMEMBERED BY `ensureStream` at the revision it failed at (`G11`, review 19 `Z13`), so a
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
     * - A shape revision is a NEW IDENTITY (`Geometry::bumpRevision` builds the next description, `DescriptionCache`
     *   keeps one), so `releaseContent(Geometry)` can only ever name the CURRENT revision - a superseded one is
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
