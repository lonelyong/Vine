#include "SessionShape.hpp"

#include <algorithm>
#include <span>
#include <typeinfo>
#include <utility>
#include <vector>

#include <vine/graphics/PassStage.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>

#include "EngineDiagnostics.hpp"
#include "FrameResources.hpp"
#include "PassScheduler.hpp"
#include "PublicationStore.hpp"
#include "TransientIdentity.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

SessionShape::SessionShape(Diagnostics& diagnostics, PublicationStore& publications, FrameResources& resources) noexcept
  : diagnostics_(diagnostics)
  , publications_(publications)
  , resources_(resources)
  , scheduler_(std::make_unique<PassScheduler>())
{}

SessionShape::~SessionShape() = default;

std::span<const SessionShape::Slot> SessionShape::slots() const noexcept
{
    return std::span<const Slot>(slots_.data(), slots_.size());
}

std::size_t SessionShape::passCount() const noexcept
{
    return slots_.size();
}

sptr<RenderPass> SessionShape::pass(const String& name) const
{
    for (const Slot& slot : slots_) {
        if (slot.pass != nullptr && slot.pass->name() == name) {
            return slot.pass;
        }
    }
    return sptr<RenderPass>();
}

sptr<RenderPass> SessionShape::passFor(const String& name, const void* owner) const
{
    if (owner == nullptr) {
        return pass(name);
    }
    for (const Slot& slot : slots_) {
        if (slot.pass != nullptr && slot.owner == owner && slot.pass->name() == name) {
            return slot.pass;
        }
    }
    return sptr<RenderPass>();
}

std::optional<int> SessionShape::passOrder(const sptr<RenderPass>& pass) const
{
    for (const auto& slot : slots_) {
        if (slot.pass != nullptr && slot.pass == pass) {
            return slot.order;
        }
    }
    return std::nullopt;
}

Plan SessionShape::planFor(const void* owner) const
{
    if (owner == nullptr) {
        return plan();
    }
    Plan shape;
    for (const Slot& slot : slots_) {
        if (slot.pass == nullptr || slot.owner != owner) {
            continue;
        }
        PassDesc desc = slot.pass->declaration();
        desc.order    = slot.order;
        shape.passes.push_back(std::move(desc));
    }
    return shape;
}

Plan SessionShape::plan() const
{
    Plan shape;
    shape.passes.reserve(slots_.size());
    for (const Slot& slot : slots_) {
        if (slot.pass == nullptr) {
            continue;
        }
        PassDesc desc = slot.pass->declaration();
        // The EFFECTIVE order, stated: the shape read back is the shape that reproduces it, even when the
        // declaration only named a stage.
        desc.order    = slot.order;
        shape.passes.push_back(std::move(desc));
    }
    return shape;
}

FrameTable SessionShape::frameTable(std::span<const PassCost> answered) const
{
    FrameTable table;
    table.passes.reserve(slots_.size());
    for (const Slot& slot : slots_) {
        const RenderPass* const pass = slot.pass.get();
        if (pass == nullptr) {
            continue;
        }
        PassRow row;
        row.pass          = pass;
        row.order         = slot.order;
        row.name          = pass->name();
        row.content       = pass->content();
        row.camera        = pass->camera();
        row.layer_mask    = pass->layerMask();
        row.selection     = pass->declaration().selection;
        row.target        = pass->renderTarget();
        row.enabled       = pass->isEnabled();
        row.clears_color  = pass->isClearEnabled();
        row.clear_color   = pass->clearColor();
        row.clears_depth  = pass->shouldClearDepth();
        // The WHOLE declaration list, spelled for a reader: an input stated by object (a shadow map, an
        // MRT g-buffer) is as much a fact of the frame as one stated by name (see ImageInput::description).
        row.inputs.reserve(pass->inputs().size());
        for (const ImageInput& input : pass->inputs()) {
            row.inputs.push_back(input.description());
        }
        row.output = pass->outputName();
        // THE COST IS THE ANSWERED FRAME'S, JOINED BY THE ROW'S REGISTRATION TICKET: a row only takes a number that
        // names THIS row, so a pass registered, removed or re-ordered after that frame answers 0 rather than
        // inheriting a neighbour's cost (see detail::PassCost). The ticket is the shape's identity for a row; the pass
        // node's ADDRESS is not one - a replacement node of the same kind is often handed the removed node's block.
        // One linear scan over the answered frame's entries - a read path, not a per-frame one.
        for (const PassCost& cost : answered) {
            if (cost.registration == slot.registration) {
                row.record_micros = cost.micros;
                break;
            }
        }
        row.viewport    = pass->viewport();
        row.depth_range = pass->depthRange();
        table.passes.push_back(std::move(row));
    }
    return table;
}

