#include <vine/graphics/PassChain.hpp>

#include <algorithm>
#include <cassert>
#include <span>
#include <utility>
#include <vector>

#include <vine/Format.hpp>
#include <vine/graphics/BuiltinShaders.hpp>
#include <vine/graphics/PassDesc.hpp>
#include <vine/graphics/Plan.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>

#include "EngineDiagnostics.hpp"
#include "PixelGeometry.hpp"

VN_GRAPHICS_NS_BEGIN

namespace
{

/**
 * @brief The declaration the picture pass takes when it states @p mode (see PassChain::restyle).
 *
 * @details
 * - Every mode is the same built-in program text with one define, applied to the WHOLE picture pass, and Lit is the
 *   per-geometry program the content came with - which is exactly what a null override means. Wireframe is the same
 *   idea one layer down: the pass RASTERISES the triangles as their edges (unlit, so the structure reads instead of
 *   the shading), and clearing that override is how every other mode goes back to surfaces.
 * - A FULL-SCREEN PICTURE HAS NO MODE TO STATE: its `program` is the pass' only shading (there is no per-geometry
 *   program below it), so clearing it the way Lit clears a Scene pass' override would leave the pass with nothing to
 *   draw (`engine.screen.no_program`). The only mode such a picture can express is Lit (see canExpress), which is
 *   the declaration unchanged.
 * - The backface-culling switch is NOT a program: `restylePicture` states it on the picture's geometry passes
 *   (`cullTargets`), and a full-screen picture pass never carries a cull override (see Plan).
 * - ONE MAPPING (`G1`): the statement a mode is lives here, so `setShadingMode`, `restyle` and a viewer's style diff
 *   cannot spell it twice.
 *
 * @param mode    What the picture is to mean.
 * @param current The picture pass' declaration (every other field survives the statement).
 * @return The declaration the picture pass is to state (unchanged for a full-screen picture).
 */
PassDesc pictureDeclaration(ShadingMode mode, const PassDesc& current)
{
    if (current.kind != DrawKind::Scene) {
        return current;
    }
    PassDesc desc = current;
    switch (mode) {
    case ShadingMode::Lit:
        desc.program = nullptr;
        desc.state.polygonMode.reset();
        break;
    case ShadingMode::Flat:
        desc.program = vn::graphics::flatForwardProgram();
        desc.state.polygonMode.reset();
        break;
    case ShadingMode::Unlit:
        desc.program = vn::graphics::unlitForwardProgram();
        desc.state.polygonMode.reset();
        break;
    case ShadingMode::Normals:
        desc.program = vn::graphics::normalsForwardProgram();
        desc.state.polygonMode.reset();
        break;
    case ShadingMode::Wireframe:
        desc.program = vn::graphics::unlitForwardProgram();
        desc.state.polygonMode    = PolygonMode::Line;
        break;
    }
    return desc;
}

/**
 * @brief States @p background on the picture pass' declaration (see PictureStyle::background).
 *
 * @details
 * - The picture pass is the pass that clears the picture's empty pixels: a forward content pass (a Scene pass clears
 *   its attachments by default) or a full-screen pass that composites the picture (the deferred lighting pass states a
 *   colour-only clear, a copy may not clear at all). A stated background therefore updates an existing policy's colour
 *   without touching its other dimensions, and a pass that stated none gets the clear policy its kind needs to make
 *   the colour visible: a Scene pass keeps its default colour+depth clear, a full-screen pass clears colour only.
 * - ONE MAPPING (`G1`): `style()` reads the same attachment-0 colour this writes, so the style diff cannot drift from
 *   the declaration it takes.
 *
 * @param desc       The picture pass' declaration (every other field survives the statement).
 * @param background Linear-light clear colour to state.
 * @return The declaration the picture pass is to state.
 */
PassDesc pictureDeclarationWithBackground(PassDesc desc, const Colorf& background)
{
    if (desc.attachments.has_value()) {
        desc.attachments->color = background;
    }
    else if (desc.kind == DrawKind::Scene) {
        AttachmentPolicy policy;
        policy.color = background;
        desc.attachments = policy;
    }
    else {
        desc.attachments = AttachmentPolicy::colorOnly(background);
    }
    return desc;
}

} // namespace

