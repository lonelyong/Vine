#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <vector>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentBatch.hpp>
#include <vine/backend_vk/internal/ContentGeometry.hpp>
#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/ContentPrograms.hpp>
#include <vine/backend_vk/internal/ContentRefusal.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/backend_vk/internal/EpochTable.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>
#include <vine/graphics/ContentId.hpp>
#include <vine/graphics/DrawBatch.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/ImageInput.hpp>
#include <vine/graphics/MaterialDescription.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_BACKEND_VK_NS_BEGIN

class ContentCaches;
class FrameAdmissions;

/**
 * @brief THE FRAME-HEAD RESOLVER: turns one frame's commands and draws into plans, building on a miss.
 *
 * @details
 * - WHY IT IS ITS OWN UNIT (`G1` / `G2`). "What does this command draw with" is one question, asked about three
 *   independent halves - the compiled programs and pipelines (`ContentPrograms`), the uploaded geometry and instance
 *   streams (`ContentGeometry`), and the sampled textures (`ContentImages`) - and asked at TWO places (the frame's
 *   head and a warm-up's transfer batch). It used to be a private half of the caches' implementation alongside the
 *   tables themselves; keeping it separate makes each unit hold only what it owns, while the planner holds references
 *   to the three and NO table, NO Vulkan object and NO lock.
 * - ONE LOCK, ONE PROOF. Every verb takes the caller's `ContentLock::Lock` and hands the same proof down to the unit
 *   it asks: the lock is taken ONCE at the frame head (`FrameDriver::resolveFrameHead`), and the recording path takes
 *   none because everything it reads was resolved into `FrameHead` here (`FrameHead::DrawPlan` is a value).
 * - THE TWO FRAME VERBS (`FrameDriver::executeFrame` / `prepareFrame`) RUN THE SAME FOUR VERBS, so a warm-up cannot
 *   build something a frame would not ask for, and a texture a warm-up uploaded is found resident by the frame that
 *   follows.
 * - IT OWNS NOTHING: no destructor work, no teardown, no object. It holds three references and is itself held by the
 *   frame driver (constructed beside the recorder, `ContentDraw`); both borrow the device's caches and are destroyed
 *   when the driver is.
 *
 * @warning Not thread-safe: one frame driver calls it on the thread that drives its frame. The caches it reaches are
 *          shared under the `ContentLock` the caller holds.
 *
 * @see `ContentDraw` (the recorder that consumes the plans), `FrameHead` (where the values land), `FrameAdmissions` (the
 *      frame's admissions and the shares that keep what it resolved alive).
 */
class VN_BACKEND_VK_API ContentPlanner final {
  public:
    /**
     * @brief WHAT ONE FRAME-HEAD RESOLUTION NEEDS BESIDE THE CONTENT IT RESOLVES: the lock proof, the recording
     *        command buffer, the driver's upload batch, the frame's admissions and the barrier tally.
     *
     * @details
     * - ONE VALUE FOR ALL FOUR VERBS (`G1` / `G4`): the frame head resolves every command, upload, texture and import
     *   against the SAME hold, command buffer, batch, admissions book and tally. Passing them as a parameter object
     *   makes that set explicit once (`FrameDriver::resolveFrameHead` constructs it) instead of repeating five
     *   positional arguments across `planCommand` / `planFullscreen` / `resolveTextures` / `resolveImports`, where a
     *   call site could pair one command buffer with another frame's admissions.
     * - IT BORROWS EVERYTHING AND OWNS NOTHING: the lock proof must outlive the context (it is the caller's hold),
     *   and the pointers name the caller's reusable books.
     */
    struct ResolveContext {
        const ContentLock::Lock& held;        ///< The content lock proof (the caller holds the caches' lock).
        VkCommandBuffer          commands{ VK_NULL_HANDLE }; ///< The frame's command buffer at the head.
        ContentBatchId           batch{ 0 };  ///< The driver recording the uploads (see ContentBatchId).
        FrameAdmissions&         admissions;  ///< This frame's residency book.
        BarrierTally*            tally{ nullptr }; ///< Receives the barriers the uploads record, or null.
        /// Whether the device offers the batch indirect features; false forces batch packets onto legacy fallback.
        bool                     batch_draw_supported{ true };
        /// Maximum records one indirect command may issue (`VkPhysicalDeviceLimits::maxDrawIndirectCount`); a run never
        /// crosses it, so the recorder's one indirect call per run stays within the device limit.
        std::uint32_t            max_draw_indirect_count{ 0xFFFFFFFFU };
        /// Bytes of one dynamic-offset batch record chunk (at most maxStorageBufferRange and aligned).
        VkDeviceSize             batch_record_chunk_bytes{ 128U * 1024U * 1024U };
        /// Records per chunk (`chunk_bytes / sizeof(VineDrawBlock)`), never zero for a supported device.
        std::uint32_t            batch_records_per_chunk{ (128U * 1024U * 1024U) / 128U };
    };

