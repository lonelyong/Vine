#include <vine/backend_vk/internal/ContentPlanner.hpp>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <utility>

#include <volk.h>

#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/ContentBatch.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/backend_vk/internal/ContentCaches.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/FrameAdmissions.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/PassSelection.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/Texture.hpp>
#include <vine/imaging/PixelFormat.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

using detail::kBaseColorSlot;
using detail::kShadowSampler;
using detail::kTextureSlots;
using vn::graphics::ProgramVariant;

/**
 * @brief What a material texture slot requires at the frame head: its report name, transfer function and sampler kind.
 *
 * @details
 * - THE SLOT CONTRACT lives here because the frame head is where a mismatched descriptor would otherwise reach the
 *   driver: only BaseColor may carry a cube map (`allows_cube`), colour slots want sRGB formats and the three data
 *   slots linear. The head reports a violation through `vk.content.material_texture_skipped` and leaves the slot
 *   absent.
 */
struct SlotContract {
    const char* name{ "" };
    bool        wants_srgb{ false };
    bool        allows_cube{ false };
};

/**
 * @brief Gets the contract of one texture slot.
 *
 * @param slot The slot to judge.
 * @return Its report name, colour-space requirement and whether it may carry a cube map.
 */
constexpr SlotContract slotContractOf(const vn::graphics::TextureSlot slot) noexcept
{
    using vn::graphics::TextureSlot;
    switch (slot) {
    case TextureSlot::BaseColor: return { "BaseColor", true, true };
    case TextureSlot::MetallicRoughness: return { "MetallicRoughness", false, false };
    case TextureSlot::Normal: return { "Normal", false, false };
    case TextureSlot::Occlusion: return { "Occlusion", false, false };
    case TextureSlot::Emissive: return { "Emissive", true, false };
    }
    return {};
}

/**
 * @brief Uploads @p texture and publishes its view into @p binding, borrowing the entry for the frame.
 *
 * @details
 * - THE ONE UPLOAD-TO-SLOT STEP both a material slot and an imported full-screen input take: a served view becomes
 *   the binding's `view` and sets its presence bit, and the entry is borrowed for the frame's life so a release that
 *   lands while the frame records parks the image instead of destroying what the command buffer samples.
 *
 * @param images     The image cache that serves the view.
 * @param texture    The texture to upload or find resident.
 * @param commands   The frame's command buffer.
 * @param batch      The driver recording the upload (see ContentBatchId).
 * @param held       The content lock proof (the caller holds the caches' lock).
 * @param binding    Receives the view and presence bit on success (untouched on failure).
 * @param admissions This frame's book (the entry is borrowed for its life).
 * @param tally      Receives the barriers the upload recorded, or null.
 * @param why        Receives the reason when no view is served, or null to ignore.
 * @return true when the view was assigned.
 */
bool bindUploadedTexture(ContentImages&                               images,
                                       const vn::sptr<const vn::graphics::Texture>& texture,
                                       const VkCommandBuffer                        commands,
                                       const ContentBatchId                         batch,
                                       const ContentLock::Lock&                     held,
                                       FrameHead::SlotBinding&                      binding,
                                       FrameAdmissions&                             admissions,
                                       BarrierTally*                              tally,
                                       vn::String*                                  why)
{
    const ContentImages::TextureView image = images.viewFor(texture, commands, batch, held, why, tally);
    if (image.view == VK_NULL_HANDLE) {
        return false;
    }
    binding.view       = image.view;
    binding.view_token = image.token;
    binding.present    = true;
    admissions.borrow(image.owner);
    return true;
}

/**
 * @brief Resolves an authored @p sampler into @p binding, keeping the default sampler and reporting when it is refused.
 *
 * @details
 * - A REFUSED SAMPLER REPLACES ONLY THE READ STATE: the slot keeps its view and presence bit, and the refusal carries
 *   its own code (the slot is not skipped).
 *
 * @param images  The image cache that builds the sampler.
 * @param sampler The authored read state.
 * @param held    The content lock proof (the caller holds the caches' lock).
 * @param binding Receives the resolved sampler on success; otherwise keeps the default.
 * @param refusal Receives the refusal when the sampler cannot be built.
 */
void applySlotSampler(ContentImages&               images,
                      const vn::graphics::Sampler& sampler,
                      const ContentLock::Lock&     held,
                      FrameHead::SlotBinding&      binding,
                      ContentRefusal&              refusal)
{
    vn::String      sampler_why;
    ResourceToken   token{};
    const VkSampler authored = images.samplerFor(sampler, held, &sampler_why, &token);
    if (authored != VK_NULL_HANDLE) {
        binding.sampler       = authored;
        binding.sampler_token = token;
    }
    else if (!sampler_why.empty()) {
        refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped, contentRefusalCode(ContentRefusalCause::SamplerSkipped), std::move(sampler_why));
    }
}

/**
 * @brief Fills the backend's VertexLayoutKey from a batch recipe's compact layout, reusing @p out's storage.
 */
void fillVertexLayoutOfBatch(const vn::graphics::DrawBatchLayout& layout, VertexLayoutKey& out)
{
    out.bindings.clear();
    out.attributes.clear();
    std::uint32_t binding = 0U;
    for (const vn::graphics::DrawBatchLayoutEntry& attribute : layout.attributes) {
        out.bindings.push_back(VertexLayoutBinding{ binding, attribute.components * static_cast<std::uint32_t>(sizeof(float)), VertexInputRate::Vertex });
        out.attributes.push_back(VertexLayoutSlot{ attribute.location, attribute.components, binding, 0U });
        ++binding;
    }
    out.active_attributes = out.attributes.size() >= 64U ? ~std::uint64_t{ 0U } : ((std::uint64_t{ 1U } << out.attributes.size()) - 1U);
}

} // namespace

ContentPlanner::ContentPlanner(ContentCaches& caches) noexcept
  : programs_(caches.programs())
  , geometry_(caches.geometry())
  , images_(caches.images())
{}

std::size_t ContentPlanner::MaterialLookupHash::operator()(const MaterialLookupKey& key) const noexcept
{
    const std::uint64_t identity = key.has_material ? detail::mixContentRef(key.ref) : 0U;
    return detail::mixHash(identity ^ (key.has_material ? 1U : 0U));
}

std::size_t ContentPlanner::ProgramLookupHash::operator()(const ProgramLookupKey& key) const noexcept
{
    return detail::mixHash(detail::mixContentRef(key.program) ^ (static_cast<std::uint64_t>(key.variant) * 0xC2B2AE3D27D4EB4FULL) ^
                           (key.batch_draw ? 0x9E3779B97F4A7C15ULL : 0U));
}

std::uint64_t ContentPlanner::materialResolutions() const noexcept
{
    return material_resolutions_;
}

std::uint64_t ContentPlanner::programResolutions() const noexcept
{
    return program_resolutions_;
}

std::uint64_t ContentPlanner::pipelineResolutions() const noexcept
{
    return pipeline_resolutions_;
}