PassChain::PassChain(PassRegistry registry, DiagnosticsHandle diagnostics, PassScope scope)
  : registry_(std::move(registry))
  , diagnostics_(std::move(diagnostics))
  , scope_(scope.isValid() ? scope : PassScope::create())
  , scope_owned_(!scope.isValid())
{}

PassChain::~PassChain()
{
    // The chain IS its registration scope: every pass it applied is filed in the engine's pass table with this chain
    // as its scope (see RenderEngine::applyPlan(plan, scope, mode)), so ONE call hands them all back - no second list to
    // keep in step and no move-only token to get wrong. A chain that outlived its engine has no table left to hand
    // anything back to: the handle answers "gone" and the passes died with the engine that owned them. A chain whose
    // rows belong to another scope takes nothing back: the rows leave with that scope.
    if (scope_owned_) {
        registry_.clearOwnedBy(scope_);
    }
}

bool PassChain::isValid() const noexcept
{
    return registry_.isValid();
}

bool PassChain::draws(const sptr<const Scene>& scene) const noexcept
{
    if (scene == nullptr) {
        return false;
    }
    // Every pass of the chain, not just the presenting one: a baked picture draws the scene far below and presents a
    // target (see the declaration).
    return std::any_of(rows_.begin(), rows_.end(), [this, &scene](const StatedPass& row) {
        const sptr<RenderPass> pass = registry_.passFor(row.declaration.name, scope_);
        return pass != nullptr && pass->content() == scene.get();
    });
}

sptr<RenderPass> PassChain::presentingPass() const
{
    // Resolved on read, like picturePass(): the node is the engine's, so a cached pointer would be a second answer
    // that every apply() has to keep in step.
    return window_name_.empty() ? sptr<RenderPass>() : registry_.passFor(window_name_, scope_);
}

void PassChain::setPicturePass(const String& name)
{
    picture_name_ = name;
}

sptr<RenderPass> PassChain::picturePass() const
{
    // Unset means the presenting pass: a chain that draws straight into the window has one pass for both.
    const String& name = picture_name_.empty() ? window_name_ : picture_name_;
    return name.empty() ? sptr<RenderPass>() : registry_.passFor(name, scope_);
}

ShadingMode PassChain::shadingMode() const noexcept
{
    return mode_;
}

std::vector<sptr<RenderPass>> PassChain::cullTargets() const
{
    std::vector<sptr<RenderPass>> targets;
    const sptr<RenderPass>        picture = picturePass();
    if (picture != nullptr && picture->declaration().kind == DrawKind::Scene) {
        targets.push_back(picture);
        return targets;
    }
    // A full-screen picture pass has no geometry: the chain's geometry-stage content passes are the picture's
    // geometry (the deferred G-buffer), if it has any. A row whose node does not resolve is left out: `style()` and
    // `restylePicture()` read and state the cull switch through this one answer, so a missing node is "no target",
    // never "already culled".
    for (const StatedPass& row : rows_) {
        if (row.declaration.kind == DrawKind::Scene && row.declaration.stage == PassStage::Geometry) {
            const sptr<RenderPass> pass = registry_.passFor(row.declaration.name, scope_);
            if (pass != nullptr) {
                targets.push_back(pass);
            }
        }
    }
    return targets;
}

PictureStyle PassChain::style() const
{
    PictureStyle current;
    current.mode = mode_;
    const sptr<RenderPass> picture = picturePass();
    current.background = picture != nullptr ? picture->clearColor(0) : AttachmentPolicy::defaultClearColor();
    const std::vector<sptr<RenderPass>> targets = cullTargets();
    current.cull_backfaces = !targets.empty() &&
                             std::all_of(targets.begin(), targets.end(), [](const sptr<RenderPass>& pass) {
                                 return pass->declaration().state.cullMode == CullMode::Back;
                             });
    return current;
}

