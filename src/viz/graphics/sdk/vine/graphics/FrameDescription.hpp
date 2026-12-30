#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>

#include "AttachmentPolicy.hpp"
#include "CameraSnapshot.hpp"
#include "DepthRange.hpp"
#include "DrawBatch.hpp"
#include "DrawItem.hpp"
#include "DrawKind.hpp"
#include "ImageInput.hpp"
#include "Light.hpp"
#include "LightSet.hpp"
#include "Node.hpp"
#include "PassSelection.hpp"
#include "StateResolution.hpp"
#include "View.hpp"
#include "Viewport.hpp"

VN_GRAPHICS_NS_BEGIN

class Camera;
class DrawListSource;
class Light;
class RenderBackend;
class RenderPass;
class RenderTarget;

/**
 * @brief ONE DRAW PACKET of a pass: the VIEW it draws, whose content answers it, and what a backend records.
 *
 * @details
 * - The value a pass produces instead of CALLING the backend (see PassDraw): the pass states a view, and the frame's
 *   EXPANSION (see `expandFrame`) turns that view into the command list a backend records. Splitting the two is what
 *   makes a frame a REQUEST first and an answer second - the collection is O(drawables) and the request is
 *   O(passes), so the step that costs has a name, a value boundary and a thread of its own (see
 *   `.ai/design/graphics-threading.md`).
 * - ONE PACKET IS A REQUEST, NOT A SUBMISSION: a value carries one view's whole list (@ref commands), so a pass
 *   that draws N drawables through one view issues ONE packet and N `DrawItem`s - and one packet is what a backend
 *   records as N submissions. `FrameCounts::draw_packets` counts these (one per pass and view), `FrameCounts::draws`
 *   counts the items - the number a profiler calls a draw call - so neither word can be read as the other
 *   (see `.ai/memory/glossary.md`).
 * - Everything in a REQUEST is a value or an identity: the camera is a snapshot (see CameraSnapshot), the view is a
 *   rectangle plus a layer mask, and `content` is the thing to ask (see DrawListSource). Nothing in it is a live
 *   scene read, which is what lets the request be built on one thread and answered on another.
 * - A description a HOST builds by hand may carry @ref commands directly (the backend's own tests and an owned
 *   frame do): the expansion leaves such a packet alone, so "a list I already have" and "a view to collect" are two
 *   spellings of the same fact, and the second one is free.
 *
 * @note
 * - Why the ORDER is not here: the old wire made the backend infer meaning from call order (state setters as
 *   the open scope's attribute; viewport / lights consumed by the NEXT draw). A description has no order -
 *   which state belongs to a pass and which to one draw is the SHAPE of these structs (PassDraw's
 *   fields belong to the pass, DrawPacket's to this packet), so the rules cannot be broken by calling
 *   something at the wrong moment.
 */
struct VN_GRAPHICS_API DrawPacket {
    /// Which of the two drawings this packet issues (see DrawKind: one value names the fact here, on the pass
    /// that declared it, and in the pipeline key that records it).
    DrawKind kind = DrawKind::Scene;
    /// The view this draw is projected, lit and collected with, as a VALUE taken when the pass described itself.
    ///
    /// Its camera half carries `present == false` when the pass issues NO draw at all (there is no view to build),
    /// which is what a pass with no camera or no program says by leaving it default. Taken once here, so one frame's
    /// culling, projection and shading cannot see a camera that moved in between; its area is the device-pixel
    /// rectangle the collection needs (see View), never the backend's viewport - that is @ref PassDraw::viewport, a
    /// different question asked a stage later.
    View view{};
    /// Scene packet: WHOSE commands this packet issues (see DrawListSource).
    ///
    /// The frame's expansion asks it for the list behind @ref view, so a host that hands a view does not also have to
    /// collect. Null (or a description that already carries @ref commands) means nothing is collected.
    rptr<const DrawListSource> content = nullptr;
    /// Scene packet: the commands this packet issues, collected for THIS frame's picture shape.
    ///
    /// FILLED BY THE EXPANSION from @ref content (or carried by a hand-built description). Shared rather than copied:
    /// every pass of a frame usually draws the same command list, and the collection is memoised per view (see
    /// DrawListSource), so one description per pass holds a handle to the same list.
    std::shared_ptr<const std::vector<DrawItem>> commands;
    /// Scene packet: the batch selection this packet issues instead of @ref commands.
    ///
    /// MUTUALLY EXCLUSIVE WITH @ref commands: expansion fills exactly one of the two, selected before collection from
    /// the backend's `Features::Feature::BatchedDraws` capability and the source's answer. A hand-built description
    /// may carry either payload; a full-screen packet carries neither.
    std::shared_ptr<const DrawBatchList> batches;
    /// Fullscreen packet: the target whose colour attachments the full-screen program samples.
    rptr<RenderTarget> source = nullptr;
    /// Fullscreen packet: the fragment program to draw the source through, as the ONE value it is
    /// (see ShaderProgramDescription); null means no draw.
    ///
    /// The frame carries the program's TEXT, identity and revision, never a live `ShaderProgram` object - the
    /// same value-channel rule every other content fact follows. A hand-built description states this value
    /// directly (`program->description()`); there is no second spelling to fall back from.
    sptr<const ShaderProgramDescription> program_description;
    /// The lights this packet announces, as VALUES taken when the pass described itself (see LightValue).
    ///
    /// THE ONE CHANNEL: a frame carries numbers, never `Light` objects, so a light edited on the content thread
    /// cannot change what a frame that is already described draws. THE SET IS SHARED, NOT COPIED PER PASS: the scene
    /// builds it once (`Scene::lightSet`) and every pass of a frame holds the same `shared_ptr`, so N passes cost one
    /// value and a steady frame copies nothing (`G10`). Null means "announce nothing" and an engaged-but-empty set
    /// means "there are none" (which is what restores a backend's default light) - two different statements, which is
    /// why the field is nullable.
    sptr<const LightSet> light_values;
};

