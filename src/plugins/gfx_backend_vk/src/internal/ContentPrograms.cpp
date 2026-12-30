#include <vine/backend_vk/internal/ContentPrograms.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/graphics/BuiltinShaders.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief The coordinator: the two stores, the one retirement seam and the built-in full-screen vertex description.
 *
 * @details
 * - `ProgramStore` compiles programs and owns their modules; `PipelineStore` owns layouts, the pipeline cache and
 *   built pipelines. Neither store knows the other's tables, and neither duplicates the lock or the park seam.
 * - This type is the only place that orders a withdrawal: pipelines go first (a pipeline key names the program
 *   identity, so once the program rows are gone it could never be found again), then the program's modules.
 * - Teardown order is the same rule: pipelines before programs, then the retirement seam is cleared before anything
 *   is destroyed because the device is already idle.
 */
struct ContentPrograms::Impl {
    ContentRetirement retirement{};
    ProgramStore      programs{};
    PipelineStore     pipelines{};
    /// The engine's full-screen vertex stage (the fragment stage of a full-screen draw is the draw's own program).
    vn::sptr<const vn::graphics::ShaderProgramDescription> fullscreen_vertex{};

    std::size_t withdrawProgram(const vn::graphics::ContentRef& identity)
    {
        // PIPELINES BEFORE MODULES: every pipeline built for this identity goes first; both kinds of objects park
        // behind the same retirement seam, so a frame that still names either is never invalidated.
        std::size_t dropped = pipelines.withdrawProgram(identity, retirement);
        dropped += programs.withdrawProgram(identity, retirement);
        return dropped;
    }

    std::size_t sweepUnheldPrograms()
    {
        const std::vector<vn::graphics::ContentRef>& ended = programs.collectUnheld();
        std::size_t                                  withdrawn = 0U;
        for (const vn::graphics::ContentRef& identity : ended) {
            withdrawn += withdrawProgram(identity);
        }
        return withdrawn;
    }

    void destroyAll() noexcept
    {
        // A TEARDOWN DESTROYS, IT DOES NOT PARK: the device has idled its queue before calling this, so a park here
        // would outlive the queue that would have run it. Pipelines go before program modules.
        retirement.clear();
        pipelines.destroy();
        programs.destroy();
        fullscreen_vertex = nullptr;
    }
};

ContentPrograms::ContentPrograms()
  : impl(std::make_unique<Impl>())
{}

ContentPrograms::~ContentPrograms()
{
    destroy();
}

bool ContentPrograms::create(const VolkDeviceTable&           table,
                             const VkDevice                   device,
                             const DeviceFacts&               facts,
                             const std::span<const std::byte> pipeline_cache_data,
                             const ContentLock::Lock&         held)
{
    (void)held; // the type is the proof; an unheld lock cannot be built outside ContentLock (see `ContentLock`)
    impl->destroyAll();
    if (device == VK_NULL_HANDLE) {
        return false;
    }

    impl->programs.open(table, device);
    if (!impl->pipelines.create(table, device, facts, pipeline_cache_data)) {
        impl->destroyAll();
        return false;
    }

    // The engine's full-screen vertex stage: the interface every full-screen fragment stage is written against.
    const vn::sptr<vn::graphics::ShaderProgram> fullscreen = vn::graphics::fullscreenVertexProgram();
    impl->fullscreen_vertex = fullscreen != nullptr ? fullscreen->description() : vn::sptr<const vn::graphics::ShaderProgramDescription>{};
    if (impl->fullscreen_vertex == nullptr) {
        // THE CONTRACT IS "ON FAILURE NOTHING IS LEFT BEHIND" (see the header): no layouts or pipeline cache outlive
        // a session whose built-in vertex stage never resolved.
        impl->destroyAll();
        return false;
    }
    return true;
}

void ContentPrograms::destroy() noexcept
{
    impl->destroyAll();
}

bool ContentPrograms::ready() const noexcept
{
    return impl->programs.ready() && impl->pipelines.ready();
}

const VolkDeviceTable& ContentPrograms::table() const noexcept
{
    return impl->pipelines.table();
}

void ContentPrograms::setRetirement(ContentParkFn park, const ContentLock::Lock& held)
{
    (void)held;
    impl->retirement.set(std::move(park));
}

const vn::sptr<const vn::graphics::ShaderProgramDescription>& ContentPrograms::fullscreenVertex() const noexcept
{
    return impl->fullscreen_vertex;
}

VkDescriptorSetLayout ContentPrograms::contentSetLayout() const noexcept
{
    return impl->pipelines.contentSetLayout();
}

