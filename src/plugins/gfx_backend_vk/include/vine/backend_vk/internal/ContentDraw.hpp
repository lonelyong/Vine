#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/ContentRefusal.hpp>
#include <vine/backend_vk/internal/DynamicStateContract.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>
#include <vine/backend_vk/internal/ResourceTokens.hpp>
#include <vine/backend_vk/internal/StateMapping.hpp>
#include <vine/graphics/DrawAbi.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/LightAbi.hpp>
#include <vine/graphics/MaterialAbi.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/ShaderAbi.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/math/Matrix4x4.hpp>

VN_BACKEND_VK_NS_BEGIN

class ContentCaches;
class FrameScratch;
struct TargetObjects;

/**
 * @brief The content path's RECORDER: the draw packets of one pass become indexed Vulkan draws, using what the
 *        device's caches built and the driver's own frame scratch.
 *
 * @details
 * - TWO OWNERS, ONE JOB EACH (see `.ai/design/graphics-sessions.md` §3.1.3): `ContentCaches` (the device's) answers
 *   WHAT a command draws with - compiled programs, uploaded streams, pipelines - and `FrameScratch` (the driver's)
 *   answers WHERE this frame's constants and descriptor sets live. This type owns neither; it is the value that turns
 *   one `DrawPacket` into commands, which is why a second driver needs a second scratch and NOT a second cache.
 * - IT HOLDS a borrowed reference to the device's caches for their IMMUTABLE projections only (`table()`, the pipeline
 *   layouts, the line-width limit): what a draw packet draws with arrives as the frame head's resolved values
 *   (`FrameHead::DrawPlan`), so the recording path takes no cache lock and names no cache entry.
 * - WHAT IT DOES NOT DO. It does not compile, upload or build pipelines: the frame head resolves every command (and
 *   `prepareFrame` runs the SAME resolution), so a frame cannot ask for something the preparation would not have built
 *   (`R23`) - and the recorder cannot change what the caches hold.
 * - THE CONTENT ABI IS THE ENGINE'S, NOT THIS BACKEND'S: set 0 is the content set - material at binding 0, the
 *   five texture slots at 1-5, the light block at 6, the shadow pair at 7/8 - and set 1 binding 0 is the draw block.
 *   The camera matrices are the 128-byte push range (`projection`, `modelView`), exactly the L2 realization
 *   `vine_params.glsl` describes. A full-screen draw uses the OTHER ABI: the source target's attachments at set 0
 *   bindings 0..N-1.
 * - THE SHADOW ABI IS PART OF THAT SET: binding 7 is the map and binding 8 is `VineShadowBlock`, because the
 *   engine's forward text declares both unconditionally. A pass that samples no map binds the 1x1 stand-in and zeroes
 *   the block (`params.x = 0` is the switch the one text takes its unshadowed path with), so a shadow is an
 *   ADDITIONAL fact about a pass rather than a second pipeline.
 * - WHAT IS REPORTED, NOT DRAWN. A draw with no camera issues nothing (see `DrawPacket::camera`), one with no
 *   program is skipped and reported, and a full-screen draw with no source target is skipped and reported. Every skip
 *   leaves the rest of the pass drawn, and the FIRST reason travels in a `ContentRefusal` so the device's report
 *   carries the code of the cause rather than a sentence about a symptom.
 *
 * @note The name says what it records, and it is deliberately the CONTENT half: the clear-only pass stays in the
 *       device, because a pass' scope is the device's, not this object's.
 *
 * @warning Not thread-safe: one frame at a time, from the thread that drives its scratch (the SDK's per-driver
 *          contract). Two drivers are concurrent because each owns its own recorder and scratch.
 */
class VN_BACKEND_VK_API ContentDraw final {
  public:
    /**
     * @brief One full-screen draw packet's source: the views a fragment stage samples, in attachment order.
     *
     * @details
     * - VIEWS ONLY. The source's IMAGES are not here because a recorder never moves them: the transitions a sampled
     *   picture needs are recorded in pass order, against the per-image records the source target owns (`G1`: one fact
     *   one owner, and the source is the owner). An empty span is a source this device never built, which makes the
     *   call report and skip instead of binding nothing. A source with more than `kFullscreenSamplerBindings` colours
     *   is refused (`vk.content.screen_source_too_wide`) rather than silently sampled with its extra attachments
     *   dropped.
     * - ONE CONTIGUOUS SPAN because the set binds 0..N-1 as one call (`vkUpdateDescriptorSets` over the same array),
     *   which is also why `PassRole` keeps its views in their own span.
     * - THE DEPTH PICTURE FOLLOWS THE COLOURS (`graphics-rendering.md` F14, `kFullscreenSamplerBindings`): a produced
     *   target's picture set is every colour attachment AND its sampleable depth, so the depth occupies binding
     *   `views.size()` - the value is null when the source has no depth picture, or when the ABI has no slot left for
     *   one (a source with `kFullscreenSamplerBindings` colours fills every binding itself).
     * - THE PASS' IMPORTED TEXTURES ARE NOT HERE: they are the frame head's answer (`FrameHead::DrawPlan::imports`),
     *   resolved by `ContentPlanner::resolveImports`, and the recorder places them after this picture set, in declaration
     *   order - the party that knows the picture set is the one that decides where they start (F14).
     */
    struct FullscreenSource {
        /// The source's colour attachment views, bound at set 0 bindings 0..N-1.
        std::span<const VkImageView> views{};
        /// Generation tokens parallel to @ref views (see ResourceTokens); empty binds zero tokens only for legacy callers.
        std::span<const ResourceToken> view_tokens{};
        /// The source's sampleable depth picture (`TargetObjects::depthPictureView`), bound at binding `views.size()`.
        VkImageView   depth_view{ VK_NULL_HANDLE };
        /// Generation token of @ref depth_view.
        ResourceToken depth_token{};

