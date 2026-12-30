#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

#include <volk.h>

#include <vine/String.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/backend_vk/internal/ProgramStore.hpp>
#include <vine/graphics/ProgramVariant.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_BACKEND_VK_NS_BEGIN

class ContentRetirement;
struct DeviceFacts;

/**
 * @brief What stopped a graphics pipeline: the stages it was handed, or the driver.
 *
 * @details
 * - `StageMissing` is a program whose text resolves no module for a stage the pipeline states; `DriverRefused` is a
 *   state the driver refused. The two send a host to different places, so they stay distinct.
 */
enum class PipelineFailure : std::uint8_t
{
    StageMissing,  ///< A program declares no module for a stage a graphics pipeline states; nothing reached the driver.
    DriverRefused, ///< vkCreateGraphicsPipelines answered a failure.
};

/// One built pipeline held as a share so a frame that resolved it can keep it alive.
struct PipelineHandle {
    VkPipeline pipeline{ VK_NULL_HANDLE };
};

/**
 * @brief THE BUILT PIPELINES, their layouts and pipeline cache: creation, refusals, identities and release.
 *
 * @details
 * - PATH: `ContentPrograms` coordinates this store with `ProgramStore` under one content-lock proof. This store never
 *   compiles shaders; the compiled program entries come from `ProgramStore`.
 * - ONE KEY, ONE PIPELINE: `PipelineKey` is the complete recipe identity; a hit is a table lookup, a refusal is
 *   remembered once per key, and a program release withdraws every pipeline built for it through the reverse index.
 * - PIPELINES GO BEFORE MODULES: `ContentPrograms` calls @ref withdrawProgram before `ProgramStore`'s withdrawal, and
 *   destroys this store before the program store at teardown.
 * - RELEASE PARKS BEHIND THE COORDINATOR'S RETIREMENT SEAM: a frame that resolved a pipeline holds a share, so a
 *   release while another driver records destroys nothing that driver is about to submit.
 * - Not thread-safe on its own: every verb is called by `ContentPrograms` on the thread that holds the content lock.
 */
class PipelineStore final {
  public:
    PipelineStore();
    ~PipelineStore();

    PipelineStore(const PipelineStore&)            = delete;
    PipelineStore& operator=(const PipelineStore&) = delete;

  public:
    /**
     * @brief Creates the set/pipeline layouts and the session pipeline cache over @p device.
     *
     * @param table               The device's entry points (borrowed).
     * @param device              The logical device (borrowed).
     * @param facts               The immutable session device facts; only the `creation_feedback` switch is retained.
     * @param pipeline_cache_data A cache a previous session saved (empty starts cold).
     * @return true when every layout and the pipeline cache exist; on failure nothing is left behind.
     */
    [[nodiscard]] bool create(const VolkDeviceTable&           table,
                              VkDevice                         device,
                              const DeviceFacts&               facts,
                              std::span<const std::byte>       pipeline_cache_data) noexcept;

    /** @brief Destroys every pipeline, layout and cache object (idempotent; teardown only). */
    void destroy() noexcept;

    /** @brief Answers whether the layouts and cache exist. */
    bool ready() const noexcept;

    /** @brief Gets the device's entry points (all null before @ref create). */
    const VolkDeviceTable& table() const noexcept;

    /** @brief Gets set 0's layout of a content program. */
    VkDescriptorSetLayout contentSetLayout() const noexcept
    {
        return content_set_layout_;
    }

    /** @brief Gets set 1's layout of a content program. */
    VkDescriptorSetLayout drawSetLayout() const noexcept
    {
        return draw_set_layout_;
    }

    /** @brief Gets set 0's layout of a full-screen program. */
    VkDescriptorSetLayout fullscreenSetLayout() const noexcept
    {
        return fullscreen_set_layout_;
    }

    /** @brief Gets the batch draw-record storage-buffer layout (set 1 of a batch content pipeline). */
    VkDescriptorSetLayout batchDrawSetLayout() const noexcept
    {
        return batch_draw_set_layout_;
    }

    /** @brief Gets the two-set pipeline layout every content pipeline is built with. */
    VkPipelineLayout contentPipelineLayout() const noexcept
    {
        return content_pipeline_layout_;
    }

    /** @brief Gets the one-set pipeline layout every full-screen pipeline is built with. */
    VkPipelineLayout fullscreenPipelineLayout() const noexcept
    {
        return fullscreen_pipeline_layout_;
    }

    /** @brief Gets the two-set pipeline layout every batch content pipeline is built with. */
    VkPipelineLayout batchContentPipelineLayout() const noexcept
    {
        return batch_content_pipeline_layout_;
    }

    /**
     * @brief Gets (or builds) the pipeline of a content draw.
     *
     * @param program       The compiled program (both stages required).
     * @param identity      The program's identity (the pipeline key's program half).
     * @param vertex_layout The complete recipe vertex layout.
     * @param variant       The variant the program was compiled under.
     * @param compatibility The target's pipeline compatibility (the key's shape half).
     * @param topology      The draw's effective topology.
     * @param why           Receives the reason when the pipeline could not be built.
     * @param failure       Receives which failure it was.
     * @return The pipeline's share, or empty.
     */
    [[nodiscard]] std::shared_ptr<PipelineHandle> ensureContentPipeline(const ProgramEntry&                   program,
                                                                        const vn::graphics::ContentRef&       identity,
                                                                        const VertexLayoutKey&                vertex_layout,
                                                                        const vn::graphics::ProgramVariant&   variant,
                                                                        const RenderPassCompatibility&        compatibility,
                                                                        vn::graphics::Topology                topology,
                                                                        vn::String&                           why,
                                                                        PipelineFailure&                      failure,
                                                                        bool                                  batch_draw = false);