std::size_t ContentPlanner::PipelineLookupHash::operator()(const PipelineLookupKey& key) const noexcept
{
    std::uint64_t recipe = static_cast<std::uint64_t>(key.kind);
    recipe               = detail::mixHash(recipe ^ key.variant);
    recipe               = detail::mixHash(recipe ^ static_cast<std::uint64_t>(key.topology));
    // THE COMPATIBILITY IS HASHED BY VALUE, like every other field `operator==` reads: two target records with one
    // attachment shape are one recipe, while a target rebuilt into another shape is another recipe.
    std::uint64_t compatibility = 0U;
    for (const vn::graphics::RenderTarget::ColorFormat format : key.compatibility.color_formats) {
        compatibility = detail::mixHash(compatibility ^ static_cast<std::uint64_t>(format));
    }
    compatibility = detail::mixHash(compatibility ^ (key.compatibility.depth_format.has_value()
                                                        ? static_cast<std::uint64_t>(*key.compatibility.depth_format) + 1U
                                                        : 0U));
    for (const DeviceFormat format : key.compatibility.device_color_formats) {
        compatibility = detail::mixHash(compatibility ^ format.code);
    }
    compatibility = detail::mixHash(compatibility ^ key.compatibility.device_depth_format.code);
    compatibility = detail::mixHash(compatibility ^ key.compatibility.samples);
    std::uint64_t hash   = detail::mixHash(detail::mixContentRef(key.program) ^ recipe ^ compatibility);
    std::uint64_t layout = 0x9E3779B97F4A7C15ULL ^ static_cast<std::uint64_t>(key.vertex_layout.attributes.size());
    for (const VertexLayoutBinding& binding : key.vertex_layout.bindings) {
        layout = detail::mixHash(layout ^ (static_cast<std::uint64_t>(binding.binding) << 32U) ^ binding.stride ^
                                 (static_cast<std::uint64_t>(binding.input_rate) << 48U));
    }
    for (const VertexLayoutSlot& slot : key.vertex_layout.attributes) {
        layout = detail::mixHash(layout ^ (static_cast<std::uint64_t>(slot.location) << 32U) ^ slot.components ^
                                 (static_cast<std::uint64_t>(slot.binding) << 8U) ^ (static_cast<std::uint64_t>(slot.offset) << 20U));
    }
    layout = detail::mixHash(layout ^ key.vertex_layout.active_attributes);
    return detail::mixHash(hash ^ layout ^ (key.batch_draw ? 0x517CC1B727220A95ULL : 0U));
}

void ContentPlanner::openHead(const FrameHead& head)
{
    if (memo_frame_serial_ == head.frameSerial()) {
        return;
    }
    memo_frame_serial_ = head.frameSerial();
    material_entries_.clear();
    program_entries_.clear();
    pipeline_entries_.clear();
    geometry_plan_memo_.clear();
    next_batch_record_slot_ = 0U;
}

ContentPrograms::ProgramEntry* ContentPlanner::resolveProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description,
                                                              const vn::graphics::ProgramVariant&                           variant,
                                                              vn::String&                                                   why,
                                                              const ContentLock::Lock&                                      held,
                                                              const bool                                                    batch_draw)
{
    const ProgramLookupKey key{ description->ref(), variant.bits(), batch_draw };
    if (ProgramMemoEntry* const known = program_entries_.find(key); known != nullptr) {
        if (known->entry == nullptr) {
            why = known->failure;
        }
        return known->entry;
    }
    ++program_resolutions_;
    vn::String                           refusal;
    ContentPrograms::ProgramEntry* const entry = programs_.ensureProgram(description, variant, refusal, held, batch_draw);
    ProgramMemoEntry                     memo{ entry, {} };
    if (entry == nullptr) {
        why          = refusal;
        memo.failure = std::move(refusal);
    }
    (void)program_entries_.insertOrAssign(key, std::move(memo));
    return entry;
}

bool ContentPlanner::tryPipelineMemo(const PipelineLookupKey&          key,
                                     const ResolveContext&             context,
                                     VkPipeline&                       pipeline,
                                     vn::String&                       why,
                                     ContentPrograms::PipelineFailure& failure)
{
    PipelineMemoEntry* const known = pipeline_entries_.find(key);
    if (known == nullptr) {
        return false;
    }
    if (known->pipeline == VK_NULL_HANDLE) {
        failure = known->failure;
        why     = known->why;
        return true;
    }
    // THE SAME RECIPE IS ALREADY BORROWED FOR THIS FRAME: the plan only needs the handle; the admissions book
    // already keeps the pipeline alive for the frame's life.
    if (known->borrowed_by == &context.admissions) {
        pipeline = known->pipeline;
        return true;
    }
    if (const std::shared_ptr<const void> hold = known->handle.lock()) {
        context.admissions.borrow(hold);
        known->borrowed_by = &context.admissions;
        pipeline           = known->pipeline;
        return true;
    }
    return false;
}

void ContentPlanner::storePipelineMemo(const PipelineLookupKey&                                 key,
                                       const ResolveContext&                                    context,
                                       const std::shared_ptr<ContentPrograms::PipelineHandle>& handle,
                                       VkPipeline&                                              pipeline)
{
    PipelineMemoEntry entry;
    entry.pipeline    = handle->pipeline;
    entry.handle      = handle;
    entry.borrowed_by = &context.admissions;
    (void)pipeline_entries_.insertOrAssign(key, std::move(entry));
    context.admissions.borrow(handle);
    pipeline = handle->pipeline;
}

void ContentPlanner::storePipelineFailure(const PipelineLookupKey&             key,
                                          const ContentPrograms::PipelineFailure failure,
                                          const vn::String&                     why)
{
    PipelineMemoEntry entry;
    entry.failure = failure;
    entry.why     = why;
    (void)pipeline_entries_.insertOrAssign(key, std::move(entry));
}

bool ContentPlanner::resolveContentPipeline(const ContentPrograms::ProgramEntry&                      program,
                                            const vn::graphics::ContentRef&                           identity,
                                            const vn::sptr<const vn::graphics::GeometryDescription>& geometry,
                                            const vn::graphics::ProgramVariant&                       variant,
                                            const bool                                                instanced,
                                            const RenderPassCompatibility&                            compatibility,
                                            const vn::graphics::Topology                              topology,
                                            const ResolveContext&                                     context,
                                            VkPipeline&                                               pipeline,
                                            vn::String&                                               why,
                                            ContentPrograms::PipelineFailure&                         failure)
{
    fillVertexLayout(*geometry, instanced, pipeline_key_scratch_.vertex_layout);
    return resolvePipelineKey(program, identity, variant, compatibility, topology, false, context, pipeline, why, failure);
}

bool ContentPlanner::resolveBatchPipeline(const ContentPrograms::ProgramEntry& program,
                                          const vn::graphics::ContentRef&      identity,
                                          const vn::graphics::DrawBatchLayout& layout,
                                          const vn::graphics::ProgramVariant&  variant,
                                          const RenderPassCompatibility&       compatibility,
                                          const vn::graphics::Topology         topology,
                                          const ResolveContext&                context,
                                          VkPipeline&                          pipeline,
                                          vn::String&                          why,
                                          ContentPrograms::PipelineFailure&    failure)
{
    fillVertexLayoutOfBatch(layout, pipeline_key_scratch_.vertex_layout);
    return resolvePipelineKey(program, identity, variant, compatibility, topology, true, context, pipeline, why, failure);
}

