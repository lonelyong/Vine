#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentBatch.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/ContentPark.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/graphics/Sampler.hpp>
#include <vine/graphics/Texture.hpp>

VN_BACKEND_VK_NS_BEGIN

struct BarrierTally;

/**
 * @brief Gets the format features a sampled texture image needs: sampling it and copying bytes into it.
 *
 * @details
 * - A texture is created with `TRANSFER_DST | SAMPLED` usages; Vulkan requires the device's format features to back
 *   both - `VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT` for the image view and
 *   `VK_FORMAT_FEATURE_TRANSFER_DST_BIT` for `vkCmdCopyBufferToImage`
 *   (`VUID-vkCmdCopyBufferToImage-dstImage-01997`). The mask mirrors the usages the cache creates with, so "this
 *   device can upload that format" and "the image asks for a format feature it does not have" cannot disagree.
 *
 * @return The OR of the two format feature bits.
 */
std::uint32_t textureFormatFeatures() noexcept;

/**
 * @brief Answers whether @p optimal_tiling_features (a `VkFormatProperties::optimalTilingFeatures` value) serves every
 *        use a texture upload has.
 *
 * @param optimal_tiling_features The device's answer for one format.
 * @return true when every bit of @ref textureFormatFeatures() is present.
 */
bool supportsTextureFormat(std::uint32_t optimal_tiling_features) noexcept;

/**
 * @brief The content path's sampled images: `Texture` objects uploaded once per revision, the stand-ins absent slots
 *        bind, and the upload batches that fill them.
 *
 * @details
 * - WHAT IT OWNS. A `VkImage`, the `MemorySlice` it is bound into and a `VkImageView` per texture REVISION (keyed by
 *   the texture's IDENTITY - `Texture::ref()`, its `(id, revision)` - with a WEAK HANDLE of it so an entry can learn
 *   that the texture ended), and the 1x1 white 2D and cube images every absent material slot is bound to. The memory
 *   itself is the device pool's (see MemoryAllocator), not this cache's. The device samplers that read these images
 *   are `SamplerCache`'s (borrowed here and kept under the same `ContentLock`), so the image lifecycle names none of
 *   the sampler limits or validation.
 * - IT NAMES THE TEXTURE, IT DOES NOT HOLD IT (`N11` superseded). A share would keep the texture alive for as long as
 *   its image is cached, so the cache could never learn that the host let go - the exact silence the frame-end sweep
 *   exists to break. The weak handle answers "did it end" without owning; the KEY answers "which value is this" and is
 *   the value's own identity, so a later texture the allocator placed at the same address is a DIFFERENT key and is never
 *   served the previous object's image (`C8`).
 * - THE UPLOAD IS RECORDED, NOT SUBMITTED BY THIS CACHE. A texture is copied on a command buffer the CALLER records
 *   the first time a draw samples it (or when its revision moved), because this backend records and submits one frame
 *   synchronously - there is no upload queue to hand it to. Two callers exist, and they are the same copies: the
 *   frame's own command buffer (recorded outside each rendering instance, at the frame head), and the ONE transfer-only
 *   command buffer a warm-up submits of its own (see `RenderFrameExecutor::prepareFrame`). Staging buffers therefore
 *   stay alive until the command buffer that recorded them has completed - and each driver's are grouped in its own
 *   batch (@ref BatchId), so the frame that ends first never frees the staging of the frame that is still recording.
 * - PREPARED, THEN RECORDED (`G3` / `G4` / `G10`). An upload has two halves with different contracts.
 *   The PREPARE half builds every object the copy names - the image, its memory, its view and ONE host-visible buffer
 *   holding every layer and mip with the regions that read it - and may fail: it records no command, so a refusal
 *   destroys what it built and leaves the caller's command buffer exactly as it found it. The RECORD half states the
 *   two transitions and the copy, hands the staging buffer to the batch, and ANSWERS NOTHING - the signature is the
 *   rule (`G4`), because a command the driver already holds cannot be taken back.
 *   What that forbids is the one destroy Vulkan cannot forgive: an object destroyed while a RECORDED command still
 *   names it. Every destroy this cache performs is either a prepare-phase refusal (no command names anything) or a
 *   release through the batch's books (@ref batchAbandoned / `ContentParkFn`).
 * - ONE STAGING BUFFER PER UPLOAD, NOT ONE PER LAYER: one allocation, one mapping and one `vkCmdCopyBufferToImage` for
 *   a cube map's six faces, and a refusal that costs one object instead of "the faces built so far".
 * - AN IMAGE BECOMES RESIDENT WHEN ITS COPY IS PROVEN, NOT WHEN ITS COPY IS RECORDED (`G6` / `G10`). The two kinds of
 *   content this backend fills from GPU work follow ONE rule: a geometry publishes on the frame's fence
 *   (`FrameAdmissions`), and a texture is PENDING in the batch that recorded it until that batch completes
 *   (@ref batchCompleted). Recording is not evidence - a frame whose submit failed would otherwise leave a resident
 *   entry whose image is still `UNDEFINED` and never re-uploaded (`T66`), and another driver's frame head would bind a
 *   view whose copy had not even been submitted. A competitor that wants the texture meanwhile copies it for itself,
 *   exactly as it does for a geometry (`FrameAdmissions`).
 * - WHAT "ABSENT" MEANS. A slot whose texture is null, empty or incomplete is not uploaded; the caller binds
 *   @ref standInView (or @ref standInCubeView for a cube-sampled BaseColor slot) with @ref standInSampler and
 *   clears the material's slot bit, so the shader never reads a binding nobody wrote (the slot bits are the
 *   shading's own switch - see ShaderAbi.hpp).
 * - A REFUSED UPLOAD IS REMEMBERED PER REVISION (`FailedUpload`): a texture that cannot be represented (a depth
 *   format, say) or whose prepare allocation failed is reported once through @p why and treated as absent; later
 *   frames that name the same revision receive the remembered sentence without rebuilding image, memory, view and
 *   staging for another refusal. A newer revision, a host release (`releaseTexture`) or the unheld sweep clears the
 *   row and lets the next attempt run.
 *
 * @note Shared by every frame driver under the device's one `ContentLock`: every table verb takes the lock proof, so
 *       two concurrent frames resolve and upload safely while the recording path itself names no cache entry.
 */