        /**
         * @brief Takes the exact picture set a target contributes to the full-screen ABI.
         *
         * @details
         * - ONE RULE FOR THE HEAD AND THE RECORDER: the target's colour views stay in order, and its depth picture is
         *   included only when the host declared the depth readable AND the colour attachments leave a binding for it
         *   (`kFullscreenSamplerBindings`). The head uses @ref samplerBindingCount to bound the imports it uploads, so
         *   the picture set cannot be counted two ways.
         *
         * @param target The built source record (borrowed; its views stay alive with the target).
         * @return The source's views and sampleable depth picture, if any.
         */
        static FullscreenSource fromTarget(const TargetObjects& target) noexcept;

        /**
         * @brief Gets how many full-screen sampler bindings this picture set occupies.
         *
         * @details
         * - The colour views fill bindings `0..views.size() - 1`, and the depth picture takes binding `views.size()`
         *   only while a slot remains in `kFullscreenSamplerBindings`. The frame head uses this count to size the
         *   imports it uploads and the recorder uses it to place them, so the rule lives here once instead of being
         *   recomputed by both callers.
         *
         * @return The occupied binding count; equal to `views.size()` when the colour views alone fill the span or no
         *         depth picture is present.
         */
        std::uint32_t samplerBindingCount() const noexcept
        {
            const auto colors = static_cast<std::uint32_t>(views.size());
            if (colors >= detail::kFullscreenSamplerBindings) {
                return colors;
            }
            return colors + (depth_view != VK_NULL_HANDLE ? 1U : 0U);
        }

        /**
         * @brief Answers whether this source names at least one sampleable picture (colour or readable depth).
         *
         * @details
         * - THE FRAME HEAD AND THE RECORDER READ THIS SAME PREDICATE: a source with neither a colour attachment nor a
         *   readable depth picture is refused with `screen_no_source`, so neither party plans, uploads or binds for it.
         *
         * @return true when @ref views is non-empty or @ref depth_view is a real view.
         */
        bool hasPicture() const noexcept
        {
            return !views.empty() || depth_view != VK_NULL_HANDLE;
        }

        /**
         * @brief Answers whether this source's picture set fits the full-screen ABI's sampler bindings.
         *
         * @details
         * - THE SAME OCCUPANCY COUNT BOUNDS BOTH THE HEAD'S WORK AND THE RECORDER'S ACCEPTANCE: a source wider than
         *   `kFullscreenSamplerBindings` is refused with `screen_source_too_wide` before either party uploads imports
         *   or resolves stand-ins.
         *
         * @return true when @ref samplerBindingCount is at most `kFullscreenSamplerBindings`.
         */
        bool fitsAbi() const noexcept
        {
            return samplerBindingCount() <= detail::kFullscreenSamplerBindings;
        }
    };

    /**
     * @brief How many lights a draw announced and how many of them the light block represents (see record's `lights`).
     *
     * @details
     * - THE REPORT'S TWO NUMBERS, COUNTED WHERE THE PACKING HAPPENS (`G4`): `LightAbi.hpp` promises that a draw
     *   announcing more typed lights than `kMaxLights` has the extra ones reported once per episode, so the party that
     *   packs the block - this recorder - is the one that can say how many were left out. The device adds the
     *   sentence and the episode; this value is what it needs to do that.
     * - BOTH HALVES COUNT TYPED LIGHTS ONLY: an enabled ambient light fills the ambient field rather than a slot, so
     *   it is in neither number - "10 announced, 8 represented" means eight of ten TYPED lights light nothing.
     * - A light the packer gives no slot for its own reason (a positional light nobody placed) is in `announced` and
     *   not in `represented`, exactly like one the block had no room for: both are lights the picture does not have.
     */
    struct LightCounts {
        std::size_t announced{ 0 };   ///< Enabled, non-ambient lights the draw announced.
        std::size_t represented{ 0 }; ///< Of those, how many the block carries (`packLightBlock`'s count minus the ambient).

        /** @brief Answers whether the block leaves an announced light out. */
        bool dropsAny() const noexcept
        {
            return represented < announced;
        }
    };

