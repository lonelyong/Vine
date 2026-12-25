#pragma once
#include "graphics_global.hpp"

#include <optional>
#include <span>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>

#include "DepthPolicy.hpp"
#include "DepthRange.hpp"
#include "DepthView.hpp"
#include "FrameDescription.hpp"
#include "ImageInput.hpp"
#include "ImageRef.hpp"
#include "PassDesc.hpp"
#include "PresentTarget.hpp"
#include "Sampler.hpp"
#include "StateResolution.hpp"
#include "Viewport.hpp"

VN_GRAPHICS_NS_BEGIN

class Camera;
class RenderBackend;
class RenderTarget;
class Scene;
class ShaderProgram;

namespace detail
{

struct PassNode;

} // namespace detail

/**
 * @brief One rendering stage: its declaration (a PassDesc, stored once) plus the execution facts a frame resolved.
 *
 * @details
 * - ONE FACT, ONE STORAGE. The pass IS its declaration: every accessor below reads or writes a field of declaration(), and a
 *   descriptor stated through `RenderEngine::applyPlan` is adopted as-is (see declaration()). There is no second
 *   copy of the clear colour, the camera, the inputs or the layer mask to keep in step, so "the value form and the
 *   node form disagree" is not a defect this type can have.
 * - WHAT IS NOT HERE: the facts the FRAME produces - the transient target a compile resolved, the measured record
 *   time - belong to the engine's slot. A pass that declares a transient target still draws into the target the compile
 *   handed it (see renderTarget()).
 * - ONE NODE TYPE, TWO READINGS: `PassDesc::kind` decides what this node describes (see describe) and whether it
 *   writes (see writesTarget); there is no class per kind and no subclass hook. A host writes a declaration
 *   (`PassDesc`), never a pass class; the engine builds the one node the declaration asks for, so a graph and its
 *   picture cannot disagree about which kind is live.
 * - THREAD [CONTENT THREAD] (default): a pass node and every accessor here are content-thread state. The frame's
 *   content half compiles on the content thread and writes the execution facts (`resolved_target_`, `draw_size_`,
 *   `source_`), while `applyPlan` / `bindPassContent` rewrite the declaration between frames; both use the engine's
 *   pass-table lock only for the table itself. A handle returned by `RenderEngine::pass()` / `passFor()` is a shared
 *   handle to that node, not a snapshot: reading a node from another thread while a frame compiles or a plan edits it
 *   is a data race (out of contract). Cross-thread inspection reads a published value (`RenderEngine::frameTable()`,
 *   `FrameDescription`) instead.
 *
 * @note
 * - Naming: this is an engine-level rendering STAGE (an OSG render stage, a VulkanSceneGraph view + target + clear
 *   policy), NOT a Vulkan render pass. Several passes targeting one framebuffer are recorded into one backend render
 *   pass; the backend owns that distinction.
 */
class VN_GRAPHICS_API RenderPass final {

  public:
    /**
     * @brief Constructs an empty Scene-kind pass (a declaration adopted through the engine sets its kind).
     */
    RenderPass();
    ~RenderPass();

  public:
    /**
     * @brief Gets the declaration this pass IS.
     *
     * @details
     * - The single storage of everything the pass states: kind, camera, content, target, inputs, clear policy, state,
     *   layer mask and the per-frame hook.
     *
     * @return The declaration (valid until the next adoption of a declaration).
     */
    const PassDesc& declaration() const noexcept
    {
        return desc_;
    }

    /**
     * @brief Gets the pass name.
     *
     * @return The name used by diagnostics and the frame plan (empty when never set).
     */
    String name() const
    {
        return desc_.name;
    }

    /**
     * @brief Gets how this pass executes (see DrawKind).
     *
     * @return The declaration's kind (the one field that selects the node's reading).
     */
    DrawKind kind() const noexcept
    {
        return desc_.kind;
    }

