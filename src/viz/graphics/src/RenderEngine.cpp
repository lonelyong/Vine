#include <algorithm>
#include <functional>
#include <utility>
#include <vine/Format.hpp>
#include <vine/graphics/RenderEngine.hpp>

#include <vine/graphics/BuiltinShaders.hpp>
#include <vine/graphics/FrameUpdate.hpp>
#include <vine/graphics/ImageRef.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderArea.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>

#include "EngineDiagnostics.hpp"
#include "EngineFrame.hpp"
#include "FrameExpand.hpp"
#include "FramePump.hpp"
#include "FrameResources.hpp"
#include "FrameRunner.hpp"
#include "PassScheduler.hpp"
#include "PublicationStore.hpp"
#include "PassTable.hpp"
#include "SurfaceLedger.hpp"

VN_GRAPHICS_NS_BEGIN

RenderEngine::RenderEngine()
  : surface_(std::make_unique<detail::SurfaceLedger>(diagnostics_))
  , resources_(std::make_unique<detail::FrameResources>())
  , pump_(std::make_unique<detail::FramePump>())
  , publications_(std::make_unique<detail::PublicationStore>())
  , pass_table_(std::make_unique<detail::PassTable>(diagnostics_, *publications_, *resources_))
// THE PUBLICATION IS THE SOURCE (see the design's 2.11): every scene pass draws the content's PUBLISHED value, so a
// frame's draws name nothing the content owns - which is what lets the engine half move to another thread. The
// per-view memo it needs (one camera drawn by two passes collects once) is the shared DrawListMemo.
{
    // The ONE default in the shading path, and it is a named program: content with no program of its
    // own is shaded with the engine's forward program until the host says otherwise. (Null would mean
    // "draw such content not at all"; nothing is ever shaded with a program nobody named.)
    default_content_program_ = forwardProgram();
    // No implicit chain: the engine starts empty. The caller registers the
    // scene passes explicitly (addPass()) or through BuiltinPipeline::build;
    // the primary interactive view (camera + content + navigation) lives in a
    // SceneView borrowing this engine.
}

RenderEngine::~RenderEngine()
{
    // A DESTRUCTOR CANNOT BE REFUSED, SO IT DOES NOT CALL A REFUSABLE VERB (`G4`): the host releases the engine ROOT
    // last (`graphics-threading.md` 2.21), and a submitted frame holds no owning handle. The destructor waits for that
    // frame to be answered and joins the frame thread before the teardown body runs; releasing the last handle from
    // the frame thread itself is out of contract.
    //
    // NO HOST CALLBACK RUNS FROM THIS BODY. The device releases teardown performs may report through borrowed routes,
    // and the route this engine installed is one of them: detach it and silence its sink BEFORE any device call, so a
    // release report cannot reach the host's callback while the engine is half-destroyed.
    diagnostics_.setSink({});
    if (const sptr<RenderBackend> device = deviceSnapshot(); device != nullptr) {
        device->removeDiagnosticsRoute(diagnostics_);
    }
    teardown();
    // The area is the SURFACE LEDGER's (createArea), and the ledger outlives this destructor's body by design: the area
    // is released while the engine is still an object, its lease reads empty, and a host still holding a handle keeps
    // a surface whose engine is gone rather than a dangling one.
    // THE FRAME DRIVER GOES BACK AFTER TEARDOWN: the device owns it (RenderDevice::createFrameDriver) and may destroy
    // its machinery at once, so the borrowed reference must not outlive this engine.
    sptr<RenderBackend> device;
    RenderFrameExecutor* session = nullptr;
    {
        const std::lock_guard<std::mutex> lock(state_mutex_);
        device  = device_;
        session = session_;
        session_ = nullptr;
    }
    if (device != nullptr && session != nullptr) {
        device->releaseFrameDriver(*session);
    }
}

rptr<RenderBackend> RenderEngine::device() const
{
    return deviceSnapshot().get();
}

sptr<RenderBackend> RenderEngine::deviceSnapshot() const
{
    const std::lock_guard<std::mutex> lock(state_mutex_);
    return device_;
}

std::optional<EngineNotReadyReason> RenderEngine::notReadyReason() const
{
    // ONE DEFINITION OF "CAN THIS ENGINE DRIVE A FRAME NOW" (`G1` / `G4`): every caller (frame, prepare) gets the
    // same two reasons in the same order, read under the composition state lock so a lifecycle swap cannot race it.
    const std::lock_guard<std::mutex> lock(state_mutex_);
    if (device_ == nullptr) {
        return EngineNotReadyReason::NoDevice;
    }
    if (!initialized_ || session_ == nullptr) {
        return EngineNotReadyReason::NotInitialized;
    }
    return std::nullopt;
}

EngineLifecycleOutcome RenderEngine::setDevice(sptr<RenderBackend> device)
{
    // Re-assigning the same device is a no-op (idempotent), read under the composition state lock.
    {
        const std::lock_guard<std::mutex> lock(state_mutex_);
        if (device_.get() == device.get()) {
            return EngineLifecycleOutcome{ EngineLifecycleOutcome::Status::Applied };
        }
    }
    // A FRAME IN FLIGHT IS FINISHED FIRST - BOTH HALVES. The driver about to go back is the one the engine half may be
    // executing through, and the session guard `session_` is about to be replaced while the content half may be
    // compiling under it: `beginLifecycle` waits for a build or an answer on another thread and keeps the interval for
    // the whole swap, so no frame can start between the wait and the mutation (design `graphics-threading.md` §2.6).
    // A call from the thread that already holds the interval (a hook or a sink on the frame thread, or the engine
    // thread itself) cannot wait for itself: it changes nothing and says so once.
    const detail::FramePump::Build lease = pump_->beginLifecycle();
    if (!lease) {
        if (device_change_episode_.shouldReport()) {
            reportDiagnostic(detail::engineProblem(
                u8"engine.device.refused_from_frame", DiagnosticCategory::PassProtocolViolation,
                u8"setDevice() was called while this engine's frame interval is held by the calling thread; the device swap "
                u8"cannot wait for itself - nothing was changed, call it after the frame returns"));
        }
        return EngineLifecycleOutcome{ EngineLifecycleOutcome::Status::Refused, EngineLifecycleRefusal::Reentrant };
    }
    // A CONCURRENT CALL MAY HAVE APPLIED THE SAME DEVICE WHILE THIS ONE WAITED FOR THE INTERVAL (`G4`): the first
    // check was only the fast no-op; re-checking under the lease makes "setting the same instance again is a no-op"
    // linearizable, so a waiting second caller tears nothing down (no extra driver release/creation).
    {
        const std::lock_guard<std::mutex> lock(state_mutex_);
        if (device_.get() == device.get()) {
            return EngineLifecycleOutcome{ EngineLifecycleOutcome::Status::Applied };
        }
    }
    device_change_episode_.rearm();
    sptr<RenderBackend>   previous;
    RenderFrameExecutor*  previous_session = nullptr;
    {
        const std::lock_guard<std::mutex> lock(state_mutex_);
        previous         = device_;
        previous_session = session_;
    }
    // A DEVICE CHANGE IS A SESSION TEARDOWN: the borrowed surface target and the transients belong to the OLD
    // device, so they are released / unbound before the device is let go, and the engine must initialize() against
    // the new device before it drives another frame. Leaving them would pass an old device's target to the new one.
    // No state lock is held across these device calls: a report a backend sinks may call device() / capabilities() /
    // frameReport() without deadlocking, and the interval keeps frames out until the swap is complete.
    if (previous != nullptr) {
        pass_table_->applyDeferredTakeBacks(previous.get());
        resources_->releaseAll(previous.get());
        surface_->detach();
        {
            const std::lock_guard<std::mutex> lock(state_mutex_);
            session_ = nullptr;
        }
        // THE OLD DRIVER GOES BACK TO THE OLD DEVICE, before that reference is replaced.
        if (previous_session != nullptr) {
            previous->releaseFrameDriver(*previous_session);
        }
        // The route this engine installed on the OLD device goes with the old device: it was borrowed there (see
        // RenderDevice::setDiagnosticsRoute) and is about to stop being valid for it.
        previous->removeDiagnosticsRoute(diagnostics_);
    }
    sptr<RenderBackend>         next;
    sptr<const ShaderProgram>   program;
    {
        const std::lock_guard<std::mutex> lock(state_mutex_);
        device_      = std::move(device);
        initialized_ = false;
        next         = device_;
        program      = default_content_program_;
    }
    // A different device is a different answer: the "not up" episode starts over (see initialize).
    device_not_up_.rearm();
    // The device reports through THIS engine's one route (see Diagnostics.hpp): attaching it is what
    // makes the engine's count the whole truth instead of half of it, and it is why a device set after
    // the sink was installed needs nothing else done to it - the sink lives in the route, not in a copy.
    if (next != nullptr) {
        next->setDiagnosticsRoute(diagnostics_);
        // A DRIVER OF THIS ENGINE'S OWN (RenderDevice::createFrameDriver): one device may serve several engines, and this
        // is the object that drives THIS one. A device that cannot hand one out leaves the engine without a driver,
        // and its frames answer NotInitialized rather than guess one. No state lock is held across the call: the
        // device may report through the route while creating the driver.
        RenderFrameExecutor* new_session = next->createFrameDriver();
        // The default content program travels with the DRIVER, not with the attach: the program shades frames, and
        // the frame driver is what resolves it. A device that runs its own frames hands the same object back, so a
        // direct driver keeps the driver it had.
        if (new_session != nullptr) {
            new_session->setDefaultContentProgram(program);
        }
        {
            const std::lock_guard<std::mutex> lock(state_mutex_);
            session_ = new_session;
        }
    }
    return EngineLifecycleOutcome{ EngineLifecycleOutcome::Status::Applied };
}