    /**
     * @brief WHAT ONE PASS RECORDS WITH: its command buffer, its rectangle, the frame's head and the shadow it resolved.
     *
     * @details
     * - ONE VALUE FOR THE PASS-VARYING FACTS (`G1` / `G4`). Every call of a pass shares the command buffer, the pass'
     *   rectangle and the frame head, and every call of the pass samples the same map - so those are stated once per
     *   pass instead of in every draw call's argument list (which used to be nine arguments, four of them the same
     *   value for the whole pass).
     * - THE RECTANGLE IS A PASS FACT AND IS COMPUTED ONCE (`T54`): the viewport is the pass' own rectangle or the whole
     *   target, its depth band comes from `DepthRange` under reverse-Z, and the scissor is the same rectangle. The
     *   recorder states them only when they differ from what the command buffer already holds (see RecordedState).
     * - IT IS A VALUE, NOT AN OWNER: the head and the command buffer are borrowed for the pass; `forPass` copies what
     *   it needs and writes nothing.
     */
    struct DrawScope {
        VkCommandBuffer  commands{ VK_NULL_HANDLE }; ///< The command buffer being recorded (inside the rendering instance).
        const FrameHead* head{ nullptr };            ///< The frame's head (stand-in and shadow sampler).
        ShadowSource     shadow{};                   ///< The map this pass samples, or an empty one.
        VkViewport       viewport{};                 ///< The pass' rectangle, translated for Vulkan.
        VkRect2D         scissor{};                  ///< The same rectangle, as a scissor.

        /**
         * @brief Builds the scope of one pass: the rectangle from @p pass (or the whole of @p extent) and the rest as given.
         *
         * @param commands The command buffer the pass is being recorded into.
         * @param extent   The attachment set's extent (the whole-rectangle fallback).
         * @param head     The frame's head (borrowed for the pass).
         * @param shadow   The shadow map the pass resolved (see ShadowSource), or an empty one.
         * @param pass     The pass being recorded (its viewport and depth band are read).
         * @return The scope, with the viewport and the scissor already resolved.
         */
        static DrawScope forPass(VkCommandBuffer               commands,
                                 VkExtent2D                    extent,
                                 const FrameHead&              head,
                                 ShadowSource                  shadow,
                                 const vn::graphics::PassDraw& pass) noexcept;
    };

  public:
    /**
     * @brief Builds a recorder over the device's caches and one frame driver's scratch.
     *
     * @param caches  The device's cache half (borrowed; outlives this recorder). Only its immutable projections are
     *                read (see the class note).
     * @param scratch The driver's frame scratch (borrowed; outlives this recorder).
     */
    ContentDraw(ContentCaches& caches, FrameScratch& scratch) noexcept;

    ContentDraw(const ContentDraw&)            = delete;
    ContentDraw& operator=(const ContentDraw&) = delete;

  public:
    /**
     * @brief Opens one recording run: forgets what the last frame left in its command buffer and material state.
     *
     * @details
     * - DYNAMIC STATE IS COMMAND BUFFER STATE, and every frame begins a NEW command buffer (see `FrameDriver`),
     *   so what the last frame set is not a fact about this one. This call is where that boundary is stated, and it is
     *   why the recorder can skip a state command that has not changed.
     * - @p material_count is the frame head's resolved material-entry count (`FrameHead::materials().size()`): the
     *   recorder's per-frame material state is a parallel vector, so a draw reaches its material's ring slice and
     *   cached content set by the plan's entry index with no per-draw material hash lookup.
     *
     * @param material_count Material entries the frame head resolved for this frame.
     */
    void beginFrame(std::size_t material_count);

    /**
     * @brief Gets how many `vkCmdSet*` commands this recorder issued over its lifetime.
     *
     * @details
     * - THE WITNESS FOR "A STATE CHANGE IS ONE COMMAND, A REPEATED STATE IS NONE": the number grows with distinct state
     *   changes, not with the draws that share one - which is what makes `T54`'s "state is a command" a cost model
     *   rather than a comment. `Device::recordingNumbers` publishes it.
     *
     * @return The cumulative count (0 before the first draw).
     */
    std::uint64_t stateCommands() const noexcept;

    /**
     * @brief Gets how many material blocks this recorder packed over its lifetime.
     *
     * @details
     * - THE WITNESS FOR MATERIAL-SLICE SHARING: one material reused by N draws of a frame packs ONCE, so this number
     *   grows with distinct frame-resolved material entries per frame, not with draws. `Device::recordingNumbers`
     *   publishes it beside `state_commands`.
     *
     * @return The cumulative count (0 before the first draw).
     */
    std::uint64_t materialPacks() const noexcept;

    /**
     * @brief Gets how many content descriptor sets this recorder reused from its per-frame material state.
     *
     * @details
     * - THE WITNESS FOR DESCRIPTOR-SET REUSE: a draw whose material entry already looked up a content set for the
     *   same shadow pair uses that handle without building the five-slot descriptor key or asking
     *   `DescriptorSetCache` again; this number grows with those reused draws. `Device::recordingNumbers` publishes
     *   it beside `material_packs`.
     *
     * @return The cumulative count (0 before the first reused draw).
     */
    std::uint64_t contentSetReuses() const noexcept;

    /** @brief Gets how many batch recipes this recorder issued at least one indirect run for. */
    std::uint64_t batchCount() const noexcept;
    /** @brief Gets how many indirect batch runs this recorder issued. */
    std::uint64_t batchRuns() const noexcept;
    /** @brief Gets how many indirect draw calls (`vkCmdDraw*Indirect`) this recorder issued. */
    std::uint64_t indirectDraws() const noexcept;
    /** @brief Gets how many batch records this recorder issued through indirect runs. */
    std::uint64_t batchRecords() const noexcept;
    /** @brief Gets how many legacy fallback commands this recorder issued from batch packets. */
    std::uint64_t fallbackDraws() const noexcept;

