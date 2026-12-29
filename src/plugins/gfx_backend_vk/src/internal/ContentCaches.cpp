#include <vine/backend_vk/internal/ContentCaches.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

VN_BACKEND_VK_NS_BEGIN

ContentCaches::ContentCaches() = default;

ContentCaches::~ContentCaches()
{
    destroy();
}

bool ContentCaches::create(const VolkDeviceTable&           table,
                           const VkDevice                   device,
                           const VkPhysicalDevice           physical,
                           MemoryAllocator&                 allocator,
                           const std::uint32_t              uniform_alignment,
                           const std::span<const std::byte> pipeline_cache_data)
{
    const ContentLock::Lock held = lock();
    destroyAll();
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    uniform_alignment_ = uniform_alignment != 0U ? uniform_alignment : detail::kDefaultUniformAlignment;

    // ONE SET OF UNITS, THREE STEPS: a failure in any step tears down what earlier steps built, so the caller may
    // simply refuse to come up (`create`'s contract). Each unit is created with the proof already in hand.
    if (!programs_.create(table, device, pipeline_cache_data, held)) {
        destroyAll();
        return false;
    }
    if (!geometry_.create(table, device, allocator, held)) {
        destroyAll();
        return false;
    }
    if (!images_.create(table, device, physical, allocator, held)) {
        destroyAll();
        return false;
    }
    return true;
}

void ContentCaches::destroy() noexcept
{
    const ContentLock::Lock held = lock();
    destroyAll();
}

void ContentCaches::destroyAll() noexcept
{
    // EACH UNIT TEARS ITSELF DOWN: park cleared, objects destroyed, counters blanked. The caller holds the lock (or
    // is `create`, which already holds it), so this calls the units' unguarded teardown verbs.
    programs_.destroy();
    geometry_.destroy();
    images_.destroy();
    // THE DEVICE SETTINGS GO BACK TO THEIR PRE-SESSION DEFAULTS: a later create or a report before the next create
    // sees no number a torn-down device happened to hold.
    max_line_width_    = 1.0F;
    uniform_alignment_ = detail::kDefaultUniformAlignment;
    fill_mode_non_solid_ = false;
}

bool ContentCaches::ready() const noexcept
{
    return programs_.ready();
}

const VolkDeviceTable& ContentCaches::table() const noexcept
{
    return programs_.table();
}

void ContentCaches::setRetirement(ContentParkFn park)
{
    const ContentLock::Lock held = lock();
    // ONE SEAM, THREE COPIES: each unit owns the park's copy it will run, and the last one moves the caller's value.
    programs_.setRetirement(park, held);
    geometry_.setRetirement(park, held);
    images_.setRetirement(std::move(park), held);
}

void ContentCaches::setCreationFeedback(const bool on) noexcept
{
    const ContentLock::Lock held = lock();
    programs_.setCreationFeedback(on, held);
}

void ContentCaches::setLineWidthLimit(const float max_line_width) noexcept
{
    const ContentLock::Lock held = lock();
    max_line_width_              = max_line_width >= 1.0F ? max_line_width : 1.0F;
}

float ContentCaches::lineWidthLimit() const noexcept
{
    return max_line_width_;
}

void ContentCaches::setFillModeNonSolid(const bool enabled) noexcept
{
    const ContentLock::Lock held = lock();
    fill_mode_non_solid_       = enabled;
}

bool ContentCaches::fillModeNonSolid() const noexcept
{
    return fill_mode_non_solid_;
}

std::uint32_t ContentCaches::uniformAlignment() const noexcept
{
    return uniform_alignment_;
}

VkDescriptorSetLayout ContentCaches::contentSetLayout() const noexcept
{
    return programs_.contentSetLayout();
}

VkDescriptorSetLayout ContentCaches::drawSetLayout() const noexcept
{
    return programs_.drawSetLayout();
}

VkDescriptorSetLayout ContentCaches::fullscreenSetLayout() const noexcept
{
    return programs_.fullscreenSetLayout();
}

VkPipelineLayout ContentCaches::contentPipelineLayout() const noexcept
{
    return programs_.contentPipelineLayout();
}

VkPipelineLayout ContentCaches::fullscreenPipelineLayout() const noexcept
{
    return programs_.fullscreenPipelineLayout();
}

std::uint64_t ContentCaches::pipelinesCreated() const noexcept
{
    const ContentLock::Lock held = lock();
    return programs_.pipelinesCreated(held);
}

std::uint64_t ContentCaches::pipelineCacheHits() const noexcept
{
    const ContentLock::Lock held = lock();
    return programs_.pipelineCacheHits(held);
}

bool ContentCaches::pipelineCachePreloadRefused() const noexcept
{
    const ContentLock::Lock held = lock();
    return programs_.pipelineCachePreloadRefused(held);
}

bool ContentCaches::pipelineCachePreloadHanded() const noexcept
{
    const ContentLock::Lock held = lock();
    return programs_.pipelineCachePreloadHanded(held);
}

