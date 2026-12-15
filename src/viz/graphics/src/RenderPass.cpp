#include <vine/graphics/RenderPass.hpp>

#include <utility>

#include <vine/Color.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_GRAPHICS_NS_BEGIN

namespace
{

/// @brief The colour an unstated attachment past the first clears to: "nothing was drawn here".
constexpr Colorf kUnstatedClearColor{ 0.0F, 0.0F, 0.0F, 0.0F };

} // namespace

VN_OBJECT_META_IMPL(RenderPass, vn::Object);

RenderPass::RenderPass() = default;

RenderPass::~RenderPass() = default;

void RenderPass::adoptDesc(PassDesc desc)
{
    // The whole declaration, not a merge: whatever this pass stated before is gone, which is what makes "the plan
    // decided this shape" one assignment (see detail::PassNode::adopt).
    desc_ = std::move(desc);
    // A resolved transient belonged to the declaration that asked for it; a new declaration needs a new resolution.
    resolved_target_.reset();
    // The resolved full-screen source belonged to the previous input list; the next frame resolves the new one.
    source_ = nullptr;
    // A STATED view is applied to the declared target; an absent one is not a statement about the target, so
    // re-stating a declaration never un-says another pass' edge (which is what the engine relies on when it
    // refuses a conflicting view and adopts the rest). An INVALID view is the stated form of "no borrowed depth"
    // and clears the mechanism it set (the old `PassDesc::depth_view = {}` contract).
    if (desc_.target.target() != nullptr && desc_.depth_view.has_value()) {
        const DepthView view = depthView();
        if (view.layer() == 0) {
            desc_.target.target()->shareDepth(view);
        }
    }
}

Colorf RenderPass::clearColor(int attachment) const
{
    // ONE SOURCE: the policy the pass states, or the module's defaults for a pass that states none. `AttachmentPolicy{}`
    // IS the default clear, so "this pass says nothing" and "this pass states the default" answer the same colour
    // (see AttachmentPolicy::defaultClearColor).
    const raw_ptr<const AttachmentPolicy> stated = desc_.attachments.has_value() ? &*desc_.attachments : nullptr;
    if (attachment <= 0) {
        return stated != nullptr ? stated->color : AttachmentPolicy::defaultClearColor();
    }
    const auto index = static_cast<std::size_t>(attachment - 1);
    return stated != nullptr && index < stated->extra_colors.size() ? stated->extra_colors[index] : kUnstatedClearColor;
}

bool RenderPass::shouldClearDepth() const noexcept
{
    // THE DEPTH HALF of what this pass announces, and NOTHING ELSE: a stated policy's flag is the answer, and a pass
    // that states none gets its KIND's policy (a Scene pass clears, a full-screen pass composites over what is there).
    // Neither dimension follows the other - a policy that clears no colour clears no depth unless it says so, which is
    // what makes AttachmentPolicy::depthOnly() the spelling of "reset the depth, keep the picture".
    if (desc_.attachments.has_value()) {
        return desc_.attachments->clear_depth;
    }
    return desc_.kind != DrawKind::Fullscreen;
}

bool RenderPass::isClearEnabled() const noexcept
{
    if (desc_.attachments.has_value()) {
        return desc_.attachments->clear_color;
    }
    return desc_.kind != DrawKind::Fullscreen;
}

std::optional<AttachmentPolicy> RenderPass::attachmentPolicy() const
{
    // The ONE place "does this pass clear, and how" is answered: a pass that clears NOTHING announces nothing, so a
    // backend can tell "clears these attachments" from "draws over what is already there".
    //
    // A STATED POLICY WINS, and it needs NO translation: the declaration carries the same type the frame value does
    // (PassDesc::attachments -> PassDraw::attachment_policy), so what a host writes is what a backend reads. The one
    // case where a stated policy announces nothing is the one the absence also states - both dimensions off and no
    // per-attachment op (see AttachmentPolicy::statesAnything).
    if (desc_.attachments.has_value()) {
        if (!desc_.attachments->statesAnything()) {
            return std::nullopt;
        }
        return desc_.attachments;
    }
    // A pass that says nothing gets its KIND's policy: a Scene pass clears both attachments to the module's grey, a
    // full-screen pass composites over what is there and clears neither.
    if (desc_.kind == DrawKind::Fullscreen) {
        return std::nullopt;
    }
    return AttachmentPolicy{};
}

