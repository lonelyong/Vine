#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentBatch.hpp>
#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/ContentRefusal.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/ImageInput.hpp>
#include <vine/graphics/MaterialDescription.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_BACKEND_VK_NS_BEGIN

class ContentCaches;
class ContentGeometry;
class ContentPrograms;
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
     * @brief Borrows @p caches' three content units.
     *
     * @param caches The device's caches (they outlive the driver that owns this planner).
     */
    explicit ContentPlanner(ContentCaches& caches) noexcept;

    ContentPlanner(const ContentPlanner&)            = delete;
    ContentPlanner& operator=(const ContentPlanner&) = delete;

  public:
    /**
     * @brief Resolves ONE CONTENT COMMAND into @p plan: its program, streams, pipeline and resolved state, building
     *        each on a miss.
     *
     * @details
     * - The single resolution the recorder and the warm-up share: "what does this command draw with" is answered here
     *   once, so a warm-up cannot build something the frame would not ask for (and vice versa).
     * - A command the pass' SELECTION excludes (see PassSelection) answers false with @p refusal untouched: the pass
     *   asked for the content's opaque set, so nothing failed - the empty plan is how the recorder skips it.
     *
     * @param command           The command to resolve.
     * @param pass              The pass drawing it (its program override and state are read).
     * @param default_program   The program content without one of its own is drawn with, or an empty handle.
     * @param compatibility     The target's pipeline compatibility (the attachment formats and the colour count).
     * @param plan              Receives what was resolved (cleared on entry).
     * @param refusal           Receives the reason a command could not be resolved, with its code and category.
     * @param held              The content lock (see `ContentLock::Lock`).
     * @param admissions        This frame's admissions (see `FrameAdmissions`): the geometry is admitted once per frame
     *                          and a key another driver is building is copied instead of waited for.
     * @param commands          The frame's command buffer: a stream that is not host-writable is copied here, at the
     *                          frame head (outside any rendering instance).
     * @param batch             The driver recording the uploads (see `ContentBatchId`).
     * @param tally             Receives the barriers the stream and texture copies recorded, or null.
     * @return true when the command can be recorded.
     */
    [[nodiscard]] bool planCommand(const vn::graphics::DrawItem&                                 command,
                                   const vn::graphics::PassDraw&                                 pass,
                                   const vn::sptr<const vn::graphics::ShaderProgramDescription>& default_program,
                                   const RenderPassCompatibility&                                compatibility,
                                   FrameHead::DrawPlan&                                          plan,
                                   ContentRefusal&                                               refusal,
                                   const ContentLock::Lock&                                      held,
                                   FrameAdmissions&                                              admissions,
                                   VkCommandBuffer                                               commands,
                                   ContentBatchId                                                batch,
                                   BarrierTally*                                                 tally = nullptr);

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
     * @param held              The content lock (see `ContentLock::Lock`).
     * @param admissions        This frame's book: the pipeline this resolves is borrowed for the frame's life.
     * @return true when the draw can be recorded.
     */
    [[nodiscard]] bool planFullscreen(const vn::graphics::DrawPacket&              draw,
                                      const vn::graphics::PassDraw&                pass,
                                      const RenderPassCompatibility& compatibility,
                                      FrameHead::DrawPlan&                         plan,
                                      ContentRefusal&                              refusal,
                                      const ContentLock::Lock&                     held,
                                      FrameAdmissions&                             admissions);

    /**
     * @brief Resolves one draw packet's texture bindings into @p plan, recording every upload that is missing on
     *        @p commands; the frame-level stand-in facts land on @p head.
     *
     * @details
     * - THE FRAME HEAD'S TEXTURE HALF: a slot the material names is uploaded here (the copy is legal only outside a
     *   rendering instance, which is where the head runs), and a slot it does not name answers the 1x1 stand-in with
     *   `present == false`. A texture the cache cannot serve is reported through @p refusal and stays absent.
     * - THE FRAME-LEVEL FACTS ARE THE HEAD'S: the stand-in's view and sampler and the shadow sampler are the same for
     *   every call of one frame, so they are resolved onto @p head and the recording reads them from there. The slots
     *   are per call and stay in @p plan.
     *
     * @param material   The material to resolve (its slots are read; null means "no material", everything absent).
     * @param commands   The frame's command buffer (uploads are recorded before any rendering instance begins).
     * @param head       The frame's head (its stand-in view/sampler and shadow sampler are (re)filled here).
     * @param plan       Receives the slots (cleared on entry).
     * @param refusal    Receives the first reason a texture could not be served (kept when already refused).
     * @param held       The content lock (see `ContentLock::Lock`).
     * @param batch      The driver recording the uploads (see `ContentBatchId`).
     * @param admissions This frame's book: every image entry served here is BORROWED for the frame's life.
     * @param tally      Receives the barriers the uploads recorded (see `BarrierTally`), or null.
     */
    void resolveTextures(const vn::sptr<const vn::graphics::MaterialDescription>& material,
                         VkCommandBuffer                                          commands,
                         FrameHead&                                               head,
                         FrameHead::DrawPlan&                                     plan,
                         ContentRefusal&                                          refusal,
                         const ContentLock::Lock&                                 held,
                         ContentBatchId                                             batch,
                         FrameAdmissions&                                         admissions,
                         BarrierTally*                                          tally = nullptr);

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
     * @param commands   The frame's command buffer (uploads are recorded here, outside any rendering instance).
     * @param head       The frame's stand-in and samplers (see @ref resolveTextures).
     * @param plan       Receives the import bindings (`plan.imports` / `plan.import_count`).
     * @param refusal    Receives the first reason an import is not bound.
     * @param held       The content lock (see `ContentLock::Lock`).
     * @param batch      The driver recording the uploads (see `ContentBatchId`).
     * @param admissions This frame's book: every image entry served here is BORROWED for the frame's life.
     * @param tally      Receives the barriers the uploads recorded, or null.
     */
    void resolveImports(std::span<const vn::graphics::ImageSource> inputs,
                        VkCommandBuffer                              commands,
                        FrameHead&                                   head,
                        FrameHead::DrawPlan&                         plan,
                        ContentRefusal&                              refusal,
                        const ContentLock::Lock&                     held,
                        ContentBatchId                               batch,
                        FrameAdmissions&                             admissions,
                        BarrierTally*                                tally = nullptr);

  private:
    ContentPrograms& programs_;
    ContentGeometry& geometry_;
    ContentImages&   images_;
};

VN_BACKEND_VK_NS_END
