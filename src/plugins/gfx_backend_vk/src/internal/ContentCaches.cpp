#include <vine/backend_vk/internal/ContentCaches.hpp>

#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/ResourceTokens.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

VN_BACKEND_VK_NS_BEGIN

ContentCaches::ContentCaches()
{
    batches_.setParticipants(ContentUploadBatches::Participants{
      .finish =
          [this](const ContentBatchId batch, const ContentBatchVerdict verdict, const ContentLock::Lock& held, ContentUploadBatches& coordinator) {
              switch (verdict) {
              case ContentBatchVerdict::Completed:
                  images_.batchCompleted(batch, held);
                  geometry_.batchCompleted(batch, held);
                  break;
              case ContentBatchVerdict::Refused:
                  images_.batchRefused(batch, held);
                  geometry_.batchRefused(batch, held);
                  break;
              case ContentBatchVerdict::Unproven:
                  images_.batchUnproven(batch, held, coordinator);
                  geometry_.batchUnproven(batch, held, coordinator);
                  break;
              }
          },
      .abandon = [this](const ContentBatchId batch, const ContentLock::Lock& held) {
          images_.batchAbandoned(batch, held);
          geometry_.batchAbandoned(batch, held);
      },
      .close = [this](const ContentBatchId batch, const ContentLock::Lock& held) {
          images_.closeBatch(batch, held);
          geometry_.closeBatch(batch, held);
      },
      .has_pending = [this](const ContentBatchId batch, const ContentLock::Lock& held) {
          return images_.hasPendingUploads(batch, held) || geometry_.hasPendingUploads(batch, held);
      },
    });
}

ContentCaches::~ContentCaches()
{
    destroy();
}

bool ContentCaches::create(const VolkDeviceTable&           table,
                           const VkDevice                   device,
                           const VkPhysicalDevice           physical,
                           MemoryAllocator&                 allocator,
                           const DeviceFacts&               facts,
                           ResourceTokens&                  tokens,
                           const std::span<const std::byte> pipeline_cache_data)
{
    const ContentLock::Lock held = lock();
    destroyAll(held);
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    facts_ = &facts;

    // ONE SET OF UNITS, THREE STEPS: a failure in any step tears down what earlier steps built, so the caller may
    // simply refuse to come up (`create`'s contract). Each unit is created with the proof already in hand.
    if (!programs_.create(table, device, facts, pipeline_cache_data, held)) {
        destroyAll(held);
        return false;
    }
    if (!geometry_.create(table, device, allocator, facts, held)) {
        destroyAll(held);
        return false;
    }
    if (!images_.create(table, device, allocator, facts, tokens, held)) {
        destroyAll(held);
        return false;
    }
    return true;
}

void ContentCaches::destroy() noexcept
{
    const ContentLock::Lock held = lock();
    destroyAll(held);
}

void ContentCaches::destroyAll(const ContentLock::Lock& held) noexcept
{
    // TEARDOWN DESTROYS, IT DOES NOT PARK: clearing each unit's park seam BEFORE closing the open batch books means
    // `batches_.destroy(held)` cannot route a closed batch's pending entries into the device's retirement queue
    // while the units are being torn down. The caller holds the lock (or is `create`, which already holds it), so
    // this calls the units' unguarded teardown verbs.
    images_.setRetirement({}, held);
    geometry_.setRetirement({}, held);
    programs_.setRetirement({}, held);
    batches_.destroy(held);
    programs_.destroy();
    geometry_.destroy();
    images_.destroy();
    facts_ = nullptr;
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

float ContentCaches::lineWidthLimit() const noexcept
{
    return facts_ != nullptr ? facts_->max_line_width : 1.0F;
}

bool ContentCaches::fillModeNonSolid() const noexcept
{
    return facts_ != nullptr && facts_->fill_mode_non_solid;
}

std::uint32_t ContentCaches::uniformAlignment() const noexcept
{
    return facts_ != nullptr ? facts_->uniform_alignment : detail::kDefaultUniformAlignment;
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

void ContentCaches::overrideMaxSamplerCountForTest(const std::uint32_t max_samplers) noexcept
{
    const ContentLock::Lock held = lock();
    images_.overrideMaxSamplerCountForTest(max_samplers, held);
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

ContentBatchHandle ContentCaches::openUploadBatch()
{
    const ContentLock::Lock held = lock();
    return batches_.open();
}

bool ContentCaches::hasPendingUploads(const ContentBatchId batch) const
{
    const ContentLock::Lock held = lock();
    return batches_.hasPending(batch, held);
}

std::size_t ContentCaches::releaseTexture(const vn::graphics::Texture& texture)
{
    const ContentLock::Lock held = lock();
    return images_.releaseTexture(texture, held);
}

void ContentCaches::endFrame(const ContentBatchId batch, const ContentBatchVerdict verdict) noexcept
{
    const ContentLock::Lock held = lock();
    if (!ready()) {
        return;
    }
    batches_.finish(batch, verdict, held);
    // AND THE OWNERSHIP A FRAME'S END SETTLES, in the order the header states: geometry entries (which drop the
    // bindings that keep uploads alive), the uploads themselves, then programs with their pipelines, then textures.
    (void)geometry_.sweepUnheldGeometries(held);
    (void)programs_.sweepUnheldPrograms(held);
    (void)images_.sweepUnheldTextures(held);
}

void ContentCaches::abandonFrame(const ContentBatchId batch) noexcept
{
    const ContentLock::Lock held = lock();
    if (!ready()) {
        return;
    }
    batches_.abandon(batch, held);
    (void)geometry_.sweepUnheldGeometries(held);
    (void)programs_.sweepUnheldPrograms(held);
    (void)images_.sweepUnheldTextures(held);
}
VN_BACKEND_VK_NS_END