class VN_BACKEND_VK_API ContentImages final {
  public:
    /**
     * @brief One served view, and the share that keeps the image behind it alive while a frame names it.
     *
     * @details
     * - THE SHARE IS THE RESIDENCY-BORROWING RULE (ADR-2026-11-24): a release ends residency, not the objects, so a
     *   frame that resolved a view keeps the entry until the frame ends. The frame stores `owner` in its own book
     *   (`FrameAdmissions::borrow`) and records the raw handle it copied - so the park's `use_count` probe
     *   answers "is any frame still naming this?"
     */
    struct TextureView {
        VkImageView                 view{ VK_NULL_HANDLE }; ///< The image's view, or the 1x1 stand-in.
        std::shared_ptr<const void> owner{};                ///< The entry to keep; empty when no view was served.
    };

    /**
     * @brief Both 1x1 stand-ins a resolved frame may bind, each with the share that keeps it alive for that frame.
     *
     * @details
     * - BOTH SHARES TRAVEL TOGETHER (`G4`): a pass that binds the cube stand-in needs the same lifetime promise as one
     *   that binds the 2D stand-in, so one answer carries both instead of leaving the cube entry unborrowed while
     *   another batch's abandonment may park it (see `ContentPlanner::resolveTextures`).
     */
    struct StandInViews {
        TextureView two_d{}; ///< The 1x1 white 2D image (every absent 2D slot).
        TextureView cube{};  ///< The 1x1 white cube image (a cube-sampled BaseColor slot).
    };

