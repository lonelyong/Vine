#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentBatch.hpp>
#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/ContentPrograms.hpp>
#include <vine/backend_vk/internal/ContentRefusal.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/backend_vk/internal/EpochTable.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>
#include <vine/graphics/ContentId.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/ImageInput.hpp>
#include <vine/graphics/MaterialDescription.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_BACKEND_VK_NS_BEGIN

class ContentCaches;
class ContentGeometry;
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
     * @param plan              Receives what was resolved (cleared on entry).
     * @param refusal           Receives the reason the draw could not be resolved, with its code and category.
     * @param context           The frame head's shared resolution inputs: its lock proof and admissions book are
     *                          used (the command buffer / batch / tally are for the content verbs).
     * @return true when the draw can be recorded.
     */
    [[nodiscard]] bool planFullscreen(const vn::graphics::DrawPacket&              draw,
                                      const vn::graphics::PassDraw&                pass,
                                      const RenderPassCompatibility& compatibility,
                                      FrameHead::DrawPlan&                         plan,
                                      ContentRefusal&                              refusal,
                                      const ResolveContext&                        context);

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
     *   with the command count.
     *
     * @return The cumulative count of `ensureProgram` calls (successful or refused).
     */
    std::uint64_t programResolutions() const noexcept;

    /**
     * @brief Gets how many content-pipeline lookups this planner performed over its lifetime (its per-head memo's misses).
     *
     * @details
     * - THE WITNESS FOR ONE PIPELINE RESOLUTION PER PIPELINE RECIPE PER HEAD (`G11`): the memo keys on the program,
     *   variant, instance flag, topology, target compatibility and geometry layout, so ten thousand placements with
     *   the same vertex layout and state rebuild one pipeline key and look the pipeline up once.
     *
     * @return The cumulative count of `ensureContentPipeline` calls (successful or refused).
     */
    std::uint64_t pipelineResolutions() const noexcept;

    /**
     * @brief Resolves a full-screen pass' IMPORTED inputs, in declaration order, into the bindings after its source.
     *
     * @details
     * - THE DECLARATION DECIDES WHAT IS BOUND, THE SOURCE DECIDES WHERE: the imported textures of the pass' input
     *   list take the sampler bindings the source's picture set leaves free. The RECORDER places them, because it is
     *   the party that knows the picture set; this verb resolves each texture the way a material slot is resolved:
     *   uploaded (or found resident) on the frame's command buffer, its entry borrowed for the frame, its declared
     *   sampler state built when it names one. The recording path therefore reads a value and asks no cache (`C3`).
     * - THE SPAN IS THE CAP: a full-screen set offers `kFullscreenSamplerBindings` sampler bindings in total, so a
     *   pass declaring more imports than that is refused here (`vk.content.screen_import_skipped`) and the extras
     *   sample the stand-in - a declaration past the ABI's span is never silently satisfied.
     * - ONE ABSENT SLOT IS NOT A SKIPPED DRAW (the material path's rule): a texture the cache cannot serve, or one
     *   that is not complete yet, stays the stand-in and the refusal names the cause.
     *
     * @param inputs     The pass' declared inputs, resolved for this frame (`FrameDescription::Pass::inputs`).
     * @param head       The frame's stand-in and samplers (see @ref resolveTextures).
     * @param plan       Receives the import bindings (`plan.imports` / `plan.import_count`).
     * @param refusal    Receives the first reason an import is not bound.
     * @param context    The frame head's shared resolution inputs: the lock proof, command buffer, batch,
     *                   admissions book and barrier tally.
     */
    void resolveImports(std::span<const vn::graphics::ImageSource> inputs,
                        FrameHead&                                   head,
                        FrameHead::DrawPlan&                         plan,
                        ContentRefusal&                              refusal,
                        const ResolveContext&                        context);

  private:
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

        friend bool operator==(const ProgramLookupKey&, const ProgramLookupKey&) noexcept = default;
    };

    struct ProgramLookupHash {
        std::size_t operator()(const ProgramLookupKey& key) const noexcept;
    };

    struct PipelineLookupKey {
        vn::graphics::ContentRef        program{};
        const RenderPassCompatibility*  compatibility{ nullptr };
        std::uint32_t                   variant{ 0U };
        vn::graphics::Topology          topology{ vn::graphics::Topology::Triangles };
        bool                            instanced{ false };

        friend bool operator==(const PipelineLookupKey&, const PipelineLookupKey&) noexcept = default;
    };

    struct PipelineLookupHash {
        std::size_t operator()(const PipelineLookupKey& key) const noexcept;
    };

    /// One resolved content pipeline plus the snapshots that verify the memo key still describes the request.
    struct PipelineMemoEntry {
        VkPipeline                pipeline{ VK_NULL_HANDLE };
        VertexLayoutKey           geometry_layout{};
        RenderPassCompatibility   compatibility{};
        std::weak_ptr<const void> handle{};
        const FrameAdmissions*    borrowed_by{ nullptr };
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
    [[nodiscard]] ContentPrograms::ProgramEntry* resolveProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description,
                                                                const vn::graphics::ProgramVariant&                           variant,
                                                                vn::String&                                                   why,
                                                                const ContentLock::Lock&                                      held);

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
    [[nodiscard]] bool resolveContentPipeline(const ContentPrograms::ProgramEntry&                      program,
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

    ContentPrograms& programs_;
    ContentGeometry& geometry_;
    ContentImages&   images_;
    /// Per-head memo tables: retired by epoch when FrameHead::frameSerial changes.
    detail::EpochTable<MaterialLookupKey, std::uint32_t, MaterialLookupHash>             material_entries_{};
    detail::EpochTable<ProgramLookupKey, ContentPrograms::ProgramEntry*, ProgramLookupHash> program_entries_{};
    detail::EpochTable<PipelineLookupKey, PipelineMemoEntry, PipelineLookupHash>          pipeline_entries_{};
    /// The head generation the memo tables describe (lagging until the first resolution of a new head).
    std::uint64_t memo_frame_serial_{ std::numeric_limits<std::uint64_t>::max() };
    /// How many material declarations needed slot resolution (see materialResolutions).
    std::uint64_t material_resolutions_{ 0U };
    /// How many program lookups reached `ContentPrograms::ensureProgram` (see programResolutions).
    std::uint64_t program_resolutions_{ 0U };
    /// How many pipeline lookups reached `ContentPrograms::ensureContentPipeline` (see pipelineResolutions).
    std::uint64_t pipeline_resolutions_{ 0U };
};

VN_BACKEND_VK_NS_END