bool ContentPlanner::resolvePipelineKey(const ContentPrograms::ProgramEntry& program,
                                        const vn::graphics::ContentRef&      identity,
                                        const vn::graphics::ProgramVariant&  variant,
                                        const RenderPassCompatibility&       compatibility,
                                        const vn::graphics::Topology         topology,
                                        const bool                           batch_draw,
                                        const ResolveContext&                context,
                                        VkPipeline&                          pipeline,
                                        vn::String&                          why,
                                        ContentPrograms::PipelineFailure&    failure)
{
    pipeline = VK_NULL_HANDLE;
    PipelineLookupKey& key = pipeline_key_scratch_;
    key.kind               = vn::graphics::DrawKind::Scene;
    key.program            = identity;
    key.compatibility      = compatibility;
    key.variant            = variant.bits();
    key.topology           = topology;
    key.batch_draw         = batch_draw;
    ContentPrograms::filterVertexLayoutForProgram(program, key.vertex_layout);
    if (tryPipelineMemo(key, context, pipeline, why, failure)) {
        return pipeline != VK_NULL_HANDLE;
    }

    ++pipeline_resolutions_;
    const std::shared_ptr<ContentPrograms::PipelineHandle> handle = programs_.ensureContentPipeline(
      program, identity, key.vertex_layout, variant, compatibility, topology, why, failure, context.held, batch_draw);
    if (handle == nullptr) {
        storePipelineFailure(key, failure, why);
        return false;
    }
    storePipelineMemo(key, context, handle, pipeline);
    return true;
}

std::uint32_t ContentPlanner::geometryPlanForEntry(FrameHead& head, ContentGeometry::GeometryEntry& streams)
{
    const ContentGeometry::GeometryEntry* const key = &streams;
    if (const std::uint32_t* const known = geometry_plan_memo_.find(key); known != nullptr) {
        return *known;
    }
    geometry_bindings_scratch_.clear();
    geometry_bindings_scratch_.reserve(streams.streams.size());
    for (const ContentGeometry::ChannelBinding& binding : streams.streams) {
        // ONE BINDING PER CHANNEL SLOT, IN CHANNEL ORDER. The key is the live stream entry plus slice offset/count, so
        // repeated placements of one stream shape share one FrameHead::GeometryPlan and copy no stream vector per plan.
        geometry_bindings_scratch_.push_back(FrameHead::GeometryBinding{
          binding.upload.get(),
          binding.upload != nullptr ? binding.upload->slice.buffer : VK_NULL_HANDLE,
          static_cast<VkDeviceSize>(binding.offset),
          binding.vertex_count,
        });
    }
    const std::uint32_t plan = head.geometryPlanFor(geometry_bindings_scratch_);
    (void)geometry_plan_memo_.insertOrAssign(key, plan);
    return plan;
}

bool ContentPlanner::resolveFullscreenPipeline(const ContentPrograms::ProgramEntry& fragment,
                                               const vn::graphics::ContentRef&      identity,
                                               const ContentPrograms::ProgramEntry& vertex,
                                               const RenderPassCompatibility&       compatibility,
                                               const ResolveContext&                context,
                                               VkPipeline&                          pipeline,
                                               vn::String&                          why,
                                               ContentPrograms::PipelineFailure&    failure)
{
    pipeline = VK_NULL_HANDLE;
    PipelineLookupKey& key = pipeline_key_scratch_;
    key.kind               = vn::graphics::DrawKind::Fullscreen;
    key.program            = identity;
    key.compatibility      = compatibility;
    key.variant            = 0U;
    key.topology           = vn::graphics::Topology::Triangles; // the canonical full-screen triangle
    key.batch_draw         = false;
    key.vertex_layout.bindings.clear();
    key.vertex_layout.attributes.clear();
    key.vertex_layout.active_attributes = 0U;
    if (tryPipelineMemo(key, context, pipeline, why, failure)) {
        return pipeline != VK_NULL_HANDLE;
    }

    ++pipeline_resolutions_;
    const std::shared_ptr<ContentPrograms::PipelineHandle> handle =
      programs_.ensureFullscreenPipeline(fragment, identity, vertex, compatibility, why, failure, context.held);
    if (handle == nullptr) {
        storePipelineFailure(key, failure, why);
        return false;
    }
    storePipelineMemo(key, context, handle, pipeline);
    return true;
}