bool PassChain::canExpress(ShadingMode mode) const
{
    const sptr<RenderPass> picture = picturePass();
    if (picture == nullptr) {
        return false; // nothing draws: there is no picture pass to override
    }
    // Lit is the ABSENT override, which even a full-screen picture carries; every other mode lands on the pass that
    // walks geometry.
    return mode == ShadingMode::Lit || picture->declaration().kind == DrawKind::Scene;
}

ChainOutcome PassChain::setShadingMode(ShadingMode mode)
{
    // THE MODE AND NOTHING ELSE: the picture's cull state and background (a host's picture pass may author either) are
    // left as they are.
    return restylePicture(mode, std::nullopt, std::nullopt, {});
}

ChainOutcome PassChain::restyle(const PictureStyle& style, std::span<const PassDesc> rows)
{
    // THE WHOLE STYLE: the picture's mode, its cull switch, its background and the caller's rows in one plan.
    return restylePicture(style.mode, style.cull_backfaces, style.background, rows);
}

ChainOutcome PassChain::restylePicture(ShadingMode mode, std::optional<bool> cull_backfaces,
                                       std::optional<Colorf> background, std::span<const PassDesc> rows)
{
    const sptr<RenderPass> picture = picturePass();
    if (picture == nullptr) {
        // NOTHING DRAWS: there is no picture pass to override, and the mode is not the problem - the shape is. Once
        // per episode, because a host that ignored it would be looking at a picture that did not change.
        if (mode_refused_.shouldReport()) {
            diagnostics_.reportEngineProblem(detail::engineProblem(
              u8"engine.chain.no_picture_pass",
              vn::graphics::DiagnosticCategory::UnsupportedRequest,
              String(u8"this chain has no picture pass yet, so it has no mode to change: state the pass (or the "
                     u8"picture pass' name) when the picture is assembled")));
        }
        return ChainOutcome{ ChainOutcome::Status::CannotExpress };
    }
    if (!canExpress(mode)) {
        // A mode is a PER-GEOMETRY program: the pass it lands on has to walk geometry. A full-screen picture (a
        // deferred lighting pass, or a copy of a baked picture) shades one triangle, so this mode has to be ASSEMBLED
        // for instead - nothing here can make the picture mean it. Reported once per episode, because the alternative
        // is a host that believes it switched something.
        if (mode_refused_.shouldReport()) {
            diagnostics_.reportEngineProblem(detail::engineProblem(
              u8"engine.chain.mode_not_expressible",
              vn::graphics::DiagnosticCategory::UnsupportedRequest,
              String(u8"this chain's picture pass draws a full-screen triangle, so it has no geometry to shade: "
                     u8"the shading mode was not changed. State the mode when the picture is assembled (a "
                     u8"Non-Lit mode needs the geometry pass, see ShadingMode)")));
        }
        return ChainOutcome{ ChainOutcome::Status::CannotExpress };
    }
    mode_refused_.rearm(); // the condition is over: the next refusal is a new episode

    // ONE PLAN FOR THE WHOLE STATEMENT (`G4` / `G10`): the picture row (what the mode, the background and the cull
    // switch mean), the remaining cull targets and the caller's rows (the fields stated beside them - an overlay's
    // enabled flag above all) are handed over as this chain's shape, so the engine validates and applies them
    // together; nothing is half stated when it refuses.
    std::vector<PassDesc> shape;
    shape.reserve(rows.size() + 2U);
    shape.push_back(pictureDeclaration(mode, picture->declaration()));
    if (background.has_value()) {
        shape.front() = pictureDeclarationWithBackground(std::move(shape.front()), *background);
    }
    const String picture_name = shape.front().name;

    // THE CULL SWITCH IS A STATE ON THE PASSES THAT RASTERISE THE VIEWED CONTENT'S GEOMETRY (see cullTargets): the
    // picture pass itself when it draws geometry, otherwise the chain's geometry-stage content passes (the deferred
    // G-buffer behind a full-screen picture). Off resets the override on the same passes, so the content's authored
    // word applies again. The picture row `pictureDeclaration` built IS the statement about the picture pass: when it
    // is a target the switch joins that row instead of adding a second one for the same pass.
    std::vector<String> cull_targets;
    if (cull_backfaces.has_value()) {
        for (const sptr<RenderPass>& target : cullTargets()) {
            const String& target_name = target->declaration().name;
            cull_targets.push_back(target_name);
            PassDesc desc = target->declaration();
            if (*cull_backfaces) {
                desc.state.cullMode = CullMode::Back;
            }
            else {
                desc.state.cullMode.reset();
            }
            if (target_name == picture_name) {
                shape.front().state.cullMode = desc.state.cullMode;
            }
            else {
                shape.push_back(std::move(desc));
            }
        }
    }

    for (const PassDesc& desc : rows) {
        // The style is the statement about the picture and about the passes the cull switch lands on: a row naming
        // one of them does not get to contradict it.
        const bool styled = desc.name == picture_name || std::find(cull_targets.begin(), cull_targets.end(), desc.name) != cull_targets.end();
        if (!styled) {
            shape.push_back(desc);
        }
    }
    ChainOutcome outcome = commit(shape);
    if (!outcome.applied()) {
        return outcome;
    }
    mode_ = mode;
    return outcome;
}