    /**
     * @brief Borrows the three content units.
     *
     * @param caches The device's caches (they outlive the driver that owns this planner).
     */
    explicit ContentPlanner(ContentCaches& caches) noexcept;

    ContentPlanner(const ContentPlanner&)            = delete;
    ContentPlanner& operator=(const ContentPlanner&) = delete;

  public:
    /**
     * @brief Resolves ONE CONTENT COMMAND into @p plan: its program, streams, pipeline, state and material slots,
     *        building each on a miss.
     *
     * @details
     * - The single resolution the recorder and the warm-up share: "what does this command draw with" is answered here
     *   once, so a warm-up cannot build something the frame would not ask for (and vice versa).
     * - The material declaration is resolved through `resolveTextures` and stored ONCE in @p head's material table;
     *   the plan names that entry by index, so a frame with thousands of chunk draws over one material resolves its
     *   slots once and copies no slot array per command.
     * - A command the pass' SELECTION excludes (see PassSelection) answers false with @p refusal untouched: the pass
     *   asked for the content's opaque set, so nothing failed - the empty plan is how the recorder skips it.
     *
     * @param command           The command to resolve.
     * @param pass              The pass drawing it (its program override and state are read).
     * @param default_program   The program content without one of its own is drawn with, or an empty handle.
     * @param compatibility     The target's pipeline compatibility (the attachment formats and the colour count).
     * @param head              The frame's head (receives the resolved material entry and its slots).
     * @param plan              Receives what was resolved (cleared on entry).
     * @param refusal           Receives the reason a command could not be resolved, with its code and category.
     * @param context           The frame head's shared resolution inputs (lock proof, command buffer, batch,
     *                          admissions, tally).
     * @return true when the command can be recorded.
     */
    [[nodiscard]] bool planCommand(const vn::graphics::DrawItem&                                 command,
                                   const vn::graphics::PassDraw&                                 pass,
                                   const vn::sptr<const vn::graphics::ShaderProgramDescription>& default_program,
                                   const RenderPassCompatibility&                                compatibility,
                                   FrameHead&                                                    head,
                                   FrameHead::DrawPlan&                                          plan,
                                   ContentRefusal&                                               refusal,
                                   const ResolveContext&                                         context);

    /**
     * @brief Resolves ONE FULL-SCREEN DRAW into @p plan: its fragment program, pipeline and resolved state.
     *
     * @details
     * - THE PACKET IS THE UNIT here (a full-screen draw has no geometry, material or streams), so this fills the plan's
     *   shared half - pipeline and resolved state - and leaves the content payload empty.
     * - THE DEPTH POLICY IS FORCED OFF for this kind (see the implementation): a full-screen triangle is at the far
     *   plane under reverse-Z, and the destination's depth is not the content's business.
     *
     * @param draw              The full-screen draw (its fragment program is read).
     * @param pass              The pass drawing it (state is read).
     * @param compatibility     The destination's pipeline compatibility (the attachment formats and the colour count).
     * @param head              The frame's head (retires the per-head memos when a new frame starts).
     * @param plan              Receives what was resolved (cleared on entry).
     * @param refusal           Receives the reason the draw could not be resolved, with its code and category.
     * @param context           The frame head's shared resolution inputs: its lock proof and admissions book are
     *                          used (the command buffer / batch / tally are for the content verbs).
     * @return true when the draw can be recorded.
     */
    [[nodiscard]] bool planFullscreen(const vn::graphics::DrawPacket&              draw,
                                      const vn::graphics::PassDraw&                pass,
                                      const RenderPassCompatibility& compatibility,
                                      FrameHead&                                    head,
                                      FrameHead::DrawPlan&                         plan,
                                      ContentRefusal&                              refusal,
                                      const ResolveContext&                        context);