/**
 * @brief What ONE PASS draws this frame: its target, the state it draws with, and its draw packets.
 *
 * @details
 * - A DIFFERENT CONCEPT FROM PassDesc, and named so it cannot be confused with it: a PassDesc is the DECLARATION
 *   a pass IS (authored, persists across frames, what RenderEngine::applyPlan adopts), while a PassDraw is what that
 *   pass ISSUES on one frame (filled by RenderPass::describe, valid until the compile reuses its storage).
 * - The pass' own half, as opposed to the facts the ENGINE owns about a pass (its identity, its order, its resolved
 *   inputs), which belong to the frame's row rather than to the pass. Splitting them that way is what lets a pass
 *   describe itself without knowing where in the frame it sits.
 *
 * @note The frame-level container is @ref FrameDescription, which carries one of these per pass next to the three
 *       facts the engine owns (identity, order, resolved inputs).
 */
struct VN_GRAPHICS_API PassDraw {
    /// The off-screen target this pass draws into; null = the presenting surface (the default framebuffer).
    rptr<RenderTarget> target = nullptr;
    /// The sub-rectangle of the target it draws into, or nullopt for the whole of it.
    std::optional<Viewport> viewport;
    /// The depth band this pass' draws are mapped into, or nullopt for the whole buffer (see DepthRange).
    std::optional<DepthRange> depth_range;
    /// The clear it announces before it draws, or nullopt to announce NONE (a pass that clears nothing must not
    /// claim to: see AttachmentPolicy).
    std::optional<AttachmentPolicy> attachment_policy;
    /// This pass' state for the content it draws (see RenderPass::state).
    PassRenderState state{};
    /// Which of a packet's commands this pass records (see PassSelection), as the declaration stated it.
    ///
    /// A PASS FACT, like @ref state and @ref program_override_description: the selection travels with the pass and the
    /// shared command lists stay untouched, so a depth pass that wants only the surfaces which occlude costs no copy
    /// of the list the colour passes draw (the same trade, for the same reason - see @ref program_override_description).
    PassSelection selection{ PassSelection::All };
    /// The program this pass draws ALL of its content with, as the ONE value it is (see ShaderProgramDescription),
    /// or null for per-geometry programs (see PassDesc::program).
    ///
    /// THE BACKEND APPLIES IT, the way it applies @ref state: the pass states the override ONCE and the draw list
    /// stays the shared, immutable list it was collected as. Rewriting every command's program instead cost a
    /// command-sized copy (allocation + memcpy + three refcounts per command) on every frame the override existed -
    /// the same trade the rasterisation override already made (see StateResolution.hpp's resolveRenderState).
    /// The frame carries the program's TEXT, identity and revision, never a live `ShaderProgram` object.
    sptr<const ShaderProgramDescription> program_override_description;
    /// The draw packets, in the order they happen. Empty is a real answer: a pass that announces its target and
    /// state but has nothing to draw with (no camera, no program) issues no packet, and does NOT become a draw of
    /// something else.
    ///
    /// There is deliberately no aspect here: the picture's shape belongs to the CAMERA a packet names (see Camera),
    /// which is what the projection, the culling and the picking ray all read - so a description carries no shape
    /// of its own that could disagree with the one the picture is drawn with.
    std::vector<DrawPacket> packets;
};