    /**
     * @brief One driver's upload bookkeeping: the staging buffers it recorded and the images its revisions replaced.
     *
     * @details
     * - A BATCH IS A FRAME DRIVER (`C2`), and a frame and its warm-up are the same driver: the staging buffer of one
     *   driver's uploads may be destroyed the moment THAT driver's submission completed, and no sooner - releasing it
     *   with another driver's frame end is the use-after-free two concurrent frames would otherwise hand the driver.
     * - 0 IS "NOBODY": ids come from @ref openBatch, start at 1 and are never reused, so a real batch is never 0.
     * - THE ID IS THE SHARED `ContentBatchId` (see `ContentBatch.hpp`): this cache MINTS it, and the geometry unit
     *   keeps its own pending book under the same id. `BatchId` stays as this unit's spelling of that shared value.
     */
    using BatchId = ContentBatchId;

  public:
    /** @brief Builds an empty cache; nothing exists until @ref create. */
    ContentImages();

    /** @brief Releases every Vulkan object this cache owns (see @ref destroy). */
    ~ContentImages();

    ContentImages(const ContentImages&)            = delete;
    ContentImages& operator=(const ContentImages&) = delete;

  public:
    /**
     * @brief Creates the sampler cache and the stand-in sampler.
     *
     * @param table     The device's entry points (volk table).
     * @param device    The logical device.
     * @param physical  The physical device whose format features gate a texture's pixel format.
     * @param allocator The device's memory pool (every image and staging buffer asks it for a slice).
     * @param held      The content lock proof (the caller holds the caches' lock).
     * @return true when the stand-in sampler exists; on failure nothing is left behind (see @ref destroy).
     */
    [[nodiscard]] bool create(const VolkDeviceTable& table,
                              VkDevice               device,
                              VkPhysicalDevice       physical,
                              MemoryAllocator&       allocator,
                              const ContentLock::Lock& held);

    /** @brief Destroys every image, view, sampler and staging buffer this cache owns (idempotent). */
    void destroy() noexcept;

    /**
     * @brief Sets the largest anisotropy factor the device honours (1 = filtering is unavailable).
     *
     * @details
     * - `Sampler::anisotropy` is a request and this is the limit it is clamped to, which is also what the
     *   capabilities report as `max_anisotropy`: a sampler built above it is an invalid create, and answering a
     *   quality setting with silence is worse than answering it with the device's best.
     *
     * @param max_anisotropy The device's `maxSamplerAnisotropy`, or 1 when the feature is not enabled.
     * @param held            The content lock proof (the caller holds the caches' lock).
     */
    void setMaxAnisotropy(float max_anisotropy, const ContentLock::Lock& held) noexcept;

    /**
     * @brief Sets the largest LOD bias the device honours (see `Capabilities::limits.max_sampler_lod_bias`).
     *
     * @details
     * - `Sampler::lod_bias` is a request and this is the limit it is clamped to: Vulkan requires
     *   `|mipLodBias| <= maxSamplerLodBias` (`VUID-VkSamplerCreateInfo-mipLodBias-01069`), so a legal host value
     *   above the device's answer would be a spec-invalid create - the same clamp-not-refuse rule `anisotropy` follows.
     *
     * @param max_lod_bias The device's `maxSamplerLodBias` (never negative; 0 clamps every bias to 0).
     * @param held         The content lock proof (the caller holds the caches' lock).
     */
    void setMaxSamplerLodBias(float max_lod_bias, const ContentLock::Lock& held) noexcept;