    /**
     * @brief Gets the content scene this pass draws.
     *
     * @details
     * - Null is how a content-less Scene pass states itself, and it announces NOTHING at all - not even the target
     *   it declared (see describe), so it writes nothing either (see writesTarget).
     *
     * @return The scene (null announces nothing).
     */
    rptr<Scene> content() const noexcept
    {
        return desc_.content.get();
    }

    /**
     * @brief Gets the target this pass draws into.
     *
     * @details
     * - The EFFECTIVE target: an explicit target as declared, the target the compile resolved for a transient
     *   declaration, or null for the window (see Target / resolvedTarget).
     *
     * @return The target, or null for the window / the frame's own presented image.
     */
    rptr<RenderTarget> renderTarget() const noexcept
    {
        return resolved_target_ != nullptr ? resolved_target_.get() : desc_.target.target();
    }

    /**
     * @brief Gets the depth image this pass draws against, when it states one.
     *
     * @details
     * - THE DECLARATION'S OWN VALUE: nullopt when the pass states no depth view (its target's own depth / no
     *   statement); an engaged view is the statement the pass made, including an invalid one ("draw no borrowed
     *   depth", see DepthView).
     *
     * @return The stated view, or nullopt when the pass states none.
     */
    std::optional<DepthView> depthView() const noexcept
    {
        return desc_.depth_view;
    }

    /**
     * @brief Gets the camera this pass draws through.
     *
     * @details
     * - A camera is the view a draw packet needs, so without one the pass issues NO draw - and a Scene pass with
     *   content and a target still announces its clear, which makes it a clear-only pass rather than a pass that does
     *   nothing (see writesTarget).
     *
     * @return The camera (null issues no draw).
     */
    rptr<Camera> camera() const noexcept
    {
        return desc_.camera.get();
    }

    /**
     * @brief Gets one attachment's clear colour (attachment 0 unless one is named).
     *
     * @details
     * - ONE SOURCE: the `AttachmentPolicy` this pass states, or the module's defaults for a pass that states none
     *   (see AttachmentPolicy::defaultClearColor). A pass that states the default policy and one that states nothing
     *   therefore answer the same colour - the difference between them is whether the pass ANNOUNCES a clear, not
     *   what a Clear would write.
     * - Attachments 1 and beyond are not that value: an unstated attachment is transparent black, so a consumer can
     *   tell "nothing drawn here" from data (see AttachmentPolicy).
     *
     * @param attachment Colour attachment index (0 = the first, the default).
     * @return The LINEAR colour stated for that attachment, or transparent black for an unstated one past the first.
     */
    Colorf clearColor(int attachment = 0) const;

    /**
     * @brief Returns whether this pass asks for a CLEARED DEPTH attachment.
     *
     * @details
     * - A REQUEST, not the state - hence "should" rather than the is/has prefix: what a target can express is the
     *   target's fact, and a backend that cannot honour the request reports it (see DiagnosticCategory).
     * - The DEPTH half of the pass' clear; the colour half is isClearEnabled, and the two are INDEPENDENT, so a HUD
     *   overlay can reset the whole depth attachment and keep the colour picture underneath (see
     *   AttachmentPolicy::depthOnly - a clear covers the whole attachment, not only the pass' viewport).
     * - Unstated, the KIND's policy answers: a Scene pass clears both attachments, a Fullscreen pass neither. A pass
     *   that states a policy answers its own flag - clearing no colour does NOT imply clearing no depth.
     *
     * @return True when this pass asks for a cleared depth buffer.
     */
    bool shouldClearDepth() const noexcept;

    /**
     * @brief Returns whether this pass asks for CLEARED COLOUR attachments.
     *
     * @details
     * - The COLOUR half of the pass' clear; the depth half is shouldClearDepth, `attachmentPolicy()` states both, and a
     *   pass that asks for neither announces no clear at all.
     *
     * @return True when the pass clears its colour attachments (the default for a Scene pass, never for a Fullscreen
     *         pass: a composite draws over what is already there).
     */
    bool isClearEnabled() const noexcept;

