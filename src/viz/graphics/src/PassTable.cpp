#include "PassTable.hpp"

#include <algorithm>
#include <span>
#include <typeinfo>
#include <utility>
#include <vector>

#include <vine/Format.hpp>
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

PassTable::PassTable(Diagnostics& diagnostics, PublicationStore& publications, FrameResources& resources) noexcept
  : diagnostics_(diagnostics)
  , publications_(publications)
  , resources_(resources)
  , scheduler_(std::make_unique<PassScheduler>())
{}

PassTable::~PassTable() = default;

void PassTable::announceContentFrame(std::uint64_t token)
{
    // THE TABLE LOCK KEEPS THE ROW LIST STILL WHILE THE CONTENT HALF ANNOUNCES ITS TOKEN: a deferred take-back or a
    // plan change cannot erase a node an iteration is walking. Scene::setContentFrame stores one number (it calls no
    // host code), so holding the lock across the walk is the whole contract.
    const std::lock_guard<std::mutex> lock(table_mutex_);
    for (const Entry& entry : entries_) {
        if (entry.pass == nullptr) {
            continue;
        }
        if (rptr<Scene> scene = entry.pass->content()) {
            scene->setContentFrame(token);
        }
    }
}

std::size_t PassTable::passCount() const noexcept
{
    const std::lock_guard<std::mutex> lock(table_mutex_);
    return entries_.size();
}

sptr<RenderPass> PassTable::pass(const String& name) const
{
    const std::lock_guard<std::mutex> lock(table_mutex_);
    for (const Entry& entry : entries_) {
        if (entry.pass != nullptr && entry.pass->name() == name) {
            return entry.pass;
        }
    }
    return sptr<RenderPass>();
}

sptr<RenderPass> PassTable::passFor(const String& name, PassScope owner) const
{
    if (!owner.isValid()) {
        return sptr<RenderPass>();
    }
    const std::lock_guard<std::mutex> lock(table_mutex_);
    for (const Entry& entry : entries_) {
        if (entry.pass != nullptr && entry.owner == owner && entry.pass->name() == name) {
            return entry.pass;
        }
    }
    return sptr<RenderPass>();
}

std::optional<int> PassTable::passOrder(const sptr<RenderPass>& pass) const
{
    const std::lock_guard<std::mutex> lock(table_mutex_);
    for (const auto& entry : entries_) {
        if (entry.pass != nullptr && entry.pass == pass) {
            return entry.order;
        }
    }
    return std::nullopt;
}

Plan PassTable::collectPlan(PassScope owner) const
{
    Plan plan;
    plan.passes.reserve(entries_.size());
    const bool scoped = owner.isValid();
    for (const Entry& entry : entries_) {
        if (entry.pass == nullptr || (scoped && entry.owner != owner)) {
            continue;
        }
        PassDesc desc = entry.pass->declaration();
        // The EFFECTIVE order, stated: the plan read back reproduces the table, even when the declaration only
        // named a stage.
        desc.order    = entry.order;
        plan.passes.push_back(std::move(desc));
    }
    return plan;
}

Plan PassTable::planFor(PassScope owner) const
{
    if (!owner.isValid()) {
        return Plan{};
    }
    const std::lock_guard<std::mutex> lock(table_mutex_);
    return collectPlan(owner);
}

Plan PassTable::plan() const
{
    const std::lock_guard<std::mutex> lock(table_mutex_);
    return collectPlan(PassScope{});
}