void RenderPass::fillPassFacts(PassDraw& out)
{
    out.target           = renderTarget();
    out.viewport         = desc_.viewport;
    out.depth_range      = desc_.depth_range;
    out.attachment_policy = attachmentPolicy();
    // A SCENE pass' program is the frame-side pass-wide override; a full-screen pass' program is its packet's
    // own (see describe), so only the Scene kind fills this pass-level field.
    const bool scene_kind = desc_.kind == DrawKind::Scene;
    out.program_override = scene_kind ? desc_.program : nullptr;
    // Its text as a value, taken with the pointer: the recorder applies THIS, so an override edited while a frame is in
    // flight keeps the text the frame described itself with (see PassDraw::program_override_description).
    out.program_override_description =
        (scene_kind && desc_.program != nullptr) ? desc_.program->description() : ShaderProgramDescriptionPtr{};
    // This pass' state for the content it draws - its depth policy and its overrides, the DECLARATION'S OWN value:
    // what a backend needs to resolve each command's final state travels without a translation, so the value a host
    // wrote is the value the recorder folds (StateResolution.hpp's resolveRenderState).
    out.state            = desc_.state;
    // WHICH commands it records: a pass fact the backend applies per command (see PassSelection), stated here so a
    // depth pass cannot be described without its own answer to "what may occlude for me".
    out.selection        = desc_.selection;
    out.packets.clear();
}

void RenderPass::resolveInputTextures(std::span<const ImageSource> inputs)
{
    // A FULL-SCREEN pass samples the first PRODUCED input; a Scene pass draws its declaration's content and has no
    // source of its own. Clearing first is what keeps a restated input list from keeping the previous source.
    source_ = nullptr;
    if (desc_.kind != DrawKind::Fullscreen) {
        return;
    }
    for (const ImageSource& input : inputs) {
        if (input.isProduced() && input.target != nullptr) {
            source_ = input.target;
            break;
        }
    }
}

bool RenderPass::writesTarget() const noexcept
{
    // THE SAME TWO FACTS describe() BRANCHES ON, asked before a description exists (the graph is compiled first):
    // the announcement happens at all, and inside it either a camera makes a packet or the attachment policy makes
    // the pass' own effect. A CAMERA-LESS PASS IS A WRITER: its clear is what the backend records for it (see
    // Device's claimPasses - "a clear is the pass' own load-op, so a clear-only pass is a real pass with no draws"),
    // so "it draws nothing" is a statement about packets, not about the target.
    if (desc_.kind == DrawKind::Fullscreen) {
        // A full-screen pass is content-agnostic: it announces nothing until an input it could sample EXISTS, and
        // an imported texture is never a source (resolveInputTextures keeps only produced ones). Past that gate it
        // writes when a program AND a camera make its packet, or when it states a policy - the depth clear a HUD owns
        // inside its own rectangle is the one a full-screen pass states.
        const auto names_a_produced_input = [](const std::vector<ImageInput>& inputs) {
            for (const ImageInput& input : inputs) {
                switch (input.kind()) {
                case ImageInput::Kind::Image:
                case ImageInput::Kind::Target:
                case ImageInput::Kind::Name: return true; // a producer may fill one of these
                case ImageInput::Kind::Texture:
                case ImageInput::Kind::None: break; // the host owns a texture: it is never this pass' source
                }
            }
            return false;
        };
        if (!names_a_produced_input(desc_.inputs)) {
            return false;
        }
        return (desc_.program != nullptr && desc_.camera != nullptr) || attachmentPolicy().has_value();
    }
    if (content() == nullptr) {
        return false; // a Scene pass with no scene announces nothing at all - not even a target (see describe)
    }
    return desc_.camera != nullptr || attachmentPolicy().has_value();
}

