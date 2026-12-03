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
    return std::any_of(rows_.begin(), rows_.end(), [this, scene](const StatedPass& row) {
        const raw_ptr<RenderPass> pass = registry_.findFor(row.declaration.name, scope_);
        return pass != nullptr && pass->content() == scene;
    });
}

raw_ptr<RenderPass> PassChain::presentingPass() const
{
    // Resolved on read, like picturePass(): the node is the engine's, so a cached pointer would be a second answer
    // that every apply() has to keep in step.
    return window_name_.empty() ? nullptr : registry_.findFor(window_name_, scope_);
}

void PassChain::setPicturePass(const String& name)
{
    picture_name_ = name;
}

raw_ptr<RenderPass> PassChain::picturePass() const
{
    // Unset means the presenting pass: a chain that draws straight into the window has one pass for both.
    const String& name = picture_name_.empty() ? window_name_ : picture_name_;
    return name.empty() ? nullptr : registry_.findFor(name, scope_);
}

ShadingMode PassChain::shadingMode() const noexcept
{
    return mode_;
}

bool PassChain::canExpress(ShadingMode mode) const
{
    const raw_ptr<RenderPass> picture = picturePass();
    if (picture == nullptr) {
        return false; // nothing draws: there is no picture pass to override
    }
    // Lit is the ABSENT override, which even a full-screen picture carries; every other mode lands on the pass that
    // walks geometry.
    return mode == ShadingMode::Lit || picture->declaration().kind == DrawKind::Scene;
}

