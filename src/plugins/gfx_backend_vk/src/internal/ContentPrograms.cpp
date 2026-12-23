#include <vine/backend_vk/internal/ContentPrograms.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/ShaderCompiler.hpp>
#include <vine/backend_vk/internal/StateMapping.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/graphics/BuiltinShaders.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/ShaderAbi.hpp>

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
using detail::vertexFormatOf;
using vn::graphics::ProgramVariant;

} // namespace

struct ContentPrograms::Impl {
    /**
     * @brief The program cache's key: one TEXT's IDENTITY (see `ContentRef`) under one VARIANT.
     *
     * @details
     * - THE IDENTITY, NOT THE ADDRESS (`G1` / `G4`): `ShaderProgramDescription::ref()` is `(program id, revision)`, which
     *   the registry never hands out twice, so a text that lived at a recycled address is a DIFFERENT key instead of a
     *   row every lookup has to re-validate. The entry keeps only the lease that says when the text ended.
     */
    struct ProgramKey {
        vn::graphics::ContentRef program{};
        std::uint32_t            variant{ 0 }; // see ProgramVariant::bits

        /**
         * @brief Compares two keys (everything the cache distinguishes).
         *
         * @param other Key to compare against.
         * @return true when both name the same text under the same variant.
         */
        bool operator==(const ProgramKey& other) const noexcept
        {
            return program == other.program && variant == other.variant;
        }
    };

    /**
     * @brief The hash a program cache needs (the ref's two halves and the variant, mixed once).
     */
    struct ProgramKeyHash {
        /**
         * @brief Hashes @p key.
         *
         * @param key The key to hash.
         * @return A stable hash of the triple.
         */
        std::size_t operator()(const ProgramKey& key) const noexcept
        {
            return std::hash<vn::graphics::ContentRef>{}(key.program) ^ (static_cast<std::size_t>(key.variant) << 4U);
        }
    };

    /**
     * @brief What one pipeline is built for: THE PORTABLE IDENTITY, and no state at all.
     *
     * @details
     * - COMPOSITION IS THE POINT (`G1`). @ref identity is `PipelineKey` - the seam's key - so a field
     *   added to the shared key is part of this key automatically.
     * - NO STATE IS IN IT. Cull, polygon mode, depth test/write/compare and blend are DYNAMIC (`VK_EXT_extended_dynamic_state`
     *   and `_state3`, which this backend now requires - see the device requirements in `Device::initialize`), so a
     *   state change is a command on the recording path and never a compile. That is what `T54` bought and
     *   `ADR-2026-11-23` D4 states: one pipeline serves a filled and a wireframe draw of the same program.
     * - THE FIELDS THIS BACKEND LEAVES AT ZERO are the ones its FIXED descriptor-set layouts do not depend on
     *   (`depth_sampleable`, `sampled_color_count`, `sampled_depth_count`): it builds one set layout for content and
     *   one for the full-screen ABI, so those counts cannot split an identity.
     * - THE VERTEX LAYOUT IS `identity.vertex_layout` AND NOTHING ELSE: one slot per declared attribute, IN THE
     *   ORDER `planCommand` hands the streams to `vkCmdBindVertexBuffers` (binding N is slot N).
     */
    struct ContentPipelineKey {
        PipelineKey identity{};

        /**
         * @brief Compares two keys (the pipeline cache's identity).
         *
         * @param other Key to compare against.
         * @return true when the identities agree.
         */
        bool operator==(const ContentPipelineKey& other) const noexcept
        {
            return identity == other.identity;
        }
    };

    /** @brief Hashes a ContentPipelineKey over exactly the fields its equality reads. */
    struct ContentPipelineKeyHash {
        /**
         * @brief Hashes @p key.
         *
         * @param key The key to hash.
         * @return A stable hash of the portable identity.
         */
        std::size_t operator()(const ContentPipelineKey& key) const noexcept
        {
            return PipelineKeyHash{}(key.identity);
        }
    };

    /**
     * @brief Copies @p source into @p destination, reusing the destination vectors' storage.
     *
     * @details
     * - The pipeline lookup runs per command on every frame; assigning into the scratch key's existing vectors keeps a
     *   steady frame from reallocating the key's compatibility lists on every lookup.
     *
     * @param destination The scratch key's compatibility to overwrite.
     * @param source      The target shape the command draws into.
     */
    static void assignCompatibility(RenderPassCompatibility& destination, const RenderPassCompatibility& source)
    {
        destination.color_formats.assign(source.color_formats.begin(), source.color_formats.end());
        destination.depth_format = source.depth_format;
        destination.device_color_formats.assign(source.device_color_formats.begin(), source.device_color_formats.end());
        destination.device_depth_format = source.device_depth_format;
        destination.samples             = source.samples;
        destination.render_pass_key     = source.render_pass_key;
    }

    const VolkDeviceTable* table{ nullptr };
    /// The table `table()` answers before `create` (and after `destroy`): no entry point is a valid answer, a null
    /// dereference is not.
    VolkDeviceTable empty_table{};
    VkDevice        device{ VK_NULL_HANDLE };

    /**
     * @brief What the device does with an object a frame may still name (see ContentParkFn).
     *
     * @details
     * - EMPTY DESTROYS AT ONCE, which is correct at both ends of a session: before `initialize` nothing has been
     *   submitted, and during `shutdown` the device has already idled its queue and flushed it.
     */
    ContentParkFn park{};

    /// The set layouts and pipeline layouts the two ABIs use: the content pair (set 0 material/slots/lights, set 1
    /// draw) and the full-screen set (the source's attachments at 0..N-1, lights at 6).
    VkDescriptorSetLayout content_set_layout{ VK_NULL_HANDLE };
    VkDescriptorSetLayout draw_set_layout{ VK_NULL_HANDLE };
    VkDescriptorSetLayout fullscreen_set_layout{ VK_NULL_HANDLE };
    VkPipelineLayout      content_pipeline_layout{ VK_NULL_HANDLE };
    VkPipelineLayout      fullscreen_pipeline_layout{ VK_NULL_HANDLE };
    /**
     * @brief The session's pipeline cache (see create).
     *
     * @details
     * - WHY IT EXISTS AT ALL: the recorder already keeps the pipelines it built, so this buys little WITHIN one session -
     *   what it buys is the driver's own deduplication and the place a serialised blob would go. The industry rule is
     *   "always create one"; persisting it to disk (keyed by driver and device) is the half that pays on cold start
     *   and is registered as backlog T44.
     */
    VkPipelineCache pipeline_cache{ VK_NULL_HANDLE };

    /// The engine's full-screen vertex stage (the fragment stage of a full-screen draw is the draw's own program).
    vn::sptr<const vn::graphics::ShaderProgramDescription> fullscreen_vertex{};
    /// ONE LOOKUP KEY, REBUILT IN PLACE: the planner holds the cache lock while it uses it, so the key's vectors keep
    /// their capacity across commands and frames and a cache hit copies nothing.
    ContentPipelineKey pipeline_key_scratch{};