bool ContentPlanner::planCommand(const vn::graphics::DrawItem&                                 command,
                                 const vn::graphics::PassDraw&                                 pass,
                                 const vn::sptr<const vn::graphics::ShaderProgramDescription>& default_program,
                                 const RenderPassCompatibility&                                compatibility,
                                 FrameHead&                                                    head,
                                 FrameHead::DrawPlan&                                          plan,
                                 ContentRefusal&                                               refusal,
                                 const ResolveContext&                                         context)
{
    // A FAILURE LEAVES AN EMPTY PLAN (`pipeline == VK_NULL_HANDLE` is what the recorder skips) - via `clear()`, NOT
    // a fresh DrawPlan: the plan's stream vector lives in the frame head's reused storage, and assigning over it
    // freed and reallocated that storage on every command of every frame (the exact defect the head's file note
    // promises cannot happen).
    plan.clear();
    // A NEW HEAD RETIRES THE PREVIOUS FRAME'S MEMOS BEFORE ANY LOOKUP (see openHead): planCommand runs before the
    // first material or texture resolution, so waiting for resolveFrameTextures would leave the program and pipeline
    // memos carrying the previous frame's rows into this one.
    openHead(head);
    // THE PASS' SELECTION, BEFORE ANYTHING IS RESOLVED (see PassSelection): a pass that records only occluders - a
    // depth map somebody samples - has nothing to draw for a command the sort calls transparent, and that is not a
    // refusal: the pass asked for the content's opaque set and this command is not in it. So the plan stays empty
    // (the recorder skips exactly this command) while the pass' other commands keep theirs.
    if (pass.selection == vn::graphics::PassSelection::Opaque && command.isTransparent()) {
        return false;
    }
    const vn::sptr<const vn::graphics::ShaderProgramDescription> stated_program =
        pass.program_override_description != nullptr ? pass.program_override_description : command.programDescription();
    const vn::sptr<const vn::graphics::ShaderProgramDescription> program_description = stated_program != nullptr ? stated_program : default_program;
    if (program_description == nullptr) {
        refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::NoProgram),
                       vn::String(u8"vk: a content draw named no program and the device has no default content program"));
        return false;
    }

    const vn::sptr<const vn::graphics::GeometryDescription> geometry = command.geometryDescription();
    if (geometry == nullptr) {
        refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::NoGeometry),
                       vn::String(u8"vk: a content draw carried no geometry description"));
        return false;
    }
    const std::span<const vn::graphics::Primitive> primitives = geometry->primitives();
    if (command.primitive_index >= primitives.size()) {
        refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::PrimitiveAbsent),
                       vn::String(u8"vk: a content draw named a primitive its geometry does not have"));
        return false;
    }

    // THE MATERIAL AND THE VARIANT, before anything is compiled: the texture slots select `VN_TEXTURED` and the
    // geometry's channels select the colour and texcoord names (see variantOf). Resolved HERE so
    // a warm-up and the frame that follows it cannot compile different programs for one drawable (G1).
    vn::sptr<const vn::graphics::MaterialDescription> material = command.material_description;
    if (material == nullptr && !command.material.empty()) {
        material = command.material.description();
    }
    const bool           instanced = command.instance_transforms.values != nullptr && command.instance_count != 0U;
    const ProgramVariant variant   = variantOf(*geometry, material.get(), instanced);

    vn::String                           build_why;
    const vn::graphics::ContentRef       program_identity = program_description->ref();
    ContentPrograms::ProgramEntry* const compiled         = resolveProgram(program_description, variant, build_why, context.held);
    if (compiled == nullptr) {
        refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                       contentRefusalCode(ContentRefusalCause::ProgramRefused),
                       build_why.empty() ? vn::String(u8"vk: the content program could not be compiled") : std::move(build_why));
        return false;
    }
    ContentGeometry::GeometryEntry* const streams = geometry_.ensureGeometry(geometry, context.admissions, context.commands, context.batch, build_why, context.held, context.tally);
    if (streams == nullptr) {
        refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::GeometryRefused),
                       build_why.empty() ? vn::String(u8"vk: the geometry's streams could not be uploaded") : std::move(build_why));
        return false;
    }
    std::shared_ptr<const ContentGeometry::StreamEntry> instances;
    if (instanced) {
        instances = geometry_.resolveInstanceStream(command.instance_transforms, context.commands, context.batch, build_why, context.held, context.tally);
        if (instances == nullptr) {
            refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::InstanceStreamRefused),
                           build_why.empty() ? vn::String(u8"vk: the instance stream could not be uploaded") : std::move(build_why));
            return false;
        }
    }

    // THE STATE, RESOLVED ONCE PER COMMAND (pass override > content > defaults; see StateResolution.hpp). No item
    // of it selects a pipeline any more: the recorder issues every one as a command (see ContentDraw). The
    // transparency class travels WITH the state, so the blend this resolves is the one the sort's answer implies
    // (the order and the rasteriser ask one question, not two).
    plan.resolved = vn::graphics::resolveRenderState(command.authored_state, pass.state, primitives[command.primitive_index].topology, command.isTransparent());
    // THE COUNT IS THE COMPATIBILITY'S (see ContentPrograms::buildPipeline): the blend commands the recorder issues
    // and the colour count the rendering instance states are the same number, because both are derived from this one
    // value.
    plan.color_attachments = static_cast<std::uint32_t>(compatibility.device_color_formats.size());
    vn::String                       pipeline_why;
    ContentPrograms::PipelineFailure pipeline_failure{ ContentPrograms::PipelineFailure::DriverRefused }; // written on every failure
    if (!resolveContentPipeline(*compiled,
                                program_identity,
                                geometry,
                                variant,
                                instanced,
                                compatibility,
                                plan.resolved.topology,
                                context,
                                plan.pipeline,
                                pipeline_why,
                                pipeline_failure))
    {
        // A PROGRAM THAT RESOLVED NO MODULE FOR A STAGE IS NOT A PIPELINE THE DRIVER REFUSED: the two
        // codes send a host to different places - the program's stage list, or the state the draw resolves to - so the
        // level that failed names itself instead of every caller reporting "pipeline".
        refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                       contentRefusalCode(pipeline_failure == ContentPrograms::PipelineFailure::StageMissing ? ContentRefusalCause::ProgramStageMissing
                                                                                                             : ContentRefusalCause::PipelineRefused),
                       pipeline_why.empty() ? vn::String(u8"vk: the content pipeline could not be built") : std::move(pipeline_why));
        return false;
    }
    // THE HANDLE IS BORROWED BY resolveContentPipeline ON THE MISS THAT RESOLVED IT (or already held by this frame's
    // admissions on a memo hit): a host release or revision replacement that lands while this frame records destroys
    // nothing this plan already names.
    if (instances != nullptr) {
        context.admissions.borrow(instances);
    }
    plan.variant      = variant;
    plan.vertex_count = streams->vertex_count;
    plan.geometry_plan   = geometryPlanForEntry(head, *streams);
    plan.instance_buffer = instances != nullptr ? instances->slice.buffer : VK_NULL_HANDLE;
    plan.instance_offset = instances != nullptr ? instances->slice.offset : 0U;
    if (command.primitive_index < streams->indices.size()) {
        const ContentGeometry::IndexBinding& index = streams->indices[command.primitive_index];
        plan.index_buffer                          = index.upload != nullptr ? index.upload->slice.buffer : VK_NULL_HANDLE;
        plan.index_offset                          = index.offset;
        plan.index_count                           = index.count;
        plan.first_index                           = index.first_index;
    }
    // THE MATERIAL SLOTS ARE PART OF THE PLAN (see resolveTextures): resolved into the frame head's material table
    // once per declaration, so the plan only carries the entry index and later commands reuse the slot array.
    resolveTextures(material, head, plan, refusal, context);
    return true;
}

bool ContentPlanner::planFullscreen(const vn::graphics::DrawPacket&              draw,
                                    const vn::graphics::PassDraw&                pass,
                                    const RenderPassCompatibility& compatibility,
                                    FrameHead&                                    head,
                                    FrameHead::DrawPlan&                         plan,
                                    ContentRefusal&                              refusal,
                                    const ResolveContext&                        context)
{
    // AN EMPTY PLAN IS "THIS DRAW RECORDS NOTHING" - via clear(), not a fresh DrawPlan (see planCommand).
    plan.clear();
    // A NEW HEAD RETIRES THE PREVIOUS FRAME'S MEMOS BEFORE ANY LOOKUP, exactly as planCommand does: a frame whose
    // first packet is a full-screen draw must not reuse the previous frame's recipe rows.
    openHead(head);
    // THE PROGRAM'S TEXT: the ONE value the frame carries (there is no live program field).
    vn::sptr<const vn::graphics::ShaderProgramDescription> fragment_description = draw.program_description;
    if (fragment_description == nullptr) {
        refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::FullscreenNoProgram),
                       vn::String(u8"vk: a full-screen draw named no fragment program"));
        return false;
    }

    vn::String                           build_why;
    ContentPrograms::ProgramEntry* const fragment = resolveProgram(fragment_description, ProgramVariant{}, build_why, context.held);
    if (fragment == nullptr) {
        refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                       contentRefusalCode(ContentRefusalCause::FullscreenProgramRefused),
                       build_why.empty() ? vn::String(u8"vk: the full-screen fragment program could not be compiled") : std::move(build_why));
        return false;
    }
    ContentPrograms::ProgramEntry* const vertex = resolveProgram(programs_.fullscreenVertex(), ProgramVariant{}, build_why, context.held);
    if (vertex == nullptr) {
        refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                       contentRefusalCode(ContentRefusalCause::FullscreenProgramRefused),
                       build_why.empty() ? vn::String(u8"vk: the full-screen vertex program could not be compiled") : std::move(build_why));
        return false;
    }

    // THE STATE, resolved from the pass (a full-screen packet has no per-command state of its own) - WITH THE DEPTH
    // POLICY FORCED OFF. A full-screen packet is the canonical triangle at z = 0.0, which under this engine's
    // reverse-Z convention is the FAR plane: any depth test against what the destination carries discards every
    // fragment. A window pass' depth attachment clears D24 to 0 (far), and the deferred chain's composite BORROWS the
    // G-buffer's depth - the destinations that expose this rule. The pass' depth policy is about the CONTENT it draws
    // into that target, not about this call.
    vn::graphics::PassRenderState fullscreen_state = pass.state;
    fullscreen_state.depth                         = vn::graphics::DepthPolicy::Disabled;
    plan.resolved          = vn::graphics::resolveRenderState(vn::graphics::RenderState{}, fullscreen_state, vn::graphics::Topology::Triangles);
    plan.color_attachments = static_cast<std::uint32_t>(compatibility.device_color_formats.size());
    vn::String                       pipeline_why;
    ContentPrograms::PipelineFailure pipeline_failure{ ContentPrograms::PipelineFailure::DriverRefused }; // written on every failure
    if (!resolveFullscreenPipeline(*fragment, fragment_description->ref(), *vertex, compatibility, context, plan.pipeline, pipeline_why, pipeline_failure)) {
        refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                       contentRefusalCode(pipeline_failure == ContentPrograms::PipelineFailure::StageMissing ? ContentRefusalCause::ProgramStageMissing
                                                                                                             : ContentRefusalCause::FullscreenPipelineRefused),
                       pipeline_why.empty() ? vn::String(u8"vk: the full-screen pipeline could not be built") : std::move(pipeline_why));
        return false;
    }
    return true;
}