PlanResult SessionShape::applyPlan(const Plan& plan, const void* owner, PlanScope scope, PendingEffects& effects)
{
    // The host's own bindings serve names too (see RenderEngine::publish), so validation must know them or it would
    // refuse a plan that reads a picture the host hands in. A SCOPED plan also reads names its siblings publish: those
    // rows are not in this plan, so they are external inputs exactly like a host binding. THE LIVE NAMES, not the
    // frame's head copy: a plan is applied between frames and must see a binding published a moment ago (C23).
    std::vector<String> external = resources_.hostBindingNames();
    if (owner != nullptr) {
        for (const Slot& slot : slots_) {
            if (slot.pass == nullptr || slot.owner == owner) {
                continue;
            }
            // A sibling's OUTPUT name is a valid input name (a consumer resolves names through the publication table,
            // never a pass' own name): a scoped plan may read what a sibling publishes without owning the row. A
            // sibling's PASS name is not a served input and must not be listed as one.
            if (!slot.pass->outputName().empty()) {
                external.push_back(slot.pass->outputName());
            }
        }
    }

    PlanResult result;
    // A PLAN'S NAMES ARE ITS OWN: validation checks one row per name INSIDE this plan. Another owner's row of the
    // same name is a different identity - `(owner, name)` is the table's key - so two contributors (two views, each
    // with its own "main") may coexist; `pass(name)` answers the first row and `passFor(name, owner)` is unambiguous.
    result.problems = validatePlan(plan, std::span<const String>(external.data(), external.size()));
    if (result.problems.empty() && owner != nullptr) {
        // THE RESULTING SHAPE, NOT ONLY THE PLAN: a sibling row that survives this scoped apply shares the
        // session-wide transient table with the rows this plan states, so a contradicting declaration is refused
        // before anything is removed or replaced (see appendSurvivingTransientConflicts).
        appendSurvivingTransientConflicts(plan, owner, scope, result.problems);
    }
    if (!result.problems.empty()) {
        // ALL OR NOTHING: a half-applied shape would be a shape nobody declared. The answer is the return value; the
        // diagnostic is for the log, one per problem per CALL (a host call, not a frame, so the call is the episode) -
        // collected here and emitted after the engine releases the phase gate (see PendingEffects).
        for (const PlanProblem& problem : result.problems) {
            effects.reports.push_back(detail::engineProblem(u8"engine.compile.plan_refused",
                                                            vn::graphics::DiagnosticCategory::PassProtocolViolation,
                                                            String(u8"plan refused [") + planCodeText(problem.code) + String(u8"]: ") + problem.detail));
        }
        result.outcome = PlanResult::Outcome::Invalid;
        return result;
    }

    applyPlanRows(plan, owner, scope, effects);
    return result;
}


void SessionShape::appendSurvivingTransientConflicts(const Plan& plan, const void* owner, PlanScope scope, std::vector<PlanProblem>& problems) const
{
    if (owner == nullptr) {
        return; // a whole-session plan replaces every row; validatePlan checked its own table
    }
    const auto named_by_plan = [&plan](const String& name) {
        return std::any_of(plan.passes.begin(), plan.passes.end(), [&name](const PassDesc& desc) { return desc.name == name; });
    };
    // A ROW THIS PLAN WILL NOT REPLACE IS A SURVIVOR: every other owner's row, plus (for a Merge) this owner's
    // row that the plan does not name. A Replace plan removes this owner's unnamed rows and validatePlan checked
    // every row the plan itself states.
    for (const PassDesc& desc : plan.passes) {
        if (!desc.target.isTransient() || !desc.target.isValid()) {
            continue;
        }
        for (const Slot& slot : slots_) {
            if (slot.pass == nullptr) {
                continue;
            }
            const bool mine = slot.owner == owner;
            if (mine && (scope == PlanScope::Replace || named_by_plan(slot.pass->name()))) {
                continue; // removed, or replaced by this plan (its own rows were already compared by validatePlan)
            }
            const Target& existing = slot.pass->declaration().target;
            if (!existing.isTransient() || !existing.isValid() || existing.name() != desc.target.name()) {
                continue;
            }
            if (detail::sameTransientTarget(existing, desc.target)) {
                continue;
            }
            problems.push_back(PlanProblem{
                PlanProblemCode::TransientConflict,
                desc.name,
                String(u8"pass '") + desc.name + String(u8"' declares the transient target '") + desc.target.name() +
                    String(u8"' with a different shape or extent than pass '") + slot.pass->name() +
                    String(u8"', which already declares it in this session: one identity names ONE target across every "
                           u8"scope, so both declarations must state the same shape and extent - or each its own name") });
            break; // one problem per contradicting plan row: the fix is the row's declaration
        }
    }
}