bool PassChain::addOverlay(const String& role, rptr<Object> content, const PassDesc& desc, OverlayPlacement layout)
{
    // A DECLARATION, like addPass: the pass and its overlay half become ONE row, and apply() commits the chain - so
    // an overlay may read a name a pass declared after it publishes (the plan is validated as a whole). The pass is
    // reached afterwards by role (see pass), which is why this answers whether the row was taken rather than the node.
    if (!addPass(desc, role)) {
        return false;
    }
    StatedPass* const row = rowForName(desc.name);
    row->content          = content;
    row->worker           = dynamic_cast<FrameUpdate*>(content); // asked ONCE: the per-frame walk is a pointer call
    row->layout           = std::move(layout);
    return true;
}

bool PassChain::setOverlayUpdater(const String& role, rptr<FrameUpdate> updater)
{
    StatedPass* const row = rowForRole(role);
    if (row == nullptr) {
        // The same condition setPassEnabled reports - this chain has no such row - so it shares that episode: a host
        // asking about a role it never stated is told once, whatever it asked for. The sentence names the call,
        // because "nothing to show or hide" would not be what went wrong here.
        reportUnknownRole(role);
        return false;
    }
    role_refused_.rearm();
    row->worker = updater;
    return true;
}

void PassChain::update(const FrameContext& context)
{
    // ROW ORDER, once per frame (see FrameUpdate): an overlay's own work happens before the frame that draws it, and
    // what it publishes is the value that frame describes. A row with no worker (a static content, a pass stated by
    // addPass, or a nullptr stated through setOverlayUpdater) is skipped. ONE context for the whole call: an overlay
    // cannot see a different frame than the one next to it.
    //
    // THE WORKER IS COPIED OUT BEFORE THE CALL: an overlay's callback may edit this chain (a rebuilt overlay adds or
    // removes rows), and a reference into `rows_` would then dangle across the call. The event walks the rows that
    // existed when it began; rows added by a callback are seen by the next update.
    const std::size_t count = rows_.size();
    for (std::size_t index = 0; index < count && index < rows_.size(); ++index) {
        const rptr<FrameUpdate> worker = rows_[index].worker;
        if (worker != nullptr) {
            worker->onFrame(context);
        }
    }
}

sptr<RenderPass> PassChain::passByRole(const String& role) const noexcept
{
    const StatedPass* const row = rowForRole(role);
    return row != nullptr ? registry_.passFor(row->declaration.name, scope_) : sptr<RenderPass>();
}

rptr<Object> PassChain::overlayContent(const String& role) const noexcept
{
    const StatedPass* const row = rowForRole(role);
    return row != nullptr ? row->content : nullptr;
}