    std::unordered_map<ProgramKey, ProgramEntry, ProgramKeyHash> programs;
    /// The variant rows grouped by the program identity they belong to (review 56): withdrawal finds every variant of
    /// one identity without walking every resident row, and the frame-end sweep reads one identity once.
    std::unordered_map<vn::graphics::ContentRef, std::vector<std::uint32_t>> program_variants;
    /// The built pipelines, as SHARED HANDLES (see PipelineHandle): a frame that resolved one keeps it alive.
    std::unordered_map<ContentPipelineKey, std::shared_ptr<PipelineHandle>, ContentPipelineKeyHash> pipelines;
    /// A driver refusal remembered per pipeline key (review 57): one `vkCreateGraphicsPipelines` attempt and one
    /// report per key instead of retrying the same failing state every frame. Cleared with its program.
    struct PipelineRefusal {
        PipelineFailure failure{ PipelineFailure::DriverRefused };
        vn::String      why{};
    };
    std::unordered_map<ContentPipelineKey, PipelineRefusal, ContentPipelineKeyHash> refused_pipelines;
    /// The pipeline keys grouped by the program identity they were built for (review 56): a program release withdraws
    /// its pipelines without scanning the whole pipeline table.
    std::unordered_map<vn::graphics::ContentRef, std::vector<ContentPipelineKey>> program_pipelines;
    /**
     * @brief THE PROGRAM HALF OF THE FRAME-END SWEEP'S WORKING SET: the identities whose last holder went.
     *
     * @details
     * - THE IDENTITY IS THE KEY, so the row that says "nobody holds this text any more" already carries what the
     *   withdrawal needs (see `ProgramKey`): no second copy of the description's identity travels beside it, and the
     *   withdrawal never reads the value that has ended.
     * - IT IS REUSED between frame ends, so the sweep allocates nothing on a steady frame (`sweepUnheldPrograms`).
     */
    std::vector<vn::graphics::ContentRef> ended_programs{};
    /// How many pipelines were CREATED (a resize must leave this unmoved; see pipelinesCreated).
    std::uint64_t created_{ 0 };
    /// The books (see Progress): cumulative builds and releases; the live total is counted from the table.
    std::uint64_t program_builds_{ 0 };
    std::uint64_t pipeline_releases_{ 0 };
    /// Pipelines the driver reported as served from the cache (see setCreationFeedback): the persisted cache's witness.
    std::uint64_t cache_hits_{ 0 };
    /// Whether this device answers pipeline creation feedback (see setCreationFeedback).
    bool creation_feedback{ false };
    /// Whether the driver refused the cache handed to it (see pipelineCachePreloadRefused).
    bool preload_refused_{ false };
    /// Whether a cache was handed to the driver at all (see pipelineCachePreloadHanded).
    bool preload_handed_{ false };

    /**
     * @brief Runs @p destroy now, or parks it with the device until no submitted frame can still name the object.
     *
     * @details
     * - THE DEVICE DECIDES *WHEN*; THIS RECORDER ONLY SAYS *WHAT*. A released entry leaves the table immediately, so
     *   the residency numbers keep answering the question they are asked ("is this content resident?"), while the
     *   Vulkan objects behind it live until the device's completion watermark has passed the frame that could still
     *   read them.
     * - WITHOUT A QUEUE IT RUNS AT ONCE, which is correct at both ends of a session: before `initialize` nothing has
     *   been submitted, and during `shutdown` the device has already idled its queue and flushed it (see
     *   Device::shutdown).
     *
     * @param named   The entry whose objects @p destroy will release (the park's share probe; empty = nobody else can
     *                hold it).
     * @param destroy What to run when the object may go. It keeps the entry alive, which is what the probe counts.
     */
    void releaseLater(std::weak_ptr<const void> named, std::function<void()> destroy)
    {
        if (park) {
            park(std::move(named), std::move(destroy));
            return;
        }
        destroy();
    }

    /**
     * @brief Withdraws ONE program revision: every compiled variant's modules and every pipeline built for it.
     *
     * @details
     * - THE PIPELINES GO FIRST: they are keyed by the program's IDENTITY AND REVISION (see `ContentPipelineKey`), so once
     *   the entries are gone they could never be looked up again - keeping them alive would be a leak nothing can name.
     * - ONE TEXT MAY BE SEVERAL VARIANTS (see `ProgramVariant`), so the entry count is what says how many compiles this
     *   description had; every one of them goes.
     * - THE OBJECTS ARE PARKED behind their own shares (see `releaseLater`): a submitted frame may still be drawing with
     *   the pipelines this withdrew, and a recording frame may hold the share it resolved. The shader modules are named
     *   by no command buffer once their pipelines exist, so they need no share of their own.
     *
     * @param program The identity to withdraw (its pipelines and every variant compiled from it).
     * @return How many entries and pipelines were dropped.
     */
    std::size_t withdrawProgram(const vn::graphics::ContentRef& program)
    {
        std::size_t                                  dropped = 0;
        std::vector<std::shared_ptr<PipelineHandle>> doomed_pipelines;
        std::vector<VkShaderModule>                  modules;
        // THE INDEXES TOUCH ONLY THIS IDENTITY'S ROWS (review 56): the old body walked every resident program and
        // pipeline per withdrawal, so a frame-end sweep or release batch that ended many identities was quadratic.
        if (const auto listed = program_pipelines.find(program); listed != program_pipelines.end()) {
            for (const ContentPipelineKey& key : listed->second) {
                const auto found = pipelines.find(key);
                if (found == pipelines.end()) {
                    (void)refused_pipelines.erase(key);
                    continue;
                }
                doomed_pipelines.push_back(std::move(found->second));
                pipelines.erase(found);
                ++pipeline_releases_;
                ++dropped;
            }
            program_pipelines.erase(listed);
        }
        if (const auto listed = program_variants.find(program); listed != program_variants.end()) {
            for (const std::uint32_t variant : listed->second) {
                const auto found = programs.find(ProgramKey{ program, variant });
                if (found == programs.end()) {
                    continue;
                }
                if (found->second.vertex != VK_NULL_HANDLE) {
                    modules.push_back(found->second.vertex);
                }
                if (found->second.fragment != VK_NULL_HANDLE) {
                    modules.push_back(found->second.fragment);
                }
                programs.erase(found);
                ++dropped;
            }
            program_variants.erase(listed);
        }
        for (std::shared_ptr<PipelineHandle>& handle : doomed_pipelines) {
            const std::shared_ptr<PipelineHandle> doomed = std::move(handle);
            const std::weak_ptr<const void>       named  = doomed;
            releaseLater(named, [table = table, device = device, doomed]() {
                if (doomed->pipeline != VK_NULL_HANDLE) {
                    table->vkDestroyPipeline(device, doomed->pipeline, nullptr);
                    doomed->pipeline = VK_NULL_HANDLE;
                }
            });
        }
        if (!modules.empty()) {
            releaseLater(std::weak_ptr<const void>{}, [table = table, device = device, modules = std::move(modules)]() {
                for (const VkShaderModule module : modules) {
                    table->vkDestroyShaderModule(device, module, nullptr);
                }
            });
        }
        return dropped;
    }