void RenderEngine::setDiagnosticSink(DiagnosticSink sink)
{
    diagnostics_.setSink(std::move(sink));
}

std::size_t RenderEngine::diagnosticCount() const noexcept
{
    return static_cast<std::size_t>(diagnostics_.total());
}

std::size_t RenderEngine::diagnosticCount(const DiagnosticOrigin origin) const noexcept
{
    return static_cast<std::size_t>(diagnostics_.total(origin));
}

std::size_t RenderEngine::diagnosticCount(DiagnosticCategory category) const noexcept
{
    return static_cast<std::size_t>(diagnostics_.count(category));
}

bool RenderEngine::diagnosticsClean() const noexcept
{
    return diagnostics_.clean();
}

void RenderEngine::reportHostProblem(vn::graphics::DiagnosticSeverity severity, vn::graphics::DiagnosticCategory category, const String& message)
{
    // THE HOST'S FORM (see the header): the caller named no finer cause than the category, and the report is
    // marked Host so the engine's own count (diagnosticCount) stays decidable.
    vn::graphics::RenderDiagnostic diagnostic;
    diagnostic.origin   = vn::graphics::DiagnosticOrigin::Host;
    diagnostic.severity = severity;
    diagnostic.category = category;
    diagnostic.message  = message;
    diagnostics_.report(diagnostic);
}

void RenderEngine::reportDiagnostic(const vn::graphics::RenderDiagnostic& diagnostic)
{
    // ONE DOOR: the host's own reports and the engine's land on the same route. The compile's checks do not come
    // through here - they collect their findings in the pass table, which decides what becomes an episode (see
    // detail::PassTable::reportCompileProblems) and emits the survivors through this same route.
    diagnostics_.report(diagnostic);
}

Capabilities RenderEngine::capabilities() const noexcept
{
    // No device, nothing can be claimed - and a field that is false is the honest answer rather than a
    // missing one (see Capabilities; it is also what a device that cannot do it answers). The shared handle is copied
    // under the composition lock so a concurrent setDevice cannot race the pointer and keeps the device alive for
    // this read.
    sptr<RenderBackend> device;
    {
        const std::lock_guard<std::mutex> lock(state_mutex_);
        device = device_;
    }
    if (device == nullptr) {
        return Capabilities{};
    }
    // One answer, from the party that knows: the DEVICE describes itself, and whether it can present at all
    // (Capabilities::presentation) is part of that description - which is what makes a display-less device a
    // first-class state rather than a failure.
    return device->capabilities();
}

FrameReport RenderEngine::frameReport() const noexcept
{
    // No device, nothing is measured: every part stays disengaged rather than reading as zeros (see
    // FrameReport - absent is not zero). The frame half of the device is what has the numbers. The composition lock
    // is held across the read so setDevice detaches the old driver under the same lock before releasing it, and a
    // concurrent frameReport can never call a borrowed driver the swap already returned.
    const std::lock_guard<std::mutex> lock(state_mutex_);
    return session_ != nullptr ? session_->frameReport() : FrameReport{};
}

EngineLifecycleOutcome RenderEngine::initialize()
{
    // LIFECYCLE ENTRY (see setDevice / shutdown): the attach mutates the surface target, the engine's ready state and the
    // window half, so another host thread waits for the frame in flight and keeps the interval; a call from the thread
    // that already holds it (a hook or a sink inside a frame) cannot wait for itself and changes NOTHING.
    const detail::FramePump::Build lease = pump_->beginLifecycle();
    if (!lease) {
        if (initialize_episode_.shouldReport()) {
            reportDiagnostic(detail::engineProblem(
                u8"engine.initialize.refused_from_frame", DiagnosticCategory::PassProtocolViolation,
                u8"initialize() was called on the thread that already holds this engine's frame interval (a hook or a "
                u8"diagnostic sink inside a frame); the attach cannot wait for itself - nothing was changed, call it "
                u8"after the frame returns"));
        }
        return EngineLifecycleOutcome{ EngineLifecycleOutcome::Status::Refused, EngineLifecycleRefusal::Reentrant };
    }
    sptr<RenderBackend> device;
    {
        const std::lock_guard<std::mutex> lock(state_mutex_);
        device = device_;
    }
    if (device == nullptr) {
        return EngineLifecycleOutcome{ EngineLifecycleOutcome::Status::Refused, EngineLifecycleRefusal::NoDevice };
    }
    // THE DEVICE IS BORROWED, so whether it is up is its CREATOR's doing (RenderDevice::initialize): an engine never
    // brings it up - that would take a device shared with another engine down under it - and never takes it down.
    // A device that is not up fails the attach and is said ONCE per episode: a frame driven through it would look
    // like a running engine drawing nothing.
    if (!device->initialized()) {
        {
            const std::lock_guard<std::mutex> lock(state_mutex_);
            initialized_ = false;
        }
        if (device_not_up_.shouldReport()) {
            reportDiagnostic(detail::engineProblem(u8"engine.device.not_up",
                                                      DiagnosticCategory::UnsupportedRequest,
                                                      u8"RenderEngine::initialize(): the device this engine borrows is not up - the party "
                                                      u8"that created it brings it up (RenderDevice::initialize); this engine only drives "
                                                      u8"frames through it"));
        }
        return EngineLifecycleOutcome{ EngineLifecycleOutcome::Status::Refused, EngineLifecycleRefusal::DeviceNotUp };
    }
    // A device that brings up a window of its OWN (the host named none) is asked for that target here, once (see
    // detail::SurfaceLedger::attach): the frame path has to have something to present through, and the device is the
    // party that knows whether it presents at all. A device that presents nothing answers `NoPresentation` with no
    // target and NO report - a display-less device is a first-class state, and the frame path then presents nowhere.
    surface_->attach(*device);
    // A size announced before initialization (a host sizes its widget before it has a device) is NOT replayed here:
    // the first frame hands it to the target at its head (see frame), the same path every later size takes - one
    // place that resizes a swapchain instead of two, and nothing to keep in step when the target object changes.
    // NO PRE-FRAME WARM-UP. It used to execute every enabled, non-clearing pass once before the first frame, so
    // a backend could see its whole pass set before presenting - which mattered when a frame arrived as a
    // sequence of calls and content was built lazily inside a draw packet. A frame now arrives as ONE value
    // (RenderFrameExecutor::executeFrame), so a backend has the whole pass set before it does anything, and the
    // engine's own path to the backend is the same one the first frame takes (see frame()). What is left to
    // pre-build is the backend's own business: the main content is compiled during device initialize().
    {
        const std::lock_guard<std::mutex> lock(state_mutex_);
        initialized_ = true;
    }
    initialize_episode_.rearm();
    return EngineLifecycleOutcome{ EngineLifecycleOutcome::Status::Applied };
}