ChainOutcome PassChain::setPassEnabled(const String& role, bool on)
{
    StatedPass* const row = rowForRole(role);
    if (row == nullptr) {
        // A switch that silently did nothing would leave a host believing the overlay was just hidden: its existence
        // is whoever stated it. Once per episode, because a host may ask every frame and the condition - not the call
        // - is the news.
        reportUnknownRole(role);
        return ChainOutcome{ ChainOutcome::Status::NotStated };
    }
    role_refused_.rearm();
    // The ROW is the statement (a switch is one declaration diff, see restate), so this works on a chain whose rows
    // are declared but not committed yet as well as on a live one.
    PassDesc desc = row->declaration;
    desc.enabled  = on;
    return restate(desc);
}

bool PassChain::isPassEnabled(const String& role) const noexcept
{
    const sptr<RenderPass> pass = this->passByRole(role);
    return pass != nullptr && pass->isEnabled();
}

PlanResult PassChain::resize(int width, int height, double pixel_ratio)
{
    if (width <= 0 || height <= 0) {
        return PlanResult{ PlanResult::Status::Applied };
    }
    // CHECK THE ENGINE BEFORE RUNNING HOST LAYOUT CALLBACKS: a layout callback may mutate the host's own objects
    // (a gizmo's framing camera, a readout's size), and those mutations cannot be rolled back if the commit then
    // answers EngineGone. The commit() path still owns the precondition for every chain edit; this early guard keeps
    // a dead chain from invoking side-effecting callbacks before that answer.
    if (!registry_.isValid()) {
        return PlanResult{ PlanResult::Status::Refused, {}, PlanRefusal::EngineGone };
    }
    // The ratio is stated once by the host and applied where it belongs (see the declaration): the named targets are
    // the consumer that wants device pixels, and the HUD overlays are laid out on the logical surface they were
    // written against (they apply their own ratio).
    const detail::PixelRatio ratio{ pixel_ratio };
    const detail::DeviceSize device = detail::toDeviceSize(detail::LogicalSize{ width, height }, ratio);
    // Each overlay lays ITSELF out (see addOverlay): the chain hands over the surface size and the ratio, and the
    // overlay restates its own content's box and ANSWERS the rectangle its pass draws into - the chain states that
    // rectangle, so a layout callback never writes pass state outside it. A third overlay therefore needs no change
    // here, and every rectangle is ONE statement (a surface change used to be one pass-table change per overlay, so a
    // refusal half way left the chain half laid out).
    // THE CANDIDATES ARE WHAT COMMITS (`G4`), through the one all-or-nothing protocol every live edit takes
    // (restate -> commit): the rows follow only when the engine took the whole shape, so a refused surface change
    // leaves this chain stating the rectangles the engine holds. Writing the rows first and applying afterwards
    // would leave them diverged, and the next unrelated apply() - a switch, a mode, a rebuild - would publish
    // rectangles nobody accepted.
    std::vector<PassDesc> laid_out;
    laid_out.reserve(rows_.size());
    const std::size_t count = rows_.size();
    for (std::size_t index = 0; index < count && index < rows_.size(); ++index) {
        // A layout callback is host code and may edit this chain; copy the callable and declaration before invoking
        // it so neither reference can outlive a vector rebuild (same rule as update()).
        const auto layout = rows_[index].layout;
        if (!layout) {
            continue;
        }
        PassDesc       desc = rows_[index].declaration;
        const Viewport box  = layout(width, height, ratio.value);
        if (box.isValid()) {
            desc.viewport = box;
        }
        else {
            desc.viewport.reset();
        }
        laid_out.push_back(std::move(desc));
    }
    // THE COMMIT COMES FIRST, THE TARGETS AFTER IT: sizing a named target is a visible mutation too, and a refused
    // plan must leave the chain exactly as the engine holds it - both the rows and the off-screen targets they draw
    // into. A refused resize therefore resizes nothing and states nothing.
    if (!laid_out.empty()) {
        ChainOutcome layout = commit(laid_out);
        if (!layout.applied()) {
            assert(layout.invalid() || layout.refused());
            if (layout.refused()) {
                return PlanResult{ PlanResult::Status::Refused, {}, layout.refusal };
            }
            return PlanResult{ PlanResult::Status::Invalid, std::move(layout.problems), PlanRefusal::Busy };
        }
    }
    for (const NamedTarget& named : named_targets_) {
        if (named.target != nullptr) {
            named.target->setSize(device.width, device.height);
        }
    }
    return PlanResult{ PlanResult::Status::Applied };
}

