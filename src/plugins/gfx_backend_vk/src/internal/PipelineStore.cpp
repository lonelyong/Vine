#include <vine/backend_vk/internal/PipelineStore.hpp>

#include <algorithm>
#include <utility>

#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/ContentPark.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/PipelineBuilder.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

using detail::kDrawBinding;
using detail::kFullscreenSamplerBindingBase;
using detail::kFullscreenSamplerBindings;
using detail::kLightsBinding;
using detail::kMaterialBinding;
using detail::kShadowBlockBinding;
using detail::kShadowMapBinding;
using detail::kTextureBindingBase;
using detail::kTextureSlots;

} // namespace

PipelineStore::PipelineStore() = default;

PipelineStore::~PipelineStore()
{
    destroy();
}

void PipelineStore::assignCompatibility(RenderPassCompatibility& destination, const RenderPassCompatibility& source)
{
    destination.color_formats.assign(source.color_formats.begin(), source.color_formats.end());
    destination.depth_format = source.depth_format;
    destination.device_color_formats.assign(source.device_color_formats.begin(), source.device_color_formats.end());
    destination.device_depth_format = source.device_depth_format;
    destination.samples             = source.samples;
}

bool PipelineStore::create(const VolkDeviceTable&     table,
                           const VkDevice             device,
                           const DeviceFacts&         facts,
                           const std::span<const std::byte> pipeline_cache_data) noexcept
{
    destroy();
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    table_             = &table;
    device_            = device;
    creation_feedback_ = facts.creation_feedback;

    // THE CONTENT SET (set 0): material at 0, the five slots at 1-5, lights at 6 - the engine's arrangement, which is
    // also the one vine_params.glsl declares. The entries are filled in table order so a capacity constant's change
    // moves the layout with it instead of leaving an index behind.
    constexpr std::uint32_t      kContentBindingCount = 1U + kTextureSlots + 3U;
    VkDescriptorSetLayoutBinding content_bindings[kContentBindingCount]{};
    std::uint32_t                binding_index      = 0U;
    content_bindings[binding_index].binding         = kMaterialBinding;
    content_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    content_bindings[binding_index].descriptorCount = 1U;
    content_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    for (std::uint32_t slot = 0; slot < kTextureSlots; ++slot) {
        VkDescriptorSetLayoutBinding& binding = content_bindings[binding_index++];
        binding.binding                       = kTextureBindingBase + slot;
        binding.descriptorType                = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount               = 1U;
        binding.stageFlags                    = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    content_bindings[binding_index].binding         = kLightsBinding;
    content_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    content_bindings[binding_index].descriptorCount = 1U;
    content_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    // THE ENGINE'S SHADOW ABI (see kShadowMapBinding): a forward program declares both, so the layout offers both -
    // fragment stages only, which is where the engine's shading reads them.
    content_bindings[binding_index].binding         = kShadowMapBinding;
    content_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    content_bindings[binding_index].descriptorCount = 1U;
    content_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    content_bindings[binding_index].binding         = kShadowBlockBinding;
    content_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    content_bindings[binding_index].descriptorCount = 1U;
    content_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;

    VkDescriptorSetLayoutCreateInfo layout_info{};
    layout_info.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout_info.bindingCount = binding_index;
    layout_info.pBindings    = content_bindings;
    if (table_->vkCreateDescriptorSetLayout(device_, &layout_info, nullptr, &content_set_layout_) != VK_SUCCESS) {
        destroy();
        return false;
    }

    // THE DRAW SET (set 1): the per-draw block at binding 0 for the legacy ABI, and a storage buffer of
    // VineDrawBlock records at the same binding for the batch ABI.
    VkDescriptorSetLayoutBinding draw_binding{};
    draw_binding.binding         = kDrawBinding;
    draw_binding.descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    draw_binding.descriptorCount = 1U;
    draw_binding.stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    layout_info.bindingCount     = 1U;
    layout_info.pBindings        = &draw_binding;
    if (table_->vkCreateDescriptorSetLayout(device_, &layout_info, nullptr, &draw_set_layout_) != VK_SUCCESS) {
        destroy();
        return false;
    }
    VkDescriptorSetLayoutBinding batch_binding{};
    batch_binding.binding         = kDrawBinding;
    batch_binding.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
    batch_binding.descriptorCount = 1U;
    batch_binding.stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    layout_info.bindingCount      = 1U;
    layout_info.pBindings         = &batch_binding;
    if (table_->vkCreateDescriptorSetLayout(device_, &layout_info, nullptr, &batch_draw_set_layout_) != VK_SUCCESS) {
        destroy();
        return false;
    }

    // THE FULL-SCREEN SET (set 0 of a full-screen program): the source's colour attachments at 0..C-1 and its depth
    // picture at C, the lights at 6, and the SAME shadow pair the content set declares at 7/8 - a full-screen pass whose
    // fragment is the engine's forward shading states both, so the layout has to offer them.
    constexpr std::uint32_t      kFullscreenBindingCount = kFullscreenSamplerBindings + 3U;
    VkDescriptorSetLayoutBinding fullscreen_bindings[kFullscreenBindingCount]{};
    binding_index = 0U;
    for (std::uint32_t slot = 0; slot < kFullscreenSamplerBindings; ++slot) {
        VkDescriptorSetLayoutBinding& binding = fullscreen_bindings[binding_index++];
        binding.binding                       = kFullscreenSamplerBindingBase + slot;
        binding.descriptorType                = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount               = 1U;
        binding.stageFlags                    = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    fullscreen_bindings[binding_index].binding         = kLightsBinding;
    fullscreen_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    fullscreen_bindings[binding_index].descriptorCount = 1U;
    fullscreen_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    fullscreen_bindings[binding_index].binding         = kShadowMapBinding;
    fullscreen_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    fullscreen_bindings[binding_index].descriptorCount = 1U;
    fullscreen_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    fullscreen_bindings[binding_index].binding         = kShadowBlockBinding;
    fullscreen_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    fullscreen_bindings[binding_index].descriptorCount = 1U;
    fullscreen_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    layout_info.bindingCount = binding_index;
    layout_info.pBindings    = fullscreen_bindings;
    if (table_->vkCreateDescriptorSetLayout(device_, &layout_info, nullptr, &fullscreen_set_layout_) != VK_SUCCESS) {
        destroy();
        return false;
    }

    // THE CONTENT LAYOUT: set 0 + set 1, and the 128-byte camera push every built-in content stage reads.
    const VkDescriptorSetLayout content_sets[2]{ content_set_layout_, draw_set_layout_ };
    VkPushConstantRange         push{};
    push.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    push.offset     = 0U;
    push.size       = sizeof(detail::PushRangeConstants);

    VkPipelineLayoutCreateInfo pipeline_info{};
    pipeline_info.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline_info.setLayoutCount         = 2U;
    pipeline_info.pSetLayouts            = content_sets;
    pipeline_info.pushConstantRangeCount = 1U;
    pipeline_info.pPushConstantRanges    = &push;
    if (table_->vkCreatePipelineLayout(device_, &pipeline_info, nullptr, &content_pipeline_layout_) != VK_SUCCESS) {
        destroy();
        return false;
    }

    // THE BATCH CONTENT LAYOUT: the same set 0, the batch draw-record storage set 1, and the same 128-byte push
    // (VineBatchView: clip_from_world + view) - the layout differs from the legacy content layout only where the
    // draw-record ABI differs.
    const VkDescriptorSetLayout batch_sets[2]{ content_set_layout_, batch_draw_set_layout_ };
    pipeline_info.setLayoutCount = 2U;
    pipeline_info.pSetLayouts    = batch_sets;
    if (table_->vkCreatePipelineLayout(device_, &pipeline_info, nullptr, &batch_content_pipeline_layout_) != VK_SUCCESS) {
        destroy();
        return false;
    }

    // THE FULL-SCREEN LAYOUT: set 0 only (a full-screen program reads no camera push).
    pipeline_info.setLayoutCount         = 1U;
    pipeline_info.pSetLayouts            = &fullscreen_set_layout_;
    pipeline_info.pushConstantRangeCount = 0U;
    pipeline_info.pPushConstantRanges    = nullptr;
    if (table_->vkCreatePipelineLayout(device_, &pipeline_info, nullptr, &fullscreen_pipeline_layout_) != VK_SUCCESS) {
        destroy();
        return false;
    }

    // THE SESSION'S PIPELINE CACHE - the driver's own deduplication, and where a serialised blob would go (backlog
    // T44 persists it). A previous session's blob is handed over here; a driver that REFUSES it gets ONE retry without
    // it, because a stale file is a slower start, never a lost session.
    VkPipelineCacheCreateInfo cache_info{};
    cache_info.sType           = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    cache_info.initialDataSize = pipeline_cache_data.size();
    cache_info.pInitialData    = pipeline_cache_data.empty() ? nullptr : pipeline_cache_data.data();
    preload_handed_            = cache_info.pInitialData != nullptr;
    if (table_->vkCreatePipelineCache(device_, &cache_info, nullptr, &pipeline_cache_) != VK_SUCCESS) {
        pipeline_cache_ = VK_NULL_HANDLE;
        if (cache_info.pInitialData != nullptr) {
            preload_refused_ = true;
            VkPipelineCacheCreateInfo cold{};
            cold.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
            if (table_->vkCreatePipelineCache(device_, &cold, nullptr, &pipeline_cache_) != VK_SUCCESS) {
                pipeline_cache_ = VK_NULL_HANDLE;
            }
        }
    }
    if (pipeline_cache_ == VK_NULL_HANDLE) {
        destroy();
        return false;
    }
    return true;
}

void PipelineStore::destroyPipelines() noexcept
{
    for (auto& [key, handle] : pipelines_) {
        (void)key;
        if (handle != nullptr && handle->pipeline != VK_NULL_HANDLE) {
            if (table_ != nullptr && device_ != VK_NULL_HANDLE) {
                table_->vkDestroyPipeline(device_, handle->pipeline, nullptr);
            }
            handle->pipeline = VK_NULL_HANDLE;
        }
    }
    pipelines_.clear();
    refused_pipelines_.clear();
    program_pipelines_.clear();
}

void PipelineStore::destroy() noexcept
{
    destroyPipelines();
    if (table_ != nullptr && device_ != VK_NULL_HANDLE) {
        if (pipeline_cache_ != VK_NULL_HANDLE) {
            table_->vkDestroyPipelineCache(device_, pipeline_cache_, nullptr);
        }
        if (batch_content_pipeline_layout_ != VK_NULL_HANDLE) {
            table_->vkDestroyPipelineLayout(device_, batch_content_pipeline_layout_, nullptr);
        }
        if (content_pipeline_layout_ != VK_NULL_HANDLE) {
            table_->vkDestroyPipelineLayout(device_, content_pipeline_layout_, nullptr);
        }
        if (fullscreen_pipeline_layout_ != VK_NULL_HANDLE) {
            table_->vkDestroyPipelineLayout(device_, fullscreen_pipeline_layout_, nullptr);
        }
        if (content_set_layout_ != VK_NULL_HANDLE) {
            table_->vkDestroyDescriptorSetLayout(device_, content_set_layout_, nullptr);
        }
        if (draw_set_layout_ != VK_NULL_HANDLE) {
            table_->vkDestroyDescriptorSetLayout(device_, draw_set_layout_, nullptr);
        }
        if (batch_draw_set_layout_ != VK_NULL_HANDLE) {
            table_->vkDestroyDescriptorSetLayout(device_, batch_draw_set_layout_, nullptr);
        }
        if (fullscreen_set_layout_ != VK_NULL_HANDLE) {
            table_->vkDestroyDescriptorSetLayout(device_, fullscreen_set_layout_, nullptr);
        }
    }
    pipeline_cache_            = VK_NULL_HANDLE;
    batch_content_pipeline_layout_ = VK_NULL_HANDLE;
    content_pipeline_layout_   = VK_NULL_HANDLE;
    fullscreen_pipeline_layout_ = VK_NULL_HANDLE;
    content_set_layout_        = VK_NULL_HANDLE;
    draw_set_layout_           = VK_NULL_HANDLE;
    batch_draw_set_layout_     = VK_NULL_HANDLE;
    fullscreen_set_layout_     = VK_NULL_HANDLE;
    table_                     = nullptr;
    device_                    = VK_NULL_HANDLE;
    creation_feedback_         = false;
    created_                   = 0;
    pipeline_releases_         = 0;
    cache_hits_                = 0;
    preload_refused_           = false;
    preload_handed_            = false;
    pipeline_key_scratch_      = PipelineKey{};
}

bool PipelineStore::ready() const noexcept
{
    return table_ != nullptr && device_ != VK_NULL_HANDLE && pipeline_cache_ != VK_NULL_HANDLE;
}

const VolkDeviceTable& PipelineStore::table() const noexcept
{
    return table_ != nullptr ? *table_ : empty_table_;
}

void PipelineStore::rememberRefusal(const PipelineKey& key, const PipelineFailure failure, const vn::String& why)
{
    // The refusal row and its reverse program index are one ownership: if the index insert fails, the row must not
    // remain visible to lookups without a withdrawal path that can find it.
    const auto inserted = refused_pipelines_.emplace(key, PipelineRefusal{ failure, why });
    if (inserted.second) {
        try {
            program_pipelines_[key.program].push_back(key);
        }
        catch (...) {
            refused_pipelines_.erase(inserted.first);
            throw;
        }
    }
}

std::shared_ptr<PipelineHandle> PipelineStore::buildPipeline(const PipelineKey& key,
                                                             const VkShaderModule vertex,
                                                             const std::string& vertex_entry,
                                                             const VkShaderModule fragment,
                                                             const std::string& fragment_entry,
                                                             const VkPipelineLayout layout,
                                                             vn::String&        why,
                                                             PipelineFailure&   failure)
{
    if (const auto found = pipelines_.find(key); found != pipelines_.end()) {
        return found->second;
    }
    if (const auto refused = refused_pipelines_.find(key); refused != refused_pipelines_.end()) {
        failure = refused->second.failure;
        why     = refused->second.why;
        return nullptr;
    }
    if (vertex == VK_NULL_HANDLE || fragment == VK_NULL_HANDLE) {
        failure = PipelineFailure::StageMissing;
        why     = vertex == VK_NULL_HANDLE
                      ? vn::String(u8"vk: the program declares no vertex stage, so there is no graphics pipeline to state")
                      : vn::String(u8"vk: the program declares no fragment stage, so there is no graphics pipeline to state");
        rememberRefusal(key, failure, why);
        return nullptr;
    }

    // THE SHARE EXISTS BEFORE THE VULKAN OBJECT: a failed allocation must not leak a pipeline the driver already
    // created, and a driver object outlives no exception handler here. If the build below refuses instead, the empty
    // handle simply goes away with the function.
    auto handle = std::make_shared<PipelineHandle>();
    const GraphicsPipelineBuildResult built = buildGraphicsPipeline(GraphicsPipelineBuild{
      .key               = key,
      .table             = table_,
      .device            = device_,
      .pipeline_cache    = pipeline_cache_,
      .creation_feedback = creation_feedback_,
      .vertex_module     = vertex,
      .vertex_entry      = vertex_entry.c_str(),
      .fragment_module   = fragment,
      .fragment_entry    = fragment_entry.c_str(),
      .layout            = layout,
    });
    if (built.pipeline == VK_NULL_HANDLE) {
        failure = PipelineFailure::DriverRefused;
        why     = vn::String(u8"vk: the graphics pipeline could not be built (see the loader's report)");
        rememberRefusal(key, failure, why);
        return nullptr;
    }
    ++created_;
    if (built.cache_hit) {
        ++cache_hits_;
    }
    handle->pipeline = built.pipeline;
    // One rollback for every failed install: destroy the built pipeline, neutralize the local handle and undo the
    // counters the build just raised.
    const auto rollback = [this, &built, &handle]() {
        if (built.pipeline != VK_NULL_HANDLE && table_ != nullptr && device_ != VK_NULL_HANDLE) {
            table_->vkDestroyPipeline(device_, built.pipeline, nullptr);
        }
        handle->pipeline = VK_NULL_HANDLE;
        --created_;
        if (built.cache_hit) {
            --cache_hits_;
        }
    };
    std::pair<std::unordered_map<PipelineKey, std::shared_ptr<PipelineHandle>, PipelineKeyHash>::iterator, bool> inserted;
    try {
        inserted = pipelines_.emplace(key, handle);
    }
    catch (...) {
        rollback();
        throw;
    }
    if (!inserted.second) {
        // A concurrent (or re-entered) build installed the same key first: answer the installed row and keep no
        // orphan pipeline from this attempt.
        rollback();
        return inserted.first->second;
    }
    try {
        program_pipelines_[key.program].push_back(key);
    }
    catch (...) {
        pipelines_.erase(inserted.first);
        rollback();
        throw;
    }
    return handle;
}

std::shared_ptr<PipelineHandle> PipelineStore::ensureContentPipeline(const ProgramEntry&                 program,
                                                                      const vn::graphics::ContentRef&     identity,
                                                                      const VertexLayoutKey&              vertex_layout,
                                                                      const vn::graphics::ProgramVariant& variant,
                                                                      const RenderPassCompatibility&      compatibility,
                                                                      const vn::graphics::Topology        topology,
                                                                      vn::String&                         why,
                                                                      PipelineFailure&                    failure,
                                                                      const bool                          batch_draw)
{
    PipelineKey& key = pipeline_key_scratch_;
    key.kind         = vn::graphics::DrawKind::Scene;
    key.program      = identity;
    key.variant      = variant.bits();
    key.topology     = topology;
    key.batch_draw   = batch_draw;
    assignCompatibility(key.compatibility, compatibility);
    key.vertex_layout = vertex_layout;
    ProgramStore::filterVertexLayoutForProgram(program, key.vertex_layout);
    // THE HIT PAYS NOTHING BUT THE LOOKUP: the complete key is rebuilt in the scratch's vectors and the builder derives
    // the Vulkan vertex-input arrays from it only on a miss.
    if (const auto found = pipelines_.find(key); found != pipelines_.end()) {
        return found->second;
    }
    return buildPipeline(key,
                         program.vertex,
                         program.vertex_entry,
                         program.fragment,
                         program.fragment_entry,
                         batch_draw ? batch_content_pipeline_layout_ : content_pipeline_layout_,
                         why,
                         failure);
}

std::shared_ptr<PipelineHandle> PipelineStore::ensureFullscreenPipeline(const ProgramEntry&             fragment,
                                                                        const vn::graphics::ContentRef& identity,
                                                                        const ProgramEntry&             vertex,
                                                                        const RenderPassCompatibility&  compatibility,
                                                                        vn::String&                     why,
                                                                        PipelineFailure&                failure)
{
    PipelineKey& key    = pipeline_key_scratch_;
    key.kind            = vn::graphics::DrawKind::Fullscreen;
    key.program         = identity;
    key.variant         = 0U;
    key.topology        = vn::graphics::Topology::Triangles; // the canonical full-screen triangle
    key.batch_draw      = false;
    assignCompatibility(key.compatibility, compatibility);
    key.vertex_layout.bindings.clear();
    key.vertex_layout.attributes.clear();
    key.vertex_layout.active_attributes = 0U;
    if (const auto found = pipelines_.find(key); found != pipelines_.end()) {
        return found->second;
    }
    return buildPipeline(key,
                         vertex.vertex,
                         vertex.vertex_entry,
                         fragment.fragment,
                         fragment.fragment_entry,
                         fullscreen_pipeline_layout_,
                         why,
                         failure);
}

std::size_t PipelineStore::withdrawProgram(const vn::graphics::ContentRef& program, ContentRetirement& retirement)
{
    std::size_t dropped = 0;
    std::vector<std::shared_ptr<PipelineHandle>> doomed_pipelines;
    // THE INDEXES TOUCH ONLY THIS IDENTITY'S ROWS: a frame-end sweep or release batch that ended many identities is
    // linear in the rows that actually go instead of walking every resident pipeline.
    if (const auto listed = program_pipelines_.find(program); listed != program_pipelines_.end()) {
        for (const PipelineKey& key : listed->second) {
            const auto found = pipelines_.find(key);
            if (found == pipelines_.end()) {
                (void)refused_pipelines_.erase(key);
                continue;
            }
            doomed_pipelines.push_back(std::move(found->second));
            pipelines_.erase(found);
            ++pipeline_releases_;
            ++dropped;
        }
        program_pipelines_.erase(listed);
    }
    for (std::shared_ptr<PipelineHandle>& handle : doomed_pipelines) {
        const std::shared_ptr<PipelineHandle> doomed = std::move(handle);
        const std::weak_ptr<const void>       named  = doomed;
        retirement.releaseLater(named, [table = table_, device = device_, doomed]() {
            if (table != nullptr && device != VK_NULL_HANDLE && doomed->pipeline != VK_NULL_HANDLE) {
                table->vkDestroyPipeline(device, doomed->pipeline, nullptr);
                doomed->pipeline = VK_NULL_HANDLE;
            }
        });
    }
    return dropped;
}

std::vector<std::byte> PipelineStore::pipelineCacheBytes() const
{
    std::vector<std::byte> bytes;
    if (pipeline_cache_ == VK_NULL_HANDLE || table_ == nullptr || device_ == VK_NULL_HANDLE) {
        return bytes;
    }
    std::size_t size = 0U;
    if (table_->vkGetPipelineCacheData(device_, pipeline_cache_, &size, nullptr) != VK_SUCCESS || size == 0U) {
        return bytes;
    }
    bytes.resize(size);
    if (table_->vkGetPipelineCacheData(device_, pipeline_cache_, &size, bytes.data()) != VK_SUCCESS) {
        bytes.clear();
        return bytes;
    }
    bytes.resize(size);
    return bytes;
}

VN_BACKEND_VK_NS_END