EngineLifecycleOutcome RenderEngine::shutdown()
{
    // A TEARDOWN IS AN INTERVAL ENTRY (design 2.20 / C25): what it releases - the transients the frame allocates and
    // the surface it presents through - is what a frame being BUILT or ANSWERED on any thread is using, and it joins
    // the thread that answers. So it takes the pump's lease the way prepare() does, and answers the same two refusals:
    // a call from a frame body (a diagnostic sink ON THE FRAME THREAD - where the vk backend reports a lost device - or
    // a hook) cannot wait for itself, and a call from another host thread mid-build belongs between frames. Either
    // way NOTHING is torn down: the half-stopped pump a refusal used to produce left a runner the next frame was handed
    // to and never ran.
    //
    // THE LEASE IS HELD ACROSS THE WHOLE TEARDOWN: the interval is what keeps a second host thread from starting a
    // frame against the tables being released below.
    const detail::FramePump::Build build = pump_->beginBuild();
    if (!build) {
        // SAID ONCE PER EPISODE, WITH THE CAUSE (`G4`), exactly as a refused mode change does: a sink cannot act on it
        // (it reports, and the host tears the engine down after the frame returns), so repeating it buys nothing.
        if (shutdown_episode_.shouldReport()) {
            if (build.refusal() == detail::FramePump::Build::Refusal::Reentrant) {
                reportDiagnostic(detail::engineProblem(
                    u8"engine.shutdown.refused_from_frame", DiagnosticCategory::PassProtocolViolation,
                    u8"shutdown() was called from inside this engine's own frame (a hook or a diagnostic sink running on "
                    u8"the frame thread); the frame is using what the teardown would release, and a thread cannot join "
                    u8"itself - nothing was torn down, shut the engine down after the frame returns"));
            }
            else {
                reportDiagnostic(detail::engineProblem(
                    u8"engine.shutdown.refused_in_flight", DiagnosticCategory::PassProtocolViolation,
                    u8"shutdown() was called from another host thread while a frame was being built; the teardown "
                    u8"releases the tables that compile is walking, so nothing was torn down - ask between frames"));
            }
        }
        return EngineLifecycleOutcome{ EngineLifecycleOutcome::Status::Refused, build.refusal() == detail::FramePump::Build::Refusal::Reentrant
                                                   ? EngineLifecycleRefusal::Reentrant
                                                   : EngineLifecycleRefusal::Concurrent };
    }
    shutdown_episode_.rearm();
    teardown();
    return EngineLifecycleOutcome{ EngineLifecycleOutcome::Status::Applied };
}

void RenderEngine::teardown()
{
    // THE ANSWER IN FLIGHT IS FINISHED FIRST, then the thread goes: a frame still executing while this call hands the
    // device back would touch objects its creator may already own (design F10 / N11), and the thread is joined, never
    // detached.
    pump_->waitIdle();
    pump_->stop();
    // THE DEVICE IS NOT SHUT DOWN: this engine borrows it (see the declaration), and another engine may still be
    // driving it. What is this engine's own is the area's binding - and it goes FIRST, because the target is one of
    // the device's objects (see RenderDevice::createSurfaceTarget): nothing is left naming something the device's
    // creator may destroy.
    //
    // A SNAPSHOT OF THE DEVICE KEEPS IT ALIVE ACROSS THE RELEASES, and takes the pointer under the composition lock.
    const sptr<RenderBackend> device = deviceSnapshot();
    // A TAKE-BACK THAT WAS WAITING FOR A FRAME LANDS NOW: nothing records after the pump stopped, and the rows' backend
    // state belongs to a device this engine is about to stop naming - leaving them for a frame that will never come
    // would lose the release exactly the way the refusal did.
    pass_table_->applyDeferredTakeBacks(device.get());
    // THE TRANSIENT TARGETS THIS ENGINE DECLARED GO BACK TOO. The device owns their GPU storage and may outlive this
    // engine (it is borrowed, and one device may serve several engines), so a table dropped in silence would leave
    // the device holding storage for targets nothing will ever ask about again - and `releaseAll` is the
    // announcement that lets it park each release against the frame that last used it (see FrameResources).
    if (device != nullptr) {
        resources_->releaseAll(device.get());
    }
    // The target this engine was resizing is gone (the area let go of it, or the device will): a re-initialized engine
    // asks its device for a new one, whose size is the device's own until the next frame hands it the announced one.
    surface_->detach();
    {
        const std::lock_guard<std::mutex> lock(state_mutex_);
        initialized_ = false;
    }
}

rptr<const RenderPass> RenderEngine::passNeedingAnUnsupportedTarget() const
{
    if (device_ == nullptr || device_->capabilities().render_targets) {
        return nullptr;
    }
    // Only ENABLED passes matter (see detail::PassTable): a disabled pass is skipped, so its target is never
    // asked for.
    return pass_table_->firstEnabledPassWithATarget();
}

void RenderEngine::bindSnapshot(Scene& scene, const SceneSnapshotRef& snapshot)
{
    // NO DEVICE AND NO FRAME IS CONSULTED: this states what this engine draws the scene with, and the next frame
    // reads it. A scene the engine has not drawn before gets its source here, exactly as an implicit publication
    // would have created one.
    publications_->bindSnapshot(scene, snapshot);
}

void RenderEngine::unbindSnapshot(Scene& scene)
{
    // The withdrawal is the same kind of statement as a bind: it changes what the NEXT frame takes, and a frame
    // already built keeps the publication it took (see detail::PublicationStore).
    publications_->unbindSnapshot(scene);
}

PrepareReport RenderEngine::prepare()
{
    // FAST REFUSAL: the two reasons nothing can be prepared are the same two answers frame() gives, and they are
    // values rather than silence: a host gating a load on this call has to be able to tell "no backend" from "not up
    // yet". The answer is re-checked under the interval after the claim (below), because a lifecycle verb may land
    // between this snapshot and the claim.
    if (const std::optional<EngineNotReadyReason> why = notReadyReason(); why.has_value()) {
        return PrepareReport{ PrepareReport::Status::NotReady, *why };
    }

    // A REQUEST FROM INSIDE THIS ENGINE'S OWN FRAME IS REFUSED, NOT WAITED OUT: the frame in flight IS the caller (a
    // hook or a diagnostic sink driving the same engine), so `waitIdle` below would be the thread waiting for itself.
    // The refusal is the pump's now (see FramePump::takeInterval), which is the class that owns the thread: it answers
    // Reentrant for this thread and Concurrent for another, and this call only spells the answer.
    //
    // ONE INTERVAL, ONE OWNER, AND THE CLAIM COMES FIRST (see FramePump::beginBuild): a prepare from ANOTHER host
    // thread is refused here as a value instead of blocking behind this one. The wait that follows is for the engine
    // half that already owns the frame value - the expansion writes the per-view memos and those are that half's
    // state (design 2.12) - and it cannot be deferred past the claim, because a refused caller must not wait at all.
    //
    // THE FRAME THE NEXT frame() WOULD BUILD, built and expanded the same way, and handed over as a QUERY. THE VALUE
    // IS NOT RENUMBERED and no frame number is taken: nothing here is a frame, so the next frame() rebuilds this same
    // value from the declarations AS THEY STAND THEN - a camera that moved in between is in it, which is what
    // keeps "prepared" a key rather than a frozen picture. The last ANSWERED frame's numbers are preserved by the
    // pump's own copies (`FrameResult` / `PassCost`), not by keeping an old frame value around.
    //
    // A PREPARE IS A BUILD TOO (see FramePump::Build): the compile below walks the pass table exactly as a frame's
    // does, so a pass-table change landing inside it corrupts the same entries - and it is the half of the interval that the
    // runner cannot see, because a prepare is answered by nobody. Nothing is published into the plan afterwards: a
    // prepare leaves the last ANSWERED frame's numbers alone (the costs a host reads come from that frame's own
    // answer, see FramePump::publishAnswer).
    const detail::FramePump::Build build = pump_->beginBuild();
    if (!build) {
        return PrepareReport{ PrepareReport::Status::NotReady,
                              build.refusal() == detail::FramePump::Build::Refusal::Reentrant ? EngineNotReadyReason::Reentrant
                                                                                              : EngineNotReadyReason::Concurrent };
    }
    // THE INTERVAL IS HELD NOW, so no lifecycle verb can change readiness underneath this build: a frame/prepare that
    // raced a shutdown observes the post-shutdown state here and builds nothing.
    if (const std::optional<EngineNotReadyReason> why = notReadyReason(); why.has_value()) {
        return PrepareReport{ PrepareReport::Status::NotReady, *why };
    }
    pump_->waitIdle();
    detail::EngineFrame& frame = build.frame();
    buildContentHalf(frame);
    // THE EXPANSION IS PART OF THE ANSWER. A compiled half is keyed per DRAW PACKET (its vertex layout, variant and
    // counts are the command's), so a frame value whose draws carry no collected commands would describe nothing to
    // build - the answer would be trivially zero and the first real frame would still compile. This is the same
    // value step the engine half runs (see FrameExpand): no device call and no submission.
    expandFrameValue(frame);
    return session_->prepareFrame(frame.description, frame.target);
}