FrameTable PassTable::frameTable(std::span<const PassCost> answered) const
{
    const std::lock_guard<std::mutex> lock(table_mutex_);
    FrameTable table;
    table.passes.reserve(entries_.size());
    for (const Entry& entry : entries_) {
        const RenderPass* const pass = entry.pass.get();
        if (pass == nullptr) {
            continue;
        }
        PassRow row;
        row.pass          = pass;
        row.order         = entry.order;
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
        // inheriting a neighbour's cost (see detail::PassCost). The ticket is the table's identity for an entry; the pass
        // node's ADDRESS is not one - a replacement node of the same kind is often handed the removed node's block.
        // One linear scan over the answered frame's entries - a read path, not a per-frame one.
        for (const PassCost& cost : answered) {
            if (cost.ticket == entry.ticket) {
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

PlanResult PassTable::applyPlan(const Plan& plan, PassScope owner, PlanScope scope, PendingEffects& effects)
{
    // THE WHOLE DIFF IS ONE TABLE TRANSACTION AGAINST READERS: a getter running concurrently sees the table before or
    // after it, never a row erased on the way to its replacement. No host callback runs here (reports and releases
    // are collected in @p effects and flushed by the caller after the phase gate and this lock are gone).
    const std::lock_guard<std::mutex> lock(table_mutex_);
    // A LAYERED-DEPTH EPISODE ENDS WHEN A PLAN DECLARES NONE: the refused declaration is dropped from the node, so a
    // later plan carrying a layered view is a new mistake and gets its own sentence (once per episode, not once per
    // engine lifetime).
    const bool declares_layered = std::any_of(plan.passes.begin(), plan.passes.end(), [](const PassDesc& desc) {
        return desc.depth_view.has_value() && desc.depth_view->isValid() && desc.depth_view->layer() != 0;
    });
    if (!declares_layered) {
        layered_depth_reported_.rearm();
    }
    // The host's own bindings serve names too (see RenderEngine::publish), so validation must know them or it would
    // refuse a plan that reads a picture the host hands in. A SCOPED plan also reads names its siblings publish: those
    // passes are not in this plan, so they are external inputs exactly like a host binding. THE LIVE NAMES, not the
    // frame's head copy: a plan is applied between frames and must see a binding published a moment ago (C23).
    std::vector<String> external = resources_.hostBindingNames();
    if (owner.isValid()) {
        for (const Entry& entry : entries_) {
            if (entry.pass == nullptr || entry.owner == owner) {
                continue;
            }
            // A sibling's OUTPUT name is a valid input name (a consumer resolves names through the publication table,
            // never a pass' own name): a scoped plan may read what a sibling publishes without owning the entry. A
            // sibling's PASS name is not a served input and must not be listed as one.
            if (!entry.pass->outputName().empty()) {
                external.push_back(entry.pass->outputName());
            }
        }
    }

    // A PLAN'S NAMES ARE ITS OWN: validation checks one pass per name INSIDE this plan. Another owner's entry of the
    // same name is a different identity - `(owner, name)` is the table's key - so two contributors (two views, each
    // with its own "main") may coexist; `pass(name)` answers the first entry and `passFor(name, owner)` is unambiguous.
    std::vector<PlanProblem> problems = validatePlan(plan, std::span<const String>(external.data(), external.size()));
    if (problems.empty() && owner.isValid()) {
        // THE RESULTING TABLE, NOT ONLY THE PLAN: a sibling entry that survives this scoped apply shares the
        // session-wide transient table with the entries this plan states, so a contradicting declaration is refused
        // before anything is removed or replaced (see appendSurvivingTransientConflicts).
        appendSurvivingTransientConflicts(plan, owner, scope, problems);
    }
    if (!problems.empty()) {
        // ALL OR NOTHING: a half-applied table would be a state nobody declared. The answer is the return value; the
        // diagnostic is for the log, one per problem per CALL (a host call, not a frame, so the call is the episode) -
        // collected here and emitted after the engine releases the phase gate (see PendingEffects).
        for (const PlanProblem& problem : problems) {
            effects.reports.push_back(detail::engineProblem(
                u8"engine.compile.plan_refused", vn::graphics::DiagnosticCategory::PassProtocolViolation,
                vn::format(u8"plan refused [{}]: {}", planCodeText(problem.code), problem.detail)));
        }
        return PlanResult{ PlanResult::Status::Invalid, std::move(problems) };
    }

    applyValidatedPlan(plan, owner, scope, effects);
    return PlanResult{ PlanResult::Status::Applied };
}


void PassTable::appendSurvivingTransientConflicts(const Plan& plan, PassScope owner, PlanScope scope, std::vector<PlanProblem>& problems) const
{
    if (!owner.isValid()) {
        return; // a whole-session plan replaces every entry; validatePlan checked its own passes
    }
    const auto named_by_plan = [&plan](const String& name) {
        return std::any_of(plan.passes.begin(), plan.passes.end(), [&name](const PassDesc& desc) { return desc.name == name; });
    };
    // AN ENTRY THIS PLAN WILL NOT REPLACE IS A SURVIVOR: every other owner's entry, plus (for a Merge) this owner's
    // entry that the plan does not name. A Replace plan removes this owner's unnamed entries and validatePlan checked
    // every pass the plan itself states.
    for (const PassDesc& desc : plan.passes) {
        if (!desc.target.isTransient() || !desc.target.isValid()) {
            continue;
        }
        for (const Entry& entry : entries_) {
            if (entry.pass == nullptr) {
                continue;
            }
            const bool mine = entry.owner == owner;
            if (mine && (scope == PlanScope::Replace || named_by_plan(entry.pass->name()))) {
                continue; // removed, or replaced by this plan (its own passes were already compared by validatePlan)
            }
            const Target& existing = entry.pass->declaration().target;
            if (!existing.isTransient() || !existing.isValid() || existing.name() != desc.target.name()) {
                continue;
            }
            if (detail::sameTransientTarget(existing, desc.target)) {
                continue;
            }
            problems.push_back(PlanProblem{
                PlanProblemCode::TransientConflict,
                desc.name,
                vn::format(u8"pass '{}' declares the transient target '{}' with a different shape or extent than pass '{}'"
                           u8", which already declares it in this session: one identity names ONE target across every "
                           u8"scope, so both declarations must state the same shape and extent - or each its own name",
                           desc.name, desc.target.name(), entry.pass->name()) });
            break; // one problem per contradicting plan pass: the fix is that pass' declaration
        }
    }
}

void PassTable::applyValidatedPlan(const Plan& plan, PassScope owner, PlanScope scope, PendingEffects& effects)
{
    // A PASS-TABLE CHANGE INVALIDATES THE LAST COMPILE'S PASS PUBLICATIONS: their passes may be removed, re-pointed or
    // renamed here, so `resolve()` must not read a publication through a stale identity until the next frame compiles.
    resources_.clearPublications();
    // PHASE 1 - REMOVE what the plan no longer names. Collected first: removePass() mutates the table and releases
    // backend state, so it must run once per pass and never while the table is being walked.
    //
    // WHOSE ENTRIES ARE SPEAKING: the whole-session form speaks for every entry and always replaces; a scoped plan speaks
    // for its owner's entries only, and removes them only when it states a REPLACE - a MERGE plan's "not in my plan"
    // means "not mine", never "gone" (see PlanScope).
    std::vector<sptr<RenderPass>> doomed;
    for (const Entry& entry : entries_) {
        if (entry.pass == nullptr) {
            continue;
        }
        if (owner.isValid() && (scope == PlanScope::Merge || entry.owner != owner)) {
            continue;
        }
        const String name  = entry.pass->name();
        const bool   named = std::any_of(plan.passes.begin(), plan.passes.end(), [&name](const PassDesc& desc) { return desc.name == name; });
        if (!named) {
            doomed.push_back(entry.pass);
        }
    }
    // RESET RIGHT AFTER THE REMOVAL: the entry's share is the one that kept the node alive past removePass (which
    // already lets go of its own copy on return), so dropping it here ends the node before phase 2 allocates the
    // replacement - the same lifetime the borrowed-pointer list had.
    for (sptr<RenderPass>& pass : doomed) {
        removePass(pass, effects);
        pass.reset();
    }

    // PHASE 2 - UPDATE the names the table already holds, ADD the ones only the plan states.
    for (const PassDesc& desc : plan.passes) {
        const int order = desc.order.value_or(passStageOrder(desc.stage));

        // A scoped plan speaks only for its own entries: its identity is (owner, name), so two contributors may each
        // state a pass of the same name (two views of one engine, each with its own "main").
        Entry* existing = nullptr;
        for (Entry& entry : entries_) {
            if (entry.pass == nullptr || (owner.isValid() && entry.owner != owner)) {
                continue;
            }
            if (entry.pass->name() == desc.name) {
                existing = &entry;
                break;
            }
        }

        if (existing != nullptr && existing->pass->declaration().kind == desc.kind) {
            // IN PLACE: the node survives, so everything the backend keyed by it survives too - and a declaration
            // that only changed its target is an update, not a remove plus an add (see P7). The depth-edge rules
            // run HERE TOO: an in-place update used to adopt a conflicting or layered view directly, bypassing the
            // refusal new nodes undergo and silently re-pointing the target's depth.
            PassDesc admitted = desc;
            admitExplicitDepthView(admitted, effects.reports);
            detail::PassNode::adopt(*existing->pass, std::move(admitted));
            if (!existing->pass->declaration().target.isTransient()) {
                // The entry's resolved transient belonged to the previous declaration: an update away from a
                // transient drops it now, so removePass() before the next compile cannot mistake a later explicit
                // target at that address for engine-owned storage and skip its release.
                existing->transient.reset();
            }
            existing->order = order;
            continue;
        }

        // A NAME THAT CHANGED KIND cannot become the other object: replace it, keeping who owned it.
        PassScope existing_owner;
        if (existing != nullptr) {
            existing_owner = existing->owner;
            removePass(existing->pass, effects);
        }

        Entry entry;
        entry.pass  = makePassNode(desc, effects);
        entry.order = order;
        entry.owner = owner.isValid() ? owner : existing_owner;
        insertEntry(std::move(entry));
    }

    // PHASE 3 - the table is ordered by the orders the plan just stated (an update can move a pass in the frame).
    std::stable_sort(entries_.begin(), entries_.end(), [](const Entry& left, const Entry& right) { return left.order < right.order; });
    pruneDepthViewConflicts();
}

bool PassTable::bindPassContent(const sptr<RenderPass>& pass, sptr<Scene> content, PendingEffects& effects)
{
    const std::lock_guard<std::mutex> lock(table_mutex_);
    for (auto& entry : entries_) {
        if (entry.pass != nullptr && entry.pass == pass) {
            // The declaration owns it (PassDesc::content), so there is one storage and the compile reads the same
            // scene this call bound. A CONTENT BINDING IS ONE DECLARATION DIFF, not a setter: the node adopts the
            // declaration it already stated with the content field replaced. Re-adoption runs the depth-edge rule
            // too, so a target whose edge changed since registration cannot be silently re-pointed by a content edit.
            PassDesc desc = entry.pass->declaration();
            desc.content  = std::move(content);
            admitExplicitDepthView(desc, effects.reports);
            detail::PassNode::adopt(*entry.pass, std::move(desc));
            return true;
        }
    }
    // An unregistered pass (or null) is not a binding: say so instead of reporting success for a change that did
    // not happen. The caller can still register it and bind again.
    return false;
}

rptr<Scene> PassTable::contentOf(const sptr<RenderPass>& pass) const
{
    const std::lock_guard<std::mutex> lock(table_mutex_);
    for (const auto& entry : entries_) {
        if (entry.pass != nullptr && entry.pass == pass) {
            return entry.pass->content();
        }
    }
    return nullptr;
}

void PassTable::removePassesOwnedBy(PassScope owner, PendingEffects& effects)
{
    const std::lock_guard<std::mutex> lock(table_mutex_);
    // EVERY entry of that owner: the bound is the ticket not handed out yet, so every entry that exists now is inside
    // it. (A deferred take-back passes the ticket it recorded when it was asked, see applyDeferredTakeBacks.)
    removeOwnedPasses(owner, next_ticket_, effects);
}

void PassTable::deferTakeBack(PassScope owner)
{
    if (!owner.isValid()) {
        return; // unowned passes belong to whoever added them; no chain can take them back
    }
    // THE TICKET IS TAKEN NOW, WITH THE ENGINE'S PHASE GATE HELD (see the header): every entry that exists at this
    // instant has a smaller one, and every entry a later registration under the same scope gets a larger one - so the
    // drain removes exactly the rows that existed when the scope asked.
    const std::lock_guard<std::mutex> lock(deferred_mutex_);
    deferred_take_backs_.push_back(DeferredTakeBack{ owner, next_ticket_ });
}

void PassTable::applyDeferredTakeBacks(RenderBackend* device)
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
        {
            // THE REMOVAL IS THE TABLE TRANSACTION; THE RELEASE AND REPORTS RUN AFTER THE LOCK IS RELEASED, so a
            // device report or diagnostic sink can ask the table what it holds without deadlocking.
            const std::lock_guard<std::mutex> lock(table_mutex_);
            removeOwnedPasses(request.owner, request.ticket, effects);
        }
        flushPendingEffects(effects, device);
    }
}

void PassTable::flushPendingEffects(const PendingEffects& effects, RenderBackend* device)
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

void PassTable::removeOwnedPasses(PassScope owner, std::uint64_t before_ticket, PendingEffects& effects)
{
    if (!owner.isValid()) {
        return; // unowned passes belong to whoever added them; no chain can take them back
    }
    resources_.clearPublications();
    // Collected first: removePass() mutates the table, and the release path it takes (backend state, an owned
    // target) must run once per pass - which is exactly what removePass does for a handle.
    std::vector<sptr<RenderPass>> doomed;
    for (const Entry& entry : entries_) {
        if (entry.owner == owner && entry.pass != nullptr && entry.ticket < before_ticket) {
            doomed.push_back(entry.pass);
        }
    }
    for (sptr<RenderPass>& pass : doomed) {
        removePass(pass, effects);
        pass.reset();
    }
}

rptr<const RenderPass> PassTable::firstEnabledPassWithATarget() const noexcept
{
    const std::lock_guard<std::mutex> lock(table_mutex_);
    for (const Entry& entry : entries_) {
        if (entry.pass != nullptr && entry.pass->isEnabled() && entry.pass->renderTarget() != nullptr) {
            return entry.pass.get();
        }
    }
    return nullptr;
}

sptr<RenderPass> PassTable::insertEntry(Entry entry)
{
    if (entry.pass == nullptr) {
        return nullptr;
    }
    // Registering the same pass instance twice is ignored: it would otherwise run twice per frame. To rebind
    // content use bindPassContent(); to change the order remove the pass and re-add it.
    for (const auto& existing : entries_) {
        if (existing.pass.get() == entry.pass.get()) {
            return nullptr;
        }
    }
    // THE TICKET (see deferTakeBack): insertion is the only place an entry joins the table, so it is the only place one
    // takes a number - and it happens under the engine's phase gate, the same one a take-back reads the count under.
    entry.ticket = next_ticket_++;
    // Keep the entries ascending by order; equal orders preserve insertion order (stable), so ties are resolved
    // by the order a plan states.
    const int  order      = entry.order;
    const auto it         = std::find_if(entries_.begin(), entries_.end(), [order](const Entry& existing) { return existing.order > order; });
    const auto registered = entries_.insert(it, std::move(entry));
    return registered->pass;
}

void PassTable::admitExplicitDepthView(PassDesc& desc, std::vector<vn::graphics::RenderDiagnostic>& reports)
{
    if (!desc.depth_view.has_value()) {
        return;
    }
    const String    subject  = desc.name.empty() ? String(u8"(unnamed)") : desc.name;
    const DepthView declared = *desc.depth_view;
    if (declared.isValid() && declared.layer() != 0) {
        if (layered_depth_reported_.shouldReport()) {
            reports.push_back(detail::engineProblem(u8"engine.compile.layered_depth_refused",
                                                    vn::graphics::DiagnosticCategory::UnsupportedRequest,
                                                    vn::format(u8"pass '{}' names a layered depth view; layered targets are not "
                                                               u8"built yet, so the declaration is refused",
                                                               subject),
                                                    subject));
        }
        desc.depth_view.reset();
        return;
    }
    if (!declared.isValid()) {
        return; // an engaged invalid view is the explicit "no borrowed depth" statement
    }
    rptr<RenderTarget> target = desc.target.target();
    if (target == nullptr) {
        return; // transient target: the compile checks the edge against the resolved instance below
    }
    const DepthView current = target->sharedDepth();
    if (current.isValid() && current.target() != declared.target()) {
        if (firstDepthViewConflict(target, declared)) {
            reports.push_back(detail::engineProblem(
                u8"engine.compile.depth_view_conflict", vn::graphics::DiagnosticCategory::UnsupportedRequest,
                vn::format(u8"pass '{}' names a different depth view for one target than the edge it already carries; the first "
                           u8"declaration stands and this one is refused",
                           subject),
                subject));
        }
        desc.depth_view.reset();
    }
}

bool PassTable::firstDepthViewConflict(rptr<const RenderTarget> target, const DepthView& view)
{
    for (const DepthViewConflict& conflict : depth_view_conflicts_) {
        if (conflict.target == target && conflict.view.target() == view.target()) {
            return false;
        }
    }
    depth_view_conflicts_.push_back(DepthViewConflict{ target, view });
    return true;
}

void PassTable::pruneDepthViewConflicts()
{
    const auto is_declared = [this](rptr<const RenderTarget> target) {
        for (const Entry& entry : entries_) {
            if (entry.pass == nullptr) {
                continue;
            }
            if (entry.pass->declaration().target.target() == target || entry.transient.get() == target) {
                return true;
            }
        }
        return false;
    };
    depth_view_conflicts_.erase(std::remove_if(depth_view_conflicts_.begin(),
                                               depth_view_conflicts_.end(),
                                               [&is_declared](const DepthViewConflict& conflict) {
                                                   return !is_declared(conflict.target);
                                               }),
                                depth_view_conflicts_.end());
}

void PassTable::clearDepthViewConflictsFor(rptr<const RenderTarget> target)
{
    depth_view_conflicts_.erase(std::remove_if(depth_view_conflicts_.begin(),
                                               depth_view_conflicts_.end(),
                                               [target](const DepthViewConflict& conflict) { return conflict.target == target; }),
                                depth_view_conflicts_.end());
}

sptr<RenderPass> PassTable::makePassNode(const PassDesc& desc, PendingEffects& effects)
{
    // The declaration is turned into the engine's ONE node type ONCE, and the node then IS the declaration
    // (RenderPass::declaration): a descriptor-declared pass and a hand-built one cannot drift apart, because by the
    // time the engine holds it, it is a hand-built pass whose kind is the declaration's own (see RenderPass).
    sptr<RenderPass> node = vn::make_shared<RenderPass>();

    // The depth edge comes with the pass that states it (see PassDesc::depth_view). The rules live in one helper so
    // adding a node and updating one in place give the same answer; a refused view is dropped from what the pass
    // adopts rather than stored as accepted.
    PassDesc admitted = desc;
    admitExplicitDepthView(admitted, effects.reports);
    detail::PassNode::adopt(*node, std::move(admitted));
    return node;
}

void PassTable::removePass(const sptr<RenderPass>& pass, PendingEffects& effects)
{
    // THE INVOCATION MAY BE THE PASS' LAST REFERENCE (its entry is one, and a host that just added a pass and forgot
    // its handle has nothing else), so hold it for the length of this call: the erase below can drop the last count,
    // and everything after it reads the pass - the same rule clearPasses states for the same reason (measured: a
    // heap-use-after-free of the pass' render target, found by the thread sanitizer because it checks liveness too).
    // The copy happens BEFORE the erase, so even a caller that passed the entry's own handle stays valid below.
    const sptr<RenderPass> keep_alive = pass;
    const auto             old_size   = entries_.size();
    // The order the pass ran at is not kept anywhere: the entry list IS the answer (see passOrder), and a pass
    // that is gone has none.
    rptr<RenderTarget> transient_owned = nullptr;
    for (const Entry& entry : entries_) {
        if (entry.pass == keep_alive) {
            transient_owned = entry.transient.get();
            break;
        }
    }
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&keep_alive](const Entry& entry) { return entry.pass == keep_alive; }), entries_.end());

    // A pass is registered at most once, so any removal drops its only user:
    // record the backend state it retained — keyed by the pass itself (see
    // RenderDevice::releasePass) — plus any off-screen target the pass owns. A
    // TRANSIENT it declared is not its own (this engine owns it, and the next compile lets it go when nothing
    // declares it any more), so it is not released here: that would hand the backend a target the engine still
    // holds for another pass declaring the same one. The handle travels in @p effects, keeping the pass (and the
    // borrowed target) alive until the caller runs the release after unlocking the phase gate.
    if (keep_alive != nullptr && entries_.size() != old_size) {
        rptr<RenderTarget> owned_target = keep_alive->renderTarget();
        if (owned_target == transient_owned) {
            owned_target = nullptr;
        }
        effects.releases.push_back(PendingEffects::Release{ keep_alive, owned_target });
        // The last row naming a target just left: its conflict episodes describe a target the table no longer holds,
        // and the allocator may hand the address to the next one. Pruning here keeps the next target from inheriting
        // an episode it never had.
        pruneDepthViewConflicts();
    }
}

} // namespace detail

VN_GRAPHICS_NS_END