bool PassChain::setShadingMode(ShadingMode mode)
{
    RenderPass* const picture = picturePass();
    if (picture == nullptr) {
        return false; // nothing draws: there is no picture pass to override
    }
    const PassDesc current = picture->declaration();
    if (!canExpress(mode)) {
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

bool PassChain::addOverlay(const String& role, raw_ptr<Object> content, const PassDesc& desc, OverlayPlacement layout)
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

bool PassChain::setOverlayUpdater(const String& role, raw_ptr<FrameUpdate> updater)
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
    for (const StatedPass& row : rows_) {
        if (row.worker != nullptr) {
            row.worker->onFrame(context);
        }
    }
}

raw_ptr<RenderPass> PassChain::pass(const String& role) const noexcept
{
    const StatedPass* const row = rowForRole(role);
    return row != nullptr ? registry_.findFor(row->declaration.name, scope_) : nullptr;
}

raw_ptr<Object> PassChain::overlayContent(const String& role) const noexcept
{
    const StatedPass* const row = rowForRole(role);
    return row != nullptr ? row->content : nullptr;
}

bool PassChain::setPassEnabled(const String& role, bool on)
{
    StatedPass* const row = rowForRole(role);
    if (row == nullptr) {
        // A switch that silently did nothing would leave a host believing the overlay was just hidden: its existence
        // is whoever stated it. Once per episode, because a host may ask every frame and the condition - not the call
        // - is the news.
        reportUnknownRole(role);
        return false;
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
    const raw_ptr<RenderPass> pass = this->pass(role);
    return pass != nullptr && pass->isEnabled();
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
    // here, and every rectangle is committed by the ONE apply() below (a surface change used to be one shape change
    // per overlay, so a refusal half way left the chain half laid out).
    bool laid_out = false;
    for (StatedPass& row : rows_) {
        if (!row.layout) {
            continue;
        }
        const Viewport box = row.layout(width, height, ratio.value);
        if (box.isValid()) {
            row.declaration.viewport = box;
        }
        else {
            row.declaration.viewport.reset();
        }
        laid_out = true;
    }
    if (laid_out) {
        (void)apply();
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
    // Match the DECLARATIONS, not the nodes: the rows are what apply() hands over, and a plan identifies a pass by
    // name - so the edit is expressed once and every other part of each row is untouched.
    std::vector<std::size_t> rows;
    for (std::size_t index = 0; index < rows_.size(); ++index) {
        if (rows_[index].declaration.content.get() == previous) {
            rows.push_back(index);
        }
    }
    if (rows.empty()) {
        return true; // no row draws it: there is nothing to rebind, which is not a failure
    }
    std::vector<PassDesc> previous_rows;
    previous_rows.reserve(rows.size());
    for (const std::size_t index : rows) {
        previous_rows.push_back(rows_[index].declaration);
        rows_[index].declaration.content = replacement;
    }
    if (apply()) {
        return true;
    }
    // A refused plan must not leave the stated shape diverged from the live one: put the declarations back.
    for (std::size_t offset = 0; offset < rows.size(); ++offset) {
        rows_[rows[offset]].declaration = std::move(previous_rows[offset]);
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
    const String message = String(u8"this chain states no pass as '") + role +
                           u8"', so nothing changed: state it with PassChain::addPass / addOverlay (or build with the "
                           u8"recipe option that declares it)";
    diagnostics_.report(vn::graphics::DiagnosticSeverity::Warning, vn::graphics::DiagnosticCategory::UnsupportedRequest, message);
}

bool PassChain::addPass(const PassDesc& desc, const String& role)
{
    // THE SHAPE IS ONE ROW TABLE (see StatedPass): a host STATES its passes, and `apply()` hands the whole shape over
    // once - a pass that reads a name another pass of the same chain publishes cannot be validated one row at a time.
    // The node comes back after apply(), by name, which is the identity a plan uses; the role is this chain's own
    // bookkeeping (what pass() asks for), and it names ONE pass: two rows under one role would make pass(role),
    // setPassEnabled(role) and overlayContent(role) answer "whichever is first".
    if (desc.name.empty()) {
        return false; // a plan identifies a pass by its name; an unnamed row is not stateable
    }
    if (!role.empty()) {
        const StatedPass* const named = rowForRole(role);
        if (named != nullptr && named->declaration.name != desc.name) {
            const String message = String(u8"the role '") + role + u8"' already names the pass '" + named->declaration.name + u8"', so the pass '" + desc.name +
                                   u8"' was not declared: state one pass per role (a second declaration of the same "
                                   u8"name replaces it)";
            diagnostics_.report(vn::graphics::DiagnosticSeverity::Warning, vn::graphics::DiagnosticCategory::UnsupportedRequest, message);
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

bool PassChain::apply()
{
    // THE ROWS ARE THE SHAPE: every committed edit wrote a row (see restate), so the plan is the projection of this
    // chain's table and nothing has to be read back from the nodes.
    return commit(nullptr, 0);
}

bool PassChain::commit(const PassDesc* replacement, std::size_t replace_index)
{
    if (scope_ == nullptr) {
        scope_ = this; // the constructor states it; this is the belt for a moved-from chain
    }
    if (!registry_.isValid()) {
        return false;
    }
    // `PassRegistry::apply` takes the plan as a value, so the shape a caller stated and the shape the engine holds
    // cannot drift - and the ONE row `restate` proposes is stated in the plan, not in the table, until it is taken.
    Plan plan;
    plan.passes.reserve(rows_.size());
    for (std::size_t index = 0; index < rows_.size(); ++index) {
        plan.passes.push_back(replacement != nullptr && index == replace_index ? *replacement : rows_[index].declaration);
    }
    // THE CHAIN'S ROWS ARE THE SHAPE IT STATES (`PlanScope::Replace`): a declaration this chain no longer has leaves
    // the frame with it. A MERGE here would keep a pass nobody states any more - which is what a rebuilt chain looked
    // like before `T95` gave the engine the removal half.
    const PlanResult result = registry_.apply(plan, scope_, PlanScope::Replace);
    if (!result.applied()) {
        for (const PlanProblem& problem : result.problems) {
            diagnostics_.report(vn::graphics::DiagnosticSeverity::Warning,
                                vn::graphics::DiagnosticCategory::PassProtocolViolation,
                                String(u8"chain pass refused [") + detail::planCodeText(problem.code) + String(u8"]: ") + problem.detail);
        }
        return false;
    }
    return true;
}

bool PassChain::restate(const PassDesc& desc)
{
    // THE ROW IS WRITTEN ONLY WHEN THE ENGINE TOOK THE SHAPE (`G4`): a row written before the commit would make "false"
    // mean "refused, but pending", and the next unrelated apply() would publish a change the caller was told had not
    // happened. The candidate shape is handed over first; the table follows on success.
    std::size_t index = 0;
    for (; index < rows_.size(); ++index) {
        if (rows_[index].declaration.name == desc.name) {
            break;
        }
    }
    if (index == rows_.size()) {
        return false; // not this chain's row (a host's own rows are edited through applyPlan's scoped form)
    }
    if (!commit(&desc, index)) {
        return false;
    }
    rows_[index].declaration = desc;
    return true;
}

void PassChain::setWindowPass(const String& name)
{
    // The name is the statement; the node is resolved when it is asked for (see presentingPass), so a pass stated
    // after this call still answers once the plan is applied.
    window_name_ = name;
}

VN_GRAPHICS_NS_END