    /**
     * @brief Gets how many `vkCmdBindVertexBuffers` / `vkCmdBindIndexBuffer` commands this recorder issued.
     *
     * @details
     * - THE SHADOWED-BINDING WITNESS (see @ref RecordedState): a command buffer keeps its vertex and index bindings
     *   across draws and pipelines, so a draw that reads the same streams as the one before it pays no second bind.
     *   `Device::recordingNumbers` publishes the count beside `stateCommands`.
     *
     * @return The cumulative count (0 before the first draw).
     */
    std::uint64_t bufferBinds() const noexcept;

    /**
     * @brief Gets how many `vkCmdBindDescriptorSets` commands this recorder issued.
     *
     * @details
     * - THE SHADOWED-BINDING WITNESS for descriptor sets: batch runs that share a recipe/packet/chunk bind the same
     *   sets and dynamic offsets, so the command buffer holds them across runs and only a real change issues a call.
     *
     * @return The cumulative count (0 before the first descriptor bind).
     */
    std::uint64_t descriptorBinds() const noexcept;

    /**
     * @brief Records one CONTENT draw description's commands into @p commands.
     *
     * @details
     * - Must run INSIDE the rendering instance that names the target, because it records drawing commands. Everything
     *   it draws with arrives as the frame head's plans: this call creates nothing, uploads nothing and takes no lock.
     * - The viewport is the pass' rectangle, or the whole of the target when the pass states none.
     * - The STATE was resolved per command (`resolveRenderState`) when the plan was made, and EVERY item of it is a
     *   command here: cull/front face, polygon mode, depth test/write/compare (reverse-Z), blend enable and factors,
     *   line width, depth bias values and the viewport. No item selects a pipeline any more, so a state change
     *   compiles nothing (`T54`); the topology does select it, and the point size travels in the draw block. A
     *   multi-attachment target never blends (its attachments hold data, not a surface - see BlendState).
     * - Each command's material values are packed into the material block; the resolved slots bind their uploaded
     *   views, and an absent one binds the 1x1 white stand-in with its slot bit clear. The draw's announced lights are
     *   packed into the light block in view space (see LightBlock.hpp).
     * - THE SHADOW MAP, when @p shadow names one: its depth view is bound at the content set's shadow binding and the
     *   `VineShadowBlock` is packed per call from the map's own statement (see ShadowSource) - the block's switch is
     *   on only when the map's light is one this call announced AND still casts, so a map nobody can name shades
     *   nothing rather than scaling a light it does not belong to.
     * - THE CONSTANTS GO INTO THE DRIVER'S RING (see FrameScratch): a material slice (material block) is written once
     *   per resolved `FrameHead::Material` entry per frame, a packet slice (lights + shadow) once per packet, and a
     *   draw slice (draw block) per call, all bound as dynamic offsets; a full ring skips the draw and grows before
     *   the next frame rather than growing in place.
     * - THE CONTENT DESCRIPTOR SET IS CACHED PER MATERIAL ENTRY FOR THE PASS' SHADOW PAIR: the set depends only on
     *   the material entry's slots and the shadow view/sampler, so repeated draws of one material build the
     *   five-slot key and ask the set cache once; the cached handle is reused for the rest of that pass (and until
     *   the pass' shadow pair changes).
     *
     * @param scope   The pass' recording scope (see DrawScope): command buffer, rectangle, head and shadow.
     * @param draw    The draw to record (borrowed for the call).
     * @param plans   One resolved plan per command of @p draw, from the frame head (same order).
     * @param refusal Receives the first reason a command was skipped (cleared on entry; empty when every
     *                command was recorded), or null.
     * @param lights  Receives how many lights the draw announced and how many the block represents (cleared on entry;
     *                see LightCounts), or null. A light left out is NOT a refusal: the draw is recorded without it, and
     *                the device reports the difference once per episode (`LightAbi.hpp`'s `kMaxLights` note).
     */
    void record(const DrawScope&                         scope,
                const vn::graphics::DrawPacket&          draw,
                std::span<const FrameHead::DrawPlan>      plans,
                ContentRefusal*                           refusal = nullptr,
                LightCounts*                              lights = nullptr);

    /**
     * @brief Records a BATCH content packet in derived order, interleaving its batch-ABI runs and its legacy
     *        fallback commands.
     *
     * @details
     * - ONE PACKET, ONE SETUP: the packet's lights/shadow slice and camera fold are resolved once even when the
     *   packet mixes a built-in recipe (batch ABI) with a host program recipe (legacy fallback), and the plans are
     *   walked in their derived batch order so fallback commands keep their place relative to indirect runs.
     * - A recipe whose program does not declare the batch record binding is recorded through the legacy content
     *   recorder with synthesized commands, preserving the picture and the legacy ABI for host programs.
     *
     * @param scope            The pass' recording scope.
     * @param draw             The batch draw packet (view camera and packet blocks).
     * @param batch_plans      Resolved batch recipes in derived order.
     * @param runs             Consecutive batch-ABI runs, in derived order.
     * @param fallback_commands Synthesized legacy commands for non-batch recipes.
     * @param fallback_plans   Legacy plans paired by index with @p fallback_commands.
     * @param batch_buffer     The frame device buffer holding records and indirect commands.
     * @param batch_set        Dynamic-offset set 1 bound to one batch record chunk (offset from the run).
     * @param refusal          Receives the first refusal, or null.
     * @param lights           Receives light counts, or null.
     */
    void recordBatchPacket(const DrawScope&                              scope,
                           const vn::graphics::DrawPacket&               draw,
                           std::span<const FrameHead::BatchPlan>         batch_plans,
                           std::span<const FrameHead::BatchRun>          runs,
                           std::span<const vn::graphics::DrawItem>       fallback_commands,
                           std::span<const FrameHead::DrawPlan>          fallback_plans,
                           VkBuffer                                      batch_buffer,
                           VkDescriptorSet                               batch_set,
                           ContentRefusal*                               refusal = nullptr,
                           LightCounts*                                  lights  = nullptr);