    /**
     * @brief Returns how this pass's content handles depth (the pass' own policy).
     *
     * @return `state().depth` (DepthPolicy::TestAndWrite by default), which is what content that authored no depth
     *         state of its own gets (see resolveRenderState).
     */
    DepthPolicy depthPolicy() const noexcept
    {
        return desc_.state.depth;
    }

    /**
     * @brief What this pass says about the state of the content it draws - the DECLARATION'S OWN value.
     *
     * @details
     * - The pass side of the state priority table, handed over as one value: the declaration states it
     *   (`PassDesc::state`), the frame carries the same value (`PassDraw::state`), and a backend folds it over what
     *   each command authored (`resolveRenderState`). Nothing translates it, so what a host writes is what a backend
     *   reads.
     * - It is the value, not a copy built for the caller: a pass that states nothing answers the defaults, and a pass
     *   that states one item answers that item with the rest defaulted - exactly what the declaration says.
     *
     * @return The pass' state for its content (borrowed: the declaration's own value).
     */
    const PassRenderState& state() const noexcept
    {
        return desc_.state;
    }

    /**
     * @brief Returns whether this pass is drawn by the engine this frame.
     *
     * @return True when enabled (the default).
     */
    bool isEnabled() const noexcept
    {
        return desc_.enabled;
    }

    /**
     * @brief Gets the draw viewport this pass states, when it states one.
     *
     * @details
     * - ABSENCE IS ABSENCE: nullopt means the pass draws into the whole target (not a default rectangle),
     *   matching `PassDesc::viewport` and `depthRange()`.
     *
     * @return The draw rectangle in device pixels, or nullopt when the pass covers the whole target.
     */
    std::optional<Viewport> viewport() const noexcept
    {
        return desc_.viewport;
    }

    /**
     * @brief Gets the depth band this pass maps its draws into.
     *
     * @return The band, or nullopt when the pass maps into the whole depth buffer.
     */
    std::optional<DepthRange> depthRange() const noexcept
    {
        return desc_.depth_range;
    }

    /**
     * @brief Gets the device-pixel size of the surface this pass draws into when it has no target.
     *
     * @return The device-pixel size of the surface this pass draws into when it has no target.
     */
    Viewport drawSize() const noexcept
    {
        return draw_size_;
    }

    /**
     * @brief Returns which layers of the content this pass draws (see Node::setLayers).
     *
     * @return The mask (kAllLayers by default, which draws every layer).
     */
    std::uint32_t layerMask() const noexcept
    {
        return desc_.layer_mask;
    }

    /**
     * @brief Gets the output name this pass publishes under.
     *
     * @return The output name (empty when publishing is disabled).
     */
    String outputName() const
    {
        return desc_.output.name();
    }

    /**
     * @brief Gets the output image this pass produces.
     *
     * @return The declared output image, or null when none was declared.
     */
    rptr<ImageRef> output() const noexcept
    {
        return desc_.output.image();
    }

    /**
     * @brief Gets the whole target this pass promises to consumers.
     *
     * @return The target the pass draws into when the whole-target claim is stated, or null.
     */
    rptr<RenderTarget> outputTarget() const noexcept
    {
        return desc_.output.kind() == Output::Kind::WholeTarget ? renderTarget() : nullptr;
    }

    /**
     * @brief Gets what this pass reads, in binding order.
     *
     * @details
     * - One entry per declaration, each naming one identity (see ImageInput): the ONE list frame resolution,
     *   scheduling edges, the wiring checks and the frame table all read.
     *
     * @return The input declarations, as the pass states them.
     */
    const std::vector<ImageInput>& inputs() const noexcept
    {
        return desc_.inputs;
    }

    /**
     * @brief Receives the engine-resolved inputs.
     *
     * @details
     * - Called by the engine once per frame before the pass is described: one entry per declaration, in
     *   declaration order (see PassDesc::inputs).
     * - An entry stays empty when nothing produced it this frame (reported once per episode).
     * - The sources are BORROWED: whatever produced a target and whatever owns a texture keep them alive.
     * - A FULL-SCREEN pass keeps the first produced input as the source it samples (see sourceTarget); a Scene
     *   pass draws its declaration's content and ignores this list (its material textures come from the draw's
     *   material), so the call changes nothing there.
     *
     * @param inputs Resolved input sources, in declaration order.
     */
    void resolveInputTextures(std::span<const ImageSource> inputs);