void ContentPlanner::resolveFrameTextures(FrameHead& head, ContentRefusal& refusal, const ResolveContext& context)
{
    // A NEW HEAD IS A NEW FRAME: the material, program and pipeline memos retire their rows by epoch and keep their
    // storage, while the head itself was cleared by beginFrame (its material entries are empty).
    openHead(head);
    if (!head.texture_facts_resolved) {
        // THE STAND-IN FIRST: it is what an absent slot binds, and its own copy has to be recorded before any
        // rendering begins - which is where this runs (the frame head, or a warm-up's transfer batch). The stand-in
        // and the two samplers are the same for every call of one frame, so they land on the HEAD, not on a plan - and
        // they are resolved ONCE per head: a frame with many draw packets used to ask the cache for the same
        // stand-ins and shadow sampler once per packet.
        vn::String                  why;
        ContentImages::StandInViews stand_ins{};
        if (context.commands != VK_NULL_HANDLE) {
            stand_ins = images_.ensureStandIns(context.commands, context.batch, context.held, &why, context.tally);
            // THE FRAME THAT CAN BIND A STAND-IN KEEPS EACH ONE: a batch that failed drops its own pending copy (see
            // batchAbandoned), and a plan names either the 2D or the cube view (`plan.variant.cube_texcoord` selects
            // the latter). The HEAD gets the views THIS BATCH serves - the published constant or this batch's pending
            // copy - so a second driver never binds a view whose fill is still unproven in another command buffer.
            context.admissions.borrow(stand_ins.two_d.owner);
            context.admissions.borrow(stand_ins.cube.owner);
        }
        head.stand_in_view      = stand_ins.two_d.view != VK_NULL_HANDLE ? stand_ins.two_d.view : images_.standInView(context.held);
        head.stand_in_cube_view = stand_ins.cube.view != VK_NULL_HANDLE ? stand_ins.cube.view : images_.standInCubeView(context.held);
        head.stand_in_view_token = stand_ins.two_d.view != VK_NULL_HANDLE ? stand_ins.two_d.token : images_.standInViewToken(context.held);
        head.stand_in_cube_view_token = stand_ins.cube.view != VK_NULL_HANDLE ? stand_ins.cube.token : images_.standInCubeViewToken(context.held);
        head.stand_in_sampler   = images_.standInSampler(context.held);
        head.stand_in_sampler_token = images_.standInSamplerToken(context.held);
        vn::String shadow_why;
        head.shadow_sampler = images_.samplerFor(kShadowSampler, context.held, &shadow_why, &head.shadow_sampler_token);
        if (head.shadow_sampler == VK_NULL_HANDLE && !shadow_why.empty()) {
            head.shadow_sampler_refusal = std::move(shadow_why);
        }
        head.texture_facts_resolved = true;
    }
    if (head.shadow_sampler == VK_NULL_HANDLE && !head.shadow_sampler_refusal.empty()) {
        // THE SHADOW SAMPLER IS THE ONE INTERNAL STATE THIS CACHE CREATES, so a refusal (the device's ceiling, reached
        // before a host state was) is named here: the recorder falls back to the default sampler, which is a stated
        // state but not the one the shadow map is meant to be read with. The sentence is the head's, so every packet
        // of the frame reports the same frame-level refusal.
        refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::SamplerSkipped),
                       head.shadow_sampler_refusal);
    }
}

void ContentPlanner::resolveTextures(const vn::sptr<const vn::graphics::MaterialDescription>& material,
                                     FrameHead&                                               head,
                                     FrameHead::DrawPlan&                                     plan,
                                     ContentRefusal&                                          refusal,
                                     const ResolveContext&                                    context)
{
    resolveTexturesForVariant(material, plan.variant, head, plan.material_entry, refusal, context);
}