    /**
     * @brief Records one SCREEN draw description: a full-screen triangle sampling @p source.
     *
     * @details
     * - The vertex stage is the engine's `BuiltinShaders::fullscreenVertexProgram()`; the fragment stage is the draw's
     *   own program description, compiled against the full-screen ABI (`vn_uv` at location 0). The source's colour
     *   attachments are bound at set 0 bindings 0..N-1 with the stand-in sampler, and the draw's lights at binding 6
     *   (the full-screen deferred program reads them there).
     * - SET 0 ALSO OFFERS THE ENGINE'S SHADOW PAIR (binding 7 the map, 8 `VineShadowBlock`), because the engine's
     *   shadowed deferred-lighting program declares both unconditionally. When the pass resolved a readable map (see
     *   ShadowSource) the REAL map and a block packed for this call are bound - a full-screen pass that shades is exactly
     *   where the sun's shadow has to arrive; with no map the white stand-in and the zeroed block are bound, which is
     *   the engine's own "no shadow reaches this pass".
     * - The pass' state becomes commands exactly as a content draw's does (reverse-Z, culling, blend - all dynamic);
     *   a full-screen draw writes its rectangle, and a multi-attachment target never blends (the content rule).
     * - The source's images must already be in `SHADER_READ_ONLY_OPTIMAL`: the device records that transition before
     *   the destination's rendering instance begins, where an image barrier is unambiguously allowed.
     *
     * @param scope   The pass' recording scope (see DrawScope): command buffer, rectangle, head and shadow.
     * @param draw    The full-screen draw (its fragment program and camera are read; borrowed).
     * @param plan    The resolved program and state, from the frame head.
     * @param source  The source target's views (see FullscreenSource): its colour attachments in order, then its depth
     *                picture.
     * @param refusal Receives the reason when the draw was skipped (cleared on entry), or null.
     * @param lights  Receives how many lights the draw announced and how many the block represents (cleared on entry;
     *                see LightCounts), or null - the same report the content path makes, because a full-screen
     *                program reads the same light block.
     */
    void recordFullscreen(const DrawScope&                scope,
                          const vn::graphics::DrawPacket& draw,
                          const FrameHead::DrawPlan&      plan,
                          FullscreenSource                source,
                          ContentRefusal*                 refusal = nullptr,
                          LightCounts*                    lights  = nullptr);

  private:
    /**
     * @brief THE PER-CALL FACTS BOTH RECORD VERBS SHARE: the scope's command buffer, head, rectangle and shadow, the
     *        sampled layout, the shadow view/sampler fallback, and the packed light and shadow blocks.
     *
     * @details
     * - ONE PROLOGUE FOR TWO PATHS (`G1` / `G6`): a content draw and a full-screen draw resolve the same
     *   shadow fallback, pack the same light block and build the same shadow block from the same packet facts; keeping
     *   that in one helper is what stops the two paths from drifting on the shadow ABI or the sampled layout.
     */
    struct CallSetup {
        VkCommandBuffer commands{ VK_NULL_HANDLE };
        const FrameHead* head{ nullptr };
        ShadowSource shadow{};
        VkViewport viewport{};
        VkRect2D scissor{};
        VkImageLayout sampled_layout{};
        VkImageView shadow_view{ VK_NULL_HANDLE };
        VkSampler shadow_sampler{ VK_NULL_HANDLE };
        ResourceToken shadow_view_token{};
        ResourceToken shadow_sampler_token{};
        vn::graphics::VineLightsBlock lights_block{};
        vn::graphics::VineShadowBlock shadow_block{};
        LightCounts packed_lights{};
    };

    /**
     * @brief Resolves the per-call facts both record verbs share (see @ref CallSetup).
     *
     * @param scope The pass' recording scope (already validated by the caller).
     * @param draw  The draw packet being recorded.
     * @return The shared call facts.
     */
    CallSetup setupCall(const DrawScope& scope, const vn::graphics::DrawPacket& draw) const noexcept;