void RenderEngine::addFrameUpdate(rptr<FrameUpdate> update)
{
    if (update == nullptr) {
        return;
    }
    if (std::find(frame_updates_.begin(), frame_updates_.end(), update) != frame_updates_.end()) {
        return;
    }
    frame_updates_.push_back(update);
}

void RenderEngine::removeFrameUpdate(rptr<FrameUpdate> update)
{
    frame_updates_.erase(std::remove(frame_updates_.begin(), frame_updates_.end(), update), frame_updates_.end());
}

FrameCallOutcome RenderEngine::frame()
{
    // A FRAME IS TWO HALVES (design 2.12): one built where the content is, one answered where the device is. Without a
    // frame thread they run one after the other, here; with one, this call builds and hands over, and the picture
    // follows one frame later.

    // The two reasons a frame cannot be driven are different answers, and both used to look like a frame that ran
    // and drew nothing: no device to hand anything to, or a device the engine is not attached to. The caller gets
    // the reason as a value (see FrameCallOutcome); "ran but issued no draw" stays a FrameReport fact.
    if (const std::optional<EngineNotReadyReason> why = notReadyReason(); why.has_value()) {
        return FrameCallOutcome{ FrameCallOutcome::Status::NotReady, *why };
    }

    // THE CALLER KEEPS THIS ENGINE ALIVE FOR THE FRAME (design `graphics-threading.md` 2.21): the hooks and the
    // sink below run borrowed, and must not release the last owning handle. In EngineThread mode the submitted
    // engine half runs on this engine's own thread; `~RenderEngine` waits for it and joins the frame thread.

    // A FRAME ASKED FROM INSIDE THIS ENGINE'S OWN FRAME IS REFUSED, NOT QUEUED: the content half is built on the
    // caller's thread and the claim waits for the frame in flight, which - on the frame thread - is the caller
    // itself. The pump owns that answer (see FramePump::takeInterval), because it is the class that knows where the
    // engine half runs; a hook or a diagnostic sink driving the same engine gets Reentrant and the frame it
    // interrupted continues.

    // THE CLAIM COMES BEFORE THE FINAL READINESS CHECK AND THE FRAME NUMBER (FramePump::claimFrame): once the interval
    // is held, no lifecycle verb can change the state the frame would run against; a caller that finds the engine no
    // longer ready releases the interval without consuming a frame id. THE BUILD IS ALSO THE INTERVAL A SHAPE CHANGE
    // MUST NOT LAND IN (see FramePump::Build): from here until this call returns, the session is recording - inline
    // and on the frame thread alike - and a plan applied from anywhere in that window is refused with Busy rather
    // than walked into the compile's own rows.
    //
    // ONE FRAME IN FLIGHT, AND ONE OWNER OF THE INTERVAL (design 2.12, D12 / `graphics-threading.md` 2.17): the
    // previous engine half is finished before this frame touches the frame value or the clock - and a caller that finds
    // the interval already held is REFUSED here, before anything is read or moved. A second frame is never QUEUED
    // behind the one in flight and never RACES it: a queue of frames is a pipeline this design does not have, and
    // filling the one frame value from two threads is the corruption the rule exists to prevent.
    const detail::FramePump::Build build = pump_->claimFrame();
    if (!build) {
        // TWO SPELLINGS, TWO ANSWERS (`G4`): "this thread already holds it" (a hook or a sink driving this engine) and
        // "another host thread does" are different mistakes, and a host can only act on them as values.
        return FrameCallOutcome{ FrameCallOutcome::Status::NotReady,
                                 build.refusal() == detail::FramePump::Build::Refusal::Reentrant ? EngineNotReadyReason::Reentrant
                                                                                                 : EngineNotReadyReason::Concurrent };
    }
    if (const std::optional<EngineNotReadyReason> why = notReadyReason(); why.has_value()) {
        // A SHUTDOWN / DEVICE SWAP LANDED BETWEEN THE FAST CHECK AND THE CLAIM: the interval is held now and says
        // this frame will not be driven, so no number is consumed and the frame clock is not advanced.
        return FrameCallOutcome{ FrameCallOutcome::Status::NotReady, *why };
    }
    // THE FRAME-START UPDATE RUNS HERE (see addFrameUpdate): the interval is held and the previous answer is already
    // complete (`claimFrame` waited for it), so the content thread may update live content and publish it for this
    // frame; the frame value has not been compiled or read yet. The frame number is the one this build will take
    // (another frame cannot be handed out while this interval is held), and a throwing update leaves the number and
    // the clock untouched for the next call.
    const std::uint64_t next_number = pump_->lastNumber() + 1U;
    if (!frame_updates_.empty()) {
        FrameContext context = frame_context_;
        context.frame_number = next_number;
        context.area_width   = areaWidth();
        context.area_height  = areaHeight();
        context.pixel_ratio  = surface_ != nullptr ? surface_->pixelRatio() : 1.0;
        const std::vector<rptr<FrameUpdate>> updates = frame_updates_;
        for (rptr<FrameUpdate> update : updates) {
            if (update != nullptr) {
                update->onFrame(context);
            }
        }
    }
    // The frame will really run, so this is where it takes its frame id and the frame clock takes its one reading
    // (see frameContext): a NotReady frame is not a frame's interval, and counting it would report a stalled engine
    // as one slow frame.
    (void)build.number();
    advanceFrameClock();

    detail::EngineFrame& next = build.frame();
    buildContentHalf(next);

    // THE ENGINE HALF IS ALWAYS HANDED THROUGH THE PUMP, and `submit` answers where it ran: inline it runs here and
    // answers false (`Ran`), threaded it is handed to the engine thread and answers true (`Submitted`). One answer,
    // from the object that owns the thread - never a separate `threaded()` question that the hand-over could
    // contradict.
    //
    // THE JOB RUNS ON THE ENGINE'S OWN THREAD WHEN IT IS THREADED: the host keeps the engine alive (class note);
    // the destructor waits for this job (`teardown`), and a last release from the engine thread itself is out of
    // contract.
    detail::EngineFrame* const submitted = &next;
    const bool handed_over = pump_->submit([this, submitted]() { answerEngineHalf(*submitted); });
    return FrameCallOutcome{ handed_over ? FrameCallOutcome::Status::Submitted : FrameCallOutcome::Status::Ran };
}