void ContentPlanner::resolveTexturesForVariant(const vn::sptr<const vn::graphics::MaterialDescription>& material,
                                               const vn::graphics::ProgramVariant&                       variant,
                                               FrameHead&                                                head,
                                               std::uint32_t&                                            material_entry,
                                               ContentRefusal&                                           refusal,
                                               const ResolveContext&                                     context)
{
    resolveFrameTextures(head, refusal, context);

    // ONE MATERIAL ENTRY PER DECLARATION PER HEAD (see FrameHead::Material): the slot array is resolved on the first
    // command naming the declaration, then every later command points at the same entry. The lookup table is retired
    // by openHead when the frame serial changes, so its epoch keeps the storage across frames.
    const MaterialLookupKey key = material != nullptr ? MaterialLookupKey{ material->ref(), true } : MaterialLookupKey{};
    if (const std::uint32_t* const known = material_entries_.find(key); known != nullptr) {
        material_entry = *known;
    }
    else {
        const std::uint32_t index = head.addMaterial(material);
        FrameHead::Material& entry = head.materialAt(index);
        // THE FALLBACK IS THE STAND-IN for every slot the material does not name (or whose texture cannot be served);
        // the BaseColor slot uses the cube stand-in when the variant samples directions.
        const VkImageView base_stand_in = variant.cube_texcoord ? head.stand_in_cube_view : head.stand_in_view;
        const ResourceToken base_stand_in_token = variant.cube_texcoord ? head.stand_in_cube_view_token : head.stand_in_view_token;
        for (std::uint32_t slot = 0; slot < kTextureSlots; ++slot) {
            const bool base = slot == kBaseColorSlot;
            entry.slots[slot].view        = base ? base_stand_in : head.stand_in_view;
            entry.slots[slot].view_token  = base ? base_stand_in_token : head.stand_in_view_token;
            entry.slots[slot].sampler     = head.stand_in_sampler;
            entry.slots[slot].sampler_token = head.stand_in_sampler_token;
        }
        if (material != nullptr) {
            const vn::graphics::MaterialParameters& values      = material->values();
            const auto                              refuse_slot = [&entry](vn::String text) {
                entry.refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                                     contentRefusalCode(ContentRefusalCause::MaterialTextureSkipped),
                                     std::move(text));
            };
            for (std::uint32_t slot = 0; slot < kTextureSlots; ++slot) {
                FrameHead::SlotBinding&                 binding = entry.slots[slot];
                const vn::graphics::TextureSlotBinding& named   = values.textures[slot];
                if (named.texture == nullptr) {
                    continue;
                }
                // THE SLOT CONTRACT (graphics-material.md §2.9): the slot's identity owns the sampler kind and the
                // transfer function. Only BaseColor may carry a cube map; the other four slots are 2D. BaseColor and
                // Emissive are colour slots (sRGB formats, hardware-decoded); the three data slots are linear. A
                // violation clears the presence bit (the shader's constant fallback) and reports once per episode
                // through the existing MaterialTextureSkipped code, never binding a mismatched descriptor. The kind
                // and format are fixed at texture construction, so they are checked before completeness: a texture
                // still being filled already obeys or violates the slot contract.
                const SlotContract contract = slotContractOf(static_cast<vn::graphics::TextureSlot>(slot));
                if (!contract.allows_cube && named.texture->kind() != vn::graphics::Texture::Kind::D2) {
                    refuse_slot(vn::String::fromUtf8("vk: material slot " + std::string(contract.name) + " must be a 2D texture but names a " +
                                                     vn::graphics::Texture::kindName(named.texture->kind()) +
                                                     " texture; the slot samples its constant fallback"));
                    continue;
                }
                if (vn::imaging::isSrgbFormat(named.texture->format()) != contract.wants_srgb) {
                    refuse_slot(vn::String::fromUtf8("vk: material slot " + std::string(contract.name) + " expects a " +
                                                     (contract.wants_srgb ? "sRGB" : "linear") + " pixel format but names " +
                                                     vn::imaging::formatName(named.texture->format()) +
                                                     "; the slot samples its constant fallback"));
                    continue;
                }
                if (!named.texture->isComplete()) {
                    continue; // absent until its faces are filled
                }
                vn::String upload_why;
                if (!bindUploadedTexture(images_, named.texture, context.commands, context.batch, context.held, binding, context.admissions, context.tally, &upload_why)) {
                    refuse_slot(upload_why.empty() ? vn::String(u8"vk: a material texture could not be uploaded") : std::move(upload_why));
                    continue;
                }
                applySlotSampler(images_, named.sampler, context.held, binding, entry.refusal);
            }
        }
        for (std::uint32_t slot = 0; slot < kTextureSlots; ++slot) {
            if (entry.slots[slot].present) {
                entry.texture_flags |= 1U << slot;
            }
        }
        (void)material_entries_.insertOrAssign(key, index);
        ++material_resolutions_;
        material_entry = index;
    }

    const FrameHead::Material& resolved = head.materials()[material_entry];
    if (resolved.refusal.isRefused()) {
        // The material's first refusal travels with every packet whose plan names this entry (first reason wins in
        // the packet's draft, as everywhere else).
        refusal.refuse(resolved.refusal.category(),
                       resolved.refusal.code(),
                       resolved.refusal.subject(),
                       resolved.refusal.limit(),
                       resolved.refusal.message());
    }
}

void ContentPlanner::resolveImports(const std::span<const vn::graphics::ImageSource> inputs,
                                    const std::uint32_t                              slot_capacity,
                                    FrameHead&                                       head,
                                    FrameHead::DrawPlan&                             plan,
                                    ContentRefusal&                                  refusal,
                                    const ResolveContext&                            context)
{
    assert(slot_capacity <= plan.imports.size());
    plan.import_count = 0;
    for (const vn::graphics::ImageSource& input : inputs) {
        if (!input.isImported() || input.texture == nullptr) {
            continue; // a produced input's binding is the source's picture set, which the recorder assembles
        }
        // THE SOURCE'S PICTURE SET IS THE CAP (see the header): the frame head computed how many sampler bindings the
        // source leaves free, so an import beyond that capacity is refused here and never uploaded.
        if (plan.import_count == slot_capacity) {
            refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::FullscreenImportSkipped),
                           vn::String(u8"vk: a full-screen pass declares more imported textures than its source's picture set "
                                      u8"leaves sampler bindings for; the extra bindings sample the 1x1 stand-in"));
            break;
        }
        FrameHead::SlotBinding& binding = plan.imports[plan.import_count];
        binding                         = FrameHead::SlotBinding{};
        binding.view                    = head.stand_in_view;
        binding.view_token              = head.stand_in_view_token;
        binding.sampler                 = head.stand_in_sampler;
        binding.sampler_token           = head.stand_in_sampler_token;
        // AN INCOMPLETE TEXTURE IS AN ABSENT SLOT (the material path's rule): not ready yet is not an error, and a
        // texture with no pixels has nothing to upload.
        if (input.texture->isComplete() && context.commands != VK_NULL_HANDLE) {
            vn::String upload_why;
            if (bindUploadedTexture(images_, input.texture, context.commands, context.batch, context.held, binding, context.admissions, context.tally, &upload_why)) {
                if (input.sampler.has_value()) {
                    applySlotSampler(images_, *input.sampler, context.held, binding, refusal);
                }
            }
            else {
                refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                               contentRefusalCode(ContentRefusalCause::FullscreenImportSkipped),
                               upload_why.empty() ? vn::String(u8"vk: an imported texture of a full-screen pass could not be uploaded")
                                                  : std::move(upload_why));
            }
        }
        ++plan.import_count;
    }
}


namespace
{

/**
 * @brief The program variant of one batch recipe: the same switches as variantOf, read from the recipe layout.
 */
vn::graphics::ProgramVariant batchVariantOf(const vn::graphics::DrawBatchRecipe&                         recipe,
                                            const vn::sptr<const vn::graphics::MaterialDescription>& material) noexcept
{
    vn::graphics::ProgramVariant variant;
    if (material != nullptr) {
        const vn::graphics::MaterialParameters& values = material->values();
        variant.textured = std::any_of(values.textures.begin(), values.textures.end(),
                                       [](const vn::graphics::TextureSlotBinding& slot) { return slot.texture != nullptr; });
        const vn::graphics::TextureSlotBinding& base_color =
          values.textures[static_cast<std::size_t>(vn::graphics::TextureSlot::BaseColor)];
        variant.cube_texcoord = base_color.texture != nullptr && base_color.texture->kind() == vn::graphics::Texture::Kind::Cube;
    }
    for (const vn::graphics::DrawBatchLayoutEntry& attribute : recipe.vertex_layout.attributes) {
        if (attribute.location == vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Color)) {
            variant.vertex_color = true;
        }
    }
    variant.instanced = false;
    return variant;
}

} // namespace