    /**
     * @brief WHAT THE LAST COMMANDS LEFT BOUND in this frame's command buffer: the shadow behind "state is a command
     *        WHEN IT CHANGES".
     *
     * @details
     * - `T54` made every state item a COMMAND rather than a pipeline variant, which is right - but a command that
     *   states what is already stated costs a driver call per draw. The viewport and the scissor are PASS facts (they
     *   are computed from the pass' rectangle), so a pass with ten draws used to state the same rectangle ten times.
     * - IT SURVIVES A PIPELINE BIND, and that is a property of THIS BACKEND, not of Vulkan: a bind resets no dynamic
     *   state, and every pipeline here comes from one builder that declares the same twelve dynamic states
     *   (`buildPipeline`), so a value the buffer already holds is still one the new pipeline reads. A second builder
     *   with a narrower list would have to invalidate the shadow where it binds. Nothing else invalidates it either -
     *   dynamic state is command buffer state, and every other boundary (a new pass) states the same values anyway.
     * - The stored values are the VULKAN ones, not the seam's: this shadow answers "would the call be redundant", not
     *   "what did the host ask for".
     */
    struct RecordedState {
        VkPipeline pipeline{ VK_NULL_HANDLE };
        /// Per DynamicStateField: whether the command buffer already holds that state family (see DynamicStateContract).
        std::array<bool, DynamicStateContract::kFieldCount> field_set{};
        VkViewport viewport{};
        VkRect2D   scissor{};
        float      line_width{ 0.0F };
        float      depth_bias_units{ 0.0F };
        float      depth_bias_factor{ 0.0F };
        VkPolygonMode      polygon{ VK_POLYGON_MODE_FILL };
        VkCullModeFlags    cull{ VK_CULL_MODE_NONE };
        VkFrontFace        front_face{ StateMapping::kFrontFace };
        VkBool32           depth_test{ VK_FALSE };
        VkBool32           depth_write{ VK_FALSE };
        VkCompareOp        depth_compare{ VK_COMPARE_OP_ALWAYS };
        VkBool32           blend_enabled{ VK_FALSE };
        VkBlendFactor      blend_src{ VK_BLEND_FACTOR_ONE };
        VkBlendFactor      blend_dst{ VK_BLEND_FACTOR_ZERO };
        std::uint32_t      blend_attachments{ 0U };
        /// The index buffer binding in this command buffer (0 = none bound yet). The vertex streams live in
        /// `bound_buffers_` / `bound_offsets_` beside this object so their vectors keep capacity across frames.
        VkBuffer           index_buffer{ VK_NULL_HANDLE };
        VkDeviceSize       index_offset{ 0 };

        /// Answers whether the state family @p field was stated in this command buffer.
        bool wasSet(const DynamicStateField field) const noexcept
        {
            return field_set[static_cast<std::size_t>(field)];
        }

        /// Marks the state family @p field as stated.
        void markSet(const DynamicStateField field) noexcept
        {
            field_set[static_cast<std::size_t>(field)] = true;
        }
    };

    /**
     * @brief Binds @p pipeline unless it is the one already bound; the state shadow is KEPT.
     *
     * @details
     * - Keeping it is sound because every pipeline this backend builds declares the same dynamic set (see
     *   `RecordedState`): Vulkan keeps dynamic state across `vkCmdBindPipeline`, so re-stating viewport, scissor and
     *   the raster half after every bind would be a command per item with no new meaning.
     *
     * @param table    The device entry points (immutable while the device is up).
     * @param commands The command buffer being recorded.
     * @param pipeline The pipeline this draw needs.
     */
    void bindPipeline(const VolkDeviceTable& table, VkCommandBuffer commands, VkPipeline pipeline) noexcept;

    /**
     * @brief States the ONE viewport, scissor, line width, depth bias and raster state a draw needs - skipping what the
     *        command buffer already holds.
     *
     * @param table             The device entry points (immutable while the device is up).
     * @param commands          The command buffer being recorded.
     * @param viewport          The pass' rectangle (or the whole target).
     * @param scissor           The same rectangle as a scissor.
     * @param dynamic           The command's resolved dynamic state snapshot: every state item is read from here
     *                          (a full-screen caller hands in zero polygon offset).
     * @param color_attachments How many colour attachments the pass writes (0 = depth-only: no blend).
     * @param reverses_winding  Whether the draw's placement reverses the authored winding (`DrawItem::reversesWinding`),
     *                          which states the other front face for this draw. A full-screen draw has no placement:
     *                          its rectangle is authored in clip space, so a caller passes false.
     */
    void recordCallState(const VolkDeviceTable& table,
                         VkCommandBuffer       commands,
                         const VkViewport&     viewport,
                         const VkRect2D&       scissor,
                         const DynamicState&   dynamic,
                         std::uint32_t         color_attachments,
                         bool                  reverses_winding) noexcept;

  private:
    /**
     * @brief Shared content-command recording loop for legacy command packets and batch legacy fallbacks.
     */
    void recordContentCommands(const DrawScope&                    scope,
                               const vn::graphics::DrawPacket&     draw,
                               std::span<const vn::graphics::DrawItem> commands,
                               std::span<const FrameHead::DrawPlan> plans,
                               ContentRefusal&                     out,
                               LightCounts*                        lights,
                               bool                                count_fallback);

    /**
     * @brief Records @p commands using an already-prepared packet setup and slice (shared by legacy and batch paths).
     */
    void recordContentCommandsUsing(const DrawScope&                         scope,
                                    const vn::graphics::DrawPacket&          draw,
                                    std::span<const vn::graphics::DrawItem>  commands,
                                    std::span<const FrameHead::DrawPlan>     plans,
                                    ContentRefusal&                          out,
                                    LightCounts*                             lights,
                                    bool                                     count_fallback,
                                    const CallSetup&                         setup,
                                    VkDeviceSize                             packet_slice,
                                    const vn::math::Mat4d&                   folded_projection);