/**
 * @brief ONE FRAME, as a value: every enabled pass with everything it issues, in the order announced.
 *
 * THE FRAME IS ALREADY A VALUE INSIDE THE ENGINE (compileFrame() decides the order, the wiring and the
 * problems), so this is that value in the form a backend consumes - see `.ai/design/graphics-architecture.md`:
 * the engine assembles it BEFORE anything is dispatched, and a backend can then run a whole frame without the
 * flat announce-call sequence (RenderFrameExecutor::executeFrame).
 *
 * @note
 * - This is an EPHEMERAL, BORROWED snapshot, not an owned or serialisable frame value: every pointer and span
 *   inside it is borrowed from its producer and is valid only until the next compile (the engine reuses its
 *   storage) or - at the executor boundary - for the duration of executeFrame(). A consumer that needs the
 *   frame later copies what it keeps; this is not a command buffer.
 * - THE ORDER IS THE EXECUTION ORDER. The entries come in the order the engine's scheduler produced (a
 *   stable topological sort: dependencies first, announcement order as the priority inside a tier, PassStage
 *   as the tie-break), and a backend materializes that order without reordering it. A cyclic component never
 *   reaches this value: the engine removes it and reports it once (see DiagnosticCategory::ContentSkipped).
 *
 * A PASS THAT ISSUES NOTHING IS STILL AN ENTRY. "This pass ran and had nothing to issue" is a fact of the frame
 * (its scope opens and closes, the backend keys per-pass retained state by it), and it is a DIFFERENT fact from
 * "this pass did not run at all" (disabled, or removed): the first is an entry with no @ref Pass::draw,
 * the second is no entry. Confusing the two is what made an empty draw packet look like a drawing of nothing.
 *
 * WHAT IT COSTS TO BUILD: nothing is collected here that the frame was not going to compute anyway - a pass
 * describes itself (RenderPass::describe) and the engine adds the three facts it owns (identity, order, resolved
 * inputs). A steady frame reuses this object's storage.
 */
struct VN_GRAPHICS_API FrameDescription {
    /** @brief One pass of a frame: what the ENGINE knows about it, and what the pass says about itself. */
    struct Pass {
        /// The pass (its identity: what a backend keys retained per-pass state by - the one object two passes never
        /// share, whatever else they have in common).
        rptr<const RenderPass> pass = nullptr;
        /// Where this pass stacks in its target (the explicit pipeline order its declaration gave).
        int order                      = 0;
        /// What its declared inputs resolved to this frame, in declaration order (ImageSource::Kind::None where
        /// nothing produced it) - exactly what the pass and the backend are handed, and the shape the backend binds
        /// the pass' sampled inputs from.
        std::vector<ImageSource> inputs;
        /// What the pass draws this frame, or nullopt when it issues NOTHING AT ALL (a scene pass with no scene,
        /// a full-screen pass with no resolved source): the scope still opens, and no attribute of it - not even its
        /// target - is announced.
        std::optional<PassDraw> draw;
    };

    /// The passes of this frame, in EXECUTION order (one entry per ENABLED pass; see @ref Pass::draw).
    /// The engine's scheduler produced it, and a backend runs it as it stands.
    std::vector<Pass> passes;
};

/**
 * @brief The frame value for ONE pass a host drives itself: identity, order, resolved inputs, description.
 *
 * The spelling RenderPass::execute() hands a backend (see RenderFrameExecutor::executeFrame), and the reason the SDK
 * needs no second wire: a host that drives one pass is running a frame with one pass in it, so it builds the same
 * value the engine builds for a whole frame and there is nothing left that could reach a backend in another order.
 *
 * @param pass        The pass (its identity; borrowed like every value in this module).
 * @param order       Where the pass stacks in its target (0 for a host driving one pass).
 * @param inputs      What its declared inputs resolved to, or empty (nothing resolved them).
 * @param description What the pass issues, or nullopt when it issues nothing at all (see Pass).
 * @return The frame to hand to RenderFrameExecutor::executeFrame.
 */
FrameDescription VN_GRAPHICS_API singlePassFrame(rptr<const RenderPass> pass,
                                                 int                       order,
                                                 std::vector<ImageSource>  inputs,
                                                 std::optional<PassDraw>   description);

/**
 * @brief Whether @p description is a draw packet a recorder ISSUES (see FrameCounts::draw_packets).
 *
 * @details
 * - THE ONE DEFINITION the counts and the recorder share. A packet is issued when its own value says so - it is
 *   NOT about the GPU commands inside it (one drawable is one command whatever its primitives):
 *   - a packet with no camera (`view.present == false`) issues nothing - the pass said it has no view to build;
 *   - a full-screen packet needs a program value (`program_description`) - without one there is nothing to run;
 *   - a scene packet needs commands - an empty list draws nothing.
 * - IT IS INLINE ON PURPOSE: a predicate over a value header must not become an exported symbol every backend links
 *   against, and it is what keeps "which packet counts" a single sentence instead of one per caller.
 *
 * @param description The draw packet as a frame describes it.
 * @return true when @p description is a packet a recorder issues.
 */