    /**
     * @brief Ends every program revision this cache is the last holder of - the program half of the frame-end sweep.
     *
     * @details
     * - WHAT IT ENDS: a program whose last non-cache holder went (the `ShaderProgram` object was destroyed, or nobody
     *   describes it any more) and, with it, every pipeline compiled for that revision - the residue `review 6` left
     *   behind ("the old halves wait until the program or the layout disappears as well"; now the program's own
     *   disappearance is enough for its variants).
     * - THE LEASE, NOT A CENSUS (see `ProgramEntry`): one row's empty lease says this revision is nobody's, and every
     *   variant row for it goes with the same withdrawal - the key carries the identity, so the withdrawal reads
     *   nothing off the value that ended.
     * - WHERE AND WHY IT COSTS O(#resident entries): the frame's end, next to the other sweeps (`ContentCaches::endFrame`),
     *   and the working vector is reused so a steady frame allocates nothing. The grouped identity index (review 56)
     *   means each identity is seen once and `withdrawProgram` touches only that identity's variants and pipelines.
     *
     * @return How many entries and pipelines were withdrawn.
     */
    std::size_t sweepUnheldPrograms()
    {
        ended_programs.clear();
        // ONE IDENTITY, ONE ANSWER (review 56): the grouped index already deduplicates the variant rows, so a program
        // with several variants no longer pays a linear `find` per row and each ended identity is withdrawn once.
        for (const auto& [identity, variants] : program_variants) {
            for (const std::uint32_t variant : variants) {
                const auto entry = programs.find(ProgramKey{ identity, variant });
                if (entry != programs.end() && entry->second.source.expired()) {
                    ended_programs.push_back(identity);
                    break; // one expired variant ends the whole identity; withdrawProgram drops every variant of it
                }
            }
        }
        std::size_t withdrawn = 0;
        for (const vn::graphics::ContentRef& identity : ended_programs) {
            withdrawn += withdrawProgram(identity);
        }
        return withdrawn;
    }

    /**
     * @brief Destroys any shader modules @p entry holds (idempotent; the handles are cleared).
     *
     * @param entry The program row or candidate whose modules leave.
     */
    void destroyModules(ProgramEntry& entry) const noexcept
    {
        if (entry.vertex != VK_NULL_HANDLE) {
            table->vkDestroyShaderModule(device, entry.vertex, nullptr);
            entry.vertex = VK_NULL_HANDLE;
        }
        if (entry.fragment != VK_NULL_HANDLE) {
            table->vkDestroyShaderModule(device, entry.fragment, nullptr);
            entry.fragment = VK_NULL_HANDLE;
        }
    }