    /**
     * @brief Gets (or builds) the pipeline of a full-screen draw.
     *
     * @param fragment      The compiled fragment program.
     * @param identity      The fragment program's identity.
     * @param vertex        The compiled full-screen vertex stage.
     * @param compatibility The destination's pipeline compatibility.
     * @param why           Receives the reason when the pipeline could not be built.
     * @param failure       Receives which failure it was.
     * @return The pipeline's share, or empty.
     */
    [[nodiscard]] std::shared_ptr<PipelineHandle> ensureFullscreenPipeline(const ProgramEntry&              fragment,
                                                                           const vn::graphics::ContentRef&  identity,
                                                                           const ProgramEntry&              vertex,
                                                                           const RenderPassCompatibility&   compatibility,
                                                                           vn::String&                      why,
                                                                           PipelineFailure&                 failure);

    /**
     * @brief Withdraws every pipeline and remembered refusal keyed by @p program.
     *
     * @param program    The program identity whose pipelines go.
     * @param retirement The coordinator's park seam (empty destroys now).
     * @return How many live pipelines were dropped.
     */
    std::size_t withdrawProgram(const vn::graphics::ContentRef& program, ContentRetirement& retirement);

    /** @brief Gets the pipeline cache's bytes (empty when there is no cache or it is empty). */
    std::vector<std::byte> pipelineCacheBytes() const;

    /** @brief Gets how many pipelines were created, cumulative. */
    std::uint64_t pipelinesCreated() const noexcept
    {
        return created_;
    }

    /** @brief Gets how many pipelines were destroyed by program withdrawal, cumulative. */
    std::uint64_t pipelineReleases() const noexcept
    {
        return pipeline_releases_;
    }

    /** @brief Gets how many pipelines are live now. */
    std::uint32_t pipelinesLive() const noexcept
    {
        return static_cast<std::uint32_t>(pipelines_.size());
    }

    /** @brief Gets how many pipelines the driver reported as served from the cache. */
    std::uint64_t pipelineCacheHits() const noexcept
    {
        return cache_hits_;
    }

    /** @brief Answers whether the driver refused the cache a previous session left. */
    bool pipelineCachePreloadRefused() const noexcept
    {
        return preload_refused_;
    }

    /** @brief Answers whether a previous session's cache was handed to the driver at create. */
    bool pipelineCachePreloadHanded() const noexcept
    {
        return preload_handed_;
    }

  private:
    /// A driver/state refusal remembered per pipeline key.
    struct PipelineRefusal {
        PipelineFailure failure{ PipelineFailure::DriverRefused };
        vn::String      why{};
    };

    static void assignCompatibility(RenderPassCompatibility& destination, const RenderPassCompatibility& source);

    void rememberRefusal(const PipelineKey& key, PipelineFailure failure, const vn::String& why);

    std::shared_ptr<PipelineHandle> buildPipeline(const PipelineKey& key,
                                                                VkShaderModule     vertex,
                                                                const std::string& vertex_entry,
                                                                VkShaderModule     fragment,
                                                                const std::string& fragment_entry,
                                                                VkPipelineLayout   layout,
                                                                vn::String&        why,
                                                                PipelineFailure&   failure);

    void destroyPipelines() noexcept;

    const VolkDeviceTable* table_{ nullptr };
    VolkDeviceTable        empty_table_{};
    VkDevice               device_{ VK_NULL_HANDLE };
    /// Whether the driver answers pipeline creation feedback (copied at create; the facts are not retained).
    bool                   creation_feedback_{ false };

    VkDescriptorSetLayout content_set_layout_{ VK_NULL_HANDLE };
    VkDescriptorSetLayout draw_set_layout_{ VK_NULL_HANDLE };
    VkDescriptorSetLayout fullscreen_set_layout_{ VK_NULL_HANDLE };
    VkDescriptorSetLayout batch_draw_set_layout_{ VK_NULL_HANDLE };
    VkPipelineLayout      content_pipeline_layout_{ VK_NULL_HANDLE };
    VkPipelineLayout      fullscreen_pipeline_layout_{ VK_NULL_HANDLE };
    VkPipelineLayout      batch_content_pipeline_layout_{ VK_NULL_HANDLE };
    VkPipelineCache       pipeline_cache_{ VK_NULL_HANDLE };

    /// One lookup key rebuilt in place across commands and frames (the key's vectors keep capacity).
    PipelineKey pipeline_key_scratch_{};
    std::unordered_map<PipelineKey, std::shared_ptr<PipelineHandle>, PipelineKeyHash> pipelines_{};
    std::unordered_map<PipelineKey, PipelineRefusal, PipelineKeyHash>                 refused_pipelines_{};
    /// The pipeline keys grouped by the program identity they were built for.
    std::unordered_map<vn::graphics::ContentRef, std::vector<PipelineKey>> program_pipelines_{};

    std::uint64_t created_{ 0 };
    std::uint64_t pipeline_releases_{ 0 };
    std::uint64_t cache_hits_{ 0 };
    bool          preload_refused_{ false };
    bool          preload_handed_{ false };
};

VN_BACKEND_VK_NS_END
