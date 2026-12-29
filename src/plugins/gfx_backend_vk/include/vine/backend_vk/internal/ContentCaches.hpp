#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/ContentBatch.hpp>
#include <vine/backend_vk/internal/ContentGeometry.hpp>
#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/ContentPark.hpp>
#include <vine/backend_vk/internal/ContentPrograms.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/ResidencyClaims.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/Texture.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief THE DEVICE'S CONTENT CACHES: the one lock, the three units they are made of, and the two settings that
 *        belong to the device rather than to one of them.
 *
 * @details
 * - ONE COORDINATOR, THREE UNITS (`G1` / `G2`). What the device keeps between frames falls into three independent
 *   kinds, each with its own tables and its own question: `ContentPrograms` (compiled programs and pipelines, using
 *   `PipelineBuilder` for raw pipeline creation), `ContentGeometry` (geometry entries, their bindings and the residency
 *   table, borrowing `StreamCache` for uploaded stream bytes) and `ContentImages` (uploaded textures, samplers and the
 *   1x1 stand-ins, borrowing `SamplerCache` for device samplers). This class owns them together with the ONE
 *   `ContentLock` they share, and forwards the device-level verbs to the unit that owns the answer.
 * - WHY ONE LOCK FOR ALL THREE. A frame head resolves a draw's program, geometry, pipeline and textures under one
 *   hold, and a host release may touch any table at any time: a lock per unit would either make one resolution take
 *   several locks at once (and define an order between them) or leave a release that touches two units only
 *   half-protected. One lock, one acquisition per frame head, and the proof type (`ContentLock::Lock`) is what the
 *   unit verbs ask for instead of a comment (`G4`).
 * - WHAT IT OWNS THAT NO UNIT DOES: the lock and its counters (`acquisitions` / `waits`), the device's line-width
 *   limit (a fact the recorder clamps to, not a cache's), and the uniform alignment `create` was given (the driver's
 *   frame scratch allocates against it). Nothing else lives here: no table, no Vulkan object, no PImpl.
 * - THE FRAME-HEAD RESOLUTION IS NOT HERE: `ContentPlanner` borrows the three units through `programs()`,
 *   `geometry()` and `images()` and answers the frame's plans. The recording path reads `table()`, the layout getters
 *   and `lineWidthLimit()` without the lock, because those are fixed while the device is up.
 * - RELEASE IS A TWO-PART ANSWER, per unit: an announced release forgets the entry NOW (so residency numbers answer
 *   the question they are asked) while the Vulkan objects park on the device's watermark through the `ContentParkFn`
 *   seam (`setRetirement`). Without a park seam they are destroyed immediately, which is correct before `initialize()`
 *   and during `shutdown` (both sit on an idle queue).
 *
 * @warning The lock is NOT recursive: a verb that takes its own lock (a release, `endFrame`, the progress readers)
 *          must not be called while a hold is alive (see `ContentLock`).
 * @warning `create` and `destroy` take the lock themselves; `destroy` is teardown only (the device is idle; no frame
 *          can name anything).
 *
 * @see `ContentPlanner` (the frame-head resolver), `ContentDraw` (the recorder that consumes the plans),
 *      `FrameAdmissions` (one frame's admissions and the shares that keep what it resolved alive).
 */
class VN_BACKEND_VK_API ContentCaches final {
  public:
    /**
     * @brief The three units' numbers, read under ONE hold (what a frame's books ask for).
     *
     * @details
     * - `programs` / `geometry` / `images` are the units' own numbers, so a reader asks the owner of each fact rather
     *   than a flattened copy that would have to be kept in step (`G1`). The single lock is what makes the three
     *   describe the same instant.
     */
    struct Numbers {
        ContentPrograms::Progress programs{}; ///< Compiled programs and pipelines (see ContentPrograms::Progress).
        ContentGeometry::Progress geometry{}; ///< Geometry entries, streams and residency (see ContentGeometry::Progress).
        ContentImages::Progress   images{};   ///< Sampled images (see ContentImages::Progress).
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
     * @brief Creates the three units over @p device: the layouts and pipeline cache, the geometry residency, the images.
     *
     * @details
     * - Called by the device once its logical device and memory pool exist; on failure nothing is left behind, so the
     *   caller may simply refuse to come up. The descriptor pool and the uniform ring are NOT created here: they are
     *   the frame's (`FrameScratch::create`), which is what lets a second driver exist without a second asset cache.
     * - The units are created in order - programs (layouts, pipeline cache, full-screen vertex stage), geometry
     *   (residency and stream table), images (sampler cache and stand-in sampler) - and a failure tears all three
     *   down again.
     *
     * @param table               The device's entry points (volk table).
     * @param device              The logical device.
     * @param physical            The physical device whose format features gate texture formats.
     * @param allocator           The device's memory pool (every stream, image and staging buffer asks it for a slice).
     * @param uniform_alignment   `minUniformBufferOffsetAlignment` of the device (0 selects 256, the Vulkan minimum).
     * @param pipeline_cache_data A cache a previous session got out of @ref pipelineCacheBytes (empty starts cold).
     * @return true when every unit exists.
     */
    [[nodiscard]] bool create(const VolkDeviceTable&     table,
                              VkDevice                   device,
                              VkPhysicalDevice           physical,
                              MemoryAllocator&           allocator,
                              std::uint32_t              uniform_alignment,
                              std::span<const std::byte> pipeline_cache_data = {});

    /** @brief Destroys every object these caches own (idempotent; safe before @ref create). */
    void destroy() noexcept;

    /** @brief Answers whether the caches are up (a device and its entry points exist). */
    bool ready() const noexcept;

    /**
     * @brief Gets the device's entry points, for a caller that records commands against the same device.
     *
     * @return The table `create` was given (all null before @ref create).
     */
    const VolkDeviceTable& table() const noexcept;

    /**
     * @brief Hands all three units the device's park seam, so a release can be deferred.
     *
     * @details
     * - THE DEVICE DECIDES WHEN A RELEASED OBJECT MAY GO (`ContentParkFn`); the caches only say what it is. A released
     *   entry leaves its table immediately, while the Vulkan objects behind it live until the device's watermark has
     *   passed the frame that could still name them.
     * - ONE SEAM FOR ALL THREE UNITS, so a released texture, stream and pipeline are dated against the same evidence
     *   rather than three retirement schedules that could disagree.
     * - Pass an empty function during teardown: a device that is going away has idled its queue and must destroy,
     *   not park.
     *
     * @param park What to do with an object a frame may still name (empty destroys immediately).
     */
    void setRetirement(ContentParkFn park);

    /**
     * @brief States whether this device answers `VK_EXT_pipeline_creation_feedback` (core in Vulkan 1.3).
     *
     * @param on Whether creation feedback is enabled for this device.
     */
    void setCreationFeedback(bool on) noexcept;

    /**
     * @brief Sets how wide a rasterised line may be (the device's `lineWidthRange[1]`).
     *
     * @param max_line_width The widest line the device accepts, in pixels (1 when it only accepts 1).
     */
    void setLineWidthLimit(float max_line_width) noexcept;

    /** @brief Gets the widest line the device accepts, in pixels (see @ref setLineWidthLimit). */
    float lineWidthLimit() const noexcept;

    /**
     * @brief States whether the device enabled `fillModeNonSolid` (see ContentDraw's polygon-mode clamp).
     *
     * @details
     * - `VK_POLYGON_MODE_LINE` / `_POINT` are legal dynamic polygon modes only with `fillModeNonSolid`
     *   (`VUID-vkCmdSetPolygonModeEXT-fillModeNonSolid-07424`); without it the recorder states `FILL` and the
     *   capability bit is the host's notice that wireframe/point rasterisation is unavailable.
     *
     * @param enabled Whether the feature is enabled for this device.
     */
    void setFillModeNonSolid(bool enabled) noexcept;

    /** @brief Answers whether non-solid polygon modes are legal on this device (see @ref setFillModeNonSolid). */
    bool fillModeNonSolid() const noexcept;

    /** @brief Gets `minUniformBufferOffsetAlignment` as `create` received it (0 became 256). */
    std::uint32_t uniformAlignment() const noexcept;

    /** @brief Gets set 0's layout of a content program (borrowed by the frame scratch, which allocates against it). */
    VkDescriptorSetLayout contentSetLayout() const noexcept;
    /** @brief Gets set 1's layout of a content program. */
    VkDescriptorSetLayout drawSetLayout() const noexcept;
    /** @brief Gets set 0's layout of a full-screen program. */
    VkDescriptorSetLayout fullscreenSetLayout() const noexcept;
    /** @brief Gets the two-set pipeline layout every content pipeline is built with. */
    VkPipelineLayout contentPipelineLayout() const noexcept;
    /** @brief Gets the one-set pipeline layout every full-screen pipeline is built with. */
    VkPipelineLayout fullscreenPipelineLayout() const noexcept;

    /** @brief Gets how many `VkPipeline` objects these caches built over their lifetime. */
    std::uint64_t pipelinesCreated() const noexcept;

    /** @brief Gets how many pipelines the driver reported as served from the cache (see @ref setCreationFeedback). */
    std::uint64_t pipelineCacheHits() const noexcept;

    /** @brief Answers whether the driver REFUSED the cache a previous session left (see @ref create). */
    bool pipelineCachePreloadRefused() const noexcept;

    /** @brief Answers whether a previous session's cache was HANDED to the driver (`pInitialData` was set). */
    bool pipelineCachePreloadHanded() const noexcept;

    /**
     * @brief Gets the pipeline cache's bytes as the device's driver would reload them (empty when there is no cache).
     *
     * @return The blob (`vkGetPipelineCacheData`'s bytes), or empty when the cache could not be created or is empty.
     */
    std::vector<std::byte> pipelineCacheBytes() const;

    /**
     * @brief Gets the three units' numbers under one acquisition (see @ref Numbers).
     *
     * @return The numbers; `programs`, `geometry` and `images` describe the same instant.
     */
    Numbers numbers() const;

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
     * @param max_lod_bias The device's `maxSamplerLodBias`.
     */
    void setMaxSamplerLodBias(float max_lod_bias) noexcept;

    /**
     * @brief Sets how many distinct sampler states the device can hold at once (see ContentImages::setMaxSamplerCount).
     *
     * @param max_samplers The device's `maxSamplerAllocationCount`, or 0 when nothing was answered.
     */
    void setMaxSamplerCount(std::uint32_t max_samplers) noexcept;

    /**
     * @brief States whether the device enabled `samplerMirrorClampToEdge` (see ContentImages::setSamplerMirrorClampToEdge).
     *
     * @param enabled Whether the feature is enabled for this device.
     */
    void setSamplerMirrorClampToEdge(bool enabled) noexcept;

    /** @brief Gets how many times the content lock was acquired over this device's lifetime (see `ContentLock`). */
    std::uint64_t lockAcquisitions() const noexcept;

    /** @brief Gets how many of those acquisitions had to WAIT for another holder (see `ContentLock`). */
    std::uint64_t lockWaits() const noexcept;

    /**
     * @brief Gets the device's RESIDENCY TABLE: who may build a geometry, who may use it, and who has to copy it.
     *
     * @return The table (empty before `create`, cleared by `destroy`).
     */
    ResidencyClaims& residency() noexcept;
    /** @brief Gets the residency table for a reader that only reports on it (see the mutable overload). */
    const ResidencyClaims& residency() const noexcept;

    /**
     * @brief Takes the caches' one lock (see `ContentLock`): the frame head holds it while it resolves its content.
     *
     * @return The hold; it releases the lock when it goes out of scope.
     */
    [[nodiscard]] ContentLock::Lock lock() const;

    /**
     * @brief Gets the compiled programs and pipelines (see `ContentPrograms`).
     *
     * @return The unit (borrowed; this object owns it).
     */
    ContentPrograms& programs() noexcept;
    /** @brief Gets the compiled programs and pipelines for a const reader. */
    const ContentPrograms& programs() const noexcept;

    /**
     * @brief Gets the geometry entries, uploaded streams and residency table (see `ContentGeometry`).
     *
     * @return The unit (borrowed; this object owns it).
     */
    ContentGeometry& geometry() noexcept;
    /** @brief Gets the geometry unit for a const reader. */
    const ContentGeometry& geometry() const noexcept;

    /**
     * @brief Gets the sampled-image cache (see `ContentImages`).
     *
     * @return The unit (borrowed; this object owns it).
     */
    ContentImages& images() noexcept;
    /** @brief Gets the image cache for a const reader. */
    const ContentImages& images() const noexcept;

    /**
     * @brief Drops @p description's geometry entry, and every upload nothing else names, so a later frame resolves
     *        them again.
     *
     * @param description The geometry's shape as the frame named it.
     * @return Entries dropped: 1 when a cache entry left, 0 when nothing was resident (already released).
     */
    std::size_t releaseGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description);

    /**
     * @brief Drops @p description's compiled modules and every pipeline built from them.
     *
     * @param description The program's text as the frame named it.
     * @return Entries dropped: the program plus the pipelines keyed by it (0 when nothing was resident).
     */
    std::size_t releaseProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description);

    /**
     * @brief Drops every upload of @p buffer (its identity, not its bytes) that the caches still hold.
     *
     * @param buffer The buffer's address, as `vn::Buffer` identity spells it.
     * @return Uploaded streams dropped (0 when no upload reads it - already released).
     */
    std::size_t releaseStreams(const void* buffer);

    /**
     * @brief Mints a fresh texture-upload batch for one driver (see `ContentImages::openBatch`).
     *
     * @details
     * - THE DRIVER HOLDS THE TOKEN from `openUploadBatch()` to `closeUploadBatch()`; `endFrame` and
     *   `hasPendingUploads` are keyed by it, and its frames settle their copies without dropping the reusable books
     *   (see `ContentImages::batchCompleted` / `batchAbandoned`).
     *
     * @return The batch id (never 0).
     */
    ContentBatchId openUploadBatch();

    /**
     * @brief Drops @p batch's books when its driver goes away (see `ContentImages::closeBatch` / `ContentGeometry::closeBatch`).
     *
     * @details
     * - BOTH UNITS DROP IT: the image cache and the stream cache each keep the driver's book across its frames, and
     *   both release their map entries here (abandoning any unproven work first).
     *
     * @param batch The batch id @ref openUploadBatch minted for that driver.
     */
    void closeUploadBatch(ContentBatchId batch) noexcept;

    /** @brief Gets whether @p batch recorded a texture OR stream copy into a command buffer not yet waited for. */
    bool hasPendingUploads(ContentBatchId batch) const;

    /**
     * @brief Drops every uploaded revision of @p texture (see ContentImages::releaseTexture).
     *
     * @param texture Texture whose images leave the cache (borrowed; the host keeps the object).
     * @return Entries dropped (0 when the cache is not up or nothing was resident).
     */
    std::size_t releaseTexture(const vn::graphics::Texture& texture);

    /**
     * @brief Closes one driver's upload batch (textures and streams), then runs the frame-end ownership sweeps.
     *
     * @details
     * - THE ONE PLACE THE TWO OUTCOMES MEET (see `ContentImages::batchCompleted` / `batchAbandoned` and
     *   `ContentGeometry::batchCompleted` / `batchAbandoned`, delegating to `StreamCache`): a batch whose submission completed publishes what it
     *   copied (textures and device-local streams alike); a batch that never reached the queue publishes nothing and
     *   its pending entries are parked. Both units keep their reusable batch books across frames; the books are
     *   dropped by @ref closeUploadBatch when the driver's scratch is destroyed. Both take the cache's lock, because
     *   both tables are part of it.
     * - A FRAME'S END IS ALSO WHERE OWNERSHIP IS SETTLED, in order: the geometry sweep (which ends geometry entries,
     *   then the streams their bindings named), the program sweep (which ends program revisions with their pipelines),
     *   and the image sweep (textures nobody names any more). Geometries go before streams because withdrawing a
     *   geometry entry drops the bindings that keep its uploads alive, so a stream whose only reader left can be
     *   collected in the same frame end. The batch's outcome does not enter it: holdings are a host fact, not a
     *   submission's.
     *
     * @param batch     The driver whose command buffer was recorded (see ContentBatchId).
     * @param completed Whether that command buffer ran to completion.
     */
    void endFrame(ContentBatchId batch, bool completed) noexcept;

  private:
    /** @brief Tears the three units down without taking the lock (the body shared by `create` and `destroy`). */
    void destroyAll() noexcept;

  private:
    mutable ContentLock lock_{};
    ContentPrograms     programs_{};
    ContentGeometry     geometry_{};
    ContentImages       images_{};
    float               max_line_width_{ 1.0F };
    std::uint32_t       uniform_alignment_{ detail::kDefaultUniformAlignment };
    bool                fill_mode_non_solid_{ false };
};

VN_BACKEND_VK_NS_END