    /**
     * @brief Gets the produced source a full-screen pass samples, or null when none resolved.
     *
     * @details
     * - The engine resolves the pass' declared inputs before it describes a full-screen pass; the first PRODUCED
     *   input (`ImageSource::isProduced()`) is the picture it samples (see describe). A Scene pass never resolves a
     *   source, so it answers null.
     *
     * @return The source target (borrowed), or null when the pass has none / is not full-screen.
     */
    rptr<RenderTarget> sourceTarget() const noexcept
    {
        return source_;
    }

    /**
     * @brief Gets the program this pass draws through (see PassDesc::program).
     *
     * @details
     * - ONE FIELD, TWO READINGS by the pass' kind: a Scene pass's program OVERRIDES every command's
     *   own program (null leaves each geometry's program), while a full-screen pass draws its triangle
     *   through it (null draws nothing).
     *
     * @return The program (borrowed), or null for the kind's default (per-geometry programs / no draw).
     */
    rptr<ShaderProgram> program() const noexcept
    {
        return desc_.program.get();
    }

    /**
     * @brief Gets the pass-level polygon-mode override.
     *
     * @return The mode, or nullopt when each command keeps its own (see state()).
     */
    std::optional<PolygonMode> polygonModeOverride() const noexcept
    {
        return desc_.state.polygonMode;
    }

    /**
     * @brief Gets the pass-level point-size override.
     *
     * @return The size in framebuffer pixels, or nullopt when each command keeps its own (see state()).
     */
    std::optional<float> pointSizeOverride() const noexcept
    {
        return desc_.state.pointSize;
    }

    /**
     * @brief Gets the pass-level line-width override.
     *
     * @return The width in framebuffer pixels, or nullopt when each command keeps its own (see state()).
     */
    std::optional<float> lineWidthOverride() const noexcept
    {
        return desc_.state.lineWidth;
    }

    /**
     * @brief Returns whether this pass changes the target it draws into this frame.
     *
     * @details
     * - THE DECLARATION-TIME FORM OF ONE QUESTION: does the entry this pass announces touch its target? True when it
     *   issues at least one draw packet, or when it announces an attachment policy - a CLEAR IS A WRITE, because the
     *   backend opens the pass' own load ops over the target even when no packet draws.
     * - ONE ANSWER, THREE READERS: the frame's scheduler orders a consumer after every writer this is true for, the
     *   produced table makes the target available to a later pass, and the wiring checks count the pass as a filler.
     *   Those three used to answer the question separately, and the one that answered "a camera-less pass writes
     *   nothing" silently let a consumer run before a clear (`G1` / `G11`).
     * - A PASS THAT ANNOUNCES NOTHING WRITES NOTHING: false for a Scene pass with no scene and for a full-screen
     *   pass with no source (see describe), so a target a pass merely NAMES is not a written target.
     *
     * @note
     * - What a pass announces is its own fact, so describe() and this answer branch on the SAME kind (`G12`): a kind
     *   that states one without the other is a kind whose graph and whose picture disagree.
     * - The answer is about the pass' OWN content - the scene the engine hands describe() - because a frame compiles
     *   its graph from declarations. `execute(scene)` takes a scene the caller chooses and reads no graph, so it asks
     *   nothing of this.
     * - Whether the engine RUNS the pass is not part of the answer: the scheduler excludes a disabled pass itself, and
     *   the wiring check reads the declaration even for a row that does not run.
     *
     * @return true when the pass' announcement changes the target (it draws, or its policy touches the attachments).
     */
    bool writesTarget() const noexcept;