void SessionShape::applyPlanRows(const Plan& plan, const void* owner, PlanScope scope, PendingEffects& effects)
{
    // A SHAPE CHANGE INVALIDATES THE LAST COMPILE'S PASS PUBLICATIONS: their passes may be removed, re-pointed or
    // renamed here, so `resolve()` must not read a row through a stale identity until the next frame compiles.
    resources_.clearPublications();
    // PHASE 1 - REMOVE what the plan no longer names. Collected first: removePass() mutates the table and releases
    // backend state, so it must run once per pass and never while the table is being walked.
    //
    // WHOSE ROWS ARE SPEAKING: the whole-session form speaks for every row and always replaces; a scoped plan speaks
    // for its owner's rows only, and removes them only when it states a REPLACE - a MERGE plan's "not in my plan"
    // means "not mine", never "gone" (see PlanScope).
    std::vector<sptr<RenderPass>> doomed;
    for (const Slot& slot : slots_) {
        if (slot.pass == nullptr) {
            continue;
        }
        if (owner != nullptr && (scope == PlanScope::Merge || slot.owner != owner)) {
            continue;
        }
        const String name  = slot.pass->name();
        const bool   named = std::any_of(plan.passes.begin(), plan.passes.end(), [&name](const PassDesc& desc) { return desc.name == name; });
        if (!named) {
            doomed.push_back(slot.pass);
        }
    }
    // RESET RIGHT AFTER THE REMOVAL: the entry's share is the one that kept the node alive past removePass (which
    // already lets go of its own copy on return), so dropping it here ends the node before phase 2 allocates the
    // replacement - the same lifetime the borrowed-pointer list had.
    for (sptr<RenderPass>& pass : doomed) {
        removePass(pass, effects);
        pass.reset();
    }

    // PHASE 2 - UPDATE the names both shapes state, ADD the ones only the plan states.
    for (const PassDesc& desc : plan.passes) {
        const int order = desc.order.value_or(passStageOrder(desc.stage));

        // A scoped plan speaks only for its own rows: its identity is (owner, name), so two contributors may each
        // state a pass of the same name (two views of one engine, each with its own "main").
        Slot* existing = nullptr;
        for (Slot& slot : slots_) {
            if (slot.pass == nullptr || (owner != nullptr && slot.owner != owner)) {
                continue;
            }
            if (slot.pass->name() == desc.name) {
                existing = &slot;
                break;
            }
        }

        if (existing != nullptr && existing->pass->declaration().kind == desc.kind) {
            // IN PLACE: the node survives, so everything the backend keyed by it survives too - and a declaration
            // that only changed its target is an update, not a remove plus an add (see P7).
            detail::PassNode::adopt(*existing->pass, desc);
            existing->order = order;
            continue;
        }

        // A NAME THAT CHANGED KIND cannot become the other object: replace it, keeping who owned it.
        const void* existing_owner = nullptr;
        if (existing != nullptr) {
            existing_owner = existing->owner;
            removePass(existing->pass, effects);
        }

        Slot slot;
        slot.pass  = makePassNode(desc, effects);
        slot.order = order;
        slot.owner = owner != nullptr ? owner : existing_owner;
        insertSlot(std::move(slot));
    }

    // PHASE 3 - the table is ordered by the orders the plan just stated (an update can move a pass in the frame).
    std::stable_sort(slots_.begin(), slots_.end(), [](const Slot& left, const Slot& right) { return left.order < right.order; });
}

bool SessionShape::bindPassContent(const sptr<RenderPass>& pass, sptr<Scene> content)
{
    for (auto& slot : slots_) {
        if (slot.pass != nullptr && slot.pass == pass) {
            // The declaration owns it (PassDesc::content), so there is one storage and the compile reads the same
            // scene this call bound. A CONTENT BINDING IS ONE DECLARATION DIFF, not a setter: the node adopts the
            // declaration it already stated with the content field replaced.
            PassDesc desc  = slot.pass->declaration();
            desc.content   = std::move(content);
            detail::PassNode::adopt(*slot.pass, std::move(desc));
            return true;
        }
    }
    // An unregistered pass (or null) is not a binding: say so instead of reporting success for a change that did
    // not happen. The caller can still register it and bind again.
    return false;
}

rptr<Scene> SessionShape::contentOf(const sptr<RenderPass>& pass) const
{
    for (const auto& slot : slots_) {
        if (slot.pass != nullptr && slot.pass == pass) {
            return slot.pass->content();
        }
    }
    return nullptr;
}

