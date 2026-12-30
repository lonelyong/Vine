#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/ContentRefusal.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/PassTarget.hpp>
#include <vine/backend_vk/internal/ResourceTokens.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/MaterialDescription.hpp>
#include <vine/graphics/ProgramVariant.hpp>
#include <vine/graphics/StateResolution.hpp>
#include <vine/math/Matrix4x4.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief The SHADOW MAP a content pass samples: whose map it is and how a fragment maps into it.
 *
 * @details
 * - THE MAP ARRIVES AS A PASS INPUT, and this is the device's reading of what the TARGET said about it
 *   (`RenderTarget::shadowOf` + `producerViewProjection`): a target is a map because it states whose shadow it is,
 *   never because it happens to have a sampleable depth (a G-buffer does too).
 * - THREE FACTS, each from its owner: the VIEW is the image the producing pass wrote (already in
 *   `SHADER_READ_ONLY_OPTIMAL`, the device transitions it before the pass begins), the MATRIX is the producer's own
 *   (light clip <- world, in the SDK's clip convention), and the LIGHT is the identity the map belongs to - what
 *   the draw packet's announced lights are matched against, because the switch lives on the light.
 * - AN EMPTY ONE MEANS "NO MAP": the content set binds the 1x1 white stand-in and the block's switch stays off, so
 *   the engine's forward text takes its unshadowed path with the same pipeline.
 * - IT IS RESOLVED AT THE CLAIM (`FrameDriver::claimPasses`) WITH THE REST OF THE FRAME'S READ SET, and the
 *   record loop only states the transition the picture needs - so the resolution (which input is a map, is it readable,
 *   does this frame lend it) happens once, under the target map's lock, and never on the recording path.
 *
 * @see ShadowBlock: the packing rules, the clip conversion and the reverse-Z comparison.
 */
struct ShadowSource {
    VkImageView     view{ VK_NULL_HANDLE };       ///< The map's depth view, bound at set 0 binding 7.
    ResourceToken   view_token{};                 ///< Generation token of that view.
    bool            has_view_projection{ false }; ///< Whether the producer published how to read the map.
    vn::math::Mat4d view_projection{};            ///< Light clip <- world, in the SDK's clip convention.
    vn::graphics::LightId light{};                 ///< Whose map it is (a `LightId`; null = not a map).
};

/**
 * @brief WHAT ONE FRAME RESOLVED: one `DrawPlan` per draw packet, and the frame-level texture facts every call binds.
 *
 * @details
 * - WHY THIS NAME, AND WHY IT IS NOT BORROWED (`G12`). Every peer names the value a frame resolves for itself, and no
 *   two agree: Filament calls it a `CommandStream` (its frame graph's front end writes it, the back end only reads),
 *   Unreal caches `FMeshDrawCommand`s per view, Frostbite's frame graph is "compiled" into a render list. A borrowed
 *   noun would therefore be one peer's word with this shape behind it; this one is named after the MOMENT that
 *   produces it - the frame's HEAD, where every cache is asked exactly once - which is what makes the contract
 *   sentence true: "the head resolves, the recording reads". The representation behind that phrase is this
 *   backend's own: the SDK has no `DrawPlan` and must not grow one (`G7`).
 * - IT IS NOT SEAM VOCABULARY (`G2`). `FrameHead` lives in `backend_vk/internal/`; the word was coined while two
 *   backends shared the SPELLING (ADR-2026-11-16-redesign-seam-and-vocabulary). A second backend would spell its own
 *   resolved-frame value, not include this declaration.
 * - A HEAD IS A VALUE, AND IT OWNS WHAT IT NAMES (`G4` / `G10`). Everything here was true when the caches were asked
 *   (the buffers, the pipeline, the state, the slots); a release or a replacement that lands while the frame records
 *   cannot change what this frame already resolved, and the objects the values name are parked until the device's
 *   watermark (see `ContentParkFn`), so they stay valid for the frame that copied them.
 * - WHAT IS FRAME-LEVEL AND WHAT IS PER PACKET. The 1x1 white stand-ins (2D and cube), the two samplers and the
 *   `Material` entries are the same for every packet of one frame, so they live HERE (resolved once at the head); a
 *   plan names its material by `material_entry` and carries only its own draw facts. Recording reads the head and the
 *   plan, and asks no cache (`C3`).
 * - THE CONTAINERS ARE REUSED ACROSS FRAMES. `beginFrame` / `beginPass` clear the slots - the pass, the packet and
 *   the plan storage alike - and keep their capacity, so a steady frame resolves without growing the vectors.
 * - WHAT IT IS NOT. It is not a cache (see `ContentCaches`), and it is not the frame's scratch (see `FrameScratch`):
 *   a head lives for one frame, belongs to one frame driver, and is discarded with it.
 *
 * @see `ContentPlanner::planCommand` / `planFullscreen` (what fills a plan), `ContentDraw` (the recorder that reads it).
 */
class FrameHead final {
  private:
    /**
     * @brief Reusable fixed-capacity slot storage for one level of the head (plans inside a packet, packets inside a
     *        pass): `begin` clears the live entries in place and keeps their capacity.
     *
     * @details
     * - ONE MECHANISM, TWO LEVELS (`G1` / `G6`): a plan's stream-binding vector and a packet's plan array follow the
     *   same retained-storage rule, so the two carriers cannot disagree about when storage grows or when an entry is
     *   cleared. `begin` answers whether the storage GREW, which is what `FrameHead::storageGrows` counts.
     *
     * @tparam T An entry with a `clear()` that resets it in place while keeping its nested capacity.
     */
    template <typename T>
    class SlotStorage final {
      public:
        /** @brief Gets the live slots (the storage's span up to the live count). */
        std::span<T> items() noexcept
        {
            return std::span<T>(slots_.data(), count_);
        }

        /** @brief Gets the live slots for a const reader. */
        std::span<const T> items() const noexcept
        {
            return std::span<const T>(slots_.data(), count_);
        }

        /** @brief Clears one live entry in place when it owns `clear()`, otherwise resets it by assignment. */
        static void clearEntry(T& entry) noexcept
        {
            if constexpr (requires { entry.clear(); }) {
                entry.clear();
            }
            else {
                entry = T{};
            }
        }

        /**
         * @brief Opens @p count slots, clearing what an earlier frame left in them; the storage is kept.
         *
         * @param count Live slots this level states.
         * @return true when the slot storage had to GROW (see FrameHead::storageGrows).
         */
        bool begin(const std::size_t count)
        {
            const bool grew = count > slots_.capacity();
            if (count > slots_.size()) {
                slots_.resize(count);
            }
            for (std::size_t index = 0; index < count; ++index) {
                clearEntry(slots_[index]);
            }
            count_ = count;
            return grew;
        }

        /**
         * @brief Appends one cleared entry and answers it; storage is retained across frames.
         *
         * @param grew Receives whether the underlying storage had to allocate a new element; optional.
         * @return The new live entry, cleared for this frame.
         */
        T& append(bool* const grew = nullptr)
        {
            if (grew != nullptr) {
                *grew = false;
            }
            if (count_ == slots_.size()) {
                const bool allocates = slots_.size() == slots_.capacity();
                slots_.emplace_back();
                if (grew != nullptr) {
                    *grew = allocates;
                }
            }
            T& slot = slots_[count_++];
            clearEntry(slot);
            return slot;
        }

        /** @brief Releases the live entries in place, keeping the slot storage for the next frame. */
        void clear() noexcept
        {
            for (std::size_t index = 0; index < count_; ++index) {
                clearEntry(slots_[index]);
            }
            count_ = 0;
        }

      private:
        std::vector<T> slots_{}; ///< Retained slot storage (see begin).
        std::size_t    count_{ 0 }; ///< Live entries of slots_ (see items).
    };

  public:
    /**
     * @brief One texture slot as the head resolved it: the view and the sampler it is read with.
     */
    struct SlotBinding {
        VkImageView   view{ VK_NULL_HANDLE }; ///< The uploaded image's view, or the 1x1 stand-in.
        VkSampler     sampler{ VK_NULL_HANDLE };
        ResourceToken view_token{};
        ResourceToken sampler_token{};
        bool          present{ false }; ///< Whether the material really names this slot (the shading's bit).
    };

    /// The sentinel of `DrawPlan::material_entry` for a full-screen plan (it names no material slots).
    static constexpr std::uint32_t kNoMaterial = std::numeric_limits<std::uint32_t>::max();

    /**
     * @brief ONE MATERIAL RESOLVED FOR THIS FRAME: its declaration, the five slots as they resolved, and its bits.
     *
     * @details
     * - ONE ENTRY PER DISTINCT DECLARATION PER FRAME (`G1` / `G10`): a large B-rep assembly places thousands of chunk
     *   draws over a handful of materials, so resolving a declaration once and sharing its slot array saves both the
     *   repeated image/sampler lookups at the head and ~120 bytes per plan in the recording loop. A `DrawPlan` names
     *   this entry by index (`material_entry`), never by a copied slot array.
     * - THE SLOTS ARE RESOLVED BEFORE THE RENDERING INSTANCE BEGINS, because a texture upload records a
     *   buffer-to-image copy and an image barrier, neither of which is legal inside a rendering instance (the same rule
     *   `ContentPlanner::resolveTextures` states for both frame verbs). The copies land on the frame's own command buffer,
     *   ahead of every pass.
     * - `refusal` is the material's own first refusal (a skipped slot contract or upload), propagated to every packet
     *   whose plan names the entry; the frame-level shadow-sampler refusal stays on the head and is merged per call.
     * - `texture_flags` is bits 0..4 of the slots that carry a map, the presence row `packMaterialBlock` reads; it is
     *   precomputed once here so neither the resolution count nor the recorder re-derives it per draw.
     */
    struct Material {
        vn::sptr<const vn::graphics::MaterialDescription> description{}; ///< Null for the default material entry.
        std::array<SlotBinding, detail::kTextureSlots> slots{};            ///< The five resolved slots (stand-ins where absent).
        std::uint32_t texture_flags{ 0 };                                 ///< Bits 0..4: the slots that carry a map.
        ContentRefusal refusal{};                                         ///< The material's own first resolution refusal.
    };

    /**
     * @brief ONE DRAW PACKET'S RESOLVED VALUE: everything recording it reads, and nothing recording it would ask.
     *
     * @details
     * - `pipeline == VK_NULL_HANDLE` means "this call cannot be recorded": the head already stated why in the drawing
     *   call's `ContentRefusal`, and the recorder skips exactly this plan.
     * - THE MATERIAL IS A FRAME-LEVEL ENTRY, NOT A PER-PLAN PAYLOAD: `material_entry` indexes `FrameHead::materials()`
     *   for a content command; the declaration and its resolved slots live there ONCE for every draw that names it.
     *   `variant` and streams still describe one `DrawItem`, and a full-screen packet has none of them.
     * - A VERTEX STREAM IS A HANDLE AND AN OFFSET (see `VertexBinding`): two channels of one arena share ONE uploaded
     *   buffer and differ only where they start, so a `VkBuffer` alone cannot say what this draw reads.
     */
    struct GeometryBinding {
        const void*  upload{ nullptr };      ///< Shared stream entry identity (plan-sharing key).
        VkBuffer     buffer{ VK_NULL_HANDLE };
        VkDeviceSize offset{ 0 };
        std::uint32_t vertex_count{ 0 };

        bool keyEquals(const GeometryBinding& other) const noexcept
        {
            return upload == other.upload && offset == other.offset && vertex_count == other.vertex_count;
        }
    };

    /// Sentinel geometry-plan index for a full-screen plan.
    static constexpr std::uint32_t kNoGeometryPlan = std::numeric_limits<std::uint32_t>::max();

    struct DrawPlan {
        /**
         * @brief Where one vertex-input binding reads: the shared upload and the byte offset this channel starts at.
         */
        struct VertexBinding {
            VkBuffer     buffer{ VK_NULL_HANDLE }; ///< The uploaded buffer this channel reads (shared with other readers).
            VkDeviceSize offset{ 0 };              ///< Bytes from the buffer's start where this channel's first vertex is.
        };

        VkPipeline                         pipeline{ VK_NULL_HANDLE };
        vn::graphics::ResolvedCommandState resolved{};
        /// The colour attachment count this plan was resolved against: the length of the blend commands the recorder
        /// issues, and the rule that a multi-attachment target never blends (see ContentDraw).
        std::uint32_t color_attachments{ 0 };

        /// The content call's payload (empty for a full-screen packet).
        std::uint32_t                       material_entry{ kNoMaterial }; ///< Index into FrameHead::materials(); kNoMaterial for full-screen.
        vn::graphics::ProgramVariant         variant{};  ///< What the program was compiled under.
        /// Index into this head's shared GeometryPlan table (see geometryPlan()).
        std::uint32_t                        geometry_plan{ kNoGeometryPlan };
        std::uint32_t                        vertex_count{ 0 };
        VkBuffer                             instance_buffer{ VK_NULL_HANDLE }; ///< The LAST binding, or null.
        VkDeviceSize                         instance_offset{ 0 };              ///< Byte offset of the instance slice in its arena block.
        VkBuffer                             index_buffer{ VK_NULL_HANDLE };    ///< This command's primitive, or null.
        VkDeviceSize                         index_offset{ 0 };                 ///< Byte offset of the index slice in its arena block.
        std::uint32_t                        index_count{ 0 };
        std::uint32_t                        first_index{ 0 }; ///< Where this primitive starts in the bound index slice.

        /// A full-screen packet's imported textures, in declaration order (see ContentPlanner::resolveImports): an
        /// absent entry is one the cache could not serve, and its binding samples the stand-in. The capacity is the
        /// full-screen ABI's sampler span; the recorder places them after the source's picture set - not at a constant
        /// binding (see ContentDraw::recordFullscreen). Entries at or past @ref import_count are ignored, and
        /// `resolveImports` writes every entry it counts, so `clear` does not zero the whole array per plan.
        std::array<SlotBinding, detail::kFullscreenSamplerBindings> imports{};
        /// How many entries of @ref imports the pass declared (the rest are ignored).
        std::uint32_t import_count{ 0 };

        /** @brief Releases what this plan names; the stream vector keeps its capacity. */
        void clear() noexcept
        {
            pipeline          = VK_NULL_HANDLE;
            resolved          = {};
            color_attachments = 0;
            material_entry    = kNoMaterial;
            variant           = {};
            geometry_plan     = kNoGeometryPlan;
            vertex_count      = 0;
            instance_buffer   = VK_NULL_HANDLE;
            instance_offset   = 0;
            index_buffer      = VK_NULL_HANDLE;
            index_offset      = 0;
            index_count       = 0;
            first_index       = 0;
            import_count      = 0U;
        }
    };

    /// One shared vertex-stream plan resolved once per geometry recipe per frame.
    struct GeometryPlan {
        std::vector<GeometryBinding>         bindings{};               ///< Key + source facts.
        std::vector<DrawPlan::VertexBinding> vertex_streams{};         ///< Binding list consumed by the recorder.

        void clear() noexcept
        {
            bindings.clear();
            vertex_streams.clear();
        }
    };

    /// One resolved batch recipe of a packet (index-parallel to DrawBatchList::batches()).
    struct BatchPlan {
        VkPipeline                          pipeline{ VK_NULL_HANDLE };
        vn::graphics::ResolvedCommandState  resolved{};
        std::uint32_t                       color_attachments{ 0 };
        std::uint32_t                       material_entry{ kNoMaterial };
        vn::graphics::ProgramVariant        variant{};
        bool                                transparent{ false };
        bool                                batch_abi{ false };
        std::uint32_t                       record_begin{ 0 };
        std::uint32_t                       record_count{ 0 };
        std::uint32_t                       fallback_begin{ 0 };
        std::uint32_t                       fallback_count{ 0 };
        std::uint32_t                       run_begin{ 0 }; ///< First BatchRun owned by this recipe.
        std::uint32_t                       run_count{ 0 }; ///< Consecutive BatchRuns owned by this recipe.

        void clear() noexcept
        {
            pipeline          = VK_NULL_HANDLE;
            resolved          = {};
            color_attachments = 0;
            material_entry    = kNoMaterial;
            variant           = {};
            transparent       = false;
            batch_abi         = false;
            record_begin      = 0;
            record_count      = 0;
            fallback_begin    = 0;
            fallback_count    = 0;
            run_begin         = 0;
            run_count         = 0;
        }
    };

    /// One resolved batch record's geometry/stream facts; index-parallel to DrawBatchList::records().
    struct RecordPlan {
        std::uint32_t geometry_plan{ kNoGeometryPlan };
        VkBuffer      index_buffer{ VK_NULL_HANDLE };
        VkDeviceSize  index_offset{ 0 };
        std::uint32_t index_count{ 0 };
        std::uint32_t first_index{ 0 };
        std::uint32_t vertex_count{ 0 };

        void clear() noexcept
        {
            geometry_plan = kNoGeometryPlan;
            index_buffer  = VK_NULL_HANDLE;
            index_offset  = 0;
            index_count   = 0;
            first_index   = 0;
            vertex_count  = 0;
        }
    };

    /// One consecutive run of batch records that share every bound command-recorder state.
    struct BatchRun {
        std::uint32_t batch_plan{ 0 };
        std::uint32_t record_begin{ 0 };
        std::uint32_t record_count{ 0 };
        std::uint32_t geometry_plan{ kNoGeometryPlan };
        VkBuffer      index_buffer{ VK_NULL_HANDLE };
        VkDeviceSize  index_offset{ 0 };
        bool          indexed{ false };
        bool          reverses_winding{ false };
        VkDeviceSize  command_offset{ 0 };

        void clear() noexcept
        {
            batch_plan       = 0;
            record_begin     = 0;
            record_count     = 0;
            geometry_plan    = kNoGeometryPlan;
            index_buffer     = VK_NULL_HANDLE;
            index_offset     = 0;
            indexed          = false;
            reverses_winding = false;
            command_offset   = 0;
        }
    };

    /**
     * @brief ONE DRAW PACKET of the frame: its plans (one per command; a full-screen packet has exactly one).
     *
     * @details
     * - WHY IT IS A PACKET AND NOT A CALL (`G1` / `G6`). A "draw call" is ONE submitted draw - the number
     *   `FrameCounters::draws` and every profiler count - while a packet is one pass' whole request for one view,
     *   which records as N draws. The SDK spells that same fact `PassDraw::packets` and retired `DrawCall` for exactly
     *   this reason, so the head uses the same word at the same level: one packet, one `plans` entry per command, and
     *   the frame's count of them is `draw_packets`.
     */
    struct Packet {
        /// The head's first reason this packet could not be resolved (reported where the draw is recorded).
        ContentRefusal refusal{};

        /** @brief Gets the packet's plans, one per command of the draw packet it describes. */
        std::span<DrawPlan> plans() noexcept
        {
            return plan_slots_.items();
        }

        /** @brief Gets the packet's plans for a const reader (see the mutable overload). */
        std::span<const DrawPlan> plans() const noexcept
        {
            return plan_slots_.items();
        }

        /**
         * @brief Opens @p count plan slots, clearing what an earlier frame left in them; the storage is kept.
         *
         * @param count Plans this packet states (one per command of its draw packet).
         * @return true when the plan storage had to GROW (see FrameHead::storageGrows).
         */
        bool beginPlans(const std::size_t count)
        {
            return plan_slots_.begin(count);
        }

        /** @brief Gets the batch recipe plans, index-parallel to the packet's DrawBatchList::batches(). */
        std::span<BatchPlan> batchPlans() noexcept
        {
            return batch_plan_slots_.items();
        }
        /** @brief Gets the batch recipe plans for a const reader. */
        std::span<const BatchPlan> batchPlans() const noexcept
        {
            return batch_plan_slots_.items();
        }
        /** @brief Gets the batch record plans, index-parallel to DrawBatchList::records(). */
        std::span<RecordPlan> recordPlans() noexcept
        {
            return record_plan_slots_.items();
        }
        /** @brief Gets the batch record plans for a const reader. */
        std::span<const RecordPlan> recordPlans() const noexcept
        {
            return record_plan_slots_.items();
        }
        /** @brief Gets the batch runs, in derived batch order. */
        std::span<BatchRun> batchRuns() noexcept
        {
            return batch_run_slots_.items();
        }
        /** @brief Gets the batch runs for a const reader. */
        std::span<const BatchRun> batchRuns() const noexcept
        {
            return batch_run_slots_.items();
        }
        /** @brief Gets legacy fallback plans for recipes whose program stayed on the legacy ABI. */
        std::span<DrawPlan> fallbackPlans() noexcept
        {
            return fallback_plan_slots_.items();
        }
        /** @brief Gets legacy fallback plans for a const reader. */
        std::span<const DrawPlan> fallbackPlans() const noexcept
        {
            return fallback_plan_slots_.items();
        }
        /** @brief Gets legacy fallback commands paired by index with fallbackPlans(). */
        std::span<vn::graphics::DrawItem> fallbackDraws() noexcept
        {
            return fallback_draw_slots_.items();
        }
        /** @brief Gets legacy fallback commands for a const reader. */
        std::span<const vn::graphics::DrawItem> fallbackDraws() const noexcept
        {
            return fallback_draw_slots_.items();
        }

        /** @brief Opens @p count batch recipe slots, clearing what an earlier frame left. */
        bool beginBatchPlans(const std::size_t count)
        {
            return batch_plan_slots_.begin(count);
        }
        /** @brief Opens @p count batch record slots, clearing what an earlier frame left. */
        bool beginRecordPlans(const std::size_t count)
        {
            return record_plan_slots_.begin(count);
        }
        /** @brief Appends one cleared batch run slot; @p grew receives whether the slot storage allocated. */
        BatchRun& appendBatchRun(bool* const grew = nullptr)
        {
            return batch_run_slots_.append(grew);
        }
        /** @brief Appends one cleared legacy fallback plan slot; @p grew receives whether the storage allocated. */
        DrawPlan& appendFallbackPlan(bool* const grew = nullptr)
        {
            return fallback_plan_slots_.append(grew);
        }
        /** @brief Appends one cleared legacy fallback command slot; @p grew receives whether the storage allocated. */
        vn::graphics::DrawItem& appendFallbackDraw(bool* const grew = nullptr)
        {
            return fallback_draw_slots_.append(grew);
        }

        /** @brief Releases what the live plans name and the refusal; the plan storage keeps its capacity. */
        void clear() noexcept
        {
            plan_slots_.clear();
            batch_plan_slots_.clear();
            record_plan_slots_.clear();
            batch_run_slots_.clear();
            fallback_plan_slots_.clear();
            fallback_draw_slots_.clear();
            refusal.clear();
        }

      private:
        SlotStorage<DrawPlan>              plan_slots_{}; ///< Reused plan storage (see beginPlans).
        SlotStorage<BatchPlan>             batch_plan_slots_{}; ///< Reused batch recipe storage.
        SlotStorage<RecordPlan>            record_plan_slots_{}; ///< Reused batch record storage.
        SlotStorage<BatchRun>              batch_run_slots_{}; ///< Reused batch run storage.
        SlotStorage<DrawPlan>              fallback_plan_slots_{}; ///< Reused legacy fallback plans.
        SlotStorage<vn::graphics::DrawItem> fallback_draw_slots_{}; ///< Reused legacy fallback commands.
    };

    /**
     * @brief ONE PASS of the frame, in the order the frame states them.
     */
    struct Pass {
        /// The pass' facts, filled where the frame CLAIMS what it will run (see FrameDriver::claimPasses): the
        /// frame entry (its name and declared inputs), the draw it carries, and WHERE IT DRAWS as one value. ONE PASS,
        /// ONE SLOT - the plan half below is what the head resolves INTO it, so the pass is one value here and not a
        /// second list beside it (`G1`).
        const vn::graphics::FrameDescription::Pass* entry{ nullptr };
        const vn::graphics::PassDraw*               draw{ nullptr };
        /// The attachment set this pass opens (an off-screen target, or the window's acquired image) and the facts a
        /// pass needs from it - extent, compatibility, whether it already holds a picture, and the verbs (see
        /// PassTarget). Read once per pass; a resize after the claim belongs to the next frame.
        PassTarget target{};

        /// The record each draw packet SAMPLES - a full-screen packet's source - one entry per packet, or null. It is
        /// resolved where the frame CLAIMS the pass (see `FrameDriver::resolveReadSet`), so a release announced
        /// after the claim parks the record instead of taking the picture away, and the record loop reads this value
        /// rather than asking the target map again (which took its lock on the recording path).
        std::vector<std::shared_ptr<TargetObjects>> sources{};
        /// The record the pass' shadow map is read from (see `ShadowSource`), or null when it samples none. Kept alive
        /// for the whole pass for the same reason `sources` is.
        std::shared_ptr<TargetObjects> shadow_map{};
        /// The shadow map this pass samples, as the claim resolved it - an empty one means "no map".
        ShadowSource shadow{};

        /** @brief Gets the draw packets, in the order the pass states them, one plan per command inside each. */
        std::span<Packet> packets() noexcept
        {
            return packet_slots_.items();
        }

        /** @brief Gets the draw packets for a const reader (see the mutable overload). */
        std::span<const Packet> packets() const noexcept
        {
            return packet_slots_.items();
        }

        /**
         * @brief Opens @p count draw-packet slots, clearing what an earlier frame left in them; the storage is kept.
         *
         * @param count Draw packets the pass states (index-parallel to `draw->packets`).
         * @return true when the packet storage had to GROW (see FrameHead::storageGrows).
         */
        bool beginPackets(const std::size_t count)
        {
            return packet_slots_.begin(count);
        }

        /** @brief Releases every draw packet and the pass' facts; the storage keeps its capacity. */
        void clear() noexcept
        {
            packet_slots_.clear();
            entry  = nullptr;
            draw   = nullptr;
            target = PassTarget{};
            sources.clear();
            shadow_map.reset();
            shadow = ShadowSource{};
        }

      private:
        /// Slots, reused across frames (see beginPackets): one plan per command inside each (see Packet).
        /// Index-parallel to `draw->packets`, so slot `i` is the same packet described there and resolved here.
        SlotStorage<Packet> packet_slots_{};
    };

  public:
    FrameHead() = default;
    FrameHead(const FrameHead&)            = delete;
    FrameHead& operator=(const FrameHead&) = delete;

  public:
    /**
     * @brief Opens a frame: forgets every pass and the frame-level texture facts; the storage is kept.
     *
     * @param reserve_passes How many passes the frame may have (a hint; the storage only ever grows).
     */
    void beginFrame(const std::size_t reserve_passes)
    {
        if (++frame_serial_ == 0U) {
            frame_serial_ = 1U;
        }
        if (passes_.capacity() < reserve_passes) {
            passes_.reserve(reserve_passes);
            ++storage_grows_;
        }
        clear();
    }

    /**
     * @brief Gets the generation the most recent `beginFrame` opened.
     *
     * @details
     * - A HEAD IS REUSED ACROSS FRAMES, so its address cannot say which frame it describes. Per-head memos
     *   (`ContentPlanner`'s material, program and pipeline tables) key their retirement on this serial: a new frame
     *   retires the previous frame's rows in O(1) without waiting for the first texture to be resolved. `clear()`
     *   releases the slots but does not open a new generation, so one frame keeps one serial from start to finish.
     *
     * @return The monotonically increasing serial, starting at 1 on the first `beginFrame`.
     */
    std::uint64_t frameSerial() const noexcept
    {
        return frame_serial_;
    }

    /**
     * @brief Gets the slot for the frame's next pass, sized to @p packet_count draw packets.
     *
     * @param packet_count How many draw packets the pass states (a hint; the storage only ever grows).
     * @return The slot to resolve into; valid until the next beginPass or beginFrame.
     */
    Pass& beginPass(const std::size_t packet_count)
    {
        if (used_ == passes_.size()) {
            const bool grows = passes_.size() == passes_.capacity();
            passes_.emplace_back();
            if (grows) {
                ++storage_grows_;
            }
        }
        Pass& slot = passes_[used_];
        if (slot.beginPackets(packet_count)) {
            ++storage_grows_;
        }
        // ONE READ SLOT PER PACKET, all null until `resolveReadSet` fills the ones that sample a target: sized HERE so
        // the recording path indexes it without a check. Its capacity is part of the witness too: growing it is a
        // storage growth, while a frame whose packet count fits leaves it unchanged.
        if (packet_count > slot.sources.capacity()) {
            ++storage_grows_;
        }
        slot.sources.clear();
        slot.sources.resize(packet_count);
        ++used_;
        return slot;
    }

    /**
     * @brief Opens @p count plan slots on @p packet, clearing what an earlier frame left in them; the storage is kept.
     *
     * @details
     * - THE PLAN SLOTS ARE THIS CLASS'S TOO: the packet and plan storage is cleared in place and only ever grows, so a
     *   steady frame reuses every plan and the stream bindings inside it (see the file note).
     *
     * @param packet The pass slot's packet to resolve into (see FrameHead::Pass::packets).
     * @param count  Plans to open, one per command of the packet's draw.
     * @return The plans to fill; valid until the next beginFrame or beginPlans on this packet.
     */
    std::span<DrawPlan> beginPlans(Packet& packet, const std::size_t count)
    {
        if (packet.beginPlans(count)) {
            ++storage_grows_;
        }
        return packet.plans();
    }

    /**
     * @brief Opens @p count batch recipe slots on @p packet and counts storage growth like @ref beginPlans.
     *
     * @param packet The pass slot's packet to resolve into.
     * @param count  Batch plans to open (one per `DrawBatchList::batches()` entry).
     * @return The batch plans to fill; valid until the next beginFrame or begin operation on this packet.
     */
    std::span<BatchPlan> beginBatchPlans(Packet& packet, const std::size_t count)
    {
        if (packet.beginBatchPlans(count)) {
            ++storage_grows_;
        }
        return packet.batchPlans();
    }

    /**
     * @brief Opens @p count record slots on @p packet and counts storage growth like @ref beginPlans.
     *
     * @param packet The pass slot's packet to resolve into.
     * @param count  Record plans to open (one per `DrawBatchList::records()` entry).
     * @return The record plans to fill; valid until the next beginFrame or begin operation on this packet.
     */
    std::span<RecordPlan> beginRecordPlans(Packet& packet, const std::size_t count)
    {
        if (packet.beginRecordPlans(count)) {
            ++storage_grows_;
        }
        return packet.recordPlans();
    }

    /** @brief Appends one cleared batch run slot and counts storage growth. */
    BatchRun& appendBatchRun(Packet& packet)
    {
        bool grew = false;
        BatchRun& run = packet.appendBatchRun(&grew);
        if (grew) {
            ++storage_grows_;
        }
        return run;
    }

    /** @brief Appends one cleared legacy fallback plan slot and counts storage growth. */
    DrawPlan& appendFallbackPlan(Packet& packet)
    {
        bool grew = false;
        DrawPlan& plan = packet.appendFallbackPlan(&grew);
        if (grew) {
            ++storage_grows_;
        }
        return plan;
    }

    /** @brief Appends one cleared legacy fallback command slot and counts storage growth. */
    vn::graphics::DrawItem& appendFallbackDraw(Packet& packet)
    {
        bool grew = false;
        vn::graphics::DrawItem& draw = packet.appendFallbackDraw(&grew);
        if (grew) {
            ++storage_grows_;
        }
        return draw;
    }

    /**
     * @brief Resolves @p bindings to one shared geometry plan index for this frame.
     *
     * @details
     * - Any two commands whose geometry channels resolve to the same live upload slices share one plan and one
     *   vertex-stream vector; only a distinct recipe builds a new plan. Storage is retained across frames.
     */
    std::uint32_t geometryPlanFor(const std::span<const GeometryBinding> bindings)
    {
        if (frame_serial_ == 0U) {
            frame_serial_ = 1U;
        }
        if (geometry_index_.empty() || (geometry_plan_count_ + 1U) * 2U > geometry_index_.size()) {
            growGeometryIndex(geometry_plan_count_ + 1U);
        }
        const std::uint64_t mask = geometry_index_.size() - 1U;
        std::size_t         slot = static_cast<std::size_t>(geometryBindingsHash(bindings)) & mask;
        while (geometry_index_[slot].stamp == frame_serial_) {
            const std::uint32_t index = geometry_index_[slot].plan;
            if (index < geometry_plan_count_) {
                const GeometryPlan& existing = geometry_plans_[index];
                if (existing.bindings.size() == bindings.size()) {
                    bool same = true;
                    for (std::size_t i = 0; i < bindings.size(); ++i) {
                        if (!existing.bindings[i].keyEquals(bindings[i])) {
                            same = false;
                            break;
                        }
                    }
                    if (same) {
                        ++geometry_plan_reuses_;
                        return index;
                    }
                }
            }
            slot = (slot + 1U) & mask;
        }
        if (geometry_plan_count_ == geometry_plans_.size()) {
            const bool grows = geometry_plans_.size() == geometry_plans_.capacity();
            geometry_plans_.resize(geometry_plans_.size() + 1U);
            if (grows) {
                ++storage_grows_;
            }
        }
        const std::uint32_t index = geometry_plan_count_++;
        GeometryPlan&       plan  = geometry_plans_[index];
        plan.bindings.assign(bindings.begin(), bindings.end());
        plan.vertex_streams.clear();
        plan.vertex_streams.reserve(bindings.size());
        for (const GeometryBinding& binding : bindings) {
            plan.vertex_streams.push_back(DrawPlan::VertexBinding{ binding.buffer, binding.offset });
        }
        geometry_index_[slot] = GeometryIndexSlot{ index, frame_serial_ };
        ++geometry_plan_builds_;
        return index;
    }

    /** @brief Gets one resolved geometry plan of this frame (valid until the next beginFrame). */
    const GeometryPlan& geometryPlan(std::uint32_t index) const noexcept
    {
        return geometry_plans_[index];
    }

    /** @brief Gets geometry plans BUILT over this head's lifetime (a distinct recipe per frame). */
    std::uint64_t geometryPlanBuilds() const noexcept
    {
        return geometry_plan_builds_;
    }

    /** @brief Gets geometry plan USES that reused an existing plan of the current frame. */
    std::uint64_t geometryPlanReuses() const noexcept
    {
        return geometry_plan_reuses_;
    }

    /**
     * @brief Gets how many times the reusable storage had to GROW (a warm-up count, not a per-frame one).
     *
     * @details
     * - THE WITNESS FOR THE FILE NOTE'S REUSE PROMISE (`G11`): "a steady frame resolves without growing the
     *   vectors" is a claim about capacity, and this is the number that moves when a vector is rebuilt instead of
     *   cleared. A steady frame must leave it unchanged; the first frames may grow it freely.
     * - WHAT IT COUNTS: the pass slots, the source-slot vector inside each pass, the packet slots, the plan slots and
     *   the material entries - the storage this class owns, counted only when capacity was short. What it does not
     *   count is `DrawPlan::vertex_streams`, which the planner reserves while it fills a plan, and the pipeline key's
     *   channel list; both grow outside this class.
     *
     * @return The cumulative growth count (0 before the first frame).
     */
    std::uint64_t storageGrows() const noexcept
    {
        return storage_grows_;
    }

    /** @brief Gets the passes resolved since beginFrame, in the frame's order. */
    std::span<const Pass> passes() const noexcept
    {
        return std::span<const Pass>(passes_.data(), used_);
    }

    /**
     * @brief Adds one material entry for this frame and returns its index.
     *
     * @details
     * - The storage is a retained vector: a steady frame reuses its capacity, while a new material still grows it
     *   once (counted by @ref storageGrows). The caller fills the entry through @ref materialAt after this call.
     *
     * @param description The material declaration, or null for the default material.
     * @return The new entry's index (valid until the next addMaterial or beginFrame).
     */
    std::uint32_t addMaterial(vn::sptr<const vn::graphics::MaterialDescription> description)
    {
        if (materials_.size() == materials_.capacity()) {
            ++storage_grows_;
        }
        Material entry;
        entry.description = std::move(description);
        materials_.push_back(std::move(entry));
        return static_cast<std::uint32_t>(materials_.size() - 1U);
    }

    /** @brief Gets the material entry at @p index for the planner filling it (see @ref addMaterial). */
    Material& materialAt(const std::size_t index) noexcept
    {
        return materials_[index];
    }

    /** @brief Gets every resolved material entry of this frame, in creation order. */
    std::span<const Material> materials() const noexcept
    {
        return std::span<const Material>(materials_.data(), materials_.size());
    }

    /**
     * @brief Gets the passes this frame claimed, for the HEAD to resolve the plans into.
     *
     * @details
     * - THE TWO PHASES OF ONE CONTAINER: the frame body CLAIMS a pass (facts, draw packets) before it touches the
     *   caches, and then resolves every draw packet's plan into the same slot while it holds the cache lock. The
     *   recorder afterwards reads the const view. A second list would let the two disagree about which pass is which,
     *   which is why there is only this one.
     *
     * @return The claimed slots, in the frame's order (empty before the first beginPass).
     */
    std::span<Pass> passes() noexcept
    {
        return std::span<Pass>(passes_.data(), used_);
    }

    /** @brief Forgets every pass and every frame-level fact (a teardown, or a frame that will not record). */
    void clear() noexcept
    {
        // Slots past `used_` were cleared when the frame that last used them ended: only the live ones hold records.
        for (std::size_t index = 0; index < used_; ++index) {
            passes_[index].clear();
        }
        materials_.clear();
        for (std::uint32_t index = 0; index < geometry_plan_count_; ++index) {
            geometry_plans_[index].clear();
        }
        geometry_plan_count_ = 0;
        used_                  = 0;
        stand_in_view          = VK_NULL_HANDLE;
        stand_in_cube_view     = VK_NULL_HANDLE;
        stand_in_sampler       = VK_NULL_HANDLE;
        shadow_sampler         = VK_NULL_HANDLE;
        stand_in_view_token    = {};
        stand_in_cube_view_token = {};
        stand_in_sampler_token = {};
        shadow_sampler_token   = {};
        texture_facts_resolved = false;
        shadow_sampler_refusal.clear();
    }

  public:
    /// The 1x1 white stand-in an absent 2D texture slot binds (see ContentPlanner::resolveTextures); null when it
    /// could not be made, which is the one condition under which a call must not record.
    VkImageView stand_in_view{ VK_NULL_HANDLE };
    /// The 1x1x6 white cube stand-in a cube-sampled BaseColor slot binds when its map is absent; paired with
    /// stand_in_view (both are built together).
    VkImageView stand_in_cube_view{ VK_NULL_HANDLE };
    /// The sampler the stand-in is read with (it also serves a full-screen packet's source attachments).
    VkSampler stand_in_sampler{ VK_NULL_HANDLE };
    /// Generation tokens of the resolved views/samplers above.
    ResourceToken stand_in_view_token{};
    ResourceToken stand_in_cube_view_token{};
    ResourceToken stand_in_sampler_token{};
    /// The sampler a shadow map is read with; null when the image cache has none (the recorder falls back to the
    /// pair above).
    VkSampler shadow_sampler{ VK_NULL_HANDLE };
    ResourceToken shadow_sampler_token{};
    /// Whether the frame-level texture facts above have been resolved for this head (see
    /// ContentPlanner::resolveTextures): the stand-ins, their sampler and the shadow sampler are the same for every
    /// packet of one frame, so they are asked of the cache once per head, not once per draw packet.
    bool texture_facts_resolved{ false };
    /// The shadow sampler's refusal sentence when it could not be served; empty when it was served or the cache was
    /// not up. Kept on the head so every packet of the frame still reports the same frame-level refusal.
    vn::String shadow_sampler_refusal{};

  private:
    struct GeometryIndexSlot {
        std::uint32_t plan{ std::numeric_limits<std::uint32_t>::max() };
        std::uint64_t stamp{ 0 };
    };

    static std::uint64_t mixGeometryHash(std::uint64_t hash, const std::uint64_t value) noexcept
    {
        hash ^= value + 0x9e3779b97f4a7c15ULL + (hash << 6U) + (hash >> 2U);
        return hash;
    }

    static std::uint64_t geometryBindingsHash(const std::span<const GeometryBinding> bindings) noexcept
    {
        std::uint64_t hash = mixGeometryHash(0x9e3779b97f4a7c15ULL, bindings.size());
        for (const GeometryBinding& binding : bindings) {
            hash = mixGeometryHash(hash, static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(binding.upload)));
            hash = mixGeometryHash(hash, binding.offset);
            hash = mixGeometryHash(hash, binding.vertex_count);
        }
        return hash;
    }

    void growGeometryIndex(const std::size_t wanted)
    {
        std::size_t capacity = 16U;
        while (capacity < wanted * 2U) {
            capacity *= 2U;
        }
        geometry_index_.assign(capacity, GeometryIndexSlot{});
        const std::uint64_t stamp = frame_serial_;
        const std::size_t   mask  = capacity - 1U;
        for (std::uint32_t index = 0U; index < geometry_plan_count_; ++index) {
            std::size_t slot = static_cast<std::size_t>(geometryBindingsHash(geometry_plans_[index].bindings)) & mask;
            while (geometry_index_[slot].stamp == stamp) {
                slot = (slot + 1U) & mask;
            }
            geometry_index_[slot] = GeometryIndexSlot{ index, stamp };
        }
    }

    std::vector<GeometryPlan> geometry_plans_{}; ///< Shared per-frame vertex-stream plans, reused across frames.
    std::vector<GeometryIndexSlot> geometry_index_{}; ///< Open-addressed per-frame lookup (stamped by frame_serial_).
    std::uint32_t         geometry_plan_count_{ 0 };
    std::uint64_t         geometry_plan_builds_{ 0 };
    std::uint64_t         geometry_plan_reuses_{ 0 };
    std::vector<Pass>     passes_{};            ///< Slots, reused across frames (see beginPass).
    std::vector<Material> materials_{};         ///< Frame-resolved materials, reused across frames (see addMaterial).
    std::size_t           used_{ 0 };           ///< Passes resolved since beginFrame.
    std::uint64_t         storage_grows_{ 0 };  ///< How many times the reusable storage had to grow (see storageGrows).
    std::uint64_t         frame_serial_{ 0 };   ///< The frame generation (see frameSerial).
};

VN_BACKEND_VK_NS_END