bool RenderPass::describe(raw_ptr<Scene> scene, PassDraw& out)
{
    if (desc_.kind == DrawKind::Fullscreen) {
        if (source_ == nullptr) {
            // Nothing was resolved to sample: this pass issues nothing at all, not even a target - which is what
            // keeps a full-screen pass whose input never resolved out of the frame entirely (the engine reports it).
            return false;
        }
        // A full-screen pass is content-agnostic, so a null scene is not its "nothing to issue" - the gate above is.
        fillPassFacts(out);
        if (desc_.program == nullptr || camera() == nullptr) {
            // Nothing to draw with, or no view to build: the ENGINE reports both while it compiles the frame's
            // declarations (collectFullscreenPassProblems), so this path stays silent and draws nothing.
            return true;
        }
        DrawPacket draw;
        draw.kind        = DrawKind::Fullscreen;
        draw.view.camera = CameraSnapshot::of(*camera());
        draw.source      = source_;
        draw.program     = desc_.program;
        // Its text as a value, taken with the pointer (see DrawPacket::program_description): the recorder reads the
        // value, so a program edited while a frame is in flight keeps the text it was described with.
        draw.program_description = desc_.program->description();
        // Forward the content scene's lights so the backend can push them to the full-screen fragment program.
        // A pass with no scene announces NONE rather than an empty set: a full-screen pass is content-agnostic, and
        // "there is no scene" is not a statement about the lighting.
        if (scene != nullptr) {
            draw.light_values = scene->lightSet();
        }
        out.packets.push_back(std::move(draw));
        return true;
    }
    if (scene == nullptr) {
        // A scene pass with no scene issues nothing AT ALL - not even a target: a pass that is not drawing must not
        // clear, stack or claim one.
        return false;
    }
    fillPassFacts(out);
    if (desc_.camera == nullptr) {
        // No view to build: the pass announces what it is and where, and issues no draw. THE CLEAR IT ANNOUNCED IS
        // ITS WHOLE EFFECT, which is what makes it a producer for the frame (see writesTarget).
        return true;
    }
    DrawPacket draw;
    draw.kind = DrawKind::Scene;
    // THE VIEW, AS A VALUE (see View). Taking it here is what lets the frame's expansion collect on another
    // thread, and what keeps this frame's culling and shading on one camera state.
    draw.view.camera = CameraSnapshot::of(*desc_.camera);
    // WHOSE PUBLICATION ANSWERS THE VIEW is bound at the frame boundary, not here: a description states the VIEW,
    // and the engine points it at the scene's published snapshot (see detail::bindSceneDraws). A live scene never
    // travels in a frame value - one edit on the content thread could otherwise reach a frame that is already being
    // recorded.
    draw.view.layer_mask = desc_.layer_mask;
    // The viewport this pass lands in, in DEVICE pixels. A sub-viewport wins; otherwise an explicit target's
    // size; otherwise the surface size the engine/chain stated for a window pass. Collection needs it for
    // view-dependent features (AutoTransform screen-space scaling), not for the backend's own viewport.
    Viewport viewport = desc_.viewport.value_or(Viewport{});
    if (!viewport.isValid()) {
        if (raw_ptr<RenderTarget> target = renderTarget(); target != nullptr) {
            viewport = Viewport{ 0, 0, target->width(), target->height() };
        }
        else {
            viewport = draw_size_;
        }
    }
    draw.view.viewport = viewport;
    // The pass lights whatever content scene it renders: forward the scene's lights AS ONE SHARED VALUE (see
    // LightValue / LightSet), so editing a light while this frame records cannot change what it lights, and a frame
    // with several passes copies the set once (the scene owns it, not the pass). Announced even when there are none:
    // "there are no lights" restores a backend's default.
    draw.light_values = scene->lightSet();
    // The command list is NOT collected here: `draw.commands` stays null and the frame's expansion asks the source the
    // draw was bound to (see FrameExpand and detail::bindSceneDraws). A program override is a PASS fact, not a
    // per-command rewrite (see PassDraw::program_override): the backend resolves it per command exactly like the
    // pass' state.
    out.packets.push_back(std::move(draw));
    return true;
}

namespace detail
{

void PassNode::adopt(RenderPass& pass, PassDesc desc)
{
    pass.adoptDesc(std::move(desc));
}

void PassNode::resolveTarget(RenderPass& pass, intrusive_ptr<RenderTarget> target) noexcept
{
    pass.resolveTarget(std::move(target));
}

void PassNode::setDrawSize(RenderPass& pass, int width, int height) noexcept
{
    pass.setDrawSize(width, height);
}

} // namespace detail

VN_GRAPHICS_NS_END
