#include <vine/graphics/PassChain.hpp>

#include <algorithm>
#include <vector>

#include <vine/graphics/BuiltinShaders.hpp>
#include <vine/graphics/PassDesc.hpp>
#include <vine/graphics/Plan.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>

#include "PixelGeometry.hpp"

VN_GRAPHICS_NS_BEGIN

PassChain::PassChain(PassRegistry registry, DiagnosticsHandle diagnostics, const void* scope)
  : registry_(std::move(registry))
  , diagnostics_(std::move(diagnostics))
  , scope_(scope != nullptr ? scope : this)
  , scope_owned_(scope == nullptr)
{}

PassChain::~PassChain()
{
    // The chain IS its registration scope: every pass it applied is filed in the engine's slot table with this chain
    // as its owner (see RenderEngine::applyPlan(plan, owner)), so ONE call hands them all back - no second list to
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

bool PassChain::draws(raw_ptr<const Scene> scene) const noexcept
{
    if (scene == nullptr) {
        return false;
    }
    // Every pass of the chain, not just the presenting one: a baked picture draws the scene far below and presents a
    // target (see the declaration).
    return std::any_of(entries_.begin(), entries_.end(), [this, scene](const Entry& entry) {
        const raw_ptr<RenderPass> pass = registry_.findFor(entry.name, scope_);
        return pass != nullptr && pass->content() == scene;
    });
}

raw_ptr<RenderPass> PassChain::presentingPass() const
{
    return window_pass_.get();
}

void PassChain::setPicturePass(const String& name)
{
    picture_name_ = name;
}

raw_ptr<RenderPass> PassChain::picturePass() const
{
    // Unset means the presenting pass: a chain that draws straight into the window has one pass for both.
    const String& name = picture_name_.empty() ? window_name_ : picture_name_;
    return registry_.findFor(name, scope_);
}

ShadingMode PassChain::shadingMode() const noexcept
{
    return mode_;
}

bool PassChain::setShadingMode(ShadingMode mode)
{
    RenderPass* const picture = picturePass();
    if (picture == nullptr) {
        return false; // nothing draws: there is no picture pass to override
    }
    const PassDesc current = picture->declaration();
    if (mode != ShadingMode::Lit && current.kind != DrawKind::Scene) {
        // A mode is a PER-GEOMETRY program: the pass it lands on has to walk geometry. A full-screen picture (a
        // deferred lighting pass, or a copy of a baked picture) shades one triangle, so this mode has to be ASSEMBLED
        // for instead - nothing here can make the picture mean it. Reported once per episode, because the alternative
        // is a host that believes it switched something.
        if (mode_refused_.shouldReport()) {
            diagnostics_.report(vn::graphics::DiagnosticSeverity::Warning,
                                vn::graphics::DiagnosticCategory::UnsupportedRequest,
                                String(u8"this chain's picture pass draws a full-screen triangle, so it has no geometry to shade: "
                                       u8"the shading mode was not changed. State the mode when the picture is assembled (a "
                                       u8"Non-Lit mode needs the geometry pass, see ShadingMode)"));
        }
        return false;
    }
    mode_refused_.rearm(); // the condition is over: the next refusal is a new episode

    // Every mode is the same built-in program text with one define, applied to the WHOLE picture pass, and
    // Lit is the per-geometry program the content came with - which is exactly what a null override means.
    // Wireframe is the same idea one layer down: the pass RASTERISES the triangles as their edges (unlit, so
    // the structure reads instead of the shading), and clearing that override is how every other mode goes
    // back to surfaces. The edit is ONE DECLARATION DIFF (see PassChain::restate): nothing here rebuilds anything.
    PassDesc desc = current;
    switch (mode) {
    case ShadingMode::Lit:
        desc.program_override = nullptr;
        desc.polygon_mode.reset();
        break;
    case ShadingMode::Flat:
        desc.program_override = vn::graphics::flatForwardProgram();
        desc.polygon_mode.reset();
        break;
    case ShadingMode::Unlit:
        desc.program_override = vn::graphics::unlitForwardProgram();
        desc.polygon_mode.reset();
        break;
    case ShadingMode::Normals:
        desc.program_override = vn::graphics::normalsForwardProgram();
        desc.polygon_mode.reset();
        break;
    case ShadingMode::Wireframe:
        desc.program_override = vn::graphics::unlitForwardProgram();
        desc.polygon_mode    = PolygonMode::Line;
        break;
    }
    if (!restate(desc)) {
        return false;
    }
    mode_ = mode;
    return true;
}

raw_ptr<RenderPass> PassChain::addOverlay(const String& role, raw_ptr<Object> content, const PassDesc& desc, OverlayPlacement layout)
{
    // The registration and the value are one step: a pass registered under a role nobody recorded, or a value pointing
    // at a pass nothing draws, are both states this method makes unreachable. The content is asked ONCE whether it
    // updates itself per frame (FrameUpdate), so the per-frame walk is a pointer call, not a cast per frame - and
    // setOverlayUpdater can restate that worker afterwards (the last statement wins).
    addPass(desc, role);
    overlays_.push_back(Overlay{ role, content, dynamic_cast<FrameUpdate*>(content), std::move(layout) });
    if (!apply()) {
        return nullptr; // the engine is gone, or the plan was refused (reported once)
    }
    return overlayPass(role);
}

bool PassChain::setOverlayUpdater(const String& role, raw_ptr<FrameUpdate> updater)
{
    const auto found = std::find_if(overlays_.begin(), overlays_.end(), [&role](const Overlay& overlay) { return overlay.role == role; });
    if (found == overlays_.end()) {
        // The same condition setOverlayVisible refuses on - this chain has no such overlay - so it shares that
        // episode: a host asking about a role it never registered is told once, whatever it asked for. The sentence
        // names the call, because "nothing to show or hide" would not be what went wrong here.
        if (overlay_refused_.shouldReport()) {
            const String message = String(u8"this chain has no overlay registered as '") + role +
                                   u8"', so no per-frame worker was stated: register it with "
                                   u8"PassChain::addOverlay (or build with the recipe option that does)";
            diagnostics_.report(vn::graphics::DiagnosticSeverity::Warning, vn::graphics::DiagnosticCategory::UnsupportedRequest, message);
        }
        return false;
    }
    overlay_refused_.rearm();
    found->worker = updater;
    return true;
}

void PassChain::update(const FrameContext& context)
{
    // REGISTRATION ORDER, once per frame (see FrameUpdate): an overlay's own work happens before the frame that draws
    // it, and what it publishes is the value that frame describes. An overlay with no worker (a static content, or a
    // nullptr stated through setOverlayUpdater) is skipped. ONE context for the whole call: an overlay cannot see a
    // different frame than the one next to it.
    for (const Overlay& overlay : overlays_) {
        if (overlay.worker != nullptr) {
            overlay.worker->onFrame(context);
        }
    }
}

raw_ptr<RenderPass> PassChain::pass(const String& role) const noexcept
{
    return passForRole(role);
}

raw_ptr<RenderPass> PassChain::overlayPass(const String& role) const noexcept
{
    return passForRole(role);
}

raw_ptr<RenderPass> PassChain::passForRole(const String& role) const noexcept
{
    const auto found = std::find_if(entries_.begin(), entries_.end(), [&role](const Entry& entry) { return entry.role == role; });
    return found != entries_.end() ? registry_.findFor(found->name, scope_) : nullptr;
}

raw_ptr<Object> PassChain::overlayContent(const String& role) const noexcept
{
    const auto found = std::find_if(overlays_.begin(), overlays_.end(), [&role](const Overlay& overlay) { return overlay.role == role; });
    return found != overlays_.end() ? found->content : nullptr;
}

bool PassChain::setOverlayVisible(const String& role, bool on)
{
    const raw_ptr<RenderPass> overlay = overlayPass(role);
    if (overlay == nullptr) {
        // A switch that silently did nothing would leave a host believing the overlay was just hidden: its existence
        // is whoever registered it (addOverlay). Once per episode, because a host may ask every frame and the
        // condition - not the call - is the news.
        if (overlay_refused_.shouldReport()) {
            const String message = String(u8"this chain has no overlay registered as '") + role +
                                   u8"', so there was nothing to show or hide: register it with "
                                   u8"PassChain::addOverlay (or build with the recipe option that does)";
            diagnostics_.report(vn::graphics::DiagnosticSeverity::Warning, vn::graphics::DiagnosticCategory::UnsupportedRequest, message);
        }
        return false;
    }
    overlay_refused_.rearm();
    PassDesc desc = overlay->declaration();
    desc.enabled   = on;
    return restate(desc);
}

bool PassChain::isOverlayVisible(const String& role) const noexcept
{
    const raw_ptr<RenderPass> overlay = overlayPass(role);
    return overlay != nullptr && overlay->isEnabled();
}

void PassChain::resize(int width, int height, double pixel_ratio)
{
    if (width <= 0 || height <= 0) {
        return;
    }
    // The ratio is stated once by the host and applied where it belongs (see the declaration): the named targets are
    // the consumer that wants device pixels, and the HUD overlays are laid out on the logical surface they were
    // written against (they apply their own ratio).
    const detail::PixelRatio ratio{ pixel_ratio };
    const detail::DeviceSize device = detail::toDeviceSize(detail::LogicalSize{ width, height }, ratio);
    for (const NamedTarget& named : named_targets_) {
        if (named.target != nullptr) {
            named.target->setSize(device.width, device.height);
        }
    }
    // Each overlay lays ITSELF out (see addOverlay): the chain hands over the surface size and the ratio, and the
    // overlay restates its own content's box and ANSWERS the rectangle its pass draws into - the chain states that
    // rectangle, so a layout callback never writes pass state outside it. A third overlay therefore needs no change
    // here.
    for (const Overlay& overlay : overlays_) {
        if (!overlay.layout) {
            continue;
        }
        if (raw_ptr<RenderPass> pass = overlayPass(overlay.role)) {
            const Viewport box = overlay.layout(width, height, ratio.value);
            PassDesc desc     = pass->declaration();
            if (box.isValid()) {
                desc.viewport = box;
            }
            else {
                desc.viewport.reset();
            }
            (void)restate(desc);
        }
    }
}

void PassChain::addTarget(const String& name, intrusive_ptr<RenderTarget> target)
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

raw_ptr<RenderTarget> PassChain::target(const String& name) const noexcept
{
    const auto found = std::find_if(named_targets_.begin(), named_targets_.end(), [&name](const NamedTarget& named) { return named.name == name; });
    return found != named_targets_.end() ? found->target.get() : nullptr;
}

void PassChain::addOwnedScene(intrusive_ptr<Scene> scene)
{
    if (scene == nullptr) {
        return;
    }
    const bool known = std::any_of(owned_scenes_.begin(), owned_scenes_.end(), [&scene](const intrusive_ptr<Scene>& owned) { return owned.get() == scene.get(); });
    if (!known) {
        owned_scenes_.push_back(std::move(scene));
    }
}

bool PassChain::rebindContent(raw_ptr<const Scene> previous, intrusive_ptr<Scene> replacement)
{
    if (previous == nullptr) {
        return false; // nothing identifies the rows
    }
    // Match the DECLARATIONS, not the nodes: the pending shape is what apply() hands over, and a plan identifies a
    // pass by name - so the edit is expressed once and every other part of each row is untouched.
    std::vector<std::size_t> rows;
    for (std::size_t index = 0; index < pending_.passes.size(); ++index) {
        if (pending_.passes[index].content.get() == previous) {
            rows.push_back(index);
        }
    }
    if (rows.empty()) {
        return true; // no row draws it: there is nothing to rebind, which is not a failure
    }
    std::vector<PassDesc> previous_rows;
    previous_rows.reserve(rows.size());
    for (const std::size_t index : rows) {
        previous_rows.push_back(pending_.passes[index]);
        pending_.passes[index].content = replacement;
    }
    if (apply()) {
        return true;
    }
    // A refused plan must not leave the pending shape diverged from the live one: put the declarations back.
    for (std::size_t offset = 0; offset < rows.size(); ++offset) {
        pending_.passes[rows[offset]] = std::move(previous_rows[offset]);
    }
    return false;
}

void PassChain::publishContent()
{
    // ONE OWNER PER SCENE: this chain owns the scenes it draws that nobody else keeps alive (see addOwnedScene), so
    // publishing them is this call's job - the host publishes the content it owns (SceneView::publishContent), and a
    // frame only draws what was published.
    for (const intrusive_ptr<Scene>& scene : owned_scenes_) {
        if (scene != nullptr) {
            (void)scene->publish();
        }
    }
}

void PassChain::addPass(const PassDesc& desc, const String& role)
{
    // THE SHAPE IS A PLAN, HERE TOO (see RenderEngine::applyPlan(plan, owner)): a host only STATES its passes, and
    // `apply()` hands the whole plan over once - a pass that reads a name another pass of the same chain publishes
    // cannot be validated one row at a time. The node comes back after apply(), by name, which is the identity a plan
    // uses; the role is this chain's own bookkeeping (what pass() asks for).
    const auto row = std::find_if(pending_.passes.begin(), pending_.passes.end(), [&desc](const PassDesc& stated) { return stated.name == desc.name; });
    if (row != pending_.passes.end()) {
        *row = desc; // a plan identifies a pass by name: a second declaration restates that row
    }
    else {
        pending_.passes.push_back(desc);
    }
    const auto entry = std::find_if(entries_.begin(), entries_.end(), [&desc](const Entry& stated) { return stated.name == desc.name; });
    if (entry != entries_.end()) {
        if (!role.empty()) {
            entry->role = role;
        }
    }
    else {
        entries_.push_back(Entry{ role, desc.name });
    }
}

bool PassChain::apply()
{
    if (scope_ == nullptr) {
        scope_ = this; // the constructor states it; this is the belt for a moved-from chain
    }
    if (!registry_.isValid()) {
        return false;
    }
    // THE PENDING SHAPE IS THE CURRENT SHAPE: every live edit is a restate() of one declaration (see E-04), so there is
    // nothing to refresh from the nodes - the nodes ARE what this chain last applied, and the plan diff makes an
    // unchanged row an in-place update.
    Plan plan = pending_;
    const PlanResult result = registry_.apply(plan, scope_);
    if (!result.applied()) {
        for (const PlanProblem& problem : result.problems) {
            diagnostics_.report(vn::graphics::DiagnosticSeverity::Warning,
                                vn::graphics::DiagnosticCategory::PassProtocolViolation,
                                String(u8"chain pass refused [") + detail::planCodeText(problem.code) + String(u8"]: ") + problem.detail);
        }
        return false;
    }
    pending_     = std::move(plan);
    window_pass_ = registry_.findFor(window_name_, scope_);
    return true;
}

bool PassChain::restate(const PassDesc& desc)
{
    const auto found = std::find_if(pending_.passes.begin(), pending_.passes.end(), [&desc](const PassDesc& row) { return row.name == desc.name; });
    if (found == pending_.passes.end()) {
        return false; // not this chain's row (a host's own rows are edited through applyPlan's scoped form)
    }
    *found = desc;
    return apply();
}

void PassChain::setWindowPass(const String& name)
{
    window_name_ = name;
    // Before apply() there is no node yet; after it (and after every re-apply) the name resolves.
    window_pass_ = registry_.findFor(window_name_, scope_);
}

VN_GRAPHICS_NS_END