    /**
     * @brief Sets how many distinct sampler states the device can hold at once (0 = unstated, which refuses nothing).
     *
     * @details
     * - ONE DEVICE SAMPLER PER DISTINCT VALUE is this cache's design, and the spec's own note on
     *   `maxSamplerAllocationCount` says exceeding it is undefined behaviour - so the cache refuses the state that
     *   would be the (N+1)th instead of handing the driver a create it is not obliged to answer. The slot keeps its
     *   default sampler and the refusal names both numbers.
     *
     * @param max_samplers The device's `maxSamplerAllocationCount`, or 0 before the device answered.
     * @param held         The content lock proof (the caller holds the caches' lock).
     */
    void setMaxSamplerCount(std::uint32_t max_samplers, const ContentLock::Lock& held) noexcept;

    /**
     * @brief States whether the device enabled `samplerMirrorClampToEdge` (see @ref samplerFor).
     *
     * @details
     * - `VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE` is optional in Vulkan 1.2/1.3: it is legal only when the
     *   feature is enabled (`VUID-VkSamplerCreateInfo-addressModeU-01079`). `DeviceLifecycle` asks the chosen device
     *   once, enables the feature when it offers it, and tells this cache; a sampler requesting the mode on a device
     *   without it is refused by name rather than handed to `vkCreateSampler`.
     *
     * @param enabled Whether the feature is enabled for this device.
     * @param held    The content lock proof (the caller holds the caches' lock).
     */
    void setSamplerMirrorClampToEdge(bool enabled, const ContentLock::Lock& held) noexcept;

    /**
     * @brief Sets the largest texture side the device creates (0 = unstated, which refuses nothing).
     *
     * @details
     * - `Capabilities::limits.max_texture_extent` is this number: above it `vkCreateImage` would be a spec-invalid
     *   call (`VUID-VkImageCreateInfo-extent-00944`, and `-00945` for a cube), so the image cache refuses the
     *   texture by name instead - the same rule a target's extent follows (`TargetTable::ensure`).
     *
     * @param max_extent The device's smallest 2-D / cube image dimension, or 0 when nothing was answered.
     * @param held       The content lock proof (the caller holds the caches' lock).
     */
    void setMaxTextureExtent(std::uint32_t max_extent, const ContentLock::Lock& held) noexcept;

    /**
     * @brief Hands this cache the device's park queue and submission timeline, so a released image can be deferred.
     *
     * @details
     * - THE SAME SEAM `ContentCaches::setRetirement` STATES, for the images that cache owns: a released texture leaves the
     *   table at once (the next frame uploads it again), and the `VkImage` behind it is destroyed once the device's
     *   watermark has passed every frame that could still sample it.
     *
     * @param park What to do with an object that a frame may still name (empty destroys immediately).
     * @param held The content lock proof (the caller holds the caches' lock).
     */
    void setRetirement(ContentParkFn park, const ContentLock::Lock& held);

    /**
     * @brief Mints the next upload batch id for one driver (see @ref BatchId).
     *
     * @details
     * - THE TABLE'S OWNER MINTS ITS IDS (`G1`): ids start at 1 and are never reused, and 0 ("nobody") is never
     *   handed out. The caller holds the token from here until @ref closeBatch.
     * - A DRIVER OPENS ITS BATCH WHEN ITS SCRATCH EXISTS (see `FrameDriver::createScratch`) and closes it when the
     *   scratch goes (see `FrameDriver::destroyScratch`), so no two drivers share one book.
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return The fresh batch id (never 0).
     */
    BatchId openBatch(const ContentLock::Lock& held) noexcept;

    /**
     * @brief Drops @p batch's book when its driver goes away.
     *
     * @details
     * - THE BOOK PERSISTS ACROSS FRAMES: `batchCompleted` / `batchAbandoned` clear its pending, stand-in, retired and
     *   staging contents while keeping its storage, so a steady driver reuses the same maps instead of allocating a
     *   new book every frame. This verb is the one that removes the book itself (driver scratch destroyed).
     * - A NORMAL DRIVER HAS ALREADY CLOSED ITS FRAME through `endFrame`; if any unproven entry is still in the book
     *   (a driver that never framed), it is abandoned first so no recorded object is leaked.
     *
     * @param batch The batch id @ref openBatch minted for that driver.
     * @param held  The content lock proof (the caller holds the caches' lock).
     */
    void closeBatch(BatchId batch, const ContentLock::Lock& held) noexcept;