FrameThreadingOutcome RenderEngine::setFrameThreading(FrameThreading mode)
{
    // A SWITCH IS AN ENTRY LIKE A FRAME'S (see FramePump::setThreaded): it takes the same interval and answers the same
    // two refusals, because it changes the fact a frame asks before it builds and ends by joining the thread an answer
    // runs on. THE ANSWER LEAVES AS A VALUE, ALWAYS (`G4`): the pump's refusal used to be reported only
    // as a diagnostic, so a host had to poll frameThreading() and correlate a string to learn that nothing moved.
    const detail::FramePump::Build::Refusal refusal = pump_->setThreaded(mode == FrameThreading::EngineThread);
    if (refusal == detail::FramePump::Build::Refusal::None) {
        frame_thread_change_episode_.rearm();
        return FrameThreadingOutcome{ FrameThreadingOutcome::Status::Applied };
    }
    // SAID ONCE PER EPISODE, WITH THE CAUSE: "asked from inside the frame that is running" and "asked while another
    // host thread is building one" are two different mistakes with two different repairs. The episode governs the
    // REPORT; the value below answers every call, because a caller that made the mistake twice still needs it once.
    const FrameThreadingOutcome::Status status = refusal == detail::FramePump::Build::Refusal::Reentrant
                                                     ? FrameThreadingOutcome::Status::RefusedFromFrame
                                                     : FrameThreadingOutcome::Status::RefusedInFlight;
    if (frame_thread_change_episode_.shouldReport()) {
        if (refusal == detail::FramePump::Build::Refusal::Reentrant) {
            reportDiagnostic(detail::engineProblem(u8"engine.threading.refused_from_frame",
                                                      DiagnosticCategory::PassProtocolViolation,
                                                      u8"setFrameThreading() was called from this engine's own frame thread; the mode a "
                                                      u8"frame is running under cannot be changed from inside it - ask between frames"));
        }
        else {
            reportDiagnostic(detail::engineProblem(u8"engine.threading.refused_in_flight",
                                                      DiagnosticCategory::PassProtocolViolation,
                                                      u8"setFrameThreading() was called from another host thread while a frame was being "
                                                      u8"built; switching the mode ends by joining the frame thread, so it is an entry that "
                                                      u8"belongs between frames - the frame in flight was left alone"));
        }
    }
    return FrameThreadingOutcome{ status };
}

FrameThreading RenderEngine::frameThreading() const noexcept
{
    return pump_->threaded() ? FrameThreading::EngineThread : FrameThreading::Inline;
}

std::uint64_t RenderEngine::frameNumber() const noexcept
{
    return pump_->lastNumber();
}

void RenderEngine::advanceFrameClock() noexcept
{
    // ONE READING PER FRAME, KEPT HERE (see frameContext): the interval between two frames is what "how fast is this
    // loop running" means, and measuring it once is what stops two overlays from windowing the same frame
    // differently. A frame that never ran (NotReady) takes no reading, so a stalled engine does not report a
    // spurious interval on its first frame afterwards.
    const auto now = std::chrono::steady_clock::now();
    if (frame_tick_taken_) {
        frame_context_.elapsed_seconds = std::chrono::duration<double>(now - last_frame_tick_).count();
    }
    last_frame_tick_ = now;
    frame_tick_taken_ = true;
}

FrameContext RenderEngine::frameContext() const noexcept
{
    // THE THREE FACTS ARE READ LIVE AND THE TIME IS THE HEAD OF THE LAST FRAME: the size is the one the passes are
    // laid out on right now rather than the one the previous frame used, and the frame id names the frame a frame()
    // call would build next. Two calls are therefore NOT promised the same answer across a frame or a resize - the
    // guarantee is that a host takes ONE value per frame and hands it to the whole update.
    FrameContext context = frame_context_;
    context.frame_number = frameNumber() + 1;
    context.area_width   = areaWidth();
    context.area_height  = areaHeight();
    context.pixel_ratio  = surface_ != nullptr ? surface_->pixelRatio() : 1.0;
    return context;
}

bool RenderEngine::waitForFrame(std::uint64_t number, std::chrono::milliseconds timeout)
{
    return pump_->wait(number, timeout);
}

bool RenderEngine::waitForFrame(std::chrono::milliseconds timeout)
{
    return waitForFrame(frameNumber(), timeout);
}

void RenderEngine::waitBetweenFrames()
{
    // THE WAIT FOR A LIFECYCLE CHANGE THAT NEEDS THE INTERVAL QUIET (see the header): the waiting gate answers the
    // gate held with nothing recording, and dropping it IS the wait - no change is made under it. A call from the
    // interval's own holder (a hook or a frame-thread sink) is answered at once instead of waiting for itself.
    (void)pump_->waitPhaseGate();
}

std::optional<CameraSnapshot> RenderEngine::presentedCamera() const
{
    const FrameResult answer = pump_->result();
    return answer.query.view.camera.present ? std::optional<CameraSnapshot>(answer.query.view.camera) : std::nullopt;
}

FrameResult RenderEngine::frameResult() const
{
    return pump_->result();
}

RenderEngine::PresentRecord RenderEngine::presentRecord() const noexcept
{
    const std::uint64_t packed = pump_->packedPresent();
    PresentRecord       record;
    record.frame   = packed >> 8U;
    record.outcome = static_cast<PresentOutcome>(packed & 0xFFU);
    return record;
}

void RenderEngine::compileFrame(detail::EngineFrame& frame)
{
    // The compile belongs to the pass table (see detail::PassTable): the engine lends the device for the
    // transients a declaration may release, and the table owns the declarations-to-frame translation.
    pass_table_->compile(frame, device_.get());
}

void RenderEngine::buildContentHalf(detail::EngineFrame& frame)
{
    // Everything below describes into THIS frame value (see detail::PassTable::compile): the frame is passed explicitly,
    // and the engine half takes the same value as an argument - the content half fills it first, the hand-over happens
    // only after this returns, and the engine half answers it afterwards, so the two halves never touch it at once.
    // THE FRAME'S SIZE AND TARGET ARE TAKEN ONCE, when the frame starts: the passes below lay themselves out on these
    // numbers, and the engine half applies THAT size to THAT target - so an announcement arriving while the frame is
    // being answered belongs to the next frame instead of tearing this one in half (design 2.12).
    frame.width             = surface_->width();
    frame.height            = surface_->height();
    frame.batched_draws     = capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws);
    const detail::SurfaceLedger::FrameTarget binding = surface_->frameTarget();
    frame.target            = binding.target;
    frame.target_generation = binding.generation;
    frame.pixel_ratio       = surface_->area() != nullptr ? surface_->area()->pixelRatio() : 1.0;
    // THE CAMERA THE USER WILL BE LOOKING AT, taken now as the same value `describe` puts in the frame's draws: the pass
    // that presents this engine's area is the picture, so its camera is the one a pointer query must aim with once this
    // frame is answered (design N17). Nothing presents the area (an offline bake, a device with no window) => empty,
    // and a query keeps aiming with the live camera.
    frame.presented_view = View{};
    if (rptr<RenderArea> area = surface_->area(); area != nullptr) {
        if (sptr<RenderPass> presenting = area->presentingPass();
            presenting != nullptr && presenting->camera() != nullptr) {
            // The SAME VIEW the pass describes: its camera as a value, the device-pixel rectangle it lands in, and
            // the layers it draws. A query that aims with this value asks about the picture the user is looking at.
            frame.presented_view.camera     = CameraSnapshot::of(*presenting->camera());
            frame.presented_view.layer_mask = presenting->layerMask();
            Viewport viewport               = presenting->viewport().value_or(Viewport{});
            if (!viewport.isValid()) {
                if (rptr<RenderTarget> target = presenting->renderTarget(); target != nullptr) {
                    viewport = Viewport{ 0, 0, target->width(), target->height() };
                }
                else {
                    viewport = presenting->drawSize();
                }
            }
            frame.presented_view.viewport = viewport;
        }
    }
    // THE PUBLICATION THE PICTURE IS DRAWN FROM, taken the same way and at the same moment as the camera: the presenting
    // pass' content, as this frame resolves it (a bound publication wins over the scene's latest, see bindSnapshot), or
    // empty when that pass draws no content at all.
    frame.presented_snapshot = SceneSnapshotRef{};
    if (rptr<RenderArea> area = surface_->area(); area != nullptr) {
        if (sptr<RenderPass> presenting = area->presentingPass()) {
            if (rptr<Scene> scene = presenting->content()) {
                frame.presented_snapshot = publications_->publicationFor(*scene);
            }
        }
    }
    // The diagnostics THIS frame produces are the delta of the engine's one counter (see FrameResult): taken before the
    // compile, because everything the frame reports - wiring problems here, the device's during the engine half - lands
    // between these two reads.
    frame.diagnostics_before = diagnosticCount();

    // Announce the content frame BEFORE the passes run: every scene this frame
    // renders may then memoise the command list it collects (see
    // Scene::setContentFrame), so the multi-pass pipelines that draw one scene
    // through one camera several times per frame (G-buffer + lighting + ...)
    // walk the tree once instead of once per pass. The token is idempotent, so
    // a scene shared by several passes is announced any number of times.
    ++content_frame_;
    frame.content_frame = content_frame_;
    pass_table_->announceContentFrame(content_frame_);

    // A frame starts by COMPILING its declarations: which pass runs when, what its declared inputs resolve
    // to, which transient target it draws into, and what is wrong with the set (see detail::PassTable). Nothing
    // tells the engine that a declaration moved - reading the declarations IS the compile, so a re-wired
    // pass lands in THIS frame and there is no revision to keep in step, no gate to forget, and no second
    // table (the old wiring registry) that had to be rebuilt per frame to answer the same questions.
    compileFrame(frame);

    // A backend whose capabilities say "no off-screen targets" IGNORES a non-null target, so a pass staged
    // through one is recorded where the pipeline never put it — a WRONG PICTURE rather than a slow one,
    // and silent unless the engine asks (see RenderDevice::capabilities). Asked here, once per
    // frame, and reported as an EPISODE: the pass is still run (its content is the host's to place), but
    // the host is told that the pipeline it built cannot mean what it says.
    if (rptr<const RenderPass> unsupported = passNeedingAnUnsupportedTarget(); unsupported != nullptr) {
        if (unsupported_target_reported_.shouldReport()) {
            diagnostics_.report(detail::engineProblem(
                u8"engine.target.unsupported_offscreen", vn::graphics::DiagnosticCategory::TargetBuildFailed,
                vn::format(u8"the backend reports no off-screen render target support, so pass '{}' (and any other pass "
                           u8"rendering into a target) is not drawn where the pipeline expects it: the backend ignores "
                           u8"the target and draws into the window", detail::reportedPassName(unsupported))));
        }
    }
    else {
        // The pipeline stopped asking for what the backend cannot do, so a later ask is a new problem.
        unsupported_target_reported_.rearm();
    }

    // The half ends with a COMPLETE VALUE: the compile above ends by assembling what every pass described (see
    // buildFrameValue, called from compileFrame), and the size and target were taken when the frame started. What
    // runs from here on is runEngineHalf - the half that touches the mirrors and the device.
}