    /**
     * @brief Describes what this pass issues this frame: its target, its state and its draw packets.
     *
     * @details
     * - ONE CALL, because nothing here needs a backend: the picture's shape is the camera's, and the VIEW it states
     *   is collected by the frame's expansion step (see DrawListSource / `expandPass`), so a whole frame's worth of
     *   requests can be assembled before anything runs.
     * - THE KIND DECIDES THE PACKETS: a Scene pass collects its content (one packet with a view); a full-screen pass
     *   samples its resolved source through the declared program (one full-screen packet, or nothing when no source
     *   resolved). There is no subclass hook - a pass is a declaration, and a declaration is data.
     * - A pass that issues NOTHING this frame answers false (a scene pass with no scene, a full-screen pass with no
     *   resolved source): nothing is announced at all, which keeps "this pass is not running" distinguishable from
     *   "this pass has no picture" (an empty PassDraw::packets).
     * - THE FRAME'S ORDER IS DECIDED FROM writesTarget(), NOT FROM THIS CALL: the graph is compiled before any
     *   description is filled.
     *
     * @param scene Content scene to draw (a scene pass with none issues nothing; a content-agnostic pass ignores it).
     * @param out   Receives the description; untouched when this returns false.
     * @return true when this pass issues anything at all this frame.
     */
    bool describe(rptr<Scene> scene, PassDraw& out);

    /**
     * @brief Executes this pass on its own: describes it, then hands the backend the one-pass frame that says so.
     *
     * @details
     * - SUGAR, NOT AN EXTENSION POINT (deliberately not virtual): there is one way a pass becomes a picture -
     *   describe() fills a value and a frame IS that value. While this was virtual, an override could draw something
     *   the engine's compile never saw.
     * - It builds `singlePassFrame(this, 0, {}, description)` and calls the executor's single entry, the same shape
     *   the engine hands over for a whole frame, so the two spellings cannot drift.
     * - The EXECUTOR presents through @p present_to at the frame's tail, so the caller does not present afterwards.
     *
     * @param scene      Content scene to draw (a content-agnostic pass ignores it).
     * @param backend    Device to render with (null does nothing).
     * @param present_to Target the pass' default framebuffer resolves to, or nullptr for off-screen work.
     */
    void execute(rptr<Scene> scene, rptr<RenderBackend> backend, rptr<PresentTarget> present_to = nullptr);

  private:
    /**
     * @brief Fills this pass' own facts (target, viewport, clear, state) into @p out.
     *
     * @details
     * - The ONE mapping from the pass' declaration to a description; the kind-specific packet follows it in
     *   describe(), so the two kinds cannot state different target / viewport / clear facts.
     *
     * @param out Receives the facts; its draw list is cleared.
     */
    void fillPassFacts(PassDraw& out);

    /**
     * @brief The attachment policy this pass announces, or nothing when it announces no attachment fact.
     *
     * @details
     * - A STATED POLICY IS THE ANSWER, without translation: the declaration carries the same `AttachmentPolicy` the
     *   frame value does, so the per-attachment ops and the group flags keep the one precedence rule the type itself
     *   states (see AttachmentPolicy::color_ops).
     * - ABSENCE comes back as `nullopt` in two cases that mean the same thing: the pass stated no policy (and its
     *   kind is Fullscreen, which composites over what is there), or it stated the one policy that announces nothing
     *   (see AttachmentPolicy::statesAnything). A Scene pass that states nothing announces the default clear.
     * - PRIVATE BECAUSE THE NODE'S OWN DESCRIPTION USES IT TOO (see describe / writesTarget): the two kinds answer
     *   "does this pass clear, and how" from this one rule; a final class has no subclass surface.
     *
     * @return The policy, or nullopt when this pass clears nothing and states no per-attachment op.
     */
    std::optional<AttachmentPolicy> attachmentPolicy() const;

    /// The declaration this pass IS: one storage for every fact the pass states.
    PassDesc desc_;

    friend struct detail::PassNode;