void ContentPlanner::planBatchPacket(const vn::graphics::DrawPacket&                                 draw,
                                     const vn::graphics::PassDraw&                                 pass,
                                     const vn::sptr<const vn::graphics::ShaderProgramDescription>& default_program,
                                     const RenderPassCompatibility&                                compatibility,
                                     FrameHead&                                                    head,
                                     FrameHead::Packet&                                            packet,
                                     ContentRefusal&                                               refusal,
                                     const ResolveContext&                                         context)
{
    openHead(head);
    const std::shared_ptr<const vn::graphics::DrawBatchList> batches = draw.batches;
    if (batches == nullptr) {
        return;
    }
    if (batches->requiresDepthTestAndWrite() && pass.state.depth != vn::graphics::DepthPolicy::TestAndWrite) {
        refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::BatchDepthPolicyUnsupported),
                       vn::String(u8"vk: a pre-grouped batch list assumed TestAndWrite depth, but the pass uses another depth policy"));
        return;
    }
    const std::span<const vn::graphics::DrawBatch>      batch_span  = batches->batches();
    const std::span<const vn::graphics::DrawBatchRecord> record_span = batches->records();
    (void)head.beginBatchPlans(packet, batch_span.size());
    (void)head.beginRecordPlans(packet, record_span.size());
    if (batch_span.empty()) {
        return;
    }
    const std::uint32_t records_per_chunk =
      context.batch_records_per_chunk != 0U ? context.batch_records_per_chunk : 0xFFFFFFFFU;
    const BatchRecordBufferLayout batch_layout{ context.batch_record_chunk_bytes, records_per_chunk };

    admitBatchGeometries(*batches, batch_span, record_span, pass, context);

    for (std::size_t batch_index = 0U; batch_index < batch_span.size(); ++batch_index) {
        const vn::graphics::DrawBatch& batch = batch_span[batch_index];
        FrameHead::BatchPlan&          plan  = packet.batchPlans()[batch_index];
        if (batch.records.empty()) {
            continue;
        }
        const std::size_t begin_index = record_span.empty() ? 0U : static_cast<std::size_t>(batch.records.data() - record_span.data());
        if (pass.selection == vn::graphics::PassSelection::Opaque && batch.recipe.transparent) {
            continue; // the pass asked for opaque content only: nothing failed
        }

        const vn::graphics::DrawBatchRecipe& recipe = batch.recipe;
        const vn::sptr<const vn::graphics::MaterialDescription> material = batches->materialDescription(recipe.material_slot);

        const auto emit_legacy_fallback = [&]() {
            // LEGACY FALLBACK PER RECIPE: a host program that does not declare the batch draw-record binding, a device
            // without the indirect features, or a single-record recipe (where batching reduces no draw call) keeps the
            // legacy push-range + dynamic draw-block ABI. Its records are planned through the existing per-command
            // resolver and recorded through the legacy content recorder.
            plan.batch_abi      = false;
            plan.fallback_begin = static_cast<std::uint32_t>(packet.fallbackPlans().size());
            const vn::graphics::MaterialBinding material_binding = batches->materialBinding(recipe.material_slot);
            for (std::size_t offset = 0U; offset < batch.records.size(); ++offset) {
                const vn::graphics::DrawBatchRecord& record = batch.records[offset];
                vn::graphics::DrawItem item;
                item.description          = batches->geometryDescription(record.geometry_slot);
                item.primitive_index      = record.primitive_index;
                item.material             = material_binding;
                item.material_description = material;
                item.program_description  = batches->programDescription(recipe.program_slot);
                item.model_matrix         = record.model_matrix;
                item.opacity              = record.opacity;
                item.authored_state       = recipe.authored_state;
                vn::graphics::applyMaterialSides(item.authored_state, material.get());
                vn::graphics::DrawItem& stored_item = head.appendFallbackDraw(packet);
                stored_item                         = std::move(item);
                FrameHead::DrawPlan& fallback_plan = head.appendFallbackPlan(packet);
                (void)planCommand(stored_item, pass, default_program, compatibility, head, fallback_plan, refusal, context);
                ++plan.fallback_count;
            }
        };
        if (!context.batch_draw_supported || batch.records.size() <= 1U) {
            // A single-record recipe gains nothing from the indirect path - staging, an indirect command and the
            // storage-buffer vertex ABI cost more than one direct draw - so keep it on the legacy launcher.
            emit_legacy_fallback();
            continue;
        }

        vn::sptr<const vn::graphics::ShaderProgramDescription> stated_program =
            pass.program_override_description != nullptr ? pass.program_override_description : batches->programDescription(recipe.program_slot);
        const vn::sptr<const vn::graphics::ShaderProgramDescription> program_description = stated_program != nullptr ? stated_program : default_program;
        if (program_description == nullptr) {
            refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::NoProgram),
                           vn::String(u8"vk: a batch draw named no program and the device has no default content program"));
            continue;
        }

        const vn::graphics::ProgramVariant variant = batchVariantOf(recipe, material);
        plan.variant                               = variant;

        vn::String                           build_why;
        ContentPrograms::ProgramEntry* const batch_program =
          resolveProgram(program_description, variant, build_why, context.held, /*batch_draw*/ true);
        if (batch_program == nullptr) {
            // A source authored for the legacy ABI can fail only under the batch define (e.g. a host stage that
            // branches on VN_BATCH_DRAW). Keep the legacy path authoritative: try it before refusing the recipe.
            vn::String                           legacy_why;
            ContentPrograms::ProgramEntry* const legacy_program =
              resolveProgram(program_description, variant, legacy_why, context.held, /*batch_draw*/ false);
            if (legacy_program != nullptr) {
                emit_legacy_fallback();
                continue;
            }
            refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                           contentRefusalCode(ContentRefusalCause::ProgramRefused),
                           build_why.empty() ? vn::String(u8"vk: the batch content program could not be compiled") : std::move(build_why));
            continue;
        }

        if (!batch_program->batch_abi) {
            emit_legacy_fallback();
            continue;
        }

        // BATCH ABI PATH: resolve the recipe's pipeline, state and material once, then each record's geometry/streams.
        vn::graphics::RenderState authored = recipe.authored_state;
        vn::graphics::applyMaterialSides(authored, material.get());
        plan.resolved = vn::graphics::resolveRenderState(authored, pass.state, recipe.topology, recipe.transparent);
        plan.color_attachments = static_cast<std::uint32_t>(compatibility.device_color_formats.size());
        vn::String                       pipeline_why;
        ContentPrograms::PipelineFailure pipeline_failure{ ContentPrograms::PipelineFailure::DriverRefused };
        if (!resolveBatchPipeline(*batch_program,
                                  program_description->ref(),
                                  recipe.vertex_layout,
                                  variant,
                                  compatibility,
                                  plan.resolved.topology,
                                  context,
                                  plan.pipeline,
                                  pipeline_why,
                                  pipeline_failure))
        {
            refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                           contentRefusalCode(pipeline_failure == ContentPrograms::PipelineFailure::StageMissing
                                                ? ContentRefusalCause::ProgramStageMissing
                                                : ContentRefusalCause::PipelineRefused),
                           pipeline_why.empty() ? vn::String(u8"vk: the batch content pipeline could not be built") : std::move(pipeline_why));
            continue;
        }
        plan.batch_abi = true;
        resolveTexturesForVariant(material, variant, head, plan.material_entry, refusal, context);

        std::size_t open_run = std::numeric_limits<std::size_t>::max();
        for (std::size_t offset = 0U; offset < batch.records.size(); ++offset) {
            const std::size_t                       record_index = begin_index + offset;
            const vn::graphics::DrawBatchRecord&    record       = batch.records[offset];
            FrameHead::RecordPlan&                  record_plan  = packet.recordPlans()[record_index];
            const std::uint32_t                     unique_index = batch_admission_.record_geometry[record_index];
            if (unique_index == BatchAdmissionScratch::kNoGeometry) {
                refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                               contentRefusalCode(ContentRefusalCause::NoGeometry),
                               vn::String(u8"vk: a batch record carried no geometry description"));
                open_run = std::numeric_limits<std::size_t>::max();
                continue;
            }
            const BatchAdmissionScratch::GeometryResolution& geometry = batch_admission_.resolved[unique_index];
            if (record.primitive_index >= geometry.primitive_count) {
                refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                               contentRefusalCode(ContentRefusalCause::PrimitiveAbsent),
                               vn::String(u8"vk: a batch record named a primitive its geometry does not have"));
                open_run = std::numeric_limits<std::size_t>::max();
                continue;
            }
            (void)resolvedBatchGeometry(head, context, unique_index);
            ContentGeometry::GeometryEntry* const streams = geometry.entry;
            if (streams == nullptr) {
                const vn::String* const remembered = geometry.failure;
                refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                               contentRefusalCode(ContentRefusalCause::GeometryRefused),
                               remembered != nullptr && !remembered->empty()
                                 ? *remembered
                                 : vn::String(u8"vk: a batch geometry's streams could not be uploaded"));
                open_run = std::numeric_limits<std::size_t>::max();
                continue;
            }
            record_plan.geometry_plan = geometry.plan;
            record_plan.vertex_count  = streams->vertex_count;
            if (record.primitive_index < streams->indices.size()) {
                const ContentGeometry::IndexBinding& index = streams->indices[record.primitive_index];
                record_plan.index_buffer                   = index.upload != nullptr ? index.upload->slice.buffer : VK_NULL_HANDLE;
                record_plan.index_offset                   = index.offset;
                record_plan.index_count                    = index.count;
                record_plan.first_index                    = index.first_index;
            }
            const bool indexed          = record_plan.index_buffer != VK_NULL_HANDLE;
            const bool reverses_winding = record.reverses_winding;
            const std::uint64_t         slot         = next_batch_record_slot_++;
            const VkDeviceSize          chunk_offset = batch_layout.chunkOffsetForSlot(slot);
            const auto opens_run = [&]() {
                if (open_run == std::numeric_limits<std::size_t>::max()) {
                    return true;
                }
                const FrameHead::BatchRun& previous = packet.batchRuns()[open_run];
                const std::uint32_t max_records =
                  context.max_draw_indirect_count != 0U ? context.max_draw_indirect_count : std::numeric_limits<std::uint32_t>::max();
                return previous.geometry_plan != record_plan.geometry_plan || previous.index_buffer != record_plan.index_buffer ||
                       previous.index_offset != record_plan.index_offset || previous.indexed != indexed ||
                       previous.reverses_winding != reverses_winding || previous.record_count >= max_records ||
                       previous.record_buffer_offset != chunk_offset;
            };
            if (opens_run()) {
                if (plan.run_count == 0U) {
                    plan.run_begin = static_cast<std::uint32_t>(packet.batchRuns().size());
                }
                FrameHead::BatchRun& run = head.appendBatchRun(packet);
                run.batch_plan           = static_cast<std::uint32_t>(batch_index);
                run.record_begin         = static_cast<std::uint32_t>(record_index);
                run.record_count         = 1U;
                run.geometry_plan        = record_plan.geometry_plan;
                run.index_buffer         = record_plan.index_buffer;
                run.index_offset         = record_plan.index_offset;
                run.indexed              = indexed;
                run.reverses_winding     = reverses_winding;
                run.record_buffer_offset = chunk_offset;
                open_run                 = packet.batchRuns().size() - 1U;
                ++plan.run_count;
            }
            else {
                ++packet.batchRuns()[open_run].record_count;
            }
        }
    }
    batch_admission_.record_geometry.clear();
    batch_admission_.unique_geometry.clear();
    batch_admission_.resolved.clear();
}