    /**
     * @brief Resolves one BATCH scene packet into batch recipe/record/run plans (with legacy fallback plans for
     *        recipes whose program does not opt into the batch content ABI).
     *
     * @param draw            The batch draw packet (reads draw.batches).
     * @param pass            The pass drawing it (selection, state, program override).
     * @param default_program Default program when a recipe names none.
     * @param compatibility   Destination pipeline compatibility.
     * @param head            The frame head receiving shared material/geometry plans.
     * @param packet          The packet slot receiving batch/record/run/fallback plans.
     * @param refusal         Receives the first refusal.
     * @param context         Shared frame-head resolution inputs.
     */
    void planBatchPacket(const vn::graphics::DrawPacket&                                 draw,
                         const vn::graphics::PassDraw&                                 pass,
                         const vn::sptr<const vn::graphics::ShaderProgramDescription>& default_program,
                         const RenderPassCompatibility&                                compatibility,
                         FrameHead&                                                    head,
                         FrameHead::Packet&                                            packet,
                         ContentRefusal&                                               refusal,
                         const ResolveContext&                                         context);

    /**
     * @brief Resolves the frame-level texture facts once per head and reports the shadow-sampler refusal.
     *
     * @details
     * - THE FRAME-LEVEL FACTS ARE THE HEAD'S: the stand-in's view and sampler and the shadow sampler are the same for
     *   every call of one frame, so they are resolved onto @p head ONCE per head: `FrameHead` records
     *   `texture_facts_resolved`, and later packets of the same frame reuse the values instead of asking the cache
     *   again. A fresh head also retires this planner's material lookup table by epoch, giving every frame a fresh
     *   material table without allocating.
     * - A shadow-sampler refusal is merged into @p refusal on EVERY call, because a host-facing report is per packet.
     *
     * @param head       The frame's head (its stand-in view/sampler and shadow sampler are (re)filled here).
     * @param refusal    Receives the frame-level sampler refusal when there is one (first reason wins).
     * @param context    The frame head's shared resolution inputs: the lock proof, command buffer, batch,
     *                   admissions book and barrier tally.
     */
    void resolveFrameTextures(FrameHead& head, ContentRefusal& refusal, const ResolveContext& context);

    /**
     * @brief Resolves one material declaration's slots into @p head ONCE per frame and points @p plan at the entry.
     *
     * @details
     * - THE MATERIAL IS A FRAME-LEVEL VALUE: a slot the material names is uploaded here (the copy is legal only
     *   outside a rendering instance, which is where the head runs), and a slot it does not name answers the 1x1
     *   stand-in with `present == false`. A texture the cache cannot serve is reported through @p refusal and stays
     *   absent. `FrameHead::Material` keeps the resolved slot array and its texture-presence bits, so every later
     *   command of the frame naming the same declaration reuses the entry instead of resolving (or copying) slots.
     * - The entry is looked up by declaration identity (`ContentRef`, plus `has_material` to distinguish the default
     *   material from a named description whose ref happens to be null); the table is retired when the head starts a
     *   new frame (see @ref resolveFrameTextures).
     * - The frame-level stand-in facts are resolved first through @ref resolveFrameTextures.
     *
     * @param material   The material to resolve (null means the default material declaration).
     * @param head       The frame's head (its material table and frame-level texture facts are filled here).
     * @param plan       Receives the material entry index (`plan.material_entry`); its variant selects the BaseColor
     *                   stand-in on first resolution.
     * @param refusal    Receives the first reason a texture could not be served (kept when already refused).
     * @param context    The frame head's shared resolution inputs: the lock proof, command buffer, batch,
     *                   admissions book and barrier tally.
     */
    void resolveTextures(const vn::sptr<const vn::graphics::MaterialDescription>& material,
                         FrameHead&                                               head,
                         FrameHead::DrawPlan&                                     plan,
                         ContentRefusal&                                          refusal,
                         const ResolveContext&                                    context);

    /**
     * @brief Gets how many material declarations this planner resolved into slot arrays over its lifetime.
     *
     * @details
     * - THE WITNESS FOR ONE MATERIAL RESOLUTION PER FRAME (`G11`): this number grows with DISTINCT material
     *   declarations resolved per head, not with the draws that name one, so a repeated resolve is visible as a
     *   flat count while `FrameHead::materials()` stays one entry.
     *
     * @return The cumulative count of material slot resolutions (0 before the first).
     */
    std::uint64_t materialResolutions() const noexcept;