    /**
     * @brief Gets (or compiles) one program text under one VARIANT.
     *
     * @details
     * - THE TEXT IS ONE THING; WHAT IT MEANS IS THE VARIANT (see ProgramVariant). A cache that keyed only the text
     *   would answer the textured variant with the untextured compile - the exact silence the engine's
     *   `#pragma import_defines` line exists to prevent.
     *
     * @param description The program's text as a value (the entry only NAMES it, see `ProgramEntry`).
     * @param variant     The defines the text is compiled under.
     * @param why         Receives the first failure's reason.
     * @return The entry, or null when the program could not be compiled.
     */
    [[nodiscard]] ProgramEntry*
    ensureProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description, const vn::graphics::ProgramVariant& variant, vn::String& why)
    {
        const ProgramKey key{ description->ref(), variant.bits() };
        const auto       found = programs.find(key);
        if (found != programs.end()) {
            // THE KEY IS THE IDENTITY (`C8`): a row found under this ref is THIS text's row, whatever address the value
            // that built it lived at - there is nothing left to compare, because a generation-checked id never names a
            // later occupant of its slot. The row's lease is re-stated for the live value, so the frame-end sweep does
            // not end a row this frame just used when the host re-described one identity (a revision set back).
            found->second.source = description;
            return found->second.failed ? nullptr : &found->second;
        }

        ProgramEntry entry;
        entry.source = description;

        const std::vector<std::string> defines = variant.defines();
        bool                           has_vertex{ false };
        bool                           has_fragment{ false };
        for (const vn::graphics::ShaderStage& stage : description->stages()) {
            if (stage.type == vn::graphics::ShaderStageType::Compute) {
                // NO STAGE IS DROPPED SILENTLY: this backend stages no compute program, and an entry that quietly
                // ignored the stage would answer "compiled" for a program it cannot run - and the draw would be
                // reported later as a missing graphics stage, which is not what is wrong (review 19 Z16). One refusal,
                // with the real cause, cached like every other refusal (`failed`).
                entry.failed = true;
                why          = vn::String(u8"vk: this backend stages no compute program (the content path is graphics only)");
                break;
            }
            // ONE STAGE PER KIND (review 57): a graphics pipeline states one vertex and one fragment module. A second
            // stage of a kind used to overwrite the first module handle and leak it, and made the pipeline's stage
            // depend on the list's order; the program is refused by name instead, before the second module is built.
            if (stage.type == vn::graphics::ShaderStageType::Vertex) {
                if (has_vertex) {
                    entry.failed = true;
                    why          = vn::String(u8"vk: a program declares more than one vertex stage; a graphics pipeline states one vertex stage");
                    break;
                }
                has_vertex = true;
            }
            else {
                if (has_fragment) {
                    entry.failed = true;
                    why          = vn::String(u8"vk: a program declares more than one fragment stage; a graphics pipeline states one fragment stage");
                    break;
                }
                has_fragment = true;
            }
            SpirvModule spirv;
            if (!compileStage(stage, defines, spirv, why)) {
                entry.failed = true;
                break;
            }

            VkShaderModuleCreateInfo info{};
            info.sType            = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
            info.codeSize         = spirv.words.size() * sizeof(std::uint32_t);
            info.pCode            = spirv.words.data();
            VkShaderModule module = VK_NULL_HANDLE;
            if (table->vkCreateShaderModule(device, &info, nullptr, &module) != VK_SUCCESS) {
                entry.failed = true;
                why          = vn::String(u8"vk: vkCreateShaderModule refused the compiled stage");
                break;
            }
            if (stage.type == vn::graphics::ShaderStageType::Vertex) {
                entry.vertex                 = module;
                entry.vertex_entry           = stage.entryPoint.as_std_str();
                // WHAT THE STAGE READS, kept for the pipeline builder: a vertex input may declare fewer attributes than
                // the geometry carries, and the set that belongs in the pipeline is the one the stage declares.
                entry.vertex_locations       = std::move(spirv.input_locations);
                entry.vertex_locations_known = spirv.input_locations_known;
            }
            else {
                entry.fragment       = module;
                entry.fragment_entry = stage.entryPoint.as_std_str();
            }
        }

        if (entry.failed) {
            // A REFUSED COMPILE KEEPS NO MODULE: a stage that compiled before a later refusal would otherwise stay in
            // the remembered failed row until the frame-end sweep - an object held for content no frame can draw.
            destroyModules(entry);
        }
        if (entry.vertex_entry.empty()) {
            entry.vertex_entry = "main";
        }
        if (entry.fragment_entry.empty()) {
            entry.fragment_entry = "main";
        }

        const auto inserted = programs.emplace(key, std::move(entry));
        if (inserted.second) {
            program_variants[key.program].push_back(key.variant);
        }
        if (inserted.first->second.failed) {
            return nullptr;
        }
        ++program_builds_;
        return &inserted.first->second;
    }

    /**
     * @brief Gets (or builds) one graphics pipeline from a fully stated key and its shader/vertex-input data.
     *
     * @details
     * - THE PIPELINE IS BUILT FOR DYNAMIC RENDERING: `renderPass` is `VK_NULL_HANDLE` and `VkPipelineRenderingCreateInfo`
     *   states the attachment formats instead. Those formats are the key's COMPATIBILITY - the same value every target
     *   of that shape states - so the count, the colour formats and the depth/stencil format cannot disagree with the
     *   set a pass will actually attach (a render pass handle could only say "a set like mine").
     * - BOTH STAGES MUST HAVE A MODULE, and that is answered here (see the guard below): this is the only place a module
     *   reaches `vkCreateGraphicsPipelines`, so the requirement is stated once for every path instead of by each caller.
     *
     * @param key               The cache key (the portable identity plus the state this device bakes).
     * @param vertex            The compiled vertex module.
     * @param vertex_entry      The vertex stage's entry point.
     * @param fragment          The compiled fragment module.
     * @param fragment_entry    The fragment stage's entry point.
     * @param bindings          The vertex input bindings (empty for the full-screen triangle).
     * @param attributes        The vertex input attributes (empty for the full-screen triangle).
     * @param layout            The pipeline layout the program's descriptor sets agree with.
     * @param why               Receives the reason when the pipeline could not be built.
     * @param failure           Receives WHICH failure it was (see PipelineFailure); written on every failure.
     * @return The pipeline's share, or empty.
     */
    [[nodiscard]] std::shared_ptr<PipelineHandle> buildPipeline(const ContentPipelineKey&                             key,
                                                                VkShaderModule                                        vertex,
                                                                const std::string&                                    vertex_entry,
                                                                VkShaderModule                                        fragment,
                                                                const std::string&                                    fragment_entry,
                                                                const std::vector<VkVertexInputBindingDescription>&   bindings,
                                                                const std::vector<VkVertexInputAttributeDescription>& attributes,
                                                                VkPipelineLayout                                      layout,
                                                                vn::String&                                           why,
                                                                PipelineFailure&                                      failure)
    {
        // A GRAPHICS PIPELINE STATES BOTH STAGES, AND BOTH MUST HAVE A MODULE: Vulkan requires a vertex stage always and
        // a fragment stage unless rasterisation is discarded (this backend never discards it), and handing
        // VK_NULL_HANDLE to vkCreateGraphicsPipelines is an invalid-handle call, not a refusal. The SDK's verbs allow a
        // program with any stage list (`clearStages`, a fragment-only file), so the requirement is asked HERE - the one
        // place that states modules to the driver - instead of by each caller: it used to be two guards in two ensure
        // functions, with two sentences, and neither named the stage that was absent (review 19 Z16).
        if (vertex == VK_NULL_HANDLE || fragment == VK_NULL_HANDLE) {
            failure = PipelineFailure::StageMissing;
            why     = vertex == VK_NULL_HANDLE ? vn::String(u8"vk: the program declares no vertex stage, so there is no graphics pipeline to state")
                                               : vn::String(u8"vk: the program declares no fragment stage, so there is no graphics pipeline to state");
            return nullptr;
        }

        const auto found = pipelines.find(key);
        if (found != pipelines.end()) {
            return found->second;
        }
        if (const auto refused = refused_pipelines.find(key); refused != refused_pipelines.end()) {
            failure = refused->second.failure;
            why     = refused->second.why;
            return nullptr;
        }

        std::vector<VkVertexInputBindingDescription>   input_bindings   = bindings;
        std::vector<VkVertexInputAttributeDescription> input_attributes = attributes;

        // WHAT THE PIPELINE STATES. The resolved state selects the pipeline variant; values that are DYNAMIC state
        // (viewport, scissor, line width, depth-bias values) are set per draw and never recompile anything.
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertex;
        stages[0].pName  = vertex_entry.c_str();
        stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment;
        stages[1].pName  = fragment_entry.c_str();

        VkPipelineVertexInputStateCreateInfo vertex_input{};
        vertex_input.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertex_input.vertexBindingDescriptionCount   = static_cast<std::uint32_t>(input_bindings.size());
        vertex_input.pVertexBindingDescriptions      = input_bindings.empty() ? nullptr : input_bindings.data();
        vertex_input.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(input_attributes.size());
        vertex_input.pVertexAttributeDescriptions    = input_attributes.empty() ? nullptr : input_attributes.data();

        VkPipelineInputAssemblyStateCreateInfo assembly{};
        assembly.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        assembly.topology = StateMapping::topology(key.identity.topology);

        VkPipelineViewportStateCreateInfo viewport{};
        viewport.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewport.viewportCount = 1U;
        viewport.scissorCount  = 1U;

        // EVERY RASTER ITEM IS DYNAMIC (see the dynamic list below): the static fields carry a valid neutral value the
        // driver ignores. `depthBiasEnable` stays TRUE so `vkCmdSetDepthBias` is legal without re-enabling it per draw.
        VkPipelineRasterizationStateCreateInfo raster{};
        raster.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.polygonMode             = VK_POLYGON_MODE_FILL;
        raster.cullMode                = VK_CULL_MODE_NONE;
        raster.frontFace               = StateMapping::kFrontFace;
        raster.depthBiasEnable         = VK_TRUE;
        raster.depthBiasConstantFactor = 0.0F;
        raster.depthBiasSlopeFactor    = 0.0F;
        raster.lineWidth               = 1.0F;

        VkPipelineMultisampleStateCreateInfo multisample{};
        multisample.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        // THE SAMPLE COUNT COMES FROM THE TARGET'S SHAPE, not from this file: a pipeline's rasterisation sample count
        // must equal the sample count every attachment in the rendering instance uses, and `compatibility.samples` is
        // the shape half of the key - so the same value the rendering instance states reaches the pipeline. The key
        // compares it, which is why a single-sample and a multisampled target never share one compiled pipeline.
        multisample.rasterizationSamples = StateMapping::sampleCount(key.identity.compatibility.samples);

        // The depth items are dynamic too (see the dynamic list): the static state is neutral and ignored.
        VkPipelineDepthStencilStateCreateInfo depth{};
        depth.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depth.depthTestEnable  = VK_FALSE;
        depth.depthWriteEnable = VK_FALSE;
        depth.depthCompareOp   = VK_COMPARE_OP_ALWAYS;

        // THE ATTACHMENT COUNT IS THE COMPATIBILITY'S (see the note above): it is the blend state's array length (one
        // entry per attachment the pass declares) AND the rendering info's colour count, because a dynamic-rendering
        // pipeline is only valid for the set its format list describes. Blend enable and the factors remain DYNAMIC, so
        // every entry carries the same neutral value and the recorder issues the per-attachment commands.
        const std::vector<DeviceFormat>&   color_formats = key.identity.compatibility.device_color_formats;
        std::vector<VkPipelineColorBlendAttachmentState> blend_attachments(color_formats.size());
        for (VkPipelineColorBlendAttachmentState& attachment : blend_attachments) {
            attachment.blendEnable         = VK_FALSE;
            attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
            attachment.colorBlendOp        = VK_BLEND_OP_ADD;
            attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            attachment.alphaBlendOp        = VK_BLEND_OP_ADD;
            attachment.colorWriteMask      = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        }

        VkPipelineColorBlendStateCreateInfo blend{};
        blend.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        blend.attachmentCount = static_cast<std::uint32_t>(blend_attachments.size());
        // A DEPTH-ONLY PASS has no attachment to blend into; the array is no more valid than an empty one (the fragment's
        // writes are discarded, which is what a shadow pass states by writing no colour).
        blend.pAttachments    = blend_attachments.empty() ? nullptr : blend_attachments.data();

        // THE TWELVE DYNAMIC ITEMS, and the reason the key has no state: the four the recorder has always set
        // (viewport, scissor, line width, depth bias) plus cull, the front face and the depth items (all CORE in Vulkan
        // 1.3) plus polygon mode and blend enable/equation (`VK_EXT_extended_dynamic_state3`, the one extension this
        // floor requires). FRONT FACE IS HERE BECAUSE A DRAW'S PLACEMENT CAN MIRROR IT (DrawItem::reversesWinding): one
        // dynamic item serves every handedness, where a pipeline key would double the cache for one bit.
        const VkDynamicState             dynamic_states[12]{ VK_DYNAMIC_STATE_VIEWPORT,
                                                             VK_DYNAMIC_STATE_SCISSOR,
                                                             VK_DYNAMIC_STATE_LINE_WIDTH,
                                                             VK_DYNAMIC_STATE_DEPTH_BIAS,
                                                             VK_DYNAMIC_STATE_CULL_MODE,
                                                             VK_DYNAMIC_STATE_FRONT_FACE,
                                                             VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
                                                             VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
                                                             VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
                                                             VK_DYNAMIC_STATE_POLYGON_MODE_EXT,
                                                             VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT,
                                                             VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT };
        VkPipelineDynamicStateCreateInfo dynamic{};
        dynamic.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamic.dynamicStateCount = 12U;
        dynamic.pDynamicStates    = dynamic_states;

        VkGraphicsPipelineCreateInfo info{};
        info.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        info.stageCount          = 2U;
        info.pStages             = stages;
        info.pVertexInputState   = &vertex_input;
        info.pInputAssemblyState = &assembly;
        info.pViewportState      = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState   = &multisample;
        info.pDepthStencilState  = &depth;
        info.pColorBlendState    = &blend;
        info.pDynamicState       = &dynamic;
        info.layout              = layout;
        // DYNAMIC RENDERING: no render pass to be compatible with, and the attachment formats say what the pipeline was
        // built for (see the method note). `viewMask` stays 0 - no multiview.
        std::vector<VkFormat> color_attachment_formats;
        color_attachment_formats.reserve(color_formats.size());
        for (const DeviceFormat& format : color_formats) {
            color_attachment_formats.push_back(static_cast<VkFormat>(format.code));
        }
        const VkFormat                depth_format = static_cast<VkFormat>(key.identity.compatibility.device_depth_format.code);
        VkPipelineRenderingCreateInfo rendering{};
        rendering.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        rendering.colorAttachmentCount    = static_cast<std::uint32_t>(color_attachment_formats.size());
        rendering.pColorAttachmentFormats = color_attachment_formats.empty() ? nullptr : color_attachment_formats.data();
        rendering.depthAttachmentFormat   = depth_format;
        // A COMBINED DEPTH/STENCIL FORMAT STATES BOTH: the pipeline's stencil format is the same handle, which is what a
        // rendering instance attaching that image uses for its depth AND stencil aspect.
        rendering.stencilAttachmentFormat =
            depth_format != VK_FORMAT_UNDEFINED && (depthAspectMask(depth_format) & VK_IMAGE_ASPECT_STENCIL_BIT) != 0U ? depth_format : VK_FORMAT_UNDEFINED;
        info.renderPass = VK_NULL_HANDLE;
        info.pNext      = &rendering;

        // THE CACHE'S ONLY WITNESS (see setCreationFeedback): with feedback enabled the driver answers, per creation,
        // whether it served this pipeline out of the cache. The structure is chained when the device offers it; a
        // device without it builds exactly the same pipelines and reports no hit at all.
        VkPipelineCreationFeedback           overall_feedback{};
        VkPipelineCreationFeedbackCreateInfo feedback_info{};
        if (creation_feedback) {
            feedback_info.sType                              = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO;
            feedback_info.pPipelineCreationFeedback          = &overall_feedback;
            feedback_info.pipelineStageCreationFeedbackCount = 0U;
            // THE RENDERING INFO IS THE TAIL OF THE CHAIN either way: feedback first, then the attachment formats.
            feedback_info.pNext                              = &rendering;
            info.pNext                                       = &feedback_info;
        }

        VkPipeline pipeline = VK_NULL_HANDLE;
        if (table->vkCreateGraphicsPipelines(device, pipeline_cache, 1U, &info, nullptr, &pipeline) != VK_SUCCESS) {
            // THE SENTENCE IS THE PIPELINE'S, not the content path's: the full-screen path comes through here too, and it
            // used to forward "the content pipeline could not be built" for a screen pipeline.
            failure = PipelineFailure::DriverRefused;
            why     = vn::String(u8"vk: the graphics pipeline could not be built (see the loader's report)");
            const auto refused = refused_pipelines.emplace(key, PipelineRefusal{ failure, why });
            if (refused.second) {
                program_pipelines[key.identity.program].push_back(key);
            }
            return nullptr;
        }
        ++created_;
        if ((overall_feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT) != 0U) {
            ++cache_hits_;
        }
        auto handle      = std::make_shared<PipelineHandle>();
        handle->pipeline = pipeline;
        const auto inserted = pipelines.emplace(key, handle);
        if (inserted.second) {
            program_pipelines[key.identity.program].push_back(key);
        }
        return handle;
    }

    /**
     * @brief Gets (or builds) the pipeline of a CONTENT draw.
     *
     * @details
     * - The vertex layout is the geometry's channel list: one binding per channel, at the channel's location and with
     *   its component count - the same arrangement `ContentGeometry::ensureGeometry` uploaded.
     *
     * @param program           The compiled program (both stages required).
     * @param identity          The program's identity (see `ProgramKey`; the pipeline key's program half).
     * @param geometry          The geometry whose channels state the vertex layout.
     * @param variant           The variant the program was compiled under (see ProgramVariant).
     * @param instanced         Whether the command reads an instance stream (one more binding at 12-15).
     * @param compatibility     The target's pipeline compatibility (the key's shape half).
     * @param topology          The draw's effective topology (the SDK enum: the key carries it, the create-info maps it).
     * @param why               Receives the reason when the pipeline could not be built.
     * @param failure           Receives which failure it was (see PipelineFailure).
     * @return The pipeline's share, or empty.
     */
    [[nodiscard]] std::shared_ptr<PipelineHandle> ensureContentPipeline(const ProgramEntry&                                      program,
                                                                        const vn::graphics::ContentRef&                          identity,
                                                                        const vn::sptr<const vn::graphics::GeometryDescription>& geometry,
                                                                        const ProgramVariant&                                    variant,
                                                                        bool                                                     instanced,
                                                                        const RenderPassCompatibility&             compatibility,
                                                                        vn::graphics::Topology                                   topology,
                                                                        vn::String&                                              why,
                                                                        PipelineFailure&                                         failure)
    {
        ContentPipelineKey& key          = pipeline_key_scratch;
        key.identity.kind                = vn::graphics::DrawKind::Scene;
        key.identity.program             = identity;
        key.identity.variant             = variant.bits();
        key.identity.depth_sampleable    = false;
        key.identity.sampled_color_count = 0U;
        key.identity.sampled_depth_count = 0U;
        key.identity.topology            = topology;
        assignCompatibility(key.identity.compatibility, compatibility);
        key.identity.vertex_layout.attributes.clear();
        for (const vn::graphics::GeometryChannel& channel : geometry->channels()) {
            if (channel.channel.empty()) {
                continue;
            }
            key.identity.vertex_layout.attributes.push_back(VertexLayoutSlot{ channel.location, channel.channel.components });
        }
        const std::size_t geometry_channels = key.identity.vertex_layout.attributes.size();
        if (instanced) {
            // THE INSTANCE MATRIX IS FOUR vec4 COLUMNS at locations 12-15 (see ShaderAbi's InstanceModel), supplied by
            // ONE binding whose stride is the matrix - the same shape the engine's vertex stage declares under
            // `VN_INSTANCED`. Putting the entries in the key's slot list is what makes two layouts different keys.
            const std::uint32_t first = vn::graphics::attributeLocation(vn::graphics::VertexAttribute::InstanceModel);
            for (std::uint32_t column = 0; column < vn::graphics::kInstanceMatrixColumns; ++column) {
                key.identity.vertex_layout.attributes.push_back(VertexLayoutSlot{ first + column, 4U });
            }
        }
        // THE HIT PAYS NOTHING BUT THE LOOKUP: the key was rebuilt in the scratch's own vectors and the vertex input
        // arrays below are only needed by the creation path.
        if (const auto found = pipelines.find(key); found != pipelines.end()) {
            return found->second;
        }

        std::vector<VkVertexInputBindingDescription>   bindings;
        std::vector<VkVertexInputAttributeDescription> attributes;
        bindings.reserve(geometry_channels + 1U);
        attributes.reserve(key.identity.vertex_layout.attributes.size());
        for (std::size_t index = 0; index < geometry_channels; ++index) {
            // ONLY WHAT THE VERTEX STAGE READS. A geometry carries the channels its data has; a program reads the ones
            // it declares, and a pipeline that names the rest describes a vertex input nobody wrote (validation says
            // so: "attribute at location N not consumed by vertex shader") and makes a draw fetch what it never uses.
            // The binding NUMBER stays the geometry channel's index - that is the slot the draw binds the stream to -
            // so narrowing leaves the binding side alone (see ContentDraw's vkCmdBindVertexBuffers).
            const VertexLayoutSlot& slot = key.identity.vertex_layout.attributes[index];
            if (!program.vertexStageReads(slot.location)) {
                continue;
            }
            const std::uint32_t             binding    = static_cast<std::uint32_t>(index);
            const std::uint32_t             components = slot.components;
            VkVertexInputBindingDescription binding_description{};
            binding_description.binding   = binding;
            binding_description.stride    = components * static_cast<std::uint32_t>(sizeof(float));
            binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
            bindings.push_back(binding_description);

            VkVertexInputAttributeDescription attribute{};
            attribute.location = slot.location;
            attribute.binding  = binding;
            attribute.format   = vertexFormatOf(components);
            attribute.offset   = 0U;
            attributes.push_back(attribute);
        }
        // The instance stream is declared only when the stage reads it (a depth-only or unlit program may not); its
        // binding keeps the LAST slot because that is where the draw binds the matrix (see ContentDraw). Asking about
        // the FIRST column is enough: the four are one matrix input, so they are either all declared or none is.
        if (instanced && program.vertexStageReads(key.identity.vertex_layout.attributes[geometry_channels].location)) {
            VkVertexInputBindingDescription binding_description{};
            binding_description.binding   = static_cast<std::uint32_t>(geometry_channels);
            binding_description.stride    = vn::graphics::kInstanceMatrixColumns * 4U * static_cast<std::uint32_t>(sizeof(float));
            binding_description.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
            bindings.push_back(binding_description);
            for (std::uint32_t column = 0; column < vn::graphics::kInstanceMatrixColumns; ++column) {
                VkVertexInputAttributeDescription attribute{};
                attribute.location = key.identity.vertex_layout.attributes[geometry_channels + column].location;
                attribute.binding  = binding_description.binding;
                attribute.format   = vertexFormatOf(4U);
                attribute.offset   = column * 4U * static_cast<std::uint32_t>(sizeof(float));
                attributes.push_back(attribute);
            }
        }

        return buildPipeline(key,
                             program.vertex,
                             program.vertex_entry,
                             program.fragment,
                             program.fragment_entry,
                             bindings,
                             attributes,
                             content_pipeline_layout,
                             why,
                             failure);
    }

    /**
     * @brief Gets (or builds) the pipeline of a FULL-SCREEN draw: the engine's full-screen vertex stage + the draw's
     *        fragment stage, with no vertex input.
     *
     * @param fragment          The compiled FRAGMENT program (its description is the key's program half).
     * @param identity          The fragment program's identity (see `ProgramKey`).
     * @param vertex            The compiled full-screen vertex stage (see `fullscreenVertex`).
     * @param compatibility     The destination's pipeline compatibility.
     * @param why               Receives the reason when the pipeline could not be built.
     * @param failure           Receives which failure it was (see PipelineFailure).
     * @return The pipeline's share, or empty.
     */
    [[nodiscard]] std::shared_ptr<PipelineHandle> ensureFullscreenPipeline(const ProgramEntry&                          fragment,
                                                                           const vn::graphics::ContentRef&              identity,
                                                                           const ProgramEntry&                          vertex,
                                                                           const RenderPassCompatibility& compatibility,
                                                                           vn::String&                                  why,
                                                                           PipelineFailure&                             failure)
    {
        ContentPipelineKey& key          = pipeline_key_scratch;
        key.identity.kind                = vn::graphics::DrawKind::Fullscreen;
        key.identity.program             = identity;
        key.identity.variant             = 0U;
        key.identity.depth_sampleable    = false;
        key.identity.sampled_color_count = 0U;
        key.identity.sampled_depth_count = 0U;
        key.identity.topology            = vn::graphics::Topology::Triangles; // the canonical full-screen triangle
        assignCompatibility(key.identity.compatibility, compatibility);
        key.identity.vertex_layout.attributes.clear();
        if (const auto found = pipelines.find(key); found != pipelines.end()) {
            return found->second;
        }

        return buildPipeline(key,
                             vertex.vertex,
                             vertex.vertex_entry,
                             fragment.fragment,
                             fragment.fragment_entry,
                             {},
                             {},
                             fullscreen_pipeline_layout,
                             why,
                             failure);
    }

    /** @brief Destroys every compiled program (and its modules). */
    void destroyPrograms() noexcept
    {
        for (auto& [description, entry] : programs) {
            (void)description;
            destroyModules(entry);
        }
        programs.clear();
        program_variants.clear();
    }

    /** @brief Destroys every pipeline. */
    void destroyPipelines() noexcept
    {
        for (auto& [key, handle] : pipelines) {
            (void)key;
            if (handle != nullptr && handle->pipeline != VK_NULL_HANDLE) {
                table->vkDestroyPipeline(device, handle->pipeline, nullptr);
                handle->pipeline = VK_NULL_HANDLE;
            }
        }
        pipelines.clear();
        refused_pipelines.clear();
        program_pipelines.clear();
    }

    /**
     * @brief The compiled-content numbers, computed WITH the lock held (the caller owns it).
     *
     * @return The numbers (see Progress).
     */
    Progress progressLocked() const noexcept
    {
        Progress out;
        out.program_builds    = program_builds_;
        out.pipeline_builds   = created_;
        out.pipeline_releases = pipeline_releases_;
        out.pipelines_live    = static_cast<std::uint32_t>(pipelines.size());
        return out;
    }

    /**
     * @brief Destroys every Vulkan object and blanks the books (the body of the public destroy, called with the lock).
     *
     * @details
     * - ONE IMPLEMENTATION, TWO CALLERS: `create` needs the same teardown at its start and on every failed step, and it
     *   already holds the lock - calling the public verb there would deadlock a non-recursive mutex (see `ContentLock`).
     */
    void destroyAll() noexcept
    {
        // A TEARDOWN DESTROYS, IT DOES NOT PARK: the device has idled its queue before calling this, so nothing can
        // still name what is about to go - and a park here would outlive the queue that would have run it.
        park = {};
        if (device != VK_NULL_HANDLE && table != nullptr) {
            destroyPipelines();
            destroyPrograms();
            if (pipeline_cache != VK_NULL_HANDLE) {
                table->vkDestroyPipelineCache(device, pipeline_cache, nullptr);
                pipeline_cache = VK_NULL_HANDLE;
            }
            if (content_pipeline_layout != VK_NULL_HANDLE) {
                table->vkDestroyPipelineLayout(device, content_pipeline_layout, nullptr);
                content_pipeline_layout = VK_NULL_HANDLE;
            }
            if (fullscreen_pipeline_layout != VK_NULL_HANDLE) {
                table->vkDestroyPipelineLayout(device, fullscreen_pipeline_layout, nullptr);
                fullscreen_pipeline_layout = VK_NULL_HANDLE;
            }
            for (VkDescriptorSetLayout* layout : { &content_set_layout, &draw_set_layout, &fullscreen_set_layout }) {
                if (*layout != VK_NULL_HANDLE) {
                    table->vkDestroyDescriptorSetLayout(device, *layout, nullptr);
                    *layout = VK_NULL_HANDLE;
                }
            }
        }
        table              = nullptr;
        device             = VK_NULL_HANDLE;
        fullscreen_vertex  = nullptr;
        program_builds_    = 0;
        pipeline_releases_ = 0;
        created_           = 0;
        cache_hits_        = 0;
        creation_feedback  = false;
        preload_refused_   = false;
        preload_handed_    = false;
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
                             const std::span<const std::byte> pipeline_cache_data,
                             const ContentLock::Lock&         held)
{
    (void)held; // the type is the proof; an unheld lock cannot be built outside ContentLock (see `ContentLock`)
    impl->destroyAll();
    if (device == VK_NULL_HANDLE) {
        return false;
    }

    impl->table  = &table;
    impl->device = device;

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
    if (impl->table->vkCreateDescriptorSetLayout(impl->device, &layout_info, nullptr, &impl->content_set_layout) != VK_SUCCESS) {
        impl->destroyAll();
        return false;
    }

    // THE DRAW SET (set 1): the per-draw block at binding 0.
    VkDescriptorSetLayoutBinding draw_binding{};
    draw_binding.binding         = kDrawBinding;
    draw_binding.descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    draw_binding.descriptorCount = 1U;
    draw_binding.stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    layout_info.bindingCount     = 1U;
    layout_info.pBindings        = &draw_binding;
    if (impl->table->vkCreateDescriptorSetLayout(impl->device, &layout_info, nullptr, &impl->draw_set_layout) != VK_SUCCESS) {
        impl->destroyAll();
        return false;
    }

    // THE FULL-SCREEN SET (set 0 of a full-screen program): the source's colour attachments at 0..C-1 and its depth
    // picture at C (see ContentDraw::FullscreenSource), the lights at 6, and the SAME shadow pair the content set declares
    // at 7/8 - a full-screen pass whose fragment is the engine's forward shading states both, so the layout has to offer
    // them (see FrameScratch::buildFullscreenSet for what is bound there).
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
    if (impl->table->vkCreateDescriptorSetLayout(impl->device, &layout_info, nullptr, &impl->fullscreen_set_layout) != VK_SUCCESS) {
        impl->destroyAll();
        return false;
    }

    // THE CONTENT LAYOUT: set 0 + set 1, and the 128-byte camera push every built-in content stage reads.
    const VkDescriptorSetLayout content_sets[2]{ impl->content_set_layout, impl->draw_set_layout };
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
    if (impl->table->vkCreatePipelineLayout(impl->device, &pipeline_info, nullptr, &impl->content_pipeline_layout) != VK_SUCCESS) {
        impl->destroyAll();
        return false;
    }

    // THE FULL-SCREEN LAYOUT: set 0 only (a full-screen program reads no camera push).
    pipeline_info.setLayoutCount         = 1U;
    pipeline_info.pSetLayouts            = &impl->fullscreen_set_layout;
    pipeline_info.pushConstantRangeCount = 0U;
    pipeline_info.pPushConstantRanges    = nullptr;
    if (impl->table->vkCreatePipelineLayout(impl->device, &pipeline_info, nullptr, &impl->fullscreen_pipeline_layout) != VK_SUCCESS) {
        impl->destroyAll();
        return false;
    }

    // THE SESSION'S PIPELINE CACHE - the driver's own deduplication, and where a serialised blob would go (backlog
    // T44 persists it). A previous session's blob is handed over here; a driver that REFUSES it gets ONE retry
    // without it, because a stale file is a slower start, never a lost session.
    VkPipelineCacheCreateInfo cache_info{};
    cache_info.sType           = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    cache_info.initialDataSize = pipeline_cache_data.size();
    cache_info.pInitialData    = pipeline_cache_data.empty() ? nullptr : pipeline_cache_data.data();
    impl->preload_handed_      = cache_info.pInitialData != nullptr;
    if (impl->table->vkCreatePipelineCache(impl->device, &cache_info, nullptr, &impl->pipeline_cache) != VK_SUCCESS) {
        impl->pipeline_cache = VK_NULL_HANDLE;
        if (cache_info.pInitialData != nullptr) {
            impl->preload_refused_ = true;
            VkPipelineCacheCreateInfo cold{};
            cold.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
            if (impl->table->vkCreatePipelineCache(impl->device, &cold, nullptr, &impl->pipeline_cache) != VK_SUCCESS) {
                impl->pipeline_cache = VK_NULL_HANDLE;
            }
        }
    }
    if (impl->pipeline_cache == VK_NULL_HANDLE) {
        // NO CACHE, NO SESSION: `create` promises the layouts, the cache and the full-screen vertex stage, so a session
        // whose cache could not be created is refused rather than silently building without one.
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
    return impl->device != VK_NULL_HANDLE && impl->table != nullptr;
}

const VolkDeviceTable& ContentPrograms::table() const noexcept
{
    return impl->table != nullptr ? *impl->table : impl->empty_table;
}

void ContentPrograms::setRetirement(ContentParkFn park, const ContentLock::Lock& held)
{
    (void)held;
    impl->park = std::move(park);
}

const vn::sptr<const vn::graphics::ShaderProgramDescription>& ContentPrograms::fullscreenVertex() const noexcept
{
    return impl->fullscreen_vertex;
}

void ContentPrograms::setCreationFeedback(const bool on, const ContentLock::Lock& held) noexcept
{
    (void)held;
    impl->creation_feedback = on;
}

VkDescriptorSetLayout ContentPrograms::contentSetLayout() const noexcept
{
    return impl->content_set_layout;
}

VkDescriptorSetLayout ContentPrograms::drawSetLayout() const noexcept
{
    return impl->draw_set_layout;
}

VkDescriptorSetLayout ContentPrograms::fullscreenSetLayout() const noexcept
{
    return impl->fullscreen_set_layout;
}

VkPipelineLayout ContentPrograms::contentPipelineLayout() const noexcept
{
    return impl->content_pipeline_layout;
}

VkPipelineLayout ContentPrograms::fullscreenPipelineLayout() const noexcept
{
    return impl->fullscreen_pipeline_layout;
}

ContentPrograms::ProgramEntry* ContentPrograms::ensureProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description,
                                                              const vn::graphics::ProgramVariant&                           variant,
                                                              vn::String&                                                   why,
                                                              const ContentLock::Lock&                                      held)
{
    (void)held;
    return impl->ensureProgram(description, variant, why);
}