    /**
     * @brief Marks one driver's upload batch COMPLETE: every copy its command buffer recorded becomes resident.
     *
     * @details
     * - THE ONE PUBLICATION POINT (see the class note), and it is the driver's own fence that earns it: called after
     *   the submission was waited for, so "the command buffer that copied this texture has finished" is true.
     * - WHAT IT DOES, in one pass over the batch: promotes its PENDING entries into the table, parks the resident entry
     *   each promotion replaces (a revision replacement), destroys the staging buffers the copies read, and parks the
     *   images an earlier replacement retired. The driver's book itself is kept (empty) for its next frame and dropped
     *   only by @ref closeBatch. Another driver's batch is untouched - its command buffer may still be recording.
     * - A SECOND DRIVER THAT COPIED THE SAME REVISION WHILE THIS ONE WAS IN FLIGHT promotes its own copy later, and the
     *   first one is parked then: two copies, one survivor, which is the cost the alternative (waiting for another
     *   driver's frame) would charge every time.
     *
     * @param batch The driver whose submission completed (see @ref BatchId).
     * @param held  The content lock proof (the caller holds the caches' lock).
     */
    void batchCompleted(BatchId batch, const ContentLock::Lock& held) noexcept;

    /**
     * @brief Marks one driver's upload batch ABANDONED: nothing it recorded is published.
     *
     * @details
     * - A FRAME THAT NEVER REACHED THE QUEUE FILLED NOTHING, so its pending entries must not become resident: each
     *   one's image is still in `UNDEFINED` and no copy will ever write it. This is the fix for the class of defect
     *   `T66` records - a texture that read as resident while it was black, and never re-uploaded because its revision
     *   matched.
     * - THE RESIDENT ENTRY IT WOULD HAVE REPLACED STAYS: that revision is the last one proven complete, so the next
     *   frame that samples the texture uses it.
     * - THE OBJECTS ARE PARKED, NOT DESTROYED: a submit that failed may still have executed part of the command buffer
     *   (the safe reading `P17` takes for layout records too), so what the driver could still name waits for the
     *   device's watermark. The driver's book itself is kept (empty) for its next frame and dropped only by
     *   @ref closeBatch.
     *
     * @param batch The driver whose submission did not complete (see @ref BatchId).
     * @param held  The content lock proof (the caller holds the caches' lock).
     */
    void batchAbandoned(BatchId batch, const ContentLock::Lock& held) noexcept;

    /**
     * @brief Gets whether a copy has been recorded into a command buffer that has not been waited for yet.
     *
     * @details
     * - THE MECHANISM IS THE STAGING BUFFERS' OWN LIFETIME: they are created when a copy is recorded and destroyed
     *   when that copy completed, so "one is alive" and "an upload is in flight" are the same fact. This is what
     *   lets a caller answer "is there anything to submit?" without opening a command buffer first (see
     *   `RenderFrameExecutor::prepareFrame`: no work means no submit).
     * - A BATCH'S PENDING ENTRIES ARE THE SAME FACT SPELLED AS "what is not published yet", which is why this asks
     *   them too: a promotion leaves both empty in the same call.
     *
     * @param batch The driver to ask about (see @ref BatchId).
     * @param held  The content lock proof (the caller holds the caches' lock).
     * @return true when a recorded upload has not been published yet.
     */
    bool hasPendingUploads(BatchId batch, const ContentLock::Lock& held) const noexcept;