void RenderEngine::runEngineHalf(detail::EngineFrame& frame)
{
    // THE FRAME'S ENGINE HALF, IN ORDER: the extent the frame was laid out on goes to the window half, then the
    // described draws are answered, then the whole frame is executed (acquire, record, submit, present).
    //
    // THE WINDOW HALF OF THE SIZE FOLLOWS THE FRAME (design 2.12): the size is the FRAME's (taken when it started, see
    // buildContentHalf), so a host resizing while this frame is answered costs the NEXT frame its resize and leaves
    // this one whole (see detail::SurfaceLedger::applyFrameSize).
    surface_->applyFrameSize(detail::SurfaceLedger::FrameTarget{ frame.target, frame.target_generation }, frame.width, frame.height);

    expandFrameValue(frame);

    // The WHOLE FRAME happens inside this ONE call (see RenderFrameExecutor::executeFrame): the device acquires the
    // presentable image, the record submits, and the frame's tail presents it through the target it names. The engine
    // does not present afterwards - presenting twice would be presenting somebody else's frame (or nothing at all).
    frame.outcome = session_->executeFrame(frame.description, frame.target);

    // A FAILED PICTURE IS THE SURFACE ASKING TO BE REBUILT, and the size is how that request is made: a swapchain is
    // rebuilt by re-announcing the extent it hangs off (PresentTarget::resize -> the session follows the surface and
    // builds a new one, counted as a device wait). So the engine FORGETS what it told the target, and the next frame
    // hands it the same numbers again - one repair, on the side that owns the swapchain's size. This applies to
    // `Outdated` and to `Lost` alike: a presenter that cannot tell the two apart answers `Lost`, and the one repair
    // attempt must still happen. If that repair does not take (the window itself is gone), the next frame answers
    // Lost again, and the HOST's move is the attach (a new handle, a new target) - never both at once, and never a
    // repair loop inside the frame. There is NO retry inside this frame on purpose: it would mean recording and
    // submitting the frame a second time, a new frame by every number this engine reports, to win one display tick;
    // the host's frame drive is already the retry.
    if (frame.outcome == PresentOutcome::Lost || frame.outcome == PresentOutcome::Outdated) {
        surface_->forgetFrameSize();
    }

    // The frame is answered: what a host's waitForFrame is actually waiting for (see design 2.12 - the completion is a
    // fact of the frame, not a callback into anybody's thread). Its per-pass cost travels WITH that answer (see
    // publishFrameAnswer): the number was measured on this frame's own value, so the engine half still never writes the
    // engine's tables - inline and threaded publish at the same moment, and the two halves share no mutable state.
    publishFrameAnswer(frame);
}

void RenderEngine::answerEngineHalf(detail::EngineFrame& frame)
{
    // A FRAME IS ALWAYS ANSWERED (design 2.12). An engine half that throws used to leave the frame unanswered - inline
    // the exception reached the host, and on a frame thread it left the thread function, which is `std::terminate`.
    // Neither is an answer, so a throw becomes one here: the same completion a host's waitForFrame blocks on, plus a
    // coded report saying the frame was not drawn.
    try {
        runEngineHalf(frame);
    }
    catch (const std::exception& error) {
        reportEngineHalfFailure(frame, error.what());
    }
    catch (...) {
        reportEngineHalfFailure(frame, "an exception that is not a std::exception");
    }
}

void RenderEngine::reportEngineHalfFailure(detail::EngineFrame& frame, const char* what)
{
    // ONE REPORT, THEN A DEFINITE OUTCOME. Severity is Error: unlike the wiring problems this route usually carries,
    // this frame drew nothing at all - and a host that only counted warnings would never learn why its picture stopped.
    //
    // THE REPORT CANNOT COST THE FRAME ITS ANSWER: building the diagnostic allocates, and `Diagnostics::report`
    // counts first and never propagates a sink's exception (see its comment), so the formatting is contained here
    // too and the publication below runs even under allocation failure or a throwing host sink. That is the
    // "a frame is always answered" guarantee of `answerEngineHalf`, and it holds for every report site, not this one.
    try {
        RenderDiagnostic diagnostic =
            detail::engineProblem(u8"engine.frame.failed",
                                  DiagnosticCategory::SubmissionFailed,
                                  vn::format(u8"the frame's engine half threw, so the frame was not drawn: {}", what),
                                  vn::format(u8"frame {}", frame.number));
        diagnostic.severity = DiagnosticSeverity::Error;
        diagnostics_.report(diagnostic);
    }
    catch (...) {
    }

    frame.outcome = PresentOutcome::Failed;
    publishFrameAnswer(frame);
}

void RenderEngine::publishFrameAnswer(detail::EngineFrame& frame)
{
    // ONE VERB FOR EVERYTHING AN ANSWERED FRAME OWES A HOST (see detail::FramePump::publishAnswer): what became of the
    // picture (the packed word presentRecord reads), what the frame consisted of, what each of its passes cost, and the
    // completion waitForFrame blocks on - published in one call, in that order, so a host that polls without waiting
    // cannot read one frame's picture beside the previous frame's numbers. ONE function for an answered frame and a
    // failed one: a host reading the answer must not have to know which of the two produced it.
    FrameResult result;
    result.frame          = frame.number;
    result.present        = frame.outcome;
    result.query.snapshot = frame.presented_snapshot;
    result.query.view     = frame.presented_view;
    for (const FrameDescription::Pass& pass : frame.description.passes) {
        ++result.passes; // every pass the compiled value CARRIED (a clear-only or idle pass is still one)
        if (!pass.draw.has_value()) {
            continue;
        }
        for (const DrawPacket& draw : pass.draw->packets) {
            if (!packetDraws(draw)) {
                continue; // a packet with no view / no program / no commands issues nothing
            }
            ++result.draw_packets;
            result.draws += drawItemsOf(draw);
        }
    }
    const std::size_t reported = diagnosticCount();
    result.diagnostics = reported >= frame.diagnostics_before ? static_cast<std::uint64_t>(reported - frame.diagnostics_before) : 0U;
    // ...AND WHAT THE FRAME COST, IN THE SAME BREATH: the numbers live on this frame's own value (detail::PassCost), so
    // they reach a host with the answer that names the frame they belong to, and the two halves never write one shared
    // cell at two different times.
    pump_->publishAnswer(frame.number, frame.outcome, std::move(result), frame.pass_costs);
}