    /**
     * @brief Gets how many program lookups this planner performed over its lifetime (its per-head memo's misses).
     *
     * @details
     * - THE WITNESS FOR ONE PROGRAM RESOLUTION PER HEAD AND VARIANT (`G11`): a draw list whose thousands of chunk
     *   placements share a program resolves its compiled modules once, so this number stays flat instead of growing
     *   with the command count. A refused compile is a memo result too, so a failed program is not retried per
     *   command of the same head.
     *
     * @return The cumulative count of `ensureProgram` calls (successful or refused).
     */
    std::uint64_t programResolutions() const noexcept;

    /**
     * @brief Gets how many pipeline lookups this planner performed over its lifetime (its per-head memo's misses).
     *
     * @details
     * - THE WITNESS FOR ONE PIPELINE RESOLUTION PER PIPELINE RECIPE PER HEAD (`G11`): the memo keys on the draw kind,
     *   program, variant, instance flag, topology, target compatibility and vertex layout (empty for a full-screen
     *   recipe), so ten thousand placements with the same vertex layout and state look the pipeline up once, and a
     *   refused recipe is not rebuilt per command either.
     *
     * @return The cumulative count of `ensureContentPipeline` / `ensureFullscreenPipeline` calls (successful or
     *         refused).
     */
    std::uint64_t pipelineResolutions() const noexcept;

    /**
     * @brief Resolves a full-screen pass' IMPORTED inputs, in declaration order, into the bindings after its source.
     *
     * @details
     * - THE DECLARATION DECIDES WHAT IS BOUND, THE SOURCE DECIDES WHERE: the imported textures of the pass' input
     *   list take the sampler bindings the source's picture set leaves free. The frame head has the source's record
     *   from the read-set claim and passes the remaining binding count as @p slot_capacity, so an import the source
     *   leaves no binding for is refused BEFORE it is uploaded; the RECORDER places the accepted ones after the
     *   source's picture set. Each accepted texture is resolved the way a material slot is resolved: uploaded (or
     *   found resident) on the frame's command buffer, its entry borrowed for the frame, its declared sampler state
     *   built when it names one. The recording path therefore reads a value and asks no cache (`C3`).
     * - CAPACITY IS THE PICTURE SET'S, NOT ONE NUMBER FOR ALL SOURCES: a source that already fills bindings (or
     *   leaves fewer than an input list declares) bounds how many imports can upload; the first beyond
     *   @p slot_capacity is refused here (`vk.content.screen_import_skipped`) and the extras sample the stand-in -
     *   a declaration the picture set cannot place is neither silently satisfied nor uploaded for a draw that cannot
     *   use it.
     * - ONE ABSENT SLOT IS NOT A SKIPPED DRAW (the material path's rule): a texture the cache cannot serve, or one
     *   that is not complete yet, stays the stand-in and the refusal names the cause.
     *
     * @param inputs        The pass' declared inputs, resolved for this frame (`FrameDescription::Pass::inputs`).
     * @param slot_capacity Sampler bindings the source's picture set leaves free (`0..kFullscreenSamplerBindings`).
     * @param head          The frame's stand-in and samplers (see @ref resolveTextures).
     * @param plan          Receives the import bindings (`plan.imports` / `plan.import_count`).
     * @param refusal       Receives the first reason an import is not bound.
     * @param context       The frame head's shared resolution inputs: the lock proof, command buffer, batch,
     *                      admissions book and barrier tally.
     */
    void resolveImports(std::span<const vn::graphics::ImageSource> inputs,
                        std::uint32_t                            slot_capacity,
                        FrameHead&                               head,
                        FrameHead::DrawPlan&                     plan,
                        ContentRefusal&                          refusal,
                        const ResolveContext&                    context);

  private:
    /// Reusable per-packet batch-admission scratch: one admission per unique geometry and one lookup per record.
    struct BatchAdmissionScratch {
        /// The unique-geometry sentinel a record carries when its slot names no description.
        static constexpr std::uint32_t kNoGeometry = std::numeric_limits<std::uint32_t>::max();

