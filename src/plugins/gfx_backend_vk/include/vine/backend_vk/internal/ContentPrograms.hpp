#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/ContentPark.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/graphics/ProgramVariant.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief THE DEVICE'S COMPILED CONTENT: every program revision it has compiled and every pipeline built from them,
 *        with the layouts and pipeline cache they are created against.
 *
 * @details
 * - WHY THIS IS THE DEVICE'S (`G1` / `G10`). A compiled program revision and a pipeline are keyed by host identity
 *   (program id + revision + variant; the pipeline key) and cost real time to build, so a second frame driver must
 *   FIND them rather than duplicate them. That is what makes "two sessions" cost two frames' worth of work instead
 *   of two assets' worth.
 * - WHAT IT OWNS: the programs table (one row per program identity under one variant, holding the compiled modules
 *   and the vertex-input declarations the vertex stage declares), the pipelines table (one shared handle per key),
 *   the three fixed set layouts and two pipeline layouts of the content and full-screen ABIs, the `VkPipelineCache`
 *   object, and the engine's built-in full-screen vertex stage description.
 * - WHAT IT IS NOT: nothing of the frame - no ring, no descriptor pool, no per-frame counters (those are
 *   `FrameScratch`'s, one per driver). And no geometry, texture or geometry admission: those are `ContentGeometry`
 *   and `ContentImages`.
 * - ONE LOCK, ONE PROOF. Every verb that reads or writes the tables takes the content lock's `ContentLock::Lock`
 *   proof (the lock itself belongs to `ContentCaches` and is taken once at a frame head). The immutable facts this
 *   type creates once (`table()`, the layouts, `fullscreenVertex()`) are read without it.
 * - RELEASE IS A TWO-PART ANSWER. A program's release forgets its rows NOW (so residency numbers answer the
 *   question they are asked and the next frame compiles again) while the Vulkan objects park on the device's
 *   completion watermark AND on the entry's own share count: every frame that resolved a pipeline holds a share, so
 *   a release announced while another driver records destroys nothing that driver is about to submit.
 * - A REFUSED COMPILE OR PIPELINE IS REMEMBERED (`ProgramEntry::failed`, `PipelineFailure`): a broken program text
 *   or state costs one compile attempt and one report per revision, not one per frame (`G11`),
 *   and a later revision is a new key that retries.
 * - NOTHING IS PARKED WITHOUT `setRetirement`: without the park seam every released object is destroyed at once,
 *   which is correct before `initialize()` and during `shutdown` (both sit on an idle queue).
 *
 * @warning The caller holds the content lock (`ContentLock::Lock`) for every verb that takes one; the lock is not
 *          recursive, and `destroy()` is teardown only (the device is idle; no frame can name anything).
 *
 * @see `ContentPlanner` (the frame-head resolver that compiles and builds on a miss), `ContentGeometry` (streams
 *      and geometry entries), `Device::contentPipelines()` / `Device::pipelineCacheReport()` (the readers).
 */
class VN_BACKEND_VK_API ContentPrograms final {
  public:
    /**
     * @brief One program revision's compiled modules.
     *
     * @details
     * - IT NAMES THE TEXT, IT DOES NOT HOLD IT (see `ContentGeometry`'s `StreamEntry`): `source` is a weak handle,
     *   so a description the host let go is visible to the frame-end sweep instead of being kept alive by this
     *   row - which is what makes "this revision is nobody's any more" an answerable question.
     * - THE ROW'S KEY IS ITS IDENTITY (`ContentRef`, see `ref()`): the pipelines are keyed by the same value
     *   (`PipelineKey::program`), so withdrawal after the description ended reads nothing off a
     *   dead value - the key already says what this row was compiled for.
     *
     * - A STAGE MAY BE ABSENT: the SDK's verbs allow any stage list (`clearStages`, a fragment-only file), so this
     *   value answers what the text DID resolve and judges nothing. Whether that is enough is the pipeline's
     *   question (see `buildPipeline`), because one description can be complete for one use and incomplete for
     *   another - a fragment-only program is a whole full-screen program and no content program at all.
     */
    struct ProgramEntry {
        vn::wptr<const vn::graphics::ShaderProgramDescription> source;
        VkShaderModule                                         vertex{ VK_NULL_HANDLE };
        VkShaderModule                                         fragment{ VK_NULL_HANDLE };
        std::string                                            vertex_entry{ "main" };
        std::string                                            fragment_entry{ "main" };
        /// The vertex-input locations the compiled vertex stage declares (see SpirvModule::input_locations).
        std::vector<std::uint32_t> vertex_locations;
        /// Whether @c vertex_locations is the module's own answer; false keeps every geometry channel declared.
        bool vertex_locations_known{ false };
        bool failed{ false };
        /// The first failure's sentence; non-empty exactly when @c failed is true.
        vn::String failure{};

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
        bool vertexStageReads(std::uint32_t location) const
        {
            return !vertex_locations_known || std::binary_search(vertex_locations.begin(), vertex_locations.end(), location);
        }
    };