    /**
     * @brief What this cache has built, what it let go and what it holds now.
     *
     * @details
     * - CUMULATIVE, EXCEPT THE `live` AND `pending` PAIRS: the frame's own numbers are the difference of two
     *   cumulative ones (see FrameUploads), while residency is a question about NOW (see ResidencyLedger).
     * - A REVISION THE NEW ONE REPLACED IS A REBUILD, NOT A RELEASE: it leaves `live_bytes` and adds to `builds`,
     *   because the entry never stopped being resident - it was replaced. `releases` counts entries a HOST release
     *   or the unheld sweep let go, which is the same rule the stream table follows.
     * - `PENDING` IS THE OTHER HALF OF THE PUBLICATION RULE and it is deliberately NOT in `live`: a copy recorded by a
     *   frame whose fence has not been waited for is not resident yet, and a residency report that counted it would be
     *   the number `T66` was about.
     */
    struct Progress {
        std::uint64_t builds{ 0 };        ///< Texture images built over this cache's lifetime.
        std::uint64_t bytes{ 0 };         ///< Bytes those images copied over its lifetime.
        std::uint64_t releases{ 0 };      ///< Entries a host release or the unheld sweep let go.
        std::uint32_t live{ 0 };          ///< Texture images RESIDENT now (their copy is proven complete).
        std::uint64_t live_bytes{ 0 };    ///< GPU bytes those images occupy now (the bytes they were uploaded from).
        std::uint32_t pending{ 0 };       ///< Copies recorded and NOT proven yet (see @ref batchCompleted).
        std::uint64_t pending_bytes{ 0 }; ///< The bytes those pending images were uploaded from.
        /// Calls to @ref ensureStandIns over this cache's lifetime: the witness that a frame head resolves the
        /// stand-ins once, not once per draw packet.
        std::uint64_t stand_in_requests{ 0 };
        /// Calls to @ref samplerFor over this cache's lifetime: the witness that the frame head asks the sampler
        /// cache once per frame-level sampler, not once per packet.
        std::uint64_t sampler_lookups{ 0 };
        /// Driver batch books created, cumulative: one per driver until @ref closeBatch, reused across its frames.
        std::uint64_t batch_books{ 0 };
    };

    /**
     * @brief Gets the numbers (see Progress).
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return The numbers at this moment.
     */
    Progress progress(const ContentLock::Lock& held) const noexcept;

    /**
     * @brief Drops every uploaded revision of @p texture, so the next frame that samples it uploads it again.
     *
     * @details
     * - EVERY REVISION OF THE OBJECT GOES: an announcement names the texture, not one version of it (the same rule
     *   `StreamCache::releaseBuffers` states for a buffer), so a superseded or pending revision leaves with the
     *   current one.
     * - THE ENTRIES LEAVE THE TABLE NOW; THE OBJECTS FOLLOW WHEN THE DEVICE SAYS THEY MAY: the next frame that samples
     *   the texture uploads it again (that re-upload is what the release costs), while a frame that already resolved
     *   the view keeps its share, so the image is destroyed only once no frame names it and the submission watermark
     *   has passed it (see `ContentParkFn`).
     * - A REMEMBERED REFUSAL FOR THE TEXTURE ALSO LEAVES: the release is the explicit retry door for a revision whose
     *   upload failed, so the next frame that names it attempts the fill again.
     *
     * @param texture Texture whose images leave the cache (borrowed; the host keeps the object).
     * @param held    The content lock proof (the caller holds the caches' lock).
     * @return Entries dropped across every revision (resident rows plus pending copies; 0 when the cache is not up
     *         or nothing was resident).
     */
    std::size_t releaseTexture(const vn::graphics::Texture& texture, const ContentLock::Lock& held);