        /// What one unique batch geometry resolved to for this packet (see resolvedBatchGeometry).
        struct GeometryResolution {
            ContentGeometry::GeometryEntry* entry{ nullptr };              ///< The admitted entry, or null on refusal.
            const vn::String*               failure{ nullptr };            ///< The refusal sentence when entry is null.
            std::uint32_t                   plan{ FrameHead::kNoGeometryPlan }; ///< Shared head geometry plan.
            std::size_t                     primitive_count{ 0 };          ///< The description's primitive count.
            bool                            resolved{ false };             ///< Whether this row has been filled.
        };

        std::vector<std::uint32_t>                                      record_geometry{}; ///< Per record: unique index or kNoGeometry.
        std::vector<const vn::graphics::GeometryDescription*>           unique_geometry{}; ///< Borrowed unique descriptions (packet lifetime).
        std::vector<vn::sptr<const vn::graphics::GeometryDescription>>  unique{};          ///< Temporary shares while admitting.
        std::vector<GeometryResolution>                                 resolved{};        ///< Per-unique resolved facts, filled lazily.
        detail::EpochTable<vn::graphics::ContentRef, std::uint32_t, detail::ContentRefHash> seen{}; ///< Identity -> unique index.
    };

    struct MaterialLookupKey {
        vn::graphics::ContentRef ref{};
        bool                     has_material{ false };

        friend bool operator==(const MaterialLookupKey&, const MaterialLookupKey&) noexcept = default;
    };

    struct MaterialLookupHash {
        std::size_t operator()(const MaterialLookupKey& key) const noexcept;
    };

    struct ProgramLookupKey {
        vn::graphics::ContentRef program{};
        std::uint32_t            variant{ 0U };
        bool                     batch_draw{ false };

        friend bool operator==(const ProgramLookupKey&, const ProgramLookupKey&) noexcept = default;
    };

    struct ProgramLookupHash {
        std::size_t operator()(const ProgramLookupKey& key) const noexcept;
    };

    /// One program memo row: a compiled entry, or a refused compile with the sentence every command receives.
    struct ProgramMemoEntry {
        ContentPrograms::ProgramEntry* entry{ nullptr };
        vn::String                     failure{};
    };

    struct PipelineLookupKey {
        vn::graphics::DrawKind          kind{ vn::graphics::DrawKind::Scene };
        vn::graphics::ContentRef        program{};
        /// The target shape the pipeline is compiled against, BY VALUE: two records with one shape are one recipe,
        /// and a target rebuilt into another shape is a different recipe without the key ever naming a record.
        RenderPassCompatibility         compatibility{};
        std::uint32_t                   variant{ 0U };
        vn::graphics::Topology          topology{ vn::graphics::Topology::Triangles };
        /// The complete effective vertex-input layout (bindings, input rates, attributes, offsets) for this recipe.
        VertexLayoutKey                 vertex_layout{};
        /// Whether the pipeline uses the batch content ABI (storage-buffer draw records + VineBatchView push).
        bool                            batch_draw{ false };

        friend bool operator==(const PipelineLookupKey&, const PipelineLookupKey&) noexcept = default;
    };

    struct PipelineLookupHash {
        std::size_t operator()(const PipelineLookupKey& key) const noexcept;
    };

    /// One pipeline memo row: a resolved handle plus the snapshot that verifies the compatibility, or the refused recipe.
    struct PipelineMemoEntry {
        VkPipeline                       pipeline{ VK_NULL_HANDLE };
        std::weak_ptr<const void>        handle{};
        const FrameAdmissions*           borrowed_by{ nullptr };
        ContentPrograms::PipelineFailure failure{ ContentPrograms::PipelineFailure::DriverRefused };
        vn::String                       why{};
    };

    /**
     * @brief Retires the previous head's memo rows when @p head begins a new frame (see FrameHead::frameSerial).
     *
     * @param head The head the next resolution belongs to.
     */
    void openHead(const FrameHead& head);