void ContentPlanner::admitBatchGeometries(const vn::graphics::DrawBatchList&                   batches,
                                          const std::span<const vn::graphics::DrawBatch>       batch_span,
                                          const std::span<const vn::graphics::DrawBatchRecord> record_span,
                                          const vn::graphics::PassDraw&                        pass,
                                          const ResolveContext&                                context)
{
    BatchAdmissionScratch& scratch = batch_admission_;
    scratch.record_geometry.assign(record_span.size(), BatchAdmissionScratch::kNoGeometry);
    scratch.resolved.clear();
    scratch.unique_geometry.clear();
    if (record_span.empty()) {
        return;
    }
    scratch.unique.clear();
    scratch.seen.clear();
    for (const vn::graphics::DrawBatch& batch : batch_span) {
        if (batch.records.size() <= 1U) {
            continue;
        }
        if (pass.selection == vn::graphics::PassSelection::Opaque && batch.recipe.transparent) {
            continue; // the pass asked for opaque content only: nothing of this batch is resolved or uploaded
        }
        const std::size_t begin_index = static_cast<std::size_t>(batch.records.data() - record_span.data());
        for (std::size_t offset = 0U; offset < batch.records.size(); ++offset) {
            const vn::graphics::DrawBatchRecord&              record   = batch.records[offset];
            vn::sptr<const vn::graphics::GeometryDescription> geometry = batches.geometryDescription(record.geometry_slot);
            std::uint32_t                                     unique_index = BatchAdmissionScratch::kNoGeometry;
            if (geometry != nullptr) {
                const std::uint32_t candidate = static_cast<std::uint32_t>(scratch.unique.size());
                const auto          inserted  = scratch.seen.tryEmplace(geometry->ref(), candidate);
                if (inserted.inserted) {
                    unique_index = candidate;
                    scratch.unique_geometry.push_back(geometry.get());
                    scratch.unique.push_back(std::move(geometry));
                }
                else {
                    unique_index = *inserted.value;
                }
            }
            scratch.record_geometry[begin_index + offset] = unique_index;
        }
    }
    if (scratch.unique.empty()) {
        return;
    }
    geometry_.ensureGeometryBatch(scratch.unique, context.admissions, context.commands, context.batch, context.held, context.tally);
    // The batch admission only borrows these shares; keeping them alive here would defeat the lease sweep. The raw
    // descriptions stay valid for this packet because the packet's list owns the content table through the record loop.
    scratch.resolved.resize(scratch.unique.size());
    for (std::size_t index = 0U; index < scratch.unique.size(); ++index) {
        scratch.resolved[index].primitive_count = scratch.unique[index]->primitives().size();
    }
    scratch.unique.clear();
}

const ContentPlanner::BatchAdmissionScratch::GeometryResolution&
ContentPlanner::resolvedBatchGeometry(FrameHead& head, const ResolveContext& context, const std::uint32_t unique_index)
{
    BatchAdmissionScratch::GeometryResolution& resolution = batch_admission_.resolved[unique_index];
    if (!resolution.resolved) {
        const vn::graphics::GeometryDescription& description = *batch_admission_.unique_geometry[unique_index];
        const vn::graphics::ContentRef           ref         = description.ref();
        resolution.entry                                     = context.admissions.entryOf(ref);
        if (resolution.entry == nullptr) {
            resolution.failure = context.admissions.failureOf(ref);
        }
        else {
            resolution.plan = geometryPlanForEntry(head, *resolution.entry);
        }
        resolution.resolved = true;
    }
    return resolution;
}

VN_BACKEND_VK_NS_END