VkDescriptorSetLayout ContentPrograms::drawSetLayout() const noexcept
{
    return impl->pipelines.drawSetLayout();
}

VkDescriptorSetLayout ContentPrograms::fullscreenSetLayout() const noexcept
{
    return impl->pipelines.fullscreenSetLayout();
}

VkPipelineLayout ContentPrograms::contentPipelineLayout() const noexcept
{
    return impl->pipelines.contentPipelineLayout();
}

VkPipelineLayout ContentPrograms::fullscreenPipelineLayout() const noexcept
{
    return impl->pipelines.fullscreenPipelineLayout();
}

VkDescriptorSetLayout ContentPrograms::batchDrawSetLayout() const noexcept
{
    return impl->pipelines.batchDrawSetLayout();
}

VkPipelineLayout ContentPrograms::batchContentPipelineLayout() const noexcept
{
    return impl->pipelines.batchContentPipelineLayout();
}

ContentPrograms::ProgramEntry* ContentPrograms::ensureProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description,
                                                              const vn::graphics::ProgramVariant&                           variant,
                                                              vn::String&                                                   why,
                                                              const ContentLock::Lock&                                      held,
                                                              const bool                                                    batch_draw)
{
    (void)held;
    return impl->programs.ensureProgram(description, variant, why, batch_draw);
}

void ContentPrograms::filterVertexLayoutForProgram(const ProgramEntry& program, VertexLayoutKey& layout) noexcept
{
    ProgramStore::filterVertexLayoutForProgram(program, layout);
}

std::shared_ptr<ContentPrograms::PipelineHandle> ContentPrograms::ensureContentPipeline(const ProgramEntry&                   program,
                                                                                        const vn::graphics::ContentRef&       identity,
                                                                                        const VertexLayoutKey&                vertex_layout,
                                                                                        const vn::graphics::ProgramVariant&   variant,
                                                                                        const RenderPassCompatibility&        compatibility,
                                                                                        const vn::graphics::Topology          topology,
                                                                                        vn::String&                           why,
                                                                                        PipelineFailure&                      failure,
                                                                                        const ContentLock::Lock&              held,
                                                                                        const bool                            batch_draw)
{
    (void)held;
    return impl->pipelines.ensureContentPipeline(program, identity, vertex_layout, variant, compatibility, topology, why, failure, batch_draw);
}

std::shared_ptr<ContentPrograms::PipelineHandle> ContentPrograms::ensureFullscreenPipeline(const ProgramEntry&              fragment,
                                                                                           const vn::graphics::ContentRef&  identity,
                                                                                           const ProgramEntry&              vertex,
                                                                                           const RenderPassCompatibility&   compatibility,
                                                                                           vn::String&                      why,
                                                                                           PipelineFailure&                 failure,
                                                                                           const ContentLock::Lock&         held)
{
    (void)held;
    return impl->pipelines.ensureFullscreenPipeline(fragment, identity, vertex, compatibility, why, failure);
}

std::size_t ContentPrograms::releaseProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description, const ContentLock::Lock& held)
{
    (void)held;
    if (!ready() || description == nullptr) {
        return 0;
    }
    // THE ONE WITHDRAWAL BODY IS THE COORDINATOR'S: this verb and the frame-end sweep that ends a revision nobody
    // holds any more must not answer "when does a program leave" twice.
    return impl->withdrawProgram(description->ref());
}

std::size_t ContentPrograms::sweepUnheldPrograms(const ContentLock::Lock& held)
{
    (void)held;
    if (!ready()) {
        return 0;
    }
    return impl->sweepUnheldPrograms();
}

std::vector<std::byte> ContentPrograms::pipelineCacheBytes(const ContentLock::Lock& held) const
{
    (void)held;
    return impl->pipelines.pipelineCacheBytes();
}

ContentPrograms::Progress ContentPrograms::progress(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    Progress out;
    out.program_builds    = impl->programs.programBuilds();
    out.pipeline_builds   = impl->pipelines.pipelinesCreated();
    out.pipeline_releases = impl->pipelines.pipelineReleases();
    out.pipelines_live    = impl->pipelines.pipelinesLive();
    return out;
}

std::uint64_t ContentPrograms::pipelinesCreated(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->pipelines.pipelinesCreated();
}

std::uint64_t ContentPrograms::pipelineCacheHits(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->pipelines.pipelineCacheHits();
}

bool ContentPrograms::pipelineCachePreloadRefused(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->pipelines.pipelineCachePreloadRefused();
}

bool ContentPrograms::pipelineCachePreloadHanded(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->pipelines.pipelineCachePreloadHanded();
}

VN_BACKEND_VK_NS_END