    /**
     * @brief Gets the compiled program for @p description and @p variant, memoized once per head.
     *
     * @param description The program's text as the frame states it.
     * @param variant     The variant defines the text is compiled under.
     * @param why         Receives the failure reason on a miss.
     * @param held        The content lock proof.
     * @return The compiled program, or null when compilation was refused.
     */
    ContentPrograms::ProgramEntry* resolveProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description,
                                                                const vn::graphics::ProgramVariant&                           variant,
                                                                vn::String&                                                   why,
                                                                const ContentLock::Lock&                                      held,
                                                                bool                                                          batch_draw = false);

    /**
     * @brief Answers a pipeline memo hit (resolved handle or remembered refusal) for @p key when it is still valid.
     *
     * @details
     * - A RESOLVED HIT borrows the handle into this frame's admissions once and returns the raw pipeline; a hit whose
     *   weak handle has expired is a miss so the caller rebuilds through the cache. A refused row answers its stored
     *   failure and sentence without reaching `ContentPrograms`.
     *
     * @param key      The recipe key (its layout and compatibility value included).
     * @param context  The frame head's resolution inputs (admissions and lock proof are used).
     * @param pipeline Receives the resolved `VkPipeline` on a successful hit.
     * @param why      Receives the remembered failure reason on a refused hit.
     * @param failure  Receives which failure it was on a refused hit.
     * @return true when the memo answered the call (success or remembered refusal); false on a miss.
     */
    bool tryPipelineMemo(const PipelineLookupKey&          key,
                                       const ResolveContext&             context,
                                       VkPipeline&                       pipeline,
                                       vn::String&                       why,
                                       ContentPrograms::PipelineFailure& failure);

    /**
     * @brief Stores one resolved pipeline in the per-head memo under @p key and borrows it into this frame.
     *
     * @param key      The recipe key.
     * @param context  The frame head's resolution inputs (admissions receive the share).
     * @param handle   The pipeline's share.
     * @param pipeline Receives the resolved `VkPipeline`.
     */
    void storePipelineMemo(const PipelineLookupKey&                               key,
                           const ResolveContext&                                 context,
                           const std::shared_ptr<ContentPrograms::PipelineHandle>& handle,
                           VkPipeline&                                            pipeline);

    /**
     * @brief Stores one refused pipeline recipe in the per-head memo under @p key.
     *
     * @param key     The recipe key.
     * @param failure Which failure it was.
     * @param why     The sentence every command of this head receives.
     */
    void storePipelineFailure(const PipelineLookupKey&             key,
                              ContentPrograms::PipelineFailure      failure,
                              const vn::String&                     why);

    /**
     * @brief Gets the shared geometry plan for @p streams, reusing an entry's plan across passes and records of this head.
     *
     * @details
     * - The stream bindings of a live `GeometryEntry` are immutable while the entry lives, so a per-head memo keyed by
     *   the entry's address skips rebuilding and hashing the binding vector for every pass and every later record of
     *   the same geometry. The cache retires with the head (see @ref openHead).
     *
     * @param head    The frame head that owns the geometry plan table.
     * @param streams The resolved geometry entry whose stream bindings the plan describes.
     * @return The plan index inside @p head.
     */
    std::uint32_t geometryPlanForEntry(FrameHead& head, ContentGeometry::GeometryEntry& streams);

    /**
     * @brief Admits the distinct geometry descriptions a batch packet's batch-ABI recipes read.
     *
     * @details
     * - ONE RESIDENCY ADMISSION PER PACKET: deduplicates the geometry identities of the multi-record, selected
     *   recipes, records each record's unique-identity index, and admits the missing ones in one
     *   `ResidencyClaims::admitMany` table lock. Single-record recipes stay out of this book because they record
     *   through the legacy launcher below; the scratch tables keep their storage and retire by epoch. Each record
     *   then names its unique row, which `resolvedBatchGeometry` fills once on first use instead of every record
     *   asking the admissions memo and the geometry-plan memo again.
     *
     * @param batches     The packet's batch list (owns the descriptions the raw pointers borrow).
     * @param batch_span  Its batch recipes.
     * @param record_span Its records.
     * @param pass        The pass being planned (its selection filters transparent batches).
     * @param context     The frame head's resolution inputs (admissions and upload record are used).
     */
    void admitBatchGeometries(const vn::graphics::DrawBatchList&             batches,
                              std::span<const vn::graphics::DrawBatch>       batch_span,
                              std::span<const vn::graphics::DrawBatchRecord> record_span,
                              const vn::graphics::PassDraw&                  pass,
                              const ResolveContext&                          context);

    /**
     * @brief Resolves one admitted batch geometry's residency answer and head plan at most once per head.
     *
     * @details
     * - The admission pass already gave every record an index into the packet's unique geometries and filled each
     *   unique row's primitive count; the first record that names a valid unique row resolves its entry, refusal and
     *   shared geometry plan, and every later record of the packet reads those facts directly. A host-program recipe
     *   that falls back to legacy never reaches this path, so a fallback-only geometry pays no plan lookup.
     *
     * @param head         The frame head that owns the geometry plan table.
     * @param context      The frame head's resolution inputs (the admissions book answers the entry and refusal).
     * @param unique_index Index into this packet's unique geometries (see BatchAdmissionScratch).
     * @return The resolved facts for @p unique_index.
     */
    const BatchAdmissionScratch::GeometryResolution& resolvedBatchGeometry(FrameHead& head,
                                                                           const ResolveContext& context,
                                                                           std::uint32_t unique_index);

    /**
     * @brief Gets the content pipeline for one recipe, memoized once per head.
     *
     * @param program       The compiled program.
     * @param identity      The program's identity.
     * @param geometry      The geometry whose channel layout selects the pipeline.
     * @param variant       The variant the program was compiled under.
     * @param instanced     Whether the command reads an instance stream.
     * @param compatibility The target's pipeline compatibility.
     * @param topology      The draw's effective topology.
     * @param context       The frame head's resolution inputs (admissions and lock proof are used).
     * @param pipeline      Receives the resolved `VkPipeline` on success.
     * @param why           Receives the failure reason when the pipeline cannot be built.
     * @param failure       Receives which pipeline failure it was.
     * @return true when @p pipeline is a usable handle.
     */
    bool resolveContentPipeline(const ContentPrograms::ProgramEntry&                      program,
                                              const vn::graphics::ContentRef&                           identity,
                                              const vn::sptr<const vn::graphics::GeometryDescription>& geometry,
                                              const vn::graphics::ProgramVariant&                       variant,
                                              bool                                                      instanced,
                                              const RenderPassCompatibility&                            compatibility,
                                              vn::graphics::Topology                                    topology,
                                              const ResolveContext&                                     context,
                                              VkPipeline&                                               pipeline,
                                              vn::String&                                               why,
                                              ContentPrograms::PipelineFailure&                         failure);

    /**
     * @brief Resolves the content pipeline for a batch recipe's compact vertex layout.
     *
     * @details
     * - Same key shape as @ref resolveContentPipeline, but the layout arrives in the recipe's compact form and is
     *   filled straight into `pipeline_key_scratch_`, so no per-recipe layout vector is allocated or copied.
     *
     * @param program       The compiled program.
     * @param identity      The program's identity.
     * @param layout        The recipe's compact vertex-input layout.
     * @param variant       The variant the program was compiled under (must match the batch ABI).
     * @param compatibility The target's pipeline compatibility.
     * @param topology      The draw's effective topology.
     * @param context       The frame head's resolution inputs (admissions and lock proof are used).
     * @param pipeline      Receives the resolved `VkPipeline` on success.
     * @param why           Receives the failure reason when the pipeline cannot be built.
     * @param failure       Receives which pipeline failure it was.
     * @return true when @p pipeline is a usable handle.
     */
    bool resolveBatchPipeline(const ContentPrograms::ProgramEntry& program,
                              const vn::graphics::ContentRef&      identity,
                              const vn::graphics::DrawBatchLayout& layout,
                              const vn::graphics::ProgramVariant&  variant,
                              const RenderPassCompatibility&       compatibility,
                              vn::graphics::Topology               topology,
                              const ResolveContext&                context,
                              VkPipeline&                          pipeline,
                              vn::String&                          why,
                              ContentPrograms::PipelineFailure&    failure);

    /**
     * @brief Resolves @p pipeline from the key in `pipeline_key_scratch_` whose vertex layout the caller filled.
     *
     * @details
     * - Fills the recipe fields, filters the layout to what @p program reads, answers the per-head memo and, on a
     *   miss, asks `ContentPrograms::ensureContentPipeline` and stores the handle or its failure.
     *
     * @param program       The compiled program (its vertex inputs filter the layout).
     * @param identity      The program's identity.
     * @param variant       The variant the program was compiled under.
     * @param compatibility The target's pipeline compatibility.
     * @param topology      The draw's effective topology.
     * @param batch_draw    Whether the pipeline uses the batch draw-record ABI.
     * @param context       The frame head's resolution inputs (admissions and lock proof are used).
     * @param pipeline      Receives the resolved `VkPipeline` on success.
     * @param why           Receives the failure reason when the pipeline cannot be built.
     * @param failure       Receives which pipeline failure it was.
     * @return true when @p pipeline is a usable handle.
     */
    bool resolvePipelineKey(const ContentPrograms::ProgramEntry& program,
                            const vn::graphics::ContentRef&      identity,
                            const vn::graphics::ProgramVariant&  variant,
                            const RenderPassCompatibility&       compatibility,
                            vn::graphics::Topology               topology,
                            bool                                 batch_draw,
                            const ResolveContext&                context,
                            VkPipeline&                          pipeline,
                            vn::String&                          why,
                            ContentPrograms::PipelineFailure&    failure);

    /**
     * @brief Resolves the material entry for an explicit program variant.
     */
    void resolveTexturesForVariant(const vn::sptr<const vn::graphics::MaterialDescription>& material,
                                   const vn::graphics::ProgramVariant&                       variant,
                                   FrameHead&                                                head,
                                   std::uint32_t&                                            material_entry,
                                   ContentRefusal&                                           refusal,
                                   const ResolveContext&                                     context);

    /**
     * @brief Gets the full-screen pipeline for one recipe, memoized once per head.
     *
     * @param fragment      The compiled fragment program.
     * @param identity      The fragment program's identity.
     * @param vertex        The compiled engine full-screen vertex stage.
     * @param compatibility The destination's pipeline compatibility.
     * @param context       The frame head's resolution inputs (admissions and lock proof are used).
     * @param pipeline      Receives the resolved `VkPipeline` on success.
     * @param why           Receives the failure reason when the pipeline cannot be built.
     * @param failure       Receives which pipeline failure it was.
     * @return true when @p pipeline is a usable handle.
     */
    bool resolveFullscreenPipeline(const ContentPrograms::ProgramEntry& fragment,
                                                 const vn::graphics::ContentRef&      identity,
                                                 const ContentPrograms::ProgramEntry& vertex,
                                                 const RenderPassCompatibility&       compatibility,
                                                 const ResolveContext&                context,
                                                 VkPipeline&                          pipeline,
                                                 vn::String&                          why,
                                                 ContentPrograms::PipelineFailure&    failure);

    ContentPrograms& programs_;
    ContentGeometry& geometry_;
    ContentImages&   images_;
    /// Per-head memo tables: retired by epoch when FrameHead::frameSerial changes.
    detail::EpochTable<MaterialLookupKey, std::uint32_t, MaterialLookupHash>             material_entries_{};
    detail::EpochTable<ProgramLookupKey, ProgramMemoEntry, ProgramLookupHash>             program_entries_{};
    detail::EpochTable<PipelineLookupKey, PipelineMemoEntry, PipelineLookupHash>          pipeline_entries_{};
    /// One recipe key rebuilt in place so a steady lookup copies no layout vector into the table.
    PipelineLookupKey pipeline_key_scratch_{};
    /// Reusable binding key vector for FrameHead::geometryPlanFor.
    std::vector<FrameHead::GeometryBinding> geometry_bindings_scratch_{};
    /// Per-head geometry plan memo: one entry's stream bindings resolve once per head, across passes and records.
    detail::EpochTable<const ContentGeometry::GeometryEntry*, std::uint32_t, detail::PointerHash> geometry_plan_memo_{};

    BatchAdmissionScratch batch_admission_{};
    /// The head generation the memo tables describe (lagging until the first resolution of a new head).
    std::uint64_t memo_frame_serial_{ std::numeric_limits<std::uint64_t>::max() };
    /// Frame-wide sequential slot of the next batch record planned in this head (drives chunk splitting).
    std::uint64_t next_batch_record_slot_{ 0U };
    /// How many material declarations needed slot resolution (see materialResolutions).
    std::uint64_t material_resolutions_{ 0U };
    /// How many program lookups reached `ContentPrograms::ensureProgram` (see programResolutions).
    std::uint64_t program_resolutions_{ 0U };
    /// How many pipeline lookups reached `ensureContentPipeline` / `ensureFullscreenPipeline` (see pipelineResolutions).
    std::uint64_t pipeline_resolutions_{ 0U };
};

VN_BACKEND_VK_NS_END