std::vector<std::byte> ContentCaches::pipelineCacheBytes() const
{
    const ContentLock::Lock held = lock();
    return programs_.pipelineCacheBytes(held);
}

ContentCaches::Numbers ContentCaches::numbers() const
{
    const ContentLock::Lock held = lock();
    Numbers                 out;
    out.programs = programs_.progress(held);
    out.geometry = geometry_.progress(held);
    out.images   = images_.progress(held);
    return out;
}

void ContentCaches::setMaxAnisotropy(const float max_anisotropy) noexcept
{
    const ContentLock::Lock held = lock();
    images_.setMaxAnisotropy(max_anisotropy, held);
}

void ContentCaches::setMaxTextureExtent(const std::uint32_t max_extent) noexcept
{
    const ContentLock::Lock held = lock();
    images_.setMaxTextureExtent(max_extent, held);
}

void ContentCaches::setMaxSamplerLodBias(const float max_lod_bias) noexcept
{
    const ContentLock::Lock held = lock();
    images_.setMaxSamplerLodBias(max_lod_bias, held);
}

void ContentCaches::setMaxSamplerCount(const std::uint32_t max_samplers) noexcept
{
    const ContentLock::Lock held = lock();
    images_.setMaxSamplerCount(max_samplers, held);
}

void ContentCaches::setSamplerMirrorClampToEdge(const bool enabled) noexcept
{
    const ContentLock::Lock held = lock();
    images_.setSamplerMirrorClampToEdge(enabled, held);
}

std::uint64_t ContentCaches::lockAcquisitions() const noexcept
{
    return lock_.acquisitions();
}

std::uint64_t ContentCaches::lockWaits() const noexcept
{
    return lock_.waits();
}

ResidencyClaims& ContentCaches::residency() noexcept
{
    return geometry_.residency();
}

const ResidencyClaims& ContentCaches::residency() const noexcept
{
    return geometry_.residency();
}

ContentLock::Lock ContentCaches::lock() const
{
    return lock_.lock();
}

ContentPrograms& ContentCaches::programs() noexcept
{
    return programs_;
}

const ContentPrograms& ContentCaches::programs() const noexcept
{
    return programs_;
}

ContentGeometry& ContentCaches::geometry() noexcept
{
    return geometry_;
}

const ContentGeometry& ContentCaches::geometry() const noexcept
{
    return geometry_;
}

ContentImages& ContentCaches::images() noexcept
{
    return images_;
}

const ContentImages& ContentCaches::images() const noexcept
{
    return images_;
}

std::size_t ContentCaches::releaseGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description)
{
    const ContentLock::Lock held = lock();
    return geometry_.releaseGeometry(description, held);
}

std::size_t ContentCaches::releaseProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description)
{
    const ContentLock::Lock held = lock();
    return programs_.releaseProgram(description, held);
}

std::size_t ContentCaches::releaseStreams(const void* buffer)
{
    const ContentLock::Lock held = lock();
    return geometry_.releaseStreams(buffer, held);
}

ContentBatchId ContentCaches::openUploadBatch()
{
    const ContentLock::Lock held = lock();
    return images_.openBatch(held);
}

void ContentCaches::closeUploadBatch(const ContentBatchId batch) noexcept
{
    const ContentLock::Lock held = lock();
    images_.closeBatch(batch, held);
    geometry_.closeBatch(batch, held);
}

bool ContentCaches::hasPendingUploads(const ContentBatchId batch) const
{
    const ContentLock::Lock held = lock();
    // BOTH KINDS OF UPLOAD: a texture copy and a device-local stream copy are recorded on the same driver's command
    // buffer, and a warm-up whose only work was a stream copy has to submit its batch as well.
    return images_.hasPendingUploads(batch, held) || geometry_.hasPendingUploads(batch, held);
}

std::size_t ContentCaches::releaseTexture(const vn::graphics::Texture& texture)
{
    const ContentLock::Lock held = lock();
    return images_.releaseTexture(texture, held);
}

void ContentCaches::endFrame(const ContentBatchId batch, const bool completed) noexcept
{
    const ContentLock::Lock held = lock();
    if (!ready()) {
        return;
    }
    // TWO OUTCOMES, ONE PLACE THEY MEET (see the header): a batch whose fence was waited on publishes what it copied,
    // a batch that never reached the queue publishes nothing.
    if (completed) {
        images_.batchCompleted(batch, held);
        geometry_.batchCompleted(batch, held);
    }
    else {
        images_.batchAbandoned(batch, held);
        geometry_.batchAbandoned(batch, held);
    }
    // AND THE OWNERSHIP A FRAME'S END SETTLES, in the order the header states: geometry entries (which drop the
    // bindings that keep uploads alive), the uploads themselves, then programs with their pipelines, then textures.
    (void)geometry_.sweepUnheldGeometries(held);
    (void)programs_.sweepUnheldPrograms(held);
    (void)images_.sweepUnheldTextures(held);
}

VN_BACKEND_VK_NS_END