void PassChain::addTarget(const String& name, sptr<RenderTarget> target)
{
    const auto found = std::find_if(named_targets_.begin(), named_targets_.end(), [&name](const NamedTarget& named) { return named.name == name; });
    if (target == nullptr) {
        if (found != named_targets_.end()) {
            named_targets_.erase(found);
        }
        return;
    }
    if (found != named_targets_.end()) {
        found->target = std::move(target);
        return;
    }
    named_targets_.push_back(NamedTarget{ name, std::move(target) });
}

sptr<RenderTarget> PassChain::target(const String& name) const noexcept
{
    const auto found = std::find_if(named_targets_.begin(), named_targets_.end(), [&name](const NamedTarget& named) { return named.name == name; });
    return found != named_targets_.end() ? found->target : sptr<RenderTarget>();
}

void PassChain::addOwnedScene(sptr<Scene> scene)
{
    if (scene == nullptr) {
        return;
    }
    const bool known = std::any_of(owned_scenes_.begin(), owned_scenes_.end(), [&scene](const sptr<Scene>& owned) { return owned.get() == scene.get(); });
    if (!known) {
        owned_scenes_.push_back(std::move(scene));
    }
}

ChainOutcome PassChain::rebindContent(const sptr<Scene>& previous, sptr<Scene> replacement)
{
    if (previous == nullptr) {
        return ChainOutcome{ ChainOutcome::Status::NotStated }; // nothing identifies the rows
    }
    // Match the DECLARATIONS, not the nodes: the rows are what apply() hands over, and a plan identifies a pass by
    // name - so the edit is expressed once and every other part of each row is untouched.
    std::vector<std::size_t> rows;
    for (std::size_t index = 0; index < rows_.size(); ++index) {
        if (rows_[index].declaration.content == previous) {
            rows.push_back(index);
        }
    }
    if (rows.empty()) {
        return ChainOutcome{ ChainOutcome::Status::Applied }; // no row draws it: there is nothing to rebind
    }
    // THE CANDIDATES ARE WHAT COMMITS (`G4`), through the same protocol as every other live edit: a refused plan
    // leaves the previous declarations stated, which is why the rollback this used to spell by hand is gone - it was
    // a second implementation of "the table follows only a taken shape" (see commit).
    std::vector<PassDesc> candidates;
    candidates.reserve(rows.size());
    for (const std::size_t index : rows) {
        PassDesc desc   = rows_[index].declaration;
        desc.content    = replacement;
        candidates.push_back(std::move(desc));
    }
    return restate(std::span<const PassDesc>(candidates));
}

void PassChain::publishContent()
{
    // ONE OWNER PER SCENE: this chain owns the scenes it draws that nobody else keeps alive (see addOwnedScene), so
    // publishing them is this call's job - the host publishes the content it owns (SceneView::publishContent), and a
    // frame only draws what was published.
    for (const sptr<Scene>& scene : owned_scenes_) {
        if (scene != nullptr) {
            (void)scene->publish();
        }
    }
}

PassChain::StatedPass* PassChain::rowForName(const String& name) noexcept
{
    const auto found = std::find_if(rows_.begin(), rows_.end(), [&name](const StatedPass& row) { return row.declaration.name == name; });
    return found != rows_.end() ? &*found : nullptr;
}

const PassChain::StatedPass* PassChain::rowForName(const String& name) const noexcept
{
    const auto found = std::find_if(rows_.begin(), rows_.end(), [&name](const StatedPass& row) { return row.declaration.name == name; });
    return found != rows_.end() ? &*found : nullptr;
}