std::shared_ptr<ContentPrograms::PipelineHandle> ContentPrograms::ensureContentPipeline(const ProgramEntry&                                      program,
                                                                                        const vn::graphics::ContentRef&                          identity,
                                                                                        const vn::sptr<const vn::graphics::GeometryDescription>& geometry,
                                                                                        const vn::graphics::ProgramVariant&                      variant,
                                                                                        const bool                                               instanced,
                                                                                        const RenderPassCompatibility&             compatibility,
                                                                                        const vn::graphics::Topology                             topology,
                                                                                        vn::String&                                              why,
                                                                                        PipelineFailure&                                         failure,
                                                                                        const ContentLock::Lock&                                 held)
{
    (void)held;
    return impl->ensureContentPipeline(program, identity, geometry, variant, instanced, compatibility, topology, why, failure);
}

std::shared_ptr<ContentPrograms::PipelineHandle> ContentPrograms::ensureFullscreenPipeline(const ProgramEntry&                          fragment,
                                                                                           const vn::graphics::ContentRef&              identity,
                                                                                           const ProgramEntry&                          vertex,
                                                                                           const RenderPassCompatibility& compatibility,
                                                                                           vn::String&                                  why,
                                                                                           PipelineFailure&                             failure,
                                                                                           const ContentLock::Lock&                     held)
{
    (void)held;
    return impl->ensureFullscreenPipeline(fragment, identity, vertex, compatibility, why, failure);
}