inline bool packetDraws(const DrawPacket& description) noexcept
{
    if (!description.view.present()) {
        return false;
    }
    if (description.kind == DrawKind::Fullscreen) {
        return description.program_description != nullptr;
    }
    return (description.commands != nullptr && !description.commands->empty()) ||
           (description.batches != nullptr && !description.batches->empty());
}

/**
 * @brief Whether @p draw has an EFFECT in its pass: at least one draw packet, or an announced clear.
 *
 * @details
 * - A PASS WITH NO PACKETS IS NOT AUTOMATICALLY EMPTY: a pass that announces a clear clears its target even when it
 *   draws nothing, so it is a real pass a recorder enters and a frame counter counts (see FrameCounters::passes).
 *   A pass with neither is skipped - it would open a scope with no effect.
 * - A pass whose `draw` is absent entirely (`FrameDescription::Pass::draw == nullopt`) is NOT this function's business:
 *   it announced nothing, not even its target (see Pass).
 *
 * @param draw The pass' description.
 * @return true when the pass draws something or clears something.
 */
inline bool passHasEffect(const PassDraw& draw) noexcept
{
    if (draw.attachment_policy.has_value()) {
        return true;
    }
    for (const DrawPacket& description : draw.packets) {
        if (packetDraws(description)) {
            return true;
        }
    }
    return false;
}

/**
 * @brief The COUNTS a frame asks for: the passes that have an effect, their draw packets, and the draws inside them.
 *
 * @details
 * - ONE PLACE COMPUTES IT (`frameCountsOf`, below), so the prepare report and a recorded frame apply the same
 *   rule. They answer different questions when a pass cannot be built: this value is the ASKED workload (a pass
 *   whose target cannot be built still counts), while a recorded frame's `FrameCounters` counts the scopes that ran.
 * - THREE NUMBERS, THREE QUESTIONS: `passes` counts the passes with an effect, `draw_packets` counts the requests
 *   those passes issue (one per pass and view, see DrawPacket), and `draws` counts the `DrawItem`s those packets
 *   submit - the number a profiler calls a draw call. A pass that draws fifty drawables through one view issues ONE
 *   packet whose `draws` is FIFTY.
 * - IT IS THE ASKED WORKLOAD, not what a backend managed to build: a pass whose target cannot be built still counts
 *   here, and the report's `halves` / `pipelines` / ... are what say how much of it became objects.
 * - ONE WIDTH FOR ONE COUNT: all three are `std::uint64_t`, the width `FrameCounters` and `FrameResult` use, so the
 *   asked workload and the recorded frame can be compared without a cast and neither can saturate silently.
 */
struct VN_GRAPHICS_API FrameCounts {
    std::uint64_t passes{ 0 };       ///< Passes that draw something or clear something.
    std::uint64_t draw_packets{ 0 }; ///< Draw packets those passes issue (one per pass and view).
    std::uint64_t draws{ 0 };        ///< Draw items those packets submit (a full-screen packet submits one).
};

/**
 * @brief Gets how many draws ONE packet submits (0 when it issues nothing).
 *
 * @details
 * - The one definition used to fill `FrameCounts::draws`: a scene packet submits its command list's size, a
 *   full-screen packet submits one full-screen draw.
 *
 * @param description The draw packet as a frame describes it.
 * @return The draws it submits.
 */
inline std::uint64_t drawItemsOf(const DrawPacket& description) noexcept
{
    if (!packetDraws(description)) {
        return 0U;
    }
    if (description.kind == DrawKind::Fullscreen) {
        return 1U;
    }
    if (description.commands != nullptr && !description.commands->empty()) {
        return static_cast<std::uint64_t>(description.commands->size());
    }
    if (description.batches != nullptr) {
        return static_cast<std::uint64_t>(description.batches->records().size());
    }
    return 0U;
}

/**
 * @brief Computes the counts @p frame asks for (see FrameCounts).
 *
 * @param frame The frame value a backend is handed.
 * @return The passes with an effect, their draw packets and their draws.
 */
inline FrameCounts frameCountsOf(const FrameDescription& frame) noexcept
{
    FrameCounts counts;
    for (const FrameDescription::Pass& entry : frame.passes) {
        if (!entry.draw.has_value()) {
            continue; // it announced nothing at all - not even a target (see Pass)
        }
        std::uint64_t packets = 0U;
        std::uint64_t draws   = 0U;
        for (const DrawPacket& description : entry.draw->packets) {
            if (!packetDraws(description)) {
                continue;
            }
            ++packets;
            draws += drawItemsOf(description);
        }
        if (packets == 0U && !entry.draw->attachment_policy.has_value()) {
            continue; // no effect: nothing drawn, nothing cleared
        }
        ++counts.passes;
        counts.draw_packets += packets;
        counts.draws += draws;
    }
    return counts;
}

VN_GRAPHICS_NS_END
