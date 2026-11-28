#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <optional>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/raw_ptr.hpp>

#include "DepthRange.hpp"
#include "Node.hpp"
#include "PassSelection.hpp"
#include "Viewport.hpp"

VN_GRAPHICS_NS_BEGIN

class Camera;
class RenderPass;
class RenderTarget;
class Scene;

/**
 * @brief One row of a frame table: which pass runs, and the facts the engine knows about it.
 *
 * @details
 * - A DESCRIPTION, not a handle: everything is a copy of a value the pass or the engine's slot already holds,
 *   so a table can be handed to a log line, a test or a HUD without keeping anything alive (the two pointers
 *   are borrowed).
 * - What it deliberately does NOT carry: whether this pass presents a SURFACE - that is the surface's table
 *   (RenderArea); the engine draws whatever is registered, and "who this is for" is not its to know.
 */
struct VN_GRAPHICS_API PassRow {
    /// The registered pass this describes (identity: two tables of the same pass compare equal here).
    raw_ptr<const RenderPass> pass = nullptr;
    /// The order the engine runs it at (see PassDesc::order / PassStage): what decides where it sits in the frame.
    int order                      = 0;
    /// The pass' name (empty when it has none - a name is what makes a row grepable, see RenderPass::name).
    String name;
    /// The content it draws, or null (a content-agnostic pass: a full-screen pass, a HUD).
    raw_ptr<const Scene> content       = nullptr;
    /// The camera it draws through, or null (a fullscreen / screen-space pass).
    raw_ptr<const Camera> camera       = nullptr;
    /// Which layers of the content it draws (see RenderPass::setLayerMask), kAllLayers by default.
    ///
    /// Per pass rather than per frame, because it is the pass that decides what it draws: a frame with a
    /// shadow pass (casters only) and a main pass (everything) says so here, one row each.
    std::uint32_t layer_mask           = kAllLayers;
    /// Which of the content's commands it records (see PassSelection): `All` for a pass that writes colour, `Opaque`
    /// for one that writes a DEPTH map other passes read.
    ///
    /// The second half of "what this pass draws": the layer mask says which rows of the content, this says which
    /// class of surface — so a frame table states why a blended leaf appears in the picture and casts nothing.
    PassSelection selection{ PassSelection::All };
    /// The off-screen target it draws into, or null: the WINDOW (the default framebuffer).
    raw_ptr<const RenderTarget> target = nullptr;
    /// Whether it runs this frame. A disabled pass is LISTED (its row is part of the picture) and skipped.
    bool enabled                       = true;
    /// Whether it clears its target's COLOUR attachments before it draws (see AttachmentPolicy: the pass' own clear, not
    /// "a clear happened"). One of the two dimensions - @ref clears_depth is the other, and a pass may state either.
    bool clears_color                 = false;
    /// The colour attachment 0 is cleared to when @ref clears_color is true (linear, like every authored colour).
    Colorf clear_color{};
    /// Whether it clears the target's DEPTH attachment before it draws (a depth-only clear is `clears_color == false`
    /// and this true).
    bool clears_depth = false;
    /// The sub-rectangle of the target it draws into, or nullopt for the whole target.
    std::optional<Viewport> viewport;
    /// The depth band its draws are mapped into, or nullopt for the whole depth buffer (see DepthRange).
    ///
    /// A row with a band is a LAYER: its content sits at a chosen depth rather than at its real distance, so the
    /// target's depth is no longer a distance field. That is the fact a host reading the table needs in order to
    /// know why one pass draws over another.
    std::optional<DepthRange> depth_range;
    /// The identity each declared input names, spelled for a reader (`name:GBuffer`, `target:gbuffer`,
    /// `image:albedo#0`, `texture:D2 256x256`), in declaration order - see ImageInput::description.
    ///
    /// This is the WHOLE declaration list, so an input stated by object (a shadow map, an MRT g-buffer)
    /// appears here too. Text for reading: never a lookup key.
    std::vector<String> inputs;
    /// The name it publishes its result under, or empty (see RenderPass::setOutputName).
    String output;
    /// How long the last ANSWERED frame's record of this pass took, in microseconds.
    ///
    /// The one number here that describes the past rather than the future: a table cannot know what a pass will
    /// cost, and the useful answer to "which pass should I look at" is what the pass cost the last time it ran.
    /// WHICH FRAME: the last one `waitForFrame` answered - the frame `presentRecord().frame` names - not "the last one
    /// built". The number is measured by both halves on their own threads (see detail::PassCost) and published with
    /// the frame's answer, so it is whole by the time that frame is answered and a frame still in flight leaves it
    /// alone; with FrameThreading::EngineThread reading it before `waitForFrame` therefore answers the frame BEFORE the
    /// one just requested.
    /// Zero before this pass has ever run, and for a pass that did not run in that frame (a disabled one, or one
    /// registered since). A pass that REPLACED another answers 0 too, never the removed pass' number: the join is the
    /// row's registration ticket, not the node's address (a successor node is often handed its predecessor's block).
    /// WHAT THAT COST IS: the frame is compiled before it runs (see RenderEngine::buildFrameValue), so a pass'
    /// share of a frame is its hook, its inputs, its own description AND the expansion that collects the view it
    /// stated (see DrawListSource) - and not the wire announcements that follow (those are the backend's, see
    /// FrameCounters).
    std::uint64_t record_micros = 0;
};

/**
 * @brief A frame's table as the ENGINE compiled it: the passes it will announce, in announcement order.
 *
 * @details
 * - The answer to "what does a frame of this pipeline consist of", which used to have to be assembled from
 *   `passCount()` and pointer comparisons (or read out of a log after the fact). Every pass appears exactly
 *   once, in the engine's announcement order, with the facts about it - a test asserts on the SHAPE of a frame
 *   instead of on a count, and a host can print one line per pass without reaching into the engine's slots.
 * - This is the HOST-FACING snapshot (names, the last answered frame's record cost), not the backend-facing value it
 *   is compiled from: executeFrame takes a FrameDescription, whose pointers are borrowed and whose order is
 *   the announced priority. Both come from the same compile, so they cannot disagree about which pass ran;
 *   they differ in what each audience needs. A dependency-resolving executor may still reorder the entries
 *   (see RenderEngine::frameDescription), so this is a view of the engine's own scheduling input, not a
 *   second schedule.
 *
 * @see RenderEngine::frameTable
 */
struct VN_GRAPHICS_API FrameTable {
    /// The passes, in the order the engine announces them (two passes at one order keep registration order).
    std::vector<PassRow> passes;

    /** @brief Renders the table as the text a human reads.
     *
     * One line per pass, key=value pairs, so the result is greppable as well as readable: this is what a dev
     * switch prints and what a bug report carries. An empty table says so in one line.
     *
     * @note
     * - The TEXT is for humans and is not a parsing contract; the fields above are. That is also why the colour it
     *   prints is spelled in the space it holds (`clear=linear(...)`): the sentence has to be unambiguous to a reader,
     *   a machine reads @ref PassRow::clear_color instead.
     *
     * @return The table, UTF-8, lines separated by '\n' (no trailing newline).
     */
    [[nodiscard]] String describe() const;
};

VN_GRAPHICS_NS_END