void SessionShape::removePassesOwnedBy(const void* owner, PendingEffects& effects)
{
    // EVERY row of that owner: the bound is the ticket not handed out yet, so every row that exists now is inside
    // it. (A deferred take-back passes the ticket it recorded when it was asked, see applyDeferredTakeBacks.)
    removeOwnedRows(owner, next_registration_, effects);
}

void SessionShape::deferTakeBack(const void* owner)
{
    if (owner == nullptr) {
        return; // unowned passes belong to whoever added them; no chain can take them back
    }
    // THE TICKET IS TAKEN NOW, WITH THE ENGINE'S PHASE GATE HELD (see the header): every row that exists at this
    // instant has a smaller one, and every row a later object registers at the same address gets a larger one - so
    // the drain can tell the requester's rows from a stranger's, which the address alone no longer can.
    const std::lock_guard<std::mutex> lock(deferred_mutex_);
    deferred_take_backs_.push_back(DeferredTakeBack{ owner, next_registration_ });
}

void SessionShape::applyDeferredTakeBacks(RenderBackend* device)
{
    // THE LIST IS TAKEN, NOT WALKED UNDER THE LOCK: an asker on another thread appends here, and `removePass`
    // releases backend state (a device call) - neither may happen while the other holds the queue's lock.
    std::vector<DeferredTakeBack> asked;
    {
        const std::lock_guard<std::mutex> lock(deferred_mutex_);
        asked.swap(deferred_take_backs_);
    }
    for (const DeferredTakeBack& request : asked) {
        PendingEffects effects;
        removeOwnedRows(request.owner, request.registration, effects);
        flushShapeChange(effects, device);
    }
}

void SessionShape::flushShapeChange(const PendingEffects& effects, RenderBackend* device)
{
    // THE EFFECTS RUN OUTSIDE THE GATE (see PendingEffects): releases first, matching the order a removal took before
    // it was split, then the collected reports. A sink may therefore re-enter the engine without deadlocking.
    if (device != nullptr) {
        for (const PendingEffects::Release& release : effects.releases) {
            if (release.pass == nullptr) {
                continue;
            }
            device->releasePass(release.pass.get());
            if (release.target != nullptr) {
                device->releaseRenderTarget(release.target);
            }
        }
    }
    for (const RenderDiagnostic& diagnostic : effects.reports) {
        diagnostics_.report(diagnostic);
    }
}

void SessionShape::removeOwnedRows(const void* owner, std::uint64_t before, PendingEffects& effects)
{
    if (owner == nullptr) {
        return; // unowned passes belong to whoever added them; no chain can take them back
    }
    resources_.clearPublications();
    // Collected first: removePass() mutates the table, and the release path it takes (backend state, an owned
    // target) must run once per pass - which is exactly what removePass does for a handle.
    std::vector<sptr<RenderPass>> doomed;
    for (const Slot& slot : slots_) {
        if (slot.owner == owner && slot.pass != nullptr && slot.registration < before) {
            doomed.push_back(slot.pass);
        }
    }
    for (sptr<RenderPass>& pass : doomed) {
        removePass(pass, effects);
        pass.reset();
    }
}

rptr<const RenderPass> SessionShape::firstEnabledPassWithATarget() const noexcept
{
    for (const Slot& slot : slots_) {
        if (slot.pass != nullptr && slot.pass->isEnabled() && slot.pass->renderTarget() != nullptr) {
            return slot.pass.get();
        }
    }
    return nullptr;
}

sptr<RenderPass> SessionShape::insertSlot(Slot slot)
{
    if (slot.pass == nullptr) {
        return nullptr;
    }
    // Registering the same pass instance twice is ignored: it would otherwise run twice per frame. To rebind
    // content use bindPassContent(); to change the order remove the pass and re-add it.
    for (const auto& existing : slots_) {
        if (existing.pass.get() == slot.pass.get()) {
            return nullptr;
        }
    }
    // THE TICKET (see deferTakeBack): insertion is the only place a row joins the table, so it is the only place one
    // takes a number - and it happens under the engine's phase gate, the same one a take-back reads the count under.
    slot.registration = next_registration_++;
    // Keep the slots ascending by order; equal orders preserve insertion order (stable), so ties are resolved
    // by the order a plan states.
    const int  order      = slot.order;
    const auto it         = std::find_if(slots_.begin(), slots_.end(), [order](const Slot& existing) { return existing.order > order; });
    const auto registered = slots_.insert(it, std::move(slot));
    return registered->pass;
}