    /**
     * @brief Adopts @p desc as this pass' whole declaration (see detail::PassNode).
     *
     * @details
     * - Everything the pass stated before is replaced - this is "I am this descriptor", not a merge.
     * - A resolved transient belonged to the declaration that asked for it, so it is dropped.
     * - A STATED depth view is applied to the declared explicit target: a valid view installs the edge, and the
     *   engaged-invalid form (`DepthView{}`) is the explicit "no borrowed depth" statement that clears the target's
     *   shared depth. An ABSENT view is not a statement about the target, so re-stating a declaration never un-says
     *   another pass' edge. (A layered view - layer != 0 - is refused by the compile before adoption.)
     *
     * @param desc Declaration to adopt (moved in).
     */
    void adoptDesc(PassDesc desc);

    /**
     * @brief Takes the target the frame compile resolved for this pass' transient declaration (execution state).
     *
     * @param target The target a transient declaration resolved to, or null to drop the resolution.
     */
    void resolveTarget(sptr<RenderTarget> target) noexcept
    {
        resolved_target_ = std::move(target);
    }

    /**
     * @brief States the device-pixel size of the surface this pass draws into when it has no target (execution state).
     *
     * @details
     * - A pass that writes an explicit RenderTarget already knows its size; a WINDOW pass does not. The engine
     *   states it once per frame, and collection uses it as the viewport for view-dependent features (AutoTransform
     *   screen-space scaling).
     * - It does NOT change the backend's viewport: a pass without a stated viewport still draws the full target.
     *
     * @param width  Draw width in DEVICE pixels (<= 0 clears the size).
     * @param height Draw height in DEVICE pixels (<= 0 clears the size).
     */
    void setDrawSize(int width, int height) noexcept
    {
        draw_size_ = (width > 0 && height > 0) ? Viewport{ 0, 0, width, height } : Viewport{};
    }

    /// Device-pixel size of the surface for a pass that has no target (see setDrawSize).
    Viewport draw_size_{};

    /// The target a transient declaration resolved to this frame, or null when the declaration is not transient.
    ///
    /// EXECUTION STATE beside the declaration: set by the frame compile (see resolveTarget), cleared when the
    /// declaration changes, so renderTarget() answers the effect while declaration().target keeps the request.
    sptr<RenderTarget> resolved_target_{};

    /// The produced source a full-screen pass samples this frame (see resolveInputTextures), or null for a Scene
    /// pass / an unresolved input. EXECUTION STATE beside the declaration: cleared when the declaration changes.
    rptr<RenderTarget> source_ = nullptr;
};

namespace detail
{

/**
 * @brief The engine's write door onto a pass node: adoption and execution facts, not authoring.
 *
 * @details
 * - TWO CALLERS, ONE SHAPE: the frame compile adopts the declarations it was handed (`RenderEngine::applyPlan` and a
 *   transient resolution), and nothing else may write a node. A host's edit is a declaration it hands to the plan -
 *   there is no setter on `RenderPass` for it to reach (see E-04).
 * - These are NOT authoring entries: `adopt` replaces the whole declaration (what the plan diff decided), it does not
 *   merge a field; `resolveTarget` and `setDrawSize` state facts of the FRAME (which target a transient resolved to,
 *   how big the surface is), which no declaration carries.
 */
struct VN_GRAPHICS_API PassNode {
    /**
     * @brief Makes @p desc the pass' whole declaration.
     *
     * @param pass Pass to adopt it (a node the engine owns).
     * @param desc Declaration to adopt (moved in).
     */
    static void adopt(RenderPass& pass, PassDesc desc);

    /**
     * @brief States the target a transient declaration resolved to this frame.
     *
     * @param pass   Pass whose transient was resolved.
     * @param target The resolved target, or null to drop the resolution.
     */
    static void resolveTarget(RenderPass& pass, sptr<RenderTarget> target) noexcept;

    /**
     * @brief States the device-pixel surface size a window pass draws into.
     *
     * @param pass   Pass to state it on.
     * @param width  Width in device pixels (<= 0 clears it).
     * @param height Height in device pixels (<= 0 clears it).
     */
    static void setDrawSize(RenderPass& pass, int width, int height) noexcept;
};

} // namespace detail

VN_GRAPHICS_NS_END