    /**
     * @brief Drops every image whose TEXTURE ended or moved past its revision: the texture half of the frame-end
     *        ownership sweep.
     *
     * @details
     * - THE PROBE IS THE ENTRY'S WEAK HANDLE AND ITS KEY (see `Entry::source`): this cache holds no share of the
     *   texture, so "nobody holds it any more" is the value's own answer - a material that names the texture holds a
     *   share of its own (`TextureSlotBinding::texture`), and a pass' imported input does too (`ImageInput::byTexture`),
     *   so live content keeps its texture alive and therefore keeps its image, without this sweep having to know which
     *   kind of content it is. THE SAME OBJECT MOVING TO A NEWER REVISION ENDS THE OLD ROW TOO: its key is
     *   `(id, revision)` and `viewFor` only ever asks for the current `ref()`, so a superseded revision's image can
     *   never be served again and must not stay resident until the texture or the session ends.
     * - WHY IT MUST EXIST. `releaseTexture` names the object, so a host that drops the last reference to a texture (a
     *   document closing, a thumbnail replaced) has no way to name it any more - and without this arm the image, its
     *   device memory and the host's own pixel data stay resident for the session.
     * - WHERE: the frame's end, once, beside the stream / geometry / program sweeps (see `ContentCaches::endFrame`).
     *   O(#resident textures + #refused revisions) - one weak-handle read each. A refused row leaves when its texture
     *   ended or moved past the refused revision (it carries no residency count).
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return How many images were withdrawn.
     */
    std::uint32_t sweepUnheldTextures(const ContentLock::Lock& held) noexcept;

    /**
     * @brief Gets the view of @p texture, recording its upload into @p commands when it is new or changed.
     *
     * @details
     * - The texture must be complete (see `Texture::isComplete`); an incomplete one, or one whose pixel format has no
     *   Vulkan colour spelling, answers no view and sets @p why.
     * - The upload is recorded on the frame's command buffer before the draw that samples it; the image is left in
     *   `SHADER_READ_ONLY_OPTIMAL` BY THAT COMMAND BUFFER. The entry is PENDING in @p batch until it completes (see
     *   @ref batchCompleted): the view serves the frame that recorded it, and no other driver until the copy is
     *   proven - a competitor records its own copy, which is the cost of never binding an image nobody filled.
     * - THE ANSWER CARRIES THE SHARE (see `TextureView`): the caller keeps it for the frame's life, which is what lets
     *   a host release the texture while this frame is still recording.
     * - THE UPLOAD IS PREPARED BEFORE IT IS RECORDED (see the class note): an image that cannot be built, or bytes that
     *   cannot be staged, answer no view and leave @p commands untouched - so the caller's frame submits a command
     *   buffer that names nothing this cache then destroyed. The refusal is remembered for this revision, so a later
     *   frame naming it answers the same @p why without reaching the allocator; a new revision or @ref releaseTexture
     *   is the retry trigger.
     *
     * @param texture  The texture to sample.
     * @param commands The command buffer the current frame is being recorded into.
     * @param batch    The driver recording the copy (see @ref BatchId).
     * @param held     The content lock proof (the caller holds the caches' lock).
     * @param why      Receives the reason when no view can be served, or null to ignore.
     * @param tally    Receives the barriers the upload recorded (see `BarrierTally`), or null.
     * @return The view and its share (`view == VK_NULL_HANDLE` when nothing can serve it).
     */
    [[nodiscard]] TextureView viewFor(const vn::sptr<const vn::graphics::Texture>& texture,
                                      VkCommandBuffer                              commands,
                                      BatchId                                      batch,
                                      const ContentLock::Lock&                     held,
                                      vn::String*                                  why,
                                      BarrierTally*                                tally = nullptr);