PassChain::StatedPass* PassChain::rowForRole(const String& role) noexcept
{
    const auto found = std::find_if(rows_.begin(), rows_.end(), [&role](const StatedPass& row) { return row.role == role; });
    return found != rows_.end() ? &*found : nullptr;
}

const PassChain::StatedPass* PassChain::rowForRole(const String& role) const noexcept
{
    const auto found = std::find_if(rows_.begin(), rows_.end(), [&role](const StatedPass& row) { return row.role == role; });
    return found != rows_.end() ? &*found : nullptr;
}

void PassChain::reportUnknownRole(const String& role)
{
    // ONE sentence for one condition - this chain states no pass under that role - whatever the caller asked for; the
    // call it names is the one that needs a row to act on.
    if (!role_refused_.shouldReport()) {
        return;
    }
    const String message = vn::format(u8"this chain states no pass as '{}', so nothing changed: state it with "
                                      u8"PassChain::addPass / addOverlay (or build with the recipe option that declares it)",
                                      role);
    diagnostics_.reportEngineProblem(detail::engineProblem(
      u8"engine.chain.unknown_role", vn::graphics::DiagnosticCategory::UnsupportedRequest, message, role));
}

bool PassChain::addPass(const PassDesc& desc, const String& role)
{
    // THE SHAPE IS ONE ROW TABLE (see StatedPass): a host STATES its passes, and `apply()` hands the whole shape over
    // once - a pass that reads a name another pass of the same chain publishes cannot be validated one row at a time.
    // The node comes back after apply(), by name, which is the identity a plan uses; the role is this chain's own
    // bookkeeping (what passByRole() asks for), and it names ONE pass: two rows under one role would make passByRole(role),
    // setPassEnabled(role) and overlayContent(role) answer "whichever is first".
    if (desc.name.empty()) {
        return false; // a plan identifies a pass by its name; an unnamed row is not stateable
    }
    if (!role.empty()) {
        const StatedPass* const named = rowForRole(role);
        if (named != nullptr && named->declaration.name != desc.name) {
            const String message = vn::format(u8"the role '{}' already names the pass '{}', so the pass '{}' was not "
                                              u8"declared: state one pass per role (a second declaration of the same name "
                                              u8"replaces it)", role, named->declaration.name, desc.name);
            diagnostics_.reportEngineProblem(detail::engineProblem(
              u8"engine.chain.role_conflict", vn::graphics::DiagnosticCategory::UnsupportedRequest, message, role));
            return false;
        }
    }
    if (StatedPass* const row = rowForName(desc.name); row != nullptr) {
        row->declaration = desc; // a plan identifies a pass by name: a second declaration restates that row
        if (!role.empty()) {
            row->role = role;
        }
        return true;
    }
    StatedPass row;
    row.declaration = desc;
    row.role        = role;
    rows_.push_back(std::move(row));
    return true;
}

ChainOutcome PassChain::apply()
{
    // THE ROWS ARE THE SHAPE: every committed edit wrote a row (see restate), so the plan is the projection of this
    // chain's table and nothing has to be read back from the nodes.
    return commit(std::span<const PassDesc>{});
}