std::uint64_t RenderEngine::contentCollectCount() const noexcept
{
    return publications_->memoStores();
}

std::uint64_t RenderEngine::contentCollectReuseCount() const noexcept
{
    return publications_->memoHits();
}

int RenderEngine::areaWidth() const noexcept
{
    return surface_->width();
}

int RenderEngine::areaHeight() const noexcept
{
    return surface_->height();
}

std::optional<int> RenderEngine::passOrder(const sptr<RenderPass>& pass) const
{
    return pass_table_->passOrder(pass);
}

FrameTable RenderEngine::frameTable() const
{
    // THE ROWS ARE THE DECLARATIONS AS THEY STAND; THE NUMBERS ARE THE LAST ANSWERED FRAME'S (see
    // FramePump::publishAnswer): a host that read this right after `waitForFrame(N)` sees N's whole cost, and a frame
    // that has not been answered yet leaves them alone rather than publishing half of itself into the table.
    return pass_table_->frameTable(pump_->answeredPassCosts());
}

const FrameDescription& RenderEngine::frameDescription() const noexcept
{
    // What the last compile produced. Before the first frame it is empty: nothing has been decided yet, and an
    // invented value would be a second answer to "what does this frame do".
    return pump_->currentFrame().description;
}

std::optional<std::unique_lock<std::mutex>> RenderEngine::beginPassTableChange(const char* verb, const PlanWait wait)
{
    // THE DECISION AND THE CHANGE ARE ONE CRITICAL SECTION (see FramePump::phaseGate): a frame start flips the phase
    // under the same gate, so "nothing is recording, so the pass table may change" cannot be overtaken by "a compile began
    // between the check and the change". The old predicate asked the RUNNER, which is blind to the content half - and
    // inline to the whole frame - so the change landed inside the compile it was meant to be refused by (C20).
    //
    // A WAITING CHANGE (PlanWait::Wait) TAKES THE GATE BY WAITING FOR THE FRAME IN FLIGHT (see
    // FramePump::waitPhaseGate): the wait and the change are still ONE critical section, so no frame can start
    // between them. A call from the interval's own holder cannot wait for itself and comes back empty - the same
    // refusal a recording engine gives the refusing form.
    std::optional<std::unique_lock<std::mutex>> gate;
    if (wait == PlanWait::Wait) {
        gate = pump_->waitPhaseGate();
    }
    else {
        gate = pump_->phaseGate();
        if (pump_->recording()) {
            gate.reset();
        }
    }
    if (gate.has_value()) {
        // Nothing is building or answering: the change is applied and the episode re-arms, so a later, separate mistake
        // still speaks once.
        pass_table_change_episode_.rearm();
        return gate;
    }
    // THE GATE IS RELEASED BEFORE THE REPORT: a sink is host code and may ask for a pass-table change itself, and a
    // report made while holding the gate would make that a self-deadlock instead of the refusal it deserves.
    if (pass_table_change_episode_.shouldReport()) {
        diagnostics_.report(detail::engineProblem(
            u8"engine.pass.changed_during_frame", DiagnosticCategory::PassProtocolViolation,
            vn::format(u8"the pass table cannot change while a frame is being built or answered: {} was refused (a change "
                       u8"that must land asks PlanWait::Wait - the engine waits for the frame in flight - or the caller "
                       u8"waits with RenderEngine::waitForFrame; a call from inside the frame itself has to wait until it "
                       u8"returns)", verb)));
    }
    return std::nullopt;
}

void RenderEngine::removePassesOwnedBy(PassScope scope)
{
    // A TAKE-BACK IS THE ONE PASS-TABLE CHANGE ITS CALLER CANNOT RETRY: a destructor asks for it
    // (`~PassChain`, `~SceneView`) and there is no later call. So it is never REFUSED - between frames it is applied
    // now, and inside one it is DEFERRED to the next frame head (see PassTable::deferTakeBack). The gate's
    // refusal used to mean "dropped", which left the entries in the frame with a dead owner and skipped the backend
    // release `removePass` performs.
    //
    // THE DECISION AND THE TICKET ARE ONE CRITICAL SECTION: the ask records the registration count under the gate a
    // registration takes, so the drain later removes the entries this scope had NOW and never an entry a later
    // registration under the same scope states in between.
    detail::PassTable::PendingEffects effects;
    std::unique_lock<std::mutex>     gate    = pump_->phaseGate();
    if (!pump_->recording()) {
        // The gate stays held across the change, as it does for a plan (see beginPassTableChange): the table a frame
        // would walk must not start being walked between the decision and the walk. It is released before the
        // collected device releases run, so a backend report cannot deadlock a sink that asks for a pass-table change.
        // THE DEVICE IS CAPTURED UNDER THE GATE: the effects belong to the device the change was made against, and
        // releasing the gate lets a lifecycle verb start; a local strong handle keeps that device alive and names the
        // right one for the releases without racing the engine's `device_` field.
        const sptr<RenderBackend> device = deviceSnapshot();
        pass_table_->removePassesOwnedBy(scope, effects);
        gate.unlock();
        pass_table_->flushPendingEffects(effects, device.get());
        return;
    }
    // NO REPORT: `engine.pass.changed_during_frame` tells a caller to wait or to change between frames, and a
    // destructor can do neither - the accepted-and-deferred answer is the whole answer (graphics-threading.md 2.19).
    pass_table_->deferTakeBack(scope);
}

PlanResult RenderEngine::applyPlan(const Plan& plan)
{
    return applyPlanInternal(plan, PassScope{}, PlanScope::Merge, PlanWait::Refuse);
}

PlanResult RenderEngine::applyPlan(const Plan& plan, const PlanWait wait)
{
    return applyPlanInternal(plan, PassScope{}, PlanScope::Merge, wait);
}

PlanResult RenderEngine::applyPlan(const Plan& plan, PassScope scope, PlanScope mode)
{
    return applyPlan(plan, scope, mode, PlanWait::Refuse);
}

PlanResult RenderEngine::applyPlan(const Plan& plan, PassScope scope, PlanScope mode, const PlanWait wait)
{
    if (!scope.isValid()) {
        return PlanResult{ PlanResult::Status::Refused, {}, PlanRefusal::InvalidScope };
    }
    return applyPlanInternal(plan, scope, mode, wait);
}

PlanResult RenderEngine::applyPlanInternal(const Plan& plan, PassScope scope, PlanScope mode, const PlanWait wait)
{
    // THE PLAN IS A VALUE, so applying it is one call - but the table it replaces is what a frame may be walking, so
    // the one rule every pass-table change obeys still holds here (see beginPassTableChange). A busy engine is a
    // REFUSAL, not a problem with the plan: the plan was not even examined, and the same call works between frames.
    // `wait` is the caller's answer to that busy answer: a caller that can retry hears it now, a change that must land
    // waits for the frame in flight inside the same critical section (see PlanWait).
    detail::PassTable::PendingEffects           effects;
    std::optional<std::unique_lock<std::mutex>> allowed = beginPassTableChange("applyPlan", wait);
    if (!allowed.has_value()) {
        return PlanResult{ PlanResult::Status::Refused, {}, PlanRefusal::Busy };
    }
    PlanResult result = pass_table_->applyPlan(plan, scope, mode, effects);
    // THE DEVICE IS CAPTURED UNDER THE GATE: these effects belong to the device the plan was applied against, and
    // once the gate is released a lifecycle verb may start; a local strong handle keeps that device alive for the
    // releases without reading the engine's changing `device_` field outside the lock.
    const sptr<RenderBackend> device = deviceSnapshot();
    // THE GATE PROTECTS THE TABLE, NOT THE HOST: release it before running a refusal report, a backend release or any
    // other effect a sink may re-enter the engine from (see PassTable::PendingEffects).
    allowed.reset();
    pass_table_->flushPendingEffects(effects, device.get());
    return result;
}