    /**
     * @brief What stopped a graphics pipeline: the stages it was handed, or the driver (see `buildPipeline`).
     *
     * @details
     * - THE BUILDER WRITES IT ON EVERY FAILURE, because the two failures send a host to different places:
     *   `StageMissing` is a program whose text resolves no module for a stage the pipeline states (add the stage),
     *   while `DriverRefused` is a state the driver refused (see the loader's report). Reporting both under one
     *   code sends a host to the blend/depth state for a defect in the program.
     */
    enum class PipelineFailure : std::uint8_t
    {
        StageMissing,  // A program declares no module for a stage a graphics pipeline states; nothing reached the driver.
        DriverRefused, // vkCreateGraphicsPipelines answered a failure.
    };

    /**
     * @brief One built pipeline, held as a share so a frame that resolved it can keep it alive (see `FrameAdmissions`).
     */
    struct PipelineHandle {
        VkPipeline pipeline{ VK_NULL_HANDLE };
    };

    /**
     * @brief What these programs have compiled, built and released, and what they hold now (see `ContentCaches::Numbers`).
     *
     * @details
     * - CUMULATIVE, EXCEPT `pipelines_live`: a frame's own numbers are the difference of two cumulative ones (see
     *   FrameUploads), while residency is a question about NOW (see ResidencyLedger).
     * - `pipelines_live` is what the residency ledger calls the compiled halves - the pipelines ARE that kind here.
     */
    struct Progress {
        std::uint64_t program_builds{ 0 };    ///< Program revisions compiled (both stages), cumulative.
        std::uint64_t pipeline_builds{ 0 };   ///< Pipelines created, cumulative (= pipelinesCreated()).
        std::uint64_t pipeline_releases{ 0 }; ///< Pipelines destroyed by a program's release, cumulative.
        std::uint32_t pipelines_live{ 0 };    ///< Pipelines resident NOW.
    };

  public:
    /** @brief Builds empty programs and layouts; nothing exists until @ref create. */
    ContentPrograms();

    /** @brief Releases every Vulkan object these programs own (see @ref destroy). */
    ~ContentPrograms();

    ContentPrograms(const ContentPrograms&)            = delete;
    ContentPrograms& operator=(const ContentPrograms&) = delete;

  public:
    /**
     * @brief Creates the three set layouts, the two pipeline layouts and the pipeline cache over @p device.
     *
     * @details
     * - Called by the device once its logical device and memory pool exist; on failure nothing is left behind, so
     *   the caller may simply refuse to come up. The descriptor pool and the uniform ring are NOT created here:
     *   they are the frame's (`FrameScratch::create`), which is what lets a second driver exist without a second
     *   asset cache.
     * - THE FULL-SCREEN VERTEX STAGE IS PART OF THE CREATION: the engine's built-in vertex description
     *   (`vn::graphics::fullscreenVertexProgram`) is what every full-screen fragment stage is paired with, so a
     *   missing engine program fails here instead of dropping every full-screen draw later.
     *
     * @param table               The device's entry points (volk table).
     * @param device              The logical device.
     * @param pipeline_cache_data A cache a previous session got out of @ref pipelineCacheBytes (empty starts cold).
     * @param held                The content lock proof (the caller holds the caches' lock).
     * @return true when every layout, the pipeline cache and the full-screen vertex description exist.
     */
    [[nodiscard]] bool create(const VolkDeviceTable& table, VkDevice device, std::span<const std::byte> pipeline_cache_data, const ContentLock::Lock& held);

    /** @brief Destroys every object these programs own (idempotent; teardown only, the device is idle). */
    void destroy() noexcept;

    /** @brief Answers whether these programs are up (a device and its entry points exist). */
    bool ready() const noexcept;

    /**
     * @brief Gets the device's entry points, for a caller that records commands against the same device.
     *
     * @return The table `create` was given (all null before @ref create).
     */
    const VolkDeviceTable& table() const noexcept;

    /**
     * @brief Hands these programs the device's park seam, so a release can be deferred.
     *
     * @param park What to do with an object a frame may still name (empty destroys immediately).
     * @param held The content lock proof (the caller holds the caches' lock).
     */
    void setRetirement(ContentParkFn park, const ContentLock::Lock& held);