sptr<RenderPass> SessionShape::makePassNode(const PassDesc& desc, PendingEffects& effects)
{
    // The declaration is turned into the engine's ONE node type ONCE, and the node then IS the declaration
    // (RenderPass::declaration): a descriptor-declared pass and a hand-built one cannot drift apart, because by the
    // time the engine holds it, it is a hand-built pass whose kind is the declaration's own (see RenderPass).
    sptr<RenderPass> node = vn::make_shared<RenderPass>();

    // The depth edge comes with the pass that states it (see PassDesc::depth_view). Three answers, in the order a
    // host can act on them:
    //   * a LAYERED view is not a mechanism this SDK has yet (a target carries one depth image) - refused, said
    //     once, and never silently turned into "the whole image";
    //   * a target draws against ONE depth image, so a second, DIFFERENT declaration is refused too, once per
    //     (target, image) pair - the first declaration stands;
    //   * otherwise the declaration becomes the target's mechanism (adoptDesc applies it, and the pass keeps it, so a
    //     later setRenderTarget carries the edge along).
    // A refused view is dropped from what the pass adopts rather than left to the pass: the refusal is this compile's
    // judgement, and a declaration the SDK cannot honour must not look accepted on the node.
    PassDesc adopted = desc;
    if (adopted.depth_view.has_value()) {
        const DepthView declared = *adopted.depth_view;
        if (declared.isValid() && declared.layer() != 0) {
            if (layered_depth_reported_.shouldReport()) {
                effects.reports.push_back(detail::engineProblem(u8"engine.compile.layered_depth_refused",
                                                                vn::graphics::DiagnosticCategory::UnsupportedRequest,
                                                                u8"a pass names a layered depth view; layered targets are not built yet, so "
                                                                u8"the declaration is refused"));
            }
            adopted.depth_view.reset();
        }
        else if (adopted.target.target() != nullptr && declared.isValid()) {
            const DepthView current = adopted.target.target()->sharedDepth();
            if (current.isValid() && current.target() != declared.target()) {
                if (depth_view_conflicts_.insert(std::make_pair(adopted.target.target(), declared.target())).second) {
                    effects.reports.push_back(detail::engineProblem(u8"engine.compile.depth_view_conflict",
                                                                    vn::graphics::DiagnosticCategory::UnsupportedRequest,
                                                                    u8"two passes name different depth views for one target; the first "
                                                                    u8"declaration stands and this one is refused"));
                }
                adopted.depth_view.reset();
            }
        }
    }
    detail::PassNode::adopt(*node, std::move(adopted));
    return node;
}

void SessionShape::removePass(const sptr<RenderPass>& pass, PendingEffects& effects)
{
    // THE INVOCATION MAY BE THE PASS' LAST REFERENCE (its slot is one, and a host that just added a pass and forgot
    // its handle has nothing else), so hold it for the length of this call: the erase below can drop the last count,
    // and everything after it reads the pass - the same rule clearPasses states for the same reason (measured: a
    // heap-use-after-free of the pass' render target, found by the thread sanitizer because it checks liveness too).
    // The copy happens BEFORE the erase, so even a caller that passed the slot's own handle stays valid below.
    const sptr<RenderPass> keep_alive = pass;
    const auto             old_size   = slots_.size();
    // The order the pass ran at is not kept anywhere: the slot list IS the answer (see passOrder), and a pass
    // that is gone has none.
    rptr<RenderTarget> transient_owned = nullptr;
    for (const Slot& slot : slots_) {
        if (slot.pass == keep_alive) {
            transient_owned = slot.transient.get();
            break;
        }
    }
    slots_.erase(std::remove_if(slots_.begin(), slots_.end(), [&keep_alive](const Slot& slot) { return slot.pass == keep_alive; }), slots_.end());

    // A pass is registered at most once, so any removal drops its only user:
    // record the backend state it retained — keyed by the pass itself (see
    // RenderDevice::releasePass) — plus any off-screen target the pass owns. A
    // TRANSIENT it declared is not its own (this engine owns it, and the next compile lets it go when nothing
    // declares it any more), so it is not released here: that would hand the backend a target the engine still
    // holds for another pass declaring the same one. The handle travels in @p effects, keeping the pass (and the
    // borrowed target) alive until the caller runs the release after unlocking the phase gate.
    if (keep_alive != nullptr && slots_.size() != old_size) {
        rptr<RenderTarget> owned_target = keep_alive->renderTarget();
        if (owned_target == transient_owned) {
            owned_target = nullptr;
        }
        effects.releases.push_back(PendingEffects::Release{ keep_alive, owned_target });
    }
}

} // namespace detail

VN_GRAPHICS_NS_END