std::size_t ContentPrograms::releaseProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description, const ContentLock::Lock& held)
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr || description == nullptr) {
        return 0;
    }
    // THE ONE WITHDRAWAL BODY IS THE CACHE'S (see Impl::withdrawProgram): this verb and the frame-end sweep that ends a
    // revision nobody holds any more must not answer "when does a program leave" twice. The host's description is LIVE
    // here (the caller just read it off the object), so its identity is read here and travels to the withdrawal.
    return impl->withdrawProgram(description->ref());
}

std::size_t ContentPrograms::sweepUnheldPrograms(const ContentLock::Lock& held)
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return 0;
    }
    return impl->sweepUnheldPrograms();
}

std::vector<std::byte> ContentPrograms::pipelineCacheBytes(const ContentLock::Lock& held) const
{
    (void)held;
    std::vector<std::byte> bytes;
    if (impl->pipeline_cache == VK_NULL_HANDLE || impl->table == nullptr || impl->device == VK_NULL_HANDLE) {
        return bytes;
    }

    // TWO CALLS, the standard Vulkan shape: the first answers the size, the second the bytes. A cache that reports no
    // size has nothing to persist, which is not a failure (a session that built no pipeline).
    std::size_t size = 0U;
    if (impl->table->vkGetPipelineCacheData(impl->device, impl->pipeline_cache, &size, nullptr) != VK_SUCCESS || size == 0U) {
        return bytes;
    }
    bytes.resize(size);
    if (impl->table->vkGetPipelineCacheData(impl->device, impl->pipeline_cache, &size, bytes.data()) != VK_SUCCESS) {
        bytes.clear();
        return bytes;
    }
    bytes.resize(size); // the driver may answer fewer bytes than the first call promised
    return bytes;
}

ContentPrograms::Progress ContentPrograms::progress(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->progressLocked();
}

std::uint64_t ContentPrograms::pipelinesCreated(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->created_;
}

std::uint64_t ContentPrograms::pipelineCacheHits(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->cache_hits_;
}

bool ContentPrograms::pipelineCachePreloadRefused(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->preload_refused_;
}

bool ContentPrograms::pipelineCachePreloadHanded(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->preload_handed_;
}

VN_BACKEND_VK_NS_END
