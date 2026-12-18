#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include <volk.h>

#include <vine/Buffer.hpp>
#include <vine/RefCounted.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/ContentRefusal.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/ResidencyClaims.hpp>
#include <vine/backend_vk/internal/StreamKey.hpp>
#include <vine/graphics/DrawState.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/ImageInput.hpp>
#include <vine/graphics/MaterialValues.hpp>
#include <vine/graphics/ProgramVariant.hpp>
#include <vine/graphics/RetirementQueue.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/StateResolution.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief What the device builds for content and keeps between frames: compiled programs, uploaded streams, pipelines,
 *        the shared layouts and the sampled-image cache.
 *
 * @details
 * - WHY THIS IS THE DEVICE'S. Everything here is keyed by an identity the host owns (a program revision, a geometry
 *   revision, a `Buffer` revision) and costs real time to rebuild, so a second frame driver must FIND it rather than
 *   duplicate it: one compile per program revision, one upload per `Buffer` revision, one pipeline per
 *   (program, variant, target shape, state, vertex layout). That is what makes "two sessions" cost two frames' worth
 *   of work instead of two assets' worth.
 * - WHAT IT IS NOT. Nothing of the frame: no ring, no descriptor pool, no per-frame counters - those are
 *   `FrameScratch`'s, one per driver, because mixing two frames' slices is a correctness problem while sharing a
 *   compiled pipeline is the point (see `.ai/design/graphics-sessions.md` §3.1.3).
 * - THE PLANNER IS HERE, NOT IN THE RECORDER. `planCommand` / `planFullscreen` answer what a draw builds with (program, streams,
 *   pipeline, resolved state, texture slots) and nothing else: the warm-up and the frame head run the SAME
 *   resolution, so a frame cannot ask for something the warm-up would not have built - and the answers CROSS the seam
 *   as values (`FrameHead`), which is what lets the recording path take no lock.
 * - ONE LOCK, ONE OWNER OF THE HOT PATH (`G10`). The tables are edited only at a frame head or by a host verb; a frame
 *   holds `Lock` while it resolves everything it will draw, and `record` / `recordFullscreen` then work from the values in
 *   the plan. The lock's acquisitions are counted (`lockAcquisitions`), which is how a test states "a frame's cache
 *   cost does not grow with its draw packets".
 * - RELEASE IS A TWO-PART ANSWER. An announced release forgets the entry NOW (so residency numbers answer the
 *   question they are asked and the next frame uploads again) while the Vulkan objects park on the device's
 *   completion watermark (`setRetirement`) AND on the entry's own share count: every frame that resolved the entry
 *   holds a share (see `FrameBuilds::borrow`), so a release announced while another driver records destroys nothing
 *   that driver is about to submit. Without a queue they are destroyed immediately, which is correct before
 *   `initialize()` and during `shutdown` (both sit on an idle queue).
 * - WHO MAY BUILD A GEOMETRY IS THE DEVICE'S TABLE (F4). `ensureGeometry` asks `ResidencyClaims::admit` before it
 *   uploads a stream: a key this driver may build is uploaded into the cache's entry and PUBLISHED when the frame is
 *   proven complete (`FrameBuilds::publishAll`), a key another driver is building is COPIED for this frame and thrown
 *   away with it (`FrameBuilds`), and a resident key is used. So a driver never waits for another driver's FRAME over
 *   one geometry, and the copies are bounded: at most one per competitor, only on the frame in which two drivers
 *   first draw the same thing (`.ai/design/graphics-sessions.md` §2.4, §3.1.4). The frame HEAD is still one hold of
 *   this cache's lock - the admission decides who builds, not how many drivers may hold the tables.
 * - MEMORY MODEL, AS IT IS TODAY. Streams and staging copies live in HOST-VISIBLE coherent memory (`upload` asks
 *   `detail::createHostBuffer`, and the allocator takes the first host-visible type it finds). The other two kinds of
 *   resource already do what streams will: `ContentImages` allocates an image device-local and fills it through a host
 *   staging copy, and a target's attachments are device-local. Moving streams behind one staging copy is a KNOWN GAP,
 *   not a mechanism this class has: it is backlog `T67`, whose trigger is a measurement on a device whose memory types
 *   actually differ - on a software rasteriser the host-visible and device-local type is the same one, so no number in
 *   this tree can see the difference either way.
 *
 * @warning The lock is NOT recursive: a verb that takes `Lock&` must be called with the frame's hold, and a verb that
 *          takes its own lock (a release, `endFrame`, the progress readers) must not be called while a hold is alive.
 *          The rule is enforced by the signatures, not by a runtime check.
 *
 * @note LOCK ORDER. Where a verb holds this cache's lock and asks the residence table, the order is always
 *       cache-then-table; nothing holds the table's lock and asks this cache. `FrameBuilds::publishAll` takes only
 *       the table's, and its destructor takes this cache's without holding the table's, so the order is a property of
 *       the code and not of a comment a later edit may contradict.
 *
 * @see `ContentDraw` (the recorder that consumes the plans), `FrameScratch` (the frame's own half), `ResidencyClaims`
 *      (who may build a key), `FrameBuilds` (one frame's admissions and the copies it owns).
 */
class VN_BACKEND_VK_API ContentCaches final {
  public:
    /**
     * @brief One program revision's compiled modules.
     *
     * @details
     * - IT NAMES THE TEXT, IT DOES NOT HOLD IT (see `StreamEntry`): `source` is a weak handle, so a description the host
     *   let go is visible to the frame-end sweep instead of being kept alive by this row - which is what makes "this
     *   revision is nobody's any more" an answerable question.
     * - THE ROW'S KEY IS ITS IDENTITY (`ContentRef`, see `ref()`): the pipelines are keyed by the same value
     *   (`ContentPipelineKey::identity.program`), so withdrawal after the description ended reads nothing off a dead
     *   value - the key already says what this row was compiled for.
     *
     * A STAGE MAY BE ABSENT: the SDK's verbs allow any stage list (`clearStages`, a fragment-only file), so this value
     * answers what the text DID resolve and judges nothing. Whether that is enough is the pipeline's question (see
     * `buildPipeline`), because one description can be complete for one use and incomplete for another - a fragment-only
     * program is a whole full-screen program and no content program at all.
     */
    struct ProgramEntry {
        vn::weak_intrusive_ptr<const vn::graphics::ShaderProgramDescription> source;
        VkShaderModule                                    vertex{ VK_NULL_HANDLE };
        VkShaderModule                                    fragment{ VK_NULL_HANDLE };
        std::string                                       vertex_entry{ "main" };
        std::string                                       fragment_entry{ "main" };
        /// The vertex-input locations the compiled vertex stage declares (see SpirvModule::input_locations).
        std::vector<std::uint32_t>                        vertex_locations;
        /// Whether @c vertex_locations is the module's own answer; false keeps every geometry channel declared.
        bool                                              vertex_locations_known{ false };
        bool                                              failed{ false };

        /**
         * @brief Answers whether the vertex stage reads @p location.
         *
         * @details
         * - UNKNOWN MEANS YES (see SpirvModule::declaresInput): a pipeline narrows its vertex input only when the
         *   stage's own answer says it may.
         *
         * @param location The geometry channel's location.
         * @return true when the stage reads it, or when that is unknown.
         */
        [[nodiscard]] bool vertexStageReads(std::uint32_t location) const
        {
            return !vertex_locations_known || std::binary_search(vertex_locations.begin(), vertex_locations.end(), location);
        }
    };

    /**
     * @brief What stopped a graphics pipeline: the stages it was handed, or the driver (see `buildPipeline`).
     *
     * @details
     * - THE BUILDER WRITES IT ON EVERY FAILURE, because the two failures send a host to different places: `StageMissing`
     *   is a program whose text resolves no module for a stage the pipeline states (add the stage), while
     *   `DriverRefused` is a state the driver refused (see the loader's report). Reporting both under one code sends a
     *   host to the blend/depth state for a defect in the program.
     */
    enum class PipelineFailure : std::uint8_t
    {
        StageMissing,  // A program declares no module for a stage a graphics pipeline states; nothing reached the driver.
        DriverRefused, // vkCreateGraphicsPipelines answered a failure.
    };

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
     * - THE HOLD IS TYPED ON PURPOSE (`G4`). `RefCounted<Derived>` is CRTP and has no common base, so the honest
     *   spelling of "a weak handle of one of the two buffer kinds" is a variant of the two typed weak handles - not a
     *   type-erased pointer that would have to be cast back at every use.
     * - A REFUSED UPLOAD IS REMEMBERED (@ref failed), keyed by the revision it failed at: a broken upload costs one
     *   report, and a NEW revision is new bytes and therefore retries.
     */
    struct StreamEntry {
        /// The buffer the bytes came from, as a WEAK HANDLE: the entry names it and never keeps it alive (see the type's
        /// note). A hold here would answer "the buffer is alive" for as long as the entry exists, so the entry
        /// could never learn that the host dropped it.
        std::variant<vn::weak_intrusive_ptr<const vn::Buffer<float>>, vn::weak_intrusive_ptr<const vn::Buffer<std::uint32_t>>> source;
        /// The address the bytes came from, captured live at creation (kept for key/drop lookups after death).
        const void*   source_address{ nullptr };
        VkBuffer      buffer{ VK_NULL_HANDLE };
        MemorySlice   memory{};
        std::uint64_t revision{ 0 }; ///< The `source` revision these bytes are (see `StreamKey`).
        std::uint64_t bytes{ 0 };    ///< Bytes copied in (the entry's residency weight).
        bool          failed{ false };

        /** @brief Gets the address of the buffer these bytes came from (its key's source). */
        [[nodiscard]] const void* sourceAddress() const noexcept
        {
            return source_address;
        }

        /** @brief Gets whether nothing can ask for these bytes again - the buffer ended, or it moved past this revision. */
        [[nodiscard]] bool sourceIsStale() const noexcept
        {
            return std::visit(
                [this](const auto& leased) {
                    const auto buffer = leased.lock();
                    return buffer == nullptr || buffer->revision() != revision;
                },
                source);
        }

        /** @brief Gets the identity these bytes were uploaded for (see `StreamKey`). */
        [[nodiscard]] StreamKey key() const noexcept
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
        vn::weak_intrusive_ptr<const vn::graphics::GeometryDescription> source;
        std::vector<ChannelBinding>                  streams;
        std::vector<IndexBinding>                    indices;
        std::uint32_t                                vertex_count{ 0 };
        bool                                         failed{ false };
    };

    /**
     * @brief One built pipeline, held as a share so a frame that resolved it can keep it alive (see `borrow`).
     */
    struct PipelineHandle {
        VkPipeline pipeline{ VK_NULL_HANDLE };
    };

    /**
     * @brief THE CACHE'S ONE LOCK, held while a frame head resolves its content or a host verb edits the caches.
     *
     * @details
     * - WHY A PROOF TYPE AND NOT A PLAIN `std::unique_lock`: every verb that reads or writes the tables takes a
     *   `Lock&`, so "I am holding the cache lock" is enforced by the compiler at the call site instead of by a
     *   comment (`G4`). The lock is acquired through @ref lock, which counts the acquisition - the witness a test uses
     *   to show that a frame's cost does not grow with its draw packets.
     * - A FRAME HOLDS IT ONCE, at its head: `planCommand` / `planFullscreen` / `resolveTextures` run there, and everything
     *   the recording path needs afterwards is a value (see `FrameHead`).
     * - HOST VERBS (release, progress, `endFrame`) take it internally: they are announcements, not frame work.
     *
     * @warning Not recursive. Holding one and calling a verb that takes its own lock (for example @ref releaseGeometry)
     *          is a deadlock, so a verb that needs the caches takes `Lock&` and a verb that owns one does not.
     */
    class Lock final {
      public:
        /** @brief Takes over @p other's hold. */
        Lock(Lock&& other) noexcept = default;

        /** @brief Releases any hold this object had, then takes over @p other's. */
        Lock& operator=(Lock&& other) noexcept = default;

        Lock(const Lock&)            = delete;
        Lock& operator=(const Lock&) = delete;

        /** @brief Answers whether this object is holding the cache. */
        [[nodiscard]] explicit operator bool() const noexcept
        {
            return held_.owns_lock();
        }

      private:
        friend class ContentCaches;

        /** @brief Builds an unheld lock: only the cache itself may hand one out (see @ref lock). */
        Lock() noexcept = default;

        explicit Lock(std::unique_lock<std::mutex> held) noexcept
          : held_(std::move(held))
        {
        }

        std::unique_lock<std::mutex> held_{};
    };

    /**
     * @brief ONE FRAME'S DEALINGS WITH RESIDENCY: what it admitted, what it built instead of waiting, and what it
     *        BORROWS from the tables while it records.
     *
     * @details
     * - WHY THE FRAME OWNS THIS AND NOT THE CACHE. A claim is a promise that ends at a KNOWN point - the frame's
     *   completion evidence - so its owner must be the frame; a copy serves exactly one frame's commands and dies
     *   with it; and a BORROWED ENTRY is the entry the frame resolved, which a host may release while the frame is
     *   still recording (`R6`). Keeping all three here is what lets the recording path work from values and still hand
     *   everything back on every exit path (`G3`): the destructor WITHDRAWS what was not published, DISPOSES the copies
     *   and DROPS the borrows, so an abandoned frame leaves no key `Uploading` (`P1`), no bytes behind, and no entry
     *   the park has to keep waiting for.
     * - THE BORROW IS THE SECOND WINDOW OF A RELEASE (ADR-2026-11-24-residency-borrowing). A release erases the table's
     *   share and parks the objects behind `(the submission watermark, nobody still names the entry)`. `borrow` is how a
     *   frame says "I name this entry", so a `releaseContent` that lands mid-frame destroys nothing the recording frame
     *   is about to submit - and a frame that ends drops every share, which is what lets the park finally run.
     * - THREE ANSWERS, THREE LIFETIMES (see `ResidencyClaims::admit`). `Use` is remembered so the frame's later
     *   commands do not ask the table twice. `Build` is remembered AND its claim kept: `publishAll` publishes it when
     *   the frame completed, and a fill that FAILED never gets here - `ensureGeometry` lets the claim's own destructor
     *   return the key to `Absent`, so a refused fill can never publish itself. `Copy` is a detached entry this object
     *   owns for the rest of the frame.
     * - IT HOLDS CLAIMS AND SHARES, NOT POINTERS INTO THE CACHE: a host may release a geometry while this frame is in
     *   flight (R6 allows it), which moves the entry out of the cache's table. A claim is self-contained (a table, a key
     *   and a token), and a borrowed entry is a `shared_ptr` (see @ref borrow), so publishing after such a release is a
     *   counted `stale` answer and reading the entry is safe - instead of a read of freed memory.
     * - A COPY IS FRAME SCRATCH AFTER IT IS BUILT. Its uploads are counted in `Progress::stream_builds` (they were
     *   really uploaded) and they ARE resident - they went into the stream table, so every later reader of them shares
     *   the copy - while the copy itself is not a cache entry and never appears under its key.
     * - IT HOLDS NO VULKAN OBJECT, ONLY BOOKS AND SHARES. A claim, a borrowed entry and a copy are all values whose
     *   destruction is enough, which is why its destructor takes no lock and cannot run client code (see the callback
     *   rule in `.github/copilot-instructions.md`).
     * - THE PLANNER'S VERBS ARE PUBLIC because `ContentCaches::Impl` is a SIBLING nested type and the two cannot see
     *   each other's private half; the frame body is the caller of `publishAll` and of the destructor, and `entryOf`
     *   is how `ensureGeometry` answers "this frame already resolved it".
     *
     * @warning NOT thread-safe and NOT shared: one frame driver creates it, on the thread that drives that frame.
     *          The table it talks to IS shared (its own lock), which is the point.
     *
     * @note Publish on the frame's COMPLETION EVIDENCE, not when the head returns: the design's rule 2 is "not before
     *       the fill is provably complete", and this backend's evidence today is the frame's waited fence (a warm-up
     *       publishes when its transfer-only submit returns). A frame that returns without reaching that point - a
     *       refused command buffer, a failed submit - must let the destructor withdraw instead.
     *
     * @see `.ai/design/graphics-sessions.md` §2.4, §3.1.4 (F4).
     */
    class FrameBuilds final {
      public:
        /** @brief Builds a value that owns nothing and publishes nothing (a caller with no device). */
        FrameBuilds() noexcept;

        /**
         * @brief Builds the admissions of one frame, asked in the name of @p session.
         *
         * @param session The frame driver's id (see `ResidencyClaims::FrameDriverId`).
         */
        explicit FrameBuilds(ResidencyClaims::FrameDriverId session) noexcept;

        /** @brief Withdraws every unresolved claim and drops every copy (see the class note). */
        ~FrameBuilds();

        /** @brief Takes over @p other's admissions; @p other is left empty. */
        FrameBuilds(FrameBuilds&& other) noexcept;

        /** @brief Settles what this object held, then takes over @p other's admissions. */
        FrameBuilds& operator=(FrameBuilds&& other) noexcept;

        FrameBuilds(const FrameBuilds&)            = delete;
        FrameBuilds& operator=(const FrameBuilds&) = delete;

      public:
        /** @brief Gets the id this frame asks the residence table in (see `ResidencyClaims::FrameDriverId`). */
        [[nodiscard]] ResidencyClaims::FrameDriverId session() const noexcept;

        /** @brief Gets what this frame already resolved for @p ref, or null (no second table ask). */
        [[nodiscard]] GeometryEntry* entryOf(const vn::graphics::ContentRef& ref) const noexcept;

        /** @brief Remembers a `Use` answer: @p entry is the cache's resident entry for @p ref. */
        void noteUsed(const vn::graphics::ContentRef& ref, GeometryEntry& entry);

        /**
         * @brief Remembers a `Build` answer: @p claim settles at the frame's completion evidence (see the class note).
         *
         * @param claim The table's ticket (moved in).
         */
        void noteClaim(ResidencyClaims::Claim claim);

        /**
         * @brief Remembers a `Copy` answer: takes ownership of @p copy and answers the entry this frame uses.
         *
         * @param ref  The identity the copy was built for (the frame's later commands look it up by this).
         * @param copy The detached entry (its `source` names the shape; the frame's own value keeps it alive).
         * @return The entry this frame names; owned by this object until it is destroyed.
         */
        [[nodiscard]] GeometryEntry* noteCopy(const vn::graphics::ContentRef& ref, GeometryEntry copy);

        /**
         * @brief Keeps @p entry alive until this frame ends: the frame resolved it, so a release may not destroy it.
         *
         * @details
         * - ONE SHARE PER ENTRY, NOT PER DRAW (`G10`): a frame that draws one geometry two hundred times takes one
         *   share, because the list is deduplicated by the entry's address. The entries a frame resolves are few (one
         *   per distinct geometry, texture, instance buffer and pipeline), so the probe is a short walk.
         * - IT TAKES A TYPE-ERASED `shared_ptr<const void>` because the four kinds of entry this backend retains have
         *   nothing in common but their lifetime - the frame never reads one through this list, it only keeps it.
         *
         * @param entry The entry to keep (empty is ignored).
         */
        void borrow(const std::shared_ptr<const void>& entry);

        /**
         * @brief Publishes every claim this frame holds: the fills they name are provably complete.
         *
         * @details
         * - EVERY CLAIM HERE NAMES A USABLE FILL: a build that failed never records one (its ticket returns the key to
         *   `Absent` where the failure happened), so publishing them all cannot make a broken entry `Resident`.
         * - A CLAIM WHOSE KEY A HOST RELEASED in the meantime answers `stale` instead - the documented, counted
         *   outcome, not an error (see `ResidencyClaims::Numbers::stale`).
         * - Idempotent: a published claim is empty, and the destructor's withdrawal of an empty claim does nothing.
         */
        void publishAll();

      private:
        void reset() noexcept;

        ResidencyClaims::FrameDriverId                               session_{ 0 };
        std::unordered_map<vn::graphics::ContentRef, GeometryEntry*> resolved_{};
        std::vector<ResidencyClaims::Claim>                          claimed_{};
        std::vector<std::unique_ptr<GeometryEntry>>                 copies_{};
        std::vector<std::shared_ptr<const void>>                     borrowed_{}; // The entries this frame named (see borrow).
    };

    /**
     * @brief What the caches have built, what they let go and what they hold now.
     *
     * @details
     * - CUMULATIVE, EXCEPT THE TWO `live` FIELDS: a frame's own numbers are the difference of two cumulative ones
     *   (see FrameUploads), while residency is a question about NOW (see ResidencyLedger).
     * - `streams_live` / `stream_bytes_live` count DISTINCT UPLOADED BUFFERS, not geometries and not readers: two
     *   geometries reading one arena, and two channels slicing it, are one entry and one row of bytes. A released
     *   `Buffer` takes its entry and nothing else - the geometries that read it keep their other bindings.
     * - `pipelines_live` is what the residency ledger calls the compiled halves - the pipelines ARE that kind here.
     *
     * @note The frame scratch's numbers (the ring and the descriptor sets) are NOT here: they belong to the driver,
     *       and `Device::contentCacheCounters()` composes both halves into one answer.
     * @note A COMPETITOR'S TEMPORARY COPY COUNTS IN THE CUMULATIVE FIELDS ONLY: it was a real upload
     *       (`stream_builds` / `stream_bytes`), but it never enters these tables, so it is not live - and disposing it
     *       is not a release announcement, so `stream_releases` stays unmoved (see `FrameBuilds`).
     */
    struct Progress {
        std::uint64_t stream_builds{ 0 };     ///< Uploaded vertex/index buffers, cumulative.
        std::uint64_t stream_bytes{ 0 };      ///< Bytes those buffers copied, cumulative.
        std::uint64_t stream_releases{ 0 };   ///< Stream buffers a release let go, cumulative.
        std::uint64_t program_builds{ 0 };    ///< Program revisions compiled (both stages), cumulative.
        std::uint64_t pipeline_builds{ 0 };   ///< Pipelines created, cumulative (= pipelinesCreated()).
        std::uint64_t pipeline_releases{ 0 }; ///< Pipelines destroyed by a program's release, cumulative.
        std::uint32_t streams_live{ 0 };      ///< Uploaded buffers resident NOW.
        std::uint64_t stream_bytes_live{ 0 };
        std::uint32_t pipelines_live{ 0 }; ///< Pipelines resident NOW.
    };

  public:
    /** @brief Builds empty caches; nothing exists until @ref create. */
    ContentCaches();

    /** @brief Releases every Vulkan object these caches own (see @ref destroy). */
    ~ContentCaches();

    ContentCaches(const ContentCaches&)            = delete;
    ContentCaches& operator=(const ContentCaches&) = delete;

  public:
    /**
     * @brief Creates the layouts, the compiled-program cache's pipeline cache and the image cache over @p device.
     *
     * @details
     * - Called by the device once its logical device and memory pool exist; on failure nothing is left behind, so the
     *   caller may simply refuse to come up. The descriptor pool and the uniform ring are NOT created here: they are
     *   the frame's (`FrameScratch::create`), which is what lets a second driver exist without a second asset cache.
     *
     * @param table               The device's entry points (volk table).
     * @param device              The logical device.
     * @param allocator           The device's memory pool (every stream is a slice of it).
     * @param uniform_alignment   `minUniformBufferOffsetAlignment` of the device (0 selects 256, the Vulkan minimum).
     * @param pipeline_cache_data A cache a previous session got out of @ref pipelineCacheBytes (empty starts cold).
     * @return true when every layout, the pipeline cache and the image cache exist.
     */
    [[nodiscard]] bool create(const VolkDeviceTable&     table,
                              VkDevice                   device,
                              MemoryAllocator&           allocator,
                              std::uint32_t              uniform_alignment,
                              std::span<const std::byte> pipeline_cache_data = {});

    /** @brief Destroys every object these caches own (idempotent; safe before @ref create). */
    void destroy() noexcept;

    /** @brief Answers whether the caches are up (a device and its entry points exist). */
    [[nodiscard]] bool ready() const noexcept;

    /**
     * @brief Gets the device's entry points, for a caller that records commands against the same device.
     *
     * @return The table `create` was given (all null before @ref create).
     */
    [[nodiscard]] const VolkDeviceTable& table() const noexcept;

    /**
     * @brief Hands these caches the device's park seam, so a release can be deferred.
     *
     * @details
     * - THE DEVICE DECIDES WHEN A RELEASED OBJECT MAY GO; the caches only say what it is. A released entry leaves
     *   the table immediately, while the Vulkan objects behind it live until the device's watermark has passed the
     *   frame that could still name them - which is what makes `releaseContent` legal while another session frames.
     * - Pass an empty function during teardown: a device that is going away has idled its queue and must destroy, not
     *   park.
     * - IT ALSO HANDS THE SAME SEAM TO THE IMAGE CACHE, so a released texture and a released stream are dated against
     *   the same evidence rather than two clocks that could disagree.
     *
     * @param park What to do with an object a frame may still name (empty destroys immediately).
     */
    void setRetirement(ContentImages::ParkFn park);

    /**
     * @brief States whether this device answers `VK_EXT_pipeline_creation_feedback` (core in Vulkan 1.3).
     *
     * @details
     * - THE ONE OBSERVABLE THAT SAYS A CACHE HELPED: with it enabled, every `vkCreateGraphicsPipelines` call reports
     *   whether the driver served the pipeline from the cache; without it, "the cache is not helping" and "the cache is
     *   not wired" are indistinguishable from outside. It is a SETTING because the extension is the device's to offer.
     *
     * @param on Whether creation feedback is enabled for this device.
     */
    void setCreationFeedback(bool on) noexcept;

    /**
     * @brief Sets how wide a rasterised line may be (the device's `lineWidthRange[1]`).
     *
     * @details
     * - A pass' line-width override is a viewing switch (see PassRenderState::lineWidth) and the host may ask for
     *   more than the device allows; this is the number the recorder clamps every `vkCmdSetLineWidth` to.
     *
     * @param max_line_width The widest line the device accepts, in pixels (1 when it accepts only 1).
     */
    void setLineWidthLimit(float max_line_width) noexcept;

    /** @brief Gets the widest line the device accepts, in pixels (see @ref setLineWidthLimit). */
    [[nodiscard]] float lineWidthLimit() const noexcept;

    /** @brief Gets `minUniformBufferOffsetAlignment` as `create` received it (0 became 256). */
    [[nodiscard]] std::uint32_t uniformAlignment() const noexcept;

    /** @brief Gets set 0's layout of a content program (borrowed by the frame scratch, which allocates against it). */
    [[nodiscard]] VkDescriptorSetLayout contentSetLayout() const noexcept;
    /** @brief Gets set 1's layout of a content program. */
    [[nodiscard]] VkDescriptorSetLayout drawSetLayout() const noexcept;
    /** @brief Gets set 0's layout of a full-screen program. */
    [[nodiscard]] VkDescriptorSetLayout fullscreenSetLayout() const noexcept;
    /** @brief Gets the two-set pipeline layout every content pipeline is built with. */
    [[nodiscard]] VkPipelineLayout contentPipelineLayout() const noexcept;
    /** @brief Gets the one-set pipeline layout every full-screen pipeline is built with. */
    [[nodiscard]] VkPipelineLayout fullscreenPipelineLayout() const noexcept;

    /**
     * @brief Gets how many `VkPipeline` objects these caches built over their lifetime.
     *
     * @details
     * - THE COUNTER THE RESIZE RULE IS OBSERVED WITH: a frame drawn again after an extent change must leave it where
     *   it was (a pipeline is keyed by the attachment SHAPE and states no extent), while a shape change or a new
     *   program moves it.
     *
     * @return Pipelines created since @ref create (0 after a failure that built none).
     */
    [[nodiscard]] std::uint64_t pipelinesCreated() const noexcept;

    /** @brief Gets how many pipelines the driver reported as served from the cache (see @ref setCreationFeedback). */
    [[nodiscard]] std::uint64_t pipelineCacheHits() const noexcept;

    /** @brief Answers whether the driver REFUSED the cache a previous session left (see @ref create). */
    [[nodiscard]] bool pipelineCachePreloadRefused() const noexcept;

    /** @brief Answers whether a previous session's cache was HANDED to the driver (`pInitialData` was set). */
    [[nodiscard]] bool pipelineCachePreloadHanded() const noexcept;

    /**
     * @brief Gets the pipeline cache's bytes as the device's driver would reload them (empty when there is no cache).
     *
     * @details
     * - THE OTHER HALF OF `create`'s `pipeline_cache_data`: what this session accumulated is read out HERE and handed
     *   to whoever persists it (the device's PipelineCacheFile). Asking a driver for its cache is not free, so this is
     *   called once, when a session ends - not per frame.
     *
     * @return The blob (`vkGetPipelineCacheData`'s bytes), or empty when the cache could not be created or is empty.
     */
    [[nodiscard]] std::vector<std::byte> pipelineCacheBytes() const;

    /** @brief Gets the numbers (see Progress). */
    [[nodiscard]] Progress progress() const;

    /** @brief Gets the sampled-image cache's numbers (see ContentImages::Progress). */
    [[nodiscard]] ContentImages::Progress imageProgress() const;

    /**
     * @brief Both halves of the content numbers, read under ONE hold (what a frame's books ask for).
     */
    struct Numbers {
        Progress                content{}; ///< Streams, programs and pipelines (see @ref Progress).
        ContentImages::Progress images{};  ///< Sampled images (see ContentImages::Progress).
    };

    /**
     * @brief Gets both halves under one acquisition (see @ref Numbers).
     *
     * @return The numbers; `content` and `images` describe the same instant.
     */
    [[nodiscard]] Numbers numbers() const;

    /**
     * @brief Sets the largest anisotropy factor the device honours (see ContentImages::setMaxAnisotropy).
     *
     * @param max_anisotropy The device's `maxSamplerAnisotropy`, or 1 when the feature is not enabled.
     */
    void setMaxAnisotropy(float max_anisotropy) noexcept;

    /**
     * @brief Sets the largest texture side the device creates, so a bigger texture is refused by name (see
     *        ContentImages::setMaxTextureExtent).
     *
     * @param max_extent The device's smallest 2-D / cube image dimension, or 0 when nothing was answered.
     */
    void setMaxTextureExtent(std::uint32_t max_extent) noexcept;

    /**
     * @brief Sets the largest LOD bias the device honours (see ContentImages::setMaxSamplerLodBias).
     *
     * @param max_lod_bias The device's `maxSamplerLodBias` (the number `Capabilities::limits` reports).
     */
    void setMaxSamplerLodBias(float max_lod_bias) noexcept;

    /**
     * @brief Sets how many distinct sampler states the device can hold at once (see ContentImages::setMaxSamplerCount).
     *
     * @param max_samplers The device's `maxSamplerAllocationCount`, or 0 when nothing was answered.
     */
    void setMaxSamplerCount(std::uint32_t max_samplers) noexcept;

    /** @brief Gets how many times the cache lock was acquired over this device's lifetime (see @ref Lock). */
    [[nodiscard]] std::uint64_t lockAcquisitions() const noexcept;

    /**
     * @brief Gets how many of those acquisitions had to WAIT for another holder (see @ref Lock and FrameLocking).
     *
     * @details
     * - THE HALF A CONTENTION CLAIM NEEDS: `lockAcquisitions()` says how often the lock was asked for, and this says
     *   how often the asker blocked - a steady single-engine loop is where zero is expected, and a number that grows
     *   there is what a regression would show.
     *
     * @return The waits, cumulative (atomic; reading it takes no lock).
     */
    [[nodiscard]] std::uint64_t lockWaits() const noexcept;

    /**
     * @brief Gets the device's RESIDENCE TABLE: who may build a geometry, who may use it, and who has to copy it.
     *
     * @details
     * - THE DEVICE-LEVEL FACT TWO DRIVERS SHARE, exposed for the same reason `Device::targetTable()` is: a claim is
     *   about the DEVICE, not one frame, and a test that plays "the other driver" must be able to hold one (see
     *   `.ai/design/graphics-sessions.md` §3.1.4). The frame path asks it through `FrameBuilds`; nothing outside this
     *   backend is promised this shape.
     *
     * @return The table (empty before `create`, cleared by `destroy`).
     */
    [[nodiscard]] ResidencyClaims& residence() noexcept;
    /** @brief Gets the residence table for a reader that only reports on it (see the mutable overload). */
    [[nodiscard]] const ResidencyClaims& residence() const noexcept;

    /**
     * @brief Takes the cache's one lock (see @ref Lock): the frame head holds it while it resolves its content.
     *
     * @return The hold; it releases the cache when it goes out of scope.
     */
    [[nodiscard]] Lock lock() const;

    /**
     * @brief Drops @p description's entry, and every upload nothing else names, so a later frame resolves them again.
     *
     * @details
     * - The pipelines stay: they are keyed by the program, the target's compatibility and the vertex LAYOUT - never
     *   by the geometry's identity - so a geometry coming back uploads its streams and reuses what it compiled.
     * - THE UPLOADS ARE SHARED, SO A GEOMETRY RELEASE NAMES ITS BUFFERS (`StreamEntry`): the shape's channels and
     *   primitives are dropped as `releaseContent(Buffer)` drops them, and every other geometry that shares them is
     *   re-pointed at a hole - so the residency row falls now and the next frame uploads exactly what left.
     * - A REMEMBERED REFUSAL IS FORGOTTEN TOO: after an announcement the next frame must be free to try the bytes again
     *   (see `StreamEntry::failed`).
     * - THE RESIDENCE KEY IS FORGOTTEN AS WELL (F4): the next frame may claim and build the key again, and a claim
     *   still in flight over it becomes stale and cannot resurrect what the host let go (see `ResidencyClaims::forget`).
     *
     * @param description The geometry's shape as the frame named it (the same value a released `Geometry` answers).
     * @return Entries dropped: 1 when a cache entry left, 0 when nothing was resident (already released).
     */
    std::size_t releaseGeometry(const vn::graphics::GeometryDescription* description);

    /**
     * @brief Drops @p description's compiled modules and every pipeline built from them.
     *
     * @param description The program's text as the frame named it.
     * @return Entries dropped: the program plus the pipelines keyed by it (0 when nothing was resident).
     */
    std::size_t releaseProgram(const vn::graphics::ShaderProgramDescription* description);

    /**
     * @brief Drops every upload of @p buffer (its identity, not its bytes) that the cache still holds.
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
     * @return Uploaded streams dropped (0 when no upload reads it - already released).
     */
    std::size_t releaseStreams(const void* buffer);

    /**
     * @brief Resolves one draw packet's texture bindings into @p plan, recording every upload that is missing on
     *        @p commands; the frame-level stand-in facts land on @p head.
     *
     * @details
     * - THE FRAME HEAD'S TEXTURE HALF: a slot the material names is uploaded here (the copy is legal only outside a
     *   rendering instance, which is where the head runs), and a slot it does not name answers the 1x1 stand-in with
     *   `present == false`. A texture the cache cannot serve is reported through @p refusal and stays absent.
     * - THE FRAME-LEVEL FACTS ARE THE HEAD'S: the stand-in's view and sampler and the shadow sampler are the same for
     *   every call of one frame, so they are resolved onto @p head and the recording reads them from there. The slots
     *   are per call and stay in @p plan.
     *
     * @param material The material to resolve (its slots are read; null means "no material", everything absent).
     *                 Each slot's kind and transfer function are checked against its slot identity (graphics-
     *                 material.md §2.9); a mismatch clears that slot's presence bit and reports.
     * @param commands The frame's command buffer (uploads are recorded before any rendering instance begins).
     * @param head     The frame's head (its stand-in view/sampler and shadow sampler are (re)filled here).
     * @param plan     Receives the slots (cleared on entry).
     * @param refusal  Receives the first reason a texture could not be served (kept when already refused).
     * @param held     The cache lock (see @ref Lock).
     * @param batch    The driver recording the uploads (see @ref ContentImages::BatchId).
     * @param builds   This frame's book: every image entry served here is BORROWED for the frame's life.
     * @param tally    Receives the barriers the uploads recorded (see `RecordingTally`), or null.
     */
    void resolveTextures(const vn::graphics::MaterialDescription* material,
                         VkCommandBuffer                          commands,
                         FrameHead&                               head,
                         FrameHead::DrawPlan&                     plan,
                         ContentRefusal&                          refusal,
                         const Lock&                              held,
                         ContentImages::BatchId                   batch,
                         FrameBuilds&                             builds,
                         RecordingTally*                          tally = nullptr);

    /**
     * @brief Resolves a full-screen pass' IMPORTED inputs, in declaration order, into the bindings after its source.
     *
     * @details
     * - THE DECLARATION DECIDES WHAT IS BOUND, THE SOURCE DECIDES WHERE: the imported textures of the pass' input
     *   list take the sampler bindings the source's picture set leaves free - its colour attachments at 0..C-1 and
     *   its sampleable depth picture at C (see ContentDraw::FullscreenSource) - so the first import sits at C, or at
     *   C+1 when a depth picture takes C. The RECORDER places them, because it is the party that knows the picture
     *   set; this verb resolves each texture the way a material slot is resolved: uploaded (or found resident) on the
     *   frame's command buffer, its entry borrowed for the frame, its declared sampler state built when it names one.
     *   The recording path therefore reads a value and asks no cache (`C3`).
     * - THE SPAN IS THE CAP: a full-screen set offers `kFullscreenSamplerBindings` sampler bindings in total, so a
     *   pass declaring more imports than that is refused here (`vk.content.screen_import_skipped`) and the extras
     *   sample the stand-in - a declaration past the ABI's span is never silently satisfied.
     * - ONE ABSENT SLOT IS NOT A SKIPPED DRAW (the material path's rule): a texture the cache cannot serve, or one
     *   that is not complete yet, stays the stand-in and the refusal names the cause.
     *
     * @param inputs   The pass' declared inputs, resolved for this frame (`FrameDescription::Pass::inputs`).
     * @param commands The frame's command buffer (uploads are recorded here, outside any rendering instance).
     * @param head     The frame's stand-in and samplers (see @ref resolveTextures).
     * @param plan     Receives the import bindings (`plan.imports` / `plan.import_count`).
     * @param refusal  Receives the first reason an import is not bound.
     * @param held     The caller's cache-lock proof (see Lock).
     * @param batch    The driver recording the uploads (see @ref ContentImages::BatchId).
     * @param builds   This frame's book: every image entry served here is BORROWED for the frame's life.
     * @param tally    Receives the barriers the uploads recorded, or null.
     */
    void resolveImports(std::span<const vn::graphics::ImageSource> inputs,
                        VkCommandBuffer                              commands,
                        FrameHead&                                   head,
                        FrameHead::DrawPlan&                         plan,
                        ContentRefusal&                              refusal,
                        const Lock&                                  held,
                        ContentImages::BatchId                       batch,
                        FrameBuilds&                                 builds,
                        RecordingTally*                              tally = nullptr);

    /** @brief Gets whether @p batch recorded a texture copy into a command buffer that has not been waited for yet. */
    [[nodiscard]] bool hasPendingUploads(ContentImages::BatchId batch) const;

    /**
     * @brief Drops @p texture's uploaded image (see ContentImages::releaseTexture).
     *
     * @param texture Texture whose image leaves the cache (borrowed; the host keeps the object).
     * @return true when the cache answered.
     */
    [[nodiscard]] bool releaseTexture(const vn::graphics::Texture& texture);

    /**
     * @brief Closes one driver's texture-upload batch, with the outcome its fence reported.
     *
     * @details
     * - THE ONE PLACE THE TWO OUTCOMES MEET (see `ContentImages::batchCompleted` / `batchAbandoned`): a batch whose
     *   submission completed publishes what it copied; a batch that never reached the queue publishes nothing and its
     *   pending entries are parked. Both take this cache's lock, because the image table is part of it.
     * - THE CALLER ALWAYS CLOSES ITS BATCH, on every path out of a frame or a warm-up: a batch left open keeps its
     *   pending entries invisible to every other driver and its staging buffers alive.
     * - A FRAME'S END IS ALSO WHERE OWNERSHIP IS SETTLED: every upload nothing outside the stream table names any more
     *   is withdrawn here (see `sweepUnheldStreams`), after the geometry sweep that dropped the bindings which named it.
     *   The batch's outcome does not enter the question, because holdings are a host fact, not a submission's.
     *
     * @param batch     The driver whose command buffer was recorded (see ContentImages::BatchId).
     * @param completed Whether that command buffer ran to completion.
     */
    void endFrame(const ContentImages::BatchId batch, bool completed) noexcept;

    /**
     * @brief Resolves ONE CONTENT COMMAND into @p plan: its program, streams, pipeline and resolved state, building
     *        each on a miss.
     *
     * @details
     * - ONE PLAN PER COMMAND, and its twin @ref planScreen resolves a full-screen packet as a whole: the two differ in
     *   what they TAKE (a command that draws geometry, a packet that draws one triangle), which is why they are two
     *   names rather than one overloaded verb a reader has to disambiguate by parameter type (`G4`).
     * - THE ONE RESOLUTION the recorder and the warm-up share: "what does this command draw with" is answered here
     *   once, so a warm-up cannot build something the frame would not ask for (and vice versa).
     *
     * @param command           The command to resolve.
     * @param pass              The pass drawing it (its program override and state are read).
     * @param default_program   The program content without one of its own is drawn with, or null.
     * @param compatibility     The target's pipeline compatibility (the attachment formats and the colour count).
     * @param plan              Receives what was resolved (untouched when this answers false).
     * @param refusal           Receives the reason a command could not be resolved, with its code and category.
     * @param held              The cache lock (see @ref Lock).
     * @param builds            This frame's admissions (see @ref FrameBuilds): the geometry is admitted once per frame
     *                          and a key another driver is building is copied instead of waited for.
     * @return true when the command can be recorded.
     */
    [[nodiscard]] bool planCommand(const vn::graphics::DrawItem&                  command,
                                   const vn::graphics::PassDraw&                       pass,
                                   const vn::graphics::ShaderProgramDescription*       default_program,
                                   const vn::graphics::RenderPassCompatibility& compatibility,
                                   FrameHead::DrawPlan&                                plan,
                                   ContentRefusal&                                     refusal,
                                   const Lock&                                         held,
                                   FrameBuilds&                                        builds);

    /**
     * @brief Resolves ONE FULL-SCREEN DRAW into @p plan: its fragment program, pipeline and resolved state.
     *
     * @details
     * - THE PACKET IS THE UNIT here (a full-screen draw has no geometry, material or streams), so this fills the plan's
     *   shared half - pipeline and resolved state - and leaves the content payload empty. It is the twin of
     *   @ref planCommand, not an overload of it: the two answer different questions about different grains.
     * - THE DEPTH POLICY IS FORCED OFF for this kind (see the implementation): a full-screen triangle is at the far
     *   plane under reverse-Z, and the destination's depth is not the content's business.
     *
     * @param draw              The full-screen draw (its fragment program is read).
     * @param pass              The pass drawing it (state is read).
     * @param compatibility     The destination's pipeline compatibility (the attachment formats and the colour count).
     * @param plan              Receives what was resolved.
     * @param refusal           Receives the reason the draw could not be resolved, with its code and category.
     * @param held              The cache lock (see @ref Lock).
     * @param builds            This frame's book: the pipeline this resolves is borrowed for the frame's life.
     * @return true when the draw can be recorded.
     */
    [[nodiscard]] bool planFullscreen(const vn::graphics::DrawPacket&              draw,
                                      const vn::graphics::PassDraw&                pass,
                                      const vn::graphics::RenderPassCompatibility& compatibility,
                                      FrameHead::DrawPlan&                         plan,
                                      ContentRefusal&                              refusal,
                                      const Lock&                                  held,
                                      FrameBuilds&                                 builds);

  private:
    struct Impl;

    std::unique_ptr<Impl> impl;
};

VN_BACKEND_VK_NS_END