void RenderEngine::releaseContent(const Geometry& geometry)
{
    if (rptr<RenderBackend> target = device(); target != nullptr) {
        target->releaseContent(geometry);
    }
}

void RenderEngine::releaseContent(const ShaderProgram& program)
{
    if (rptr<RenderBackend> target = device(); target != nullptr) {
        target->releaseContent(program);
    }
}

void RenderEngine::releaseContent(const Texture& texture)
{
    if (rptr<RenderBackend> target = device(); target != nullptr) {
        target->releaseContent(texture);
    }
}

void RenderEngine::releaseContent(const vn::Buffer<float>& buffer)
{
    if (rptr<RenderBackend> target = device(); target != nullptr) {
        target->releaseContent(buffer);
    }
}

void RenderEngine::releaseContent(const vn::Buffer<std::uint32_t>& buffer)
{
    if (rptr<RenderBackend> target = device(); target != nullptr) {
        target->releaseContent(buffer);
    }
}

std::size_t RenderEngine::passCount() const
{
    return pass_table_->passCount();
}

ContentBindOutcome RenderEngine::bindPassContent(const sptr<RenderPass>& pass, sptr<Scene> content)
{
    return bindPassContent(pass, std::move(content), PlanWait::Refuse);
}

ContentBindOutcome RenderEngine::bindPassContent(const sptr<RenderPass>& pass, sptr<Scene> content, const PlanWait wait)
{
    // A CONTENT BIND IS A PASS-TABLE CHANGE (see beginPassTableChange): it rewrites the pass' declaration - "the same one
    // storage a plan writes and the compile reads" - so it takes the same gate and answers the same refusal. It used
    // to be the one door that skipped the gate, which is a race against the compile rather than a value the host can
    // act on. `wait` is the caller's answer to a busy engine (see PlanWait).
    std::optional<std::unique_lock<std::mutex>> allowed = beginPassTableChange("bindPassContent", wait);
    if (!allowed.has_value()) {
        return ContentBindOutcome{ ContentBindOutcome::Status::Refused };
    }
    detail::PassTable::PendingEffects effects;
    ContentBindOutcome                  outcome = ContentBindOutcome{ ContentBindOutcome::Status::NotRegistered };
    if (pass_table_->bindPassContent(pass, std::move(content), effects)) {
        outcome = ContentBindOutcome{ ContentBindOutcome::Status::Bound };
    }
    // Captured under the gate, like applyPlan's effects: the release belongs to the device the bind was made against
    // and must survive a lifecycle swap that starts the moment the gate is released.
    const sptr<RenderBackend> device = deviceSnapshot();
    // THE GATE PROTECTS THE TABLE, NOT HOST CODE: a depth-edge refusal the re-adoption collected runs after both the
    // table lock and the phase gate are gone, like applyPlan's effects (see PassTable::PendingEffects).
    allowed.reset();
    pass_table_->flushPendingEffects(effects, device.get());
    return outcome;
}

rptr<Scene> RenderEngine::contentOf(const sptr<RenderPass>& pass) const
{
    return pass_table_->contentOf(pass);
}

sptr<RenderPass> RenderEngine::pass(const String& name) const
{
    return pass_table_->pass(name);
}

sptr<RenderPass> RenderEngine::passFor(const String& name, PassScope scope) const
{
    return pass_table_->passFor(name, scope);
}

Plan RenderEngine::plan() const
{
    return pass_table_->plan();
}

Plan RenderEngine::planFor(PassScope scope) const
{
    return pass_table_->planFor(scope);
}

std::size_t RenderEngine::transientTargetCount() const noexcept
{
    return resources_->transientCount();
}

rptr<RenderTarget> RenderEngine::transientTarget(const String& identity) const
{
    return resources_->transient(identity);
}

void RenderEngine::expandFrameValue(detail::EngineFrame& frame)
{
    // A FRAME IS OPEN: the token every per-view memo is keyed by (a list outlives one frame, but nothing is memoised
    // outside one - see DrawListMemo). Opened HERE and not where the frame was built, because it writes the publications'
    // memos - the very state this half reads - and because the token travels on the frame (see detail::EngineFrame):
    // a frame answered late opens its OWN number, never the one the content has moved on to.
    publications_->beginFrame(frame.content_frame);

    // THE ENGINE HALF'S EXPANSION: every draw of the described frame is answered here, one expansion per pass, in
    // run order (see design 2.12 - the two halves are the seam a thread crosses, so they are two functions and not one
    // loop). Nothing in this function reads content: every scene draw was bound to its content's publication by the
    // content half (see detail::bindSceneDraws) and `expandPass` asks that publication, which is exactly what makes it
    // safe to run away from the content's thread.
    //
    // record_micros keeps meaning "describe + collect": the content half measured its part per pass while it described
    // the frame, and the expansion adds its own share to the SAME frame value here - one clock read per pass, not per
    // draw. Nothing is written into the plan: the number travels with the frame's answer (see publishFrameAnswer).
    for (const detail::EngineFrame::OrderedPass& ordered : frame.engine_order) {
        if (ordered.description_index >= frame.description.passes.size()) {
            continue;
        }
        FrameDescription::Pass& described = frame.description.passes[ordered.description_index];
        const auto              started   = std::chrono::steady_clock::now();
        if (described.draw.has_value()) {
            detail::expandPass(*described.draw, frame.batched_draws);
        }
        const std::uint64_t micros =
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count());
        if (ordered.pass_index < frame.pass_costs.size()) {
            frame.pass_costs[ordered.pass_index].micros += micros;
        }
    }
}

void RenderEngine::publish(const String& name, sptr<RenderTarget> target)
{
    const String problem = resources_->publish(name, std::move(target));
    if (!problem.empty()) {
        reportDiagnostic(detail::engineProblem(u8"engine.target.publish_refused", vn::graphics::DiagnosticCategory::ContentSkipped, problem));
    }
}

rptr<RenderTarget> RenderEngine::resolve(const String& name) const
{
    // The last compiled frame's answer: a pass publication (that pass ran, so its content is this frame's),
    // else a standing host binding.
    return resources_->resolve(name);
}

void RenderEngine::unpublish(const String& name)
{
    // A pass' publication lives only inside the frame that compiled it (see compileFrame), so the only binding
    // there is to withdraw is the host's: the next compile stops answering the name on its own.
    resources_->unpublish(name);
}

void RenderEngine::setDefaultContentProgram(sptr<const ShaderProgram> program)
{
    RenderFrameExecutor*     session = nullptr;
    sptr<const ShaderProgram> held;
    {
        const std::lock_guard<std::mutex> lock(state_mutex_);
        default_content_program_ = std::move(program);
        held                     = default_content_program_;
        session                  = session_;
    }
    if (session != nullptr) {
        // Forwarded straight away: the driver treats a call before initialize() as the session
        // decision and one after it as a live switch (rebuild the window sets, drop the slots), so
        // the engine's accessor and the picture cannot disagree. No state lock is held across the backend call;
        // lifecycle verbs are serialised by the host (see the header).
        session->setDefaultContentProgram(held);
    }
}

sptr<const ShaderProgram> RenderEngine::defaultContentProgram() const
{
    const std::lock_guard<std::mutex> lock(state_mutex_);
    return default_content_program_;
}

bool RenderEngine::drivesArea(rptr<const RenderArea> area) const noexcept
{
    // The question RenderArea::present asks before it lets a declaration through (see RenderArea): one engine drives
    // one area, and an area another engine drives would present nothing at all.
    return area != nullptr && surface_->area() == area;
}

sptr<RenderArea> RenderEngine::createArea(const sptr<RenderEngine>& self)
{
    // ONE engine drives ONE area, and the ledger owns it (see detail::SurfaceLedger): the relation has an owner
    // instead of a paragraph of documentation, so "the area must die first" and "a second area is refused" stop
    // being conventions. `self` mints the wptr the area observes the engine through (C6); it is not a keep guard.
    return surface_->createArea(self);
}

VN_GRAPHICS_NS_END