    /**
     * @brief Gets (or creates) the sampler for @p sampler.
     *
     * @details
     * - THE TWO QUALITY REQUESTS ARE CLAMPED, never dropped: `anisotropy` to @ref setMaxAnisotropy's number and
     *   `lod_bias` to ±@ref setMaxSamplerLodBias's, because both above the device's answer are spec-invalid creates.
     * - A SHAPE THE DRIVER CANNOT BE HANDED IS REFUSED, not approximated: a non-finite field, an inverted LOD range
     *   (`min_lod > max_lod`, which no level satisfies), a state beyond @ref setMaxSamplerCount and
     *   `MirrorClampToEdge` without the `samplerMirrorClampToEdge` feature (see @ref setSamplerMirrorClampToEdge) all
     *   answer no sampler and set @p why. The caller keeps its default sampler, so the draw runs with a stated state
     *   instead of a spec-invalid one.
     * - THE CACHE IS A HASH TABLE KEYED BY THE VALUE: equal states share one row (including `-0.0F` and
     *   `+0.0F`, which compare equal), so a session with many distinct sampler states does not pay a linear walk on
     *   every textured slot. The device's `maxSamplerAllocationCount` ceiling still bounds the number of rows.
     *
     * @param sampler The read state (a value: equal state is one sampler).
     * @param held    The content lock proof (the caller holds the caches' lock).
     * @param why     Receives the reason when no sampler can be served, or null to ignore.
     * @return The sampler, or `VK_NULL_HANDLE` when it could not be created or was refused (see @p why).
     */
    [[nodiscard]] VkSampler samplerFor(const vn::graphics::Sampler& sampler, const ContentLock::Lock& held, vn::String* why = nullptr);

    /**
     * @brief Creates and uploads the 1x1 white 2D and cube stand-in images on first use.
     *
     * @details
     * - The 2D stand-in serves every absent 2D slot; the cube stand-in serves a cube-sampled BaseColor
     *   slot whose texture is absent or was skipped, because binding a 2D view to `samplerCube` is a
     *   descriptor mismatch even when the slot's presence bit is clear.
     *
     * @param commands The command buffer the current frame is being recorded into.
     * @param batch    The driver recording the copy (see @ref BatchId).
     * @param held     The content lock proof (the caller holds the caches' lock).
     * @param why      Receives the reason when the 2D stand-in cannot be built, or null to ignore.
     * @param tally    Receives the barriers the upload recorded (see `BarrierTally`), or null.
     * @return Both stand-ins' views and shares (`two_d.view == VK_NULL_HANDLE` when the 2D one cannot be built).
     *
     * @note The cube stand-in is built only when the 2D one is usable; a failure there leaves `two_d` usable and
     *       answers a null `cube.view` without overwriting @p why.
     */
    [[nodiscard]] StandInViews ensureStandIns(VkCommandBuffer            commands,
                                               BatchId                    batch,
                                               const ContentLock::Lock&   held,
                                               vn::String*                why,
                                               BarrierTally*              tally = nullptr);

    /**
     * @brief Gets the 1x1 white 2D view every absent 2D slot is bound to (null until @ref ensureStandIns succeeded).
     *
     * @note
     * - THE STAND-IN IS A SHARED CONSTANT, NOT AN ASSET: it is the same one pixel for every pass of every driver, so a
     *   frame that finds it mid-fill binds it anyway rather than dropping every draw that needs it. The one thing that
     *   is NOT shared is its failure: a batch that never ran drops the stand-in so the next frame makes a fresh one
     *   (see @ref batchAbandoned), which is what keeps a black stand-in from outliving the frame that failed to fill it.
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return The 2D stand-in's view, or `VK_NULL_HANDLE` before the stand-in was built.
     */
    VkImageView standInView(const ContentLock::Lock& held) const noexcept;

    /**
     * @brief Gets the 1x1x6 cube stand-in a cube-sampled BaseColor slot binds when its map is absent.
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return The cube view, or `VK_NULL_HANDLE` before the stand-in was built.
     */
    VkImageView standInCubeView(const ContentLock::Lock& held) const noexcept;

    /**
     * @brief Gets the sampler the stand-in and absent slots are read with.
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return The stand-in sampler, or `VK_NULL_HANDLE` before @ref create.
     */
    VkSampler standInSampler(const ContentLock::Lock& held) const noexcept;

  private:
    struct Impl;

    std::unique_ptr<Impl> impl;
};

VN_BACKEND_VK_NS_END