ChainOutcome PassChain::commit(std::span<const PassDesc> replacements)
{
    // BOTH PRECONDITIONS LIVE HERE, IN ONE ORDER: the replacement names belong to this chain, and the engine this
    // chain states rows on still exists. A set that is only partly this chain's states nothing (see restate), and a
    // name this chain does not state is never a row the engine may be told about - "not this chain's" is an answer,
    // not a refusal to report (a host's own rows go through applyPlan). Layout candidates are built from rows, so
    // resize() reaches this same path and cannot skip either check.
    for (const PassDesc& desc : replacements) {
        if (rowForName(desc.name) == nullptr) {
            return ChainOutcome{ ChainOutcome::Status::NotStated };
        }
    }
    if (!registry_.isValid()) {
        return ChainOutcome{ ChainOutcome::Status::Refused, {}, PlanRefusal::EngineGone };
    }

    // `PassRegistry::applyPlan` takes the plan as a value, so the shape a caller stated and the shape the engine holds
    // cannot drift - and the rows a live edit proposes are stated in the plan, not in the table, until it is taken.
    Plan plan;
    plan.passes.reserve(rows_.size());
    for (const StatedPass& row : rows_) {
        const PassDesc* stated = &row.declaration;
        // THE LAST REPLACEMENT FOR A NAME WINS, EXACTLY AS THE ROW WRITE BELOW DOES: a caller that states one row
        // twice (restyle's rows beside a field the style also states) gets the same shape in the plan it commits and
        // in the table that follows it - scanning past a match keeps the two in step instead of committing the first
        // declaration while remembering the last.
        for (const PassDesc& desc : replacements) {
            if (desc.name == row.declaration.name) {
                stated = &desc;
            }
        }
        plan.passes.push_back(*stated);
    }
    // THE CHAIN'S ROWS ARE THE SHAPE IT STATES (`PlanScope::Replace`): a declaration this chain no longer has leaves
    // the frame with it. A MERGE here would keep a pass nobody states any more - which is what a rebuilt chain looked
    // like before `T95` gave the engine the removal half.
    // ONE DIAGNOSTIC HOME: `PassRegistry::applyPlan` reaches the engine's `applyPlan`, whose one route already reports
    // every refused problem (`engine.compile.plan_refused`) and the Busy episode. The chain reports nothing a second
    // time - its answer carries the engine's problems and refusal unchanged (`ChainOutcome`'s contract) - so one
    // refused shape reads as one message, whichever layer the host called.
    // A CHAIN'S COMMIT WAITS FOR THE FRAME IN FLIGHT (PlanWait::Wait): its verbs are the UI's picture edits (adopt,
    // resize, restyle, toggle, rebind), so a frame being answered must not refuse them - the wait is the one the next
    // frame takes in FramePump::beginFrame (`graphics-threading.md` R8). A commit asked from INSIDE the frame (a hook
    // or a diagnostic sink) still cannot wait for itself and answers Busy.
    PlanResult result = registry_.applyPlan(plan, scope_, PlanScope::Replace, PlanWait::Wait);
    if (!result.applied()) {
        if (result.refused()) {
            return ChainOutcome{ ChainOutcome::Status::Refused, {}, result.refusal };
        }
        return ChainOutcome{ ChainOutcome::Status::Invalid, std::move(result.problems), PlanRefusal::Busy };
    }
    // THE TABLE FOLLOWS ONLY A TAKEN SHAPE (`G4`): nothing was written above, so a non-applied answer means "nothing
    // happened", and no later, unrelated apply() can publish a change the caller was told had not been made.
    for (const PassDesc& desc : replacements) {
        StatedPass* const row = rowForName(desc.name);
        if (row != nullptr) {
            row->declaration = desc;
        }
    }
    return ChainOutcome{ ChainOutcome::Status::Applied };
}

ChainOutcome PassChain::restate(const PassDesc& desc)
{
    // ONE ROW IS THE ONE-ELEMENT CASE OF THE SET (`G1`): the shape, the all-or-nothing answer and "a row is written
    // only when the engine took it" are the same answers as restate(std::span), not a second copy of them.
    return restate(std::span<const PassDesc>(&desc, 1U));
}

ChainOutcome PassChain::restate(std::span<const PassDesc> descs)
{
    // NOTHING TO STATE IS NOT A REFUSAL: an empty statement (every field of a style already what it is) changed
    // nothing, which is exactly what the caller asked for.
    if (descs.empty()) {
        return ChainOutcome{ ChainOutcome::Status::Applied };
    }
    return commit(descs);
}

void PassChain::setWindowPass(const String& name)
{
    // The name is the statement; the node is resolved when it is asked for (see presentingPass), so a pass stated
    // after this call still answers once the plan is applied.
    window_name_ = name;
}

VN_GRAPHICS_NS_END