    /**
     * @brief Records the batch-ABI runs of one recipe using an already-prepared packet setup and slice.
     *
     * @param runs The recipe's resolved runs (non-empty, within @p batch_plans; verified by the frame head).
     */
    void recordBatchRunsUsing(const DrawScope&                       scope,
                              const vn::graphics::DrawPacket&        draw,
                              std::span<const FrameHead::BatchPlan>  batch_plans,
                              std::span<const FrameHead::BatchRun>   runs,
                              VkBuffer                               batch_buffer,
                              VkDescriptorSet                        batch_set,
                              ContentRefusal&                        out,
                              LightCounts*                           lights,
                              const CallSetup&                       setup,
                              VkDeviceSize                           packet_slice,
                              const vn::math::Mat4d&                 folded_projection,
                              bool&                                  pushed_view);

    /**
     * @brief Binds descriptor sets from set 0, skipping the call when the command buffer already has the same bindings.
     *
     * @details
     * - A BATCH RUN OF THE SAME PACKET/MATERIAL/CHUNK differs only in vertex/index buffers (and often not even
     *   those): the descriptor sets and their dynamic offsets are the same command-buffer state, so re-issuing them
     *   per run is pure driver overhead. The recorder shadows the last binding and compares layout, set handles and
     *   offsets; a different layout (legacy vs batch vs full-screen) fails that comparison and rebinds.
     * - A pipeline bind does not clear the shadow: Vulkan keeps descriptor-set bindings across pipeline binds, and
     *   the layout handle is part of the compared key.
     * - The call contract is the recorder's three shapes: first set 0, at most 2 sets and at most 4 dynamic offsets.
     *
     * @param table    The device entry points.
     * @param commands The command buffer.
     * @param layout   The pipeline layout the sets belong to.
     * @param sets     The descriptor sets to bind, starting at set 0.
     * @param offsets  The dynamic offsets in binding order.
     */
    void bindDescriptorSets(const VolkDeviceTable&           table,
                            VkCommandBuffer                  commands,
                            VkPipelineLayout                 layout,
                            std::span<const VkDescriptorSet> sets,
                            std::span<const std::uint32_t>   offsets) noexcept;

    /**
     * @brief Resolves the frame's material slice for @p material_entry when the entry has not reserved one yet.
     *
     * @details
     * - ONE MATERIAL SLICE PER RESOLVED MATERIAL ENTRY, SHARED BY EVERY DRAW OF THIS FRAME: the block is packed and
     *   written once, and every later draw of the entry binds the same offset.
     * - The BaseColor cube-stand-in check lives here because a cube-sampled slot without its stand-in cannot bind
     *   the material at all.
     *
     * @param head           The frame head (its cube stand-in is checked).
     * @param material_plan  The resolved material entry.
     * @param material_entry Its index into @ref material_states_.
     * @param cube_texcoord  Whether the drawing recipe samples a cube BaseColor slot.
     * @param out            Receives the refusal when the material cannot be bound.
     * @param slice          Receives the material slice offset on success.
     * @return true when @p slice is usable.
     */
    [[nodiscard]] bool ensureMaterialSlice(const FrameHead&           head,
                                           const FrameHead::Material& material_plan,
                                           std::uint32_t              material_entry,
                                           bool                       cube_texcoord,
                                           ContentRefusal&            out,
                                           VkDeviceSize&              slice);

    /**
     * @brief Resolves the content descriptor set for @p material_entry, reusing the per-frame material state.
     *
     * @details
     * - The set depends only on the material entry's resolved slots and the pass' shadow pair, so the first draw of
     *   the entry builds the five-slot key and every later draw of that entry and shadow pair reuses the handle.
     *
     * @param material_plan  The resolved material entry.
     * @param material_entry Its index into @ref material_states_.
     * @param setup          The per-call facts (sampled layout and shadow pair).
     * @param out            Receives the refusal when the descriptor cache cannot serve a set.
     * @param content_set    Receives the descriptor set on success.
     * @return true when @p content_set is non-null.
     */
    [[nodiscard]] bool ensureContentSet(const FrameHead::Material& material_plan,
                                        std::uint32_t              material_entry,
                                        const CallSetup&           setup,
                                        ContentRefusal&            out,
                                        VkDescriptorSet&           content_set);

    /**
     * @brief Binds the vertex streams of @p geometry_plan (and optional instance stream), skipping a repeat bind.
     *
     * @param table           The device entry points.
     * @param commands        The command buffer.
     * @param geometry_plan   The shared geometry plan whose stream bindings to bind.
     * @param instance_buffer The instance stream buffer appended as the last binding, or null.
     * @param instance_offset The instance stream's byte offset.
     */
    void bindVertexStreams(const VolkDeviceTable&         table,
                           VkCommandBuffer                commands,
                           const FrameHead::GeometryPlan& geometry_plan,
                           VkBuffer                       instance_buffer = VK_NULL_HANDLE,
                           VkDeviceSize                   instance_offset = 0) noexcept;