    /**
     * @brief Gets the engine's full-screen vertex stage (the fragment stage of a full-screen draw is the draw's own).
     *
     * @return The built-in vertex description, or an empty handle before @ref create.
     */
    const vn::sptr<const vn::graphics::ShaderProgramDescription>& fullscreenVertex() const noexcept;

    /**
     * @brief States whether this device answers `VK_EXT_pipeline_creation_feedback` (core in Vulkan 1.3).
     *
     * @details
     * - THE ONE OBSERVABLE THAT SAYS A CACHE HELPED: with it enabled, every `vkCreateGraphicsPipelines` call reports
     *   whether the driver served the pipeline from the cache; without it, "the cache is not helping" and "the cache
     *   is not wired" are indistinguishable from outside. It is a SETTING because the extension is the device's to
     *   offer.
     *
     * @param on   Whether creation feedback is enabled for this device.
     * @param held The content lock proof (the caller holds the caches' lock).
     */
    void setCreationFeedback(bool on, const ContentLock::Lock& held) noexcept;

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

    /**
     * @brief Gets (or compiles) one program text under one VARIANT.
     *
     * @details
     * - THE TEXT IS ONE THING; WHAT IT MEANS IS THE VARIANT (see ProgramVariant). A cache that keyed only the text
     *   would answer the textured variant with the untextured compile - the exact silence the engine's
     *   `#pragma import_defines` line exists to prevent.
     * - A FAILED COMPILE IS REMEMBERED (`ProgramEntry::failed` / `failure`): the row is kept with its reason
     *   and the next lookup answers that same sentence without compiling again.
     *
     * @param description The program's text as a value (the entry only NAMES it).
     * @param variant     The defines the text is compiled under.
     * @param why         Receives the first failure's reason (also on a remembered refusal).
     * @param held        The content lock proof (the caller holds the caches' lock).
     * @return The entry, or null when the program could not be compiled.
     */
    [[nodiscard]] ProgramEntry* ensureProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description,
                                              const vn::graphics::ProgramVariant&                           variant,
                                              vn::String&                                                   why,
                                              const ContentLock::Lock&                                      held);

    /**
     * @brief Gets (or builds) the pipeline of a CONTENT draw.
     *
     * @details
     * - The vertex layout is the geometry's channel list: one binding per channel, at the channel's location and with
     *   its component count - the same arrangement the geometry upload built.
     * - A HIT COSTS ONE LOOKUP: the key is rebuilt in place in this object's scratch key (reusing its vectors) and the
     *   vertex-input arrays are only constructed on the creation path.
     *
     * @param program       The compiled program (both stages required).
     * @param identity      The program's identity (see `ProgramKey`; the pipeline key's program half).
     * @param vertex_layout The recipe's vertex layout, as `fillVertexLayout` built it for the frame head's memo key:
     *                      the geometry's non-empty channels in binding order, then the four instance columns when
     *                      @p instanced.
     * @param variant       The variant the program was compiled under (see ProgramVariant).
     * @param instanced     Whether the command reads an instance stream (one more binding at 12-15).
     * @param compatibility The target's pipeline compatibility (the key's shape half).
     * @param topology      The draw's effective topology (the SDK enum: the key carries it, the create-info maps it).
     * @param why           Receives the reason when the pipeline could not be built.
     * @param failure       Receives which failure it was (see PipelineFailure).
     * @param held          The content lock proof (the caller holds the caches' lock).
     * @return The pipeline's share, or empty.
     */
    [[nodiscard]] std::shared_ptr<PipelineHandle> ensureContentPipeline(const ProgramEntry&                   program,
                                                                        const vn::graphics::ContentRef&       identity,
                                                                        const VertexLayoutKey&                vertex_layout,
                                                                        const vn::graphics::ProgramVariant&   variant,
                                                                        bool                                  instanced,
                                                                        const RenderPassCompatibility&        compatibility,
                                                                        vn::graphics::Topology                topology,
                                                                        vn::String&                           why,
                                                                        PipelineFailure&                      failure,
                                                                        const ContentLock::Lock&              held);

    /**
     * @brief Gets (or builds) the pipeline of a FULL-SCREEN draw: the engine's full-screen vertex stage + the draw's
     *        fragment stage, with no vertex input.
     *
     * @param fragment      The compiled FRAGMENT program (its description is the key's program half).
     * @param identity      The fragment program's identity (see `ProgramKey`).
     * @param vertex        The compiled full-screen vertex stage (see @ref fullscreenVertex).
     * @param compatibility The destination's pipeline compatibility.
     * @param why           Receives the reason when the pipeline could not be built.
     * @param failure       Receives which failure it was (see PipelineFailure).
     * @param held          The content lock proof (the caller holds the caches' lock).
     * @return The pipeline's share, or empty.
     */
    [[nodiscard]] std::shared_ptr<PipelineHandle> ensureFullscreenPipeline(const ProgramEntry&                          fragment,
                                                                           const vn::graphics::ContentRef&              identity,
                                                                           const ProgramEntry&                          vertex,
                                                                           const RenderPassCompatibility& compatibility,
                                                                           vn::String&                                  why,
                                                                           PipelineFailure&                             failure,
                                                                           const ContentLock::Lock&                     held);

    /**
     * @brief Drops @p description's compiled modules and every pipeline built from them.
     *
     * @details
     * - THE PIPELINES GO FIRST: they are keyed by the program's IDENTITY AND REVISION (see `PipelineKey`), so
     *   once the entries are gone they could never be looked up again - keeping them alive would be a leak nothing
     *   can name. The released objects park behind their own shares (`ContentRetirement`).
     *
     * @param description The program's text as the frame named it (the live value's identity is read here).
     * @param held        The content lock proof (the caller holds the caches' lock).
     * @return Entries dropped: the program plus the pipelines keyed by it (0 when nothing was resident).
     */
    std::size_t releaseProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description, const ContentLock::Lock& held);

    /**
     * @brief Ends every program revision these programs are the last holder of - the program half of the frame-end
     *        ownership sweep.
     *
     * @details
     * - WHAT IT ENDS: a program whose last non-cache holder went (the `ShaderProgram` object was destroyed, or
     *   nobody describes it any more) and, with it, every pipeline compiled for that revision.
     * - THE LEASE, NOT A CENSUS (see `ProgramEntry`): one row's empty lease says this revision is nobody's, and every
     *   variant row for it goes with the same withdrawal - the key carries the identity, so the withdrawal reads
     *   nothing off the value that ended.
     * - WHERE AND WHY IT COSTS O(#resident entries): the frame's end, once; the working vector is reused so a
     *   steady frame allocates nothing.
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return How many entries and pipelines were withdrawn.
     */
    std::size_t sweepUnheldPrograms(const ContentLock::Lock& held);

    /**
     * @brief Gets the pipeline cache's bytes as the device's driver would reload them (empty when there is no cache).
     *
     * @details
     * - THE OTHER HALF OF `create`'s `pipeline_cache_data`: what this session accumulated is read out HERE and handed
     *   to whoever persists it (the device's PipelineCacheFile). Asking a driver for its cache is not free, so this
     *   is called once, when a session ends - not per frame.
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return The blob (`vkGetPipelineCacheData`'s bytes), or empty when the cache could not be created or is empty.
     */
    std::vector<std::byte> pipelineCacheBytes(const ContentLock::Lock& held) const;

    /**
     * @brief Gets the compiled-content numbers (see Progress).
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return The numbers at this moment.
     */
    Progress progress(const ContentLock::Lock& held) const noexcept;

    /**
     * @brief Gets how many `VkPipeline` objects these programs built over their lifetime.
     *
     * @details
     * - THE COUNTER THE RESIZE RULE IS OBSERVED WITH: a frame drawn again after an extent change must leave it where
     *   it was (a pipeline is keyed by the attachment SHAPE and states no extent), while a shape change or a new
     *   program moves it.
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return Pipelines created since @ref create (0 after a failure that built none).
     */
    std::uint64_t pipelinesCreated(const ContentLock::Lock& held) const noexcept;

    /**
     * @brief Gets how many pipelines the driver reported as served from the cache (see @ref setCreationFeedback).
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return The hits, cumulative.
     */
    std::uint64_t pipelineCacheHits(const ContentLock::Lock& held) const noexcept;

    /**
     * @brief Answers whether the driver REFUSED the cache a previous session left.
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return true when the cache handed to `create` was refused.
     */
    bool pipelineCachePreloadRefused(const ContentLock::Lock& held) const noexcept;

    /**
     * @brief Answers whether a previous session's cache was HANDED to the driver at create.
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     * @return true when `pInitialData` was set.
     */
    bool pipelineCachePreloadHanded(const ContentLock::Lock& held) const noexcept;

  private:
    struct Impl;

    std::unique_ptr<Impl> impl;
};

VN_BACKEND_VK_NS_END