    /**
     * @brief Binds @p buffer as the index stream when it differs from the bound one.
     *
     * @param table    The device entry points.
     * @param commands The command buffer.
     * @param buffer   The non-null index buffer to bind.
     * @param offset   The index buffer's byte offset.
     */
    void bindIndexStream(const VolkDeviceTable& table, VkCommandBuffer commands, VkBuffer buffer, VkDeviceSize offset) noexcept;

    /**
     * @brief Writes @p material into @p slice (a material slice starts at the block's offset 0).
     *
     * @param slice    The material slice's byte offset (see FrameScratch::reserveMaterialSlice).
     * @param material The packed material block.
     */
    void writeMaterialSlice(VkDeviceSize slice, const vn::graphics::VineMaterialBlock& material) const noexcept;

    /**
     * @brief Writes @p draw into @p slice (a draw slice starts at the draw block's offset 0).
     *
     * @param slice The draw slice's byte offset (see FrameScratch::reserveDrawSlice).
     * @param draw  The per-draw block.
     */
    void writeDrawSlice(VkDeviceSize slice, const vn::graphics::VineDrawBlock& draw) const noexcept;

    /**
     * @brief Writes one packet's light and shadow blocks into @p slice at the offsets the scratch states.
     *
     * @param slice  The packet slice's byte offset (see FrameScratch::reservePacketSlice).
     * @param lights The light block (offset 0).
     * @param shadow The shadow block (offset `shadowOffset`).
     */
    void writePacketSlice(VkDeviceSize                          slice,
                          const vn::graphics::VineLightsBlock&  lights,
                          const vn::graphics::VineShadowBlock&  shadow) const noexcept;

  private:
    ContentCaches& caches_;
    FrameScratch&  scratch_;
    /// What the last commands left bound (see RecordedState); reset by @ref beginFrame, and only there.
    RecordedState recorded_{};

    /// The last descriptor bind this command buffer holds (see @ref bindDescriptorSets); reset by @ref beginFrame.
    struct BoundDescriptors {
        VkPipelineLayout               layout{ VK_NULL_HANDLE };
        std::array<VkDescriptorSet, 2> sets{};
        std::array<std::uint32_t, 4>   offsets{};
        std::uint32_t                  set_count{ 0U };
        std::uint32_t                  offset_count{ 0U };
    };

    BoundDescriptors bound_descriptors_{};
    /// The vertex bind lists of the command being recorded: cleared and refilled per call, so their storage is
    /// allocated once instead of twice per command (see the class note on the recording cost).
    std::vector<VkBuffer>     bind_buffers_{};
    /// The offsets that go with `bind_buffers_`: each channel's first vertex in its uploaded buffer (instance streams use 0).
    std::vector<VkDeviceSize> bind_offsets_{};
    /// The vertex streams the command buffer holds bound (see @ref bufferBinds); reset by @ref beginFrame.
    std::vector<VkBuffer>     bound_buffers_{};
    /// The offsets that go with `bound_buffers_`.
    std::vector<VkDeviceSize> bound_offsets_{};
    /**
     * @brief What this frame wrote and looked up for ONE `FrameHead::Material` entry.
     *
     * @details
     * - The vector is parallel to `FrameHead::materials()` and reset by @ref beginFrame, so a draw reaches its
     *   state by `plan.material_entry` directly. The material slice is fixed for the frame; the content set is valid
     *   for `set_shadow_view` / `set_shadow_sampler`, the pass' shadow pair the last lookup used (a pass' shadow is
     *   constant across its draws, so all draws of the pass reuse it).
     */
    struct MaterialState {
        VkDeviceSize       slice{ 0 };
        bool               slice_reserved{ false };
        VkDescriptorSet    content_set{ VK_NULL_HANDLE };
        VkImageView        set_shadow_view{ VK_NULL_HANDLE };
        VkSampler          set_shadow_sampler{ VK_NULL_HANDLE };
        ResourceToken      set_shadow_view_token{};
        ResourceToken      set_shadow_sampler_token{};
        bool               set_attempted{ false };
    };
    /// Per-frame material state, parallel to `FrameHead::materials()` and reset by @ref beginFrame.
    std::vector<MaterialState> material_states_{};
    /// How many state commands this recorder issued (see @ref stateCommands).
    std::uint64_t  state_commands_{ 0U };
    /// How many buffer-binding commands this recorder issued (see @ref bufferBinds).
    std::uint64_t  buffer_binds_{ 0U };
    /// How many descriptor-set bind commands this recorder issued (see @ref descriptorBinds).
    std::uint64_t descriptor_binds_{ 0U };
    /// How many material blocks this recorder PACKED over its lifetime (one per material entry per frame).
    std::uint64_t  material_packs_{ 0U };
    /// How many content descriptor sets this recorder reused from @ref material_states_ (see @ref contentSetReuses).
    std::uint64_t  content_set_reuses_{ 0U };
    std::uint64_t  batch_count_{ 0U };
    std::uint64_t  batch_runs_{ 0U };
    std::uint64_t  indirect_draws_{ 0U };
    std::uint64_t  batch_records_{ 0U };
    std::uint64_t  fallback_draws_{ 0U };
};

VN_BACKEND_VK_NS_END
