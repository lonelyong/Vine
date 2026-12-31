#pragma once
#include "graphics_global.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Object.hpp>
#include <vine/Ptr.hpp>

#include "CameraSnapshot.hpp"
#include "Capabilities.hpp"
#include "Diagnostics.hpp"
#include "DiagnosticsHandle.hpp"
#include "EngineNotReadyReason.hpp"
#include "FrameContext.hpp"
#include "FrameDescription.hpp"
#include "FrameResult.hpp"
#include "FrameReport.hpp"
#include "FrameTable.hpp"
#include "OutputRegistry.hpp"
#include "PassDesc.hpp"
#include "PassRegistry.hpp"
#include "PassScope.hpp"
#include "Plan.hpp"
#include "PrepareReport.hpp"
#include "RenderDiagnostic.hpp"
#include "RenderArea.hpp"
#include "ReportOnce.hpp"
#include "SceneSnapshotRef.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

class FrameResources;
class PassScheduler;
class FramePump;                     // The frame's numbers, its one-in-flight thread and its answers (see src/FramePump.hpp).
class PublicationStore;              // The content side of the publication channel (see src/PublicationStore.hpp).
class PassTable;                    // The pass table, the plan diff and the compile (see src/PassTable.hpp).
class SurfaceLedger;                 // The one area, its size and the target a frame presents through (see src/SurfaceLedger.hpp).
struct EngineFrame;                  // One frame as it travels between the two halves (see src/EngineFrame.hpp).
class FrameRunner;                   // The thread a frame's engine half runs on (see src/FrameRunner.hpp).

} // namespace detail

class FrameUpdate;
class Light;
class Material;
class MaterialInstance;
class Scene;
class RenderPass;
class ImageRef;
class RenderTarget;
class RenderBackend;
class RenderFrameExecutor;
class PresentTarget;

/**
 * @brief What one RenderEngine::frame() call did.
 *
 * @details
 * - TWO OUTCOMES, one per price the call paid (`G4`): #Status::Ran means this call compiled AND answered the frame
 *   before returning (there is no frame thread), #Status::Submitted means it compiled and handed it over, so the
 *   picture follows one frame later (see waitForFrame). Nothing else is a frame outcome.
 * - #Status::NotReady is not a third frame outcome: it says the call drove NOTHING, and @ref reason says which
 *   precondition failed. It shares #EngineNotReadyReason with `prepare()` so a host answers "is this engine ready" once.
 * - What it deliberately does not answer: whether anything was drawn (RenderEngine::frameReport) or where the picture
 *   went (RenderEngine::presentRecord / #PresentOutcome). Both describe the frame, not the call's readiness.
 *
 * @note
 * - The value describes the CALL; it is not the per-frame result the frame pipeline design calls `FrameResult`
 *   (`graphics-frame-pipeline.md` F12), which carries the snapshot, view, poses and diagnostics a host queries with.
 */
struct VN_GRAPHICS_API FrameCallOutcome {
    /**
     * @brief What became of the call (see the struct's own note).
     */
    enum class Status : std::uint8_t
    {
        Ran,       // Compiled and answered before the call returned (no frame thread).
        Submitted, // Compiled and handed to the frame thread; see waitForFrame.
        NotReady,  // Nothing was driven: see reason.
    };

    Status         status{ Status::NotReady };            ///< Which answer this is.
    EngineNotReadyReason reason{ EngineNotReadyReason::NoDevice };     ///< Why, when @ref status is #Status::NotReady.

    /**
     * @brief Gets whether the frame was answered before this call returned.
     *
     * @return true when @ref status is #Status::Ran.
     */
    bool ran() const noexcept
    {
        return status == Status::Ran;
    }

    /**
     * @brief Gets whether the frame was handed to the engine thread (see waitForFrame).
     *
     * @return true when @ref status is #Status::Submitted.
     */
    bool submitted() const noexcept
    {
        return status == Status::Submitted;
    }

    /**
     * @brief Gets whether this call drove a frame at all.
     *
     * @return true when the frame ran here or was submitted; false when the engine was not ready.
     */
    bool driven() const noexcept
    {
        return status != Status::NotReady;
    }

    /**
     * @brief Gets the same answer as @ref driven, for a caller that tests the outcome directly.
     *
     * @return true when the frame ran here or was submitted.
     */
    explicit operator bool() const noexcept
    {
        return driven();
    }
};

/**
 * @brief What one RenderEngine::setFrameThreading() call answered: the mode is the one asked for, or a frame refused the switch.
 *
 * @details
 * - THREE MUTUALLY EXCLUSIVE ANSWERS (`G4`), because the negatives ask for different moves: #Status::RefusedFromFrame
 *   is a call made ON this engine's frame thread (a hook or a diagnostic sink driving the same engine, which cannot end
 *   the mode it is running under - ask between frames from the host thread), while #Status::RefusedInFlight is a call
 *   from ANOTHER host thread while a frame is being built (retry between frames).
 * - #Status::Applied means the mode is NOW the one the call asked for; it is also the answer when it already was,
 *   because the caller's statement ("run the engine half here") holds either way. Whether it moved is readable from
 *   frameThreading(), and the two are deliberately not folded into one value: a host that cares about the transition
 *   asks, and a host that only needs the mode does not.
 * - A refusal still reports ONE PassProtocolViolation per episode (`engine.threading.refused_from_frame` /
 *   `refused_in_flight`); this value is the programmatic half of the same fact, so a host does not have to read a
 *   diagnostic to learn that its frames did not move.
 * - No `operator bool`: a refusal is an ordinary answer here, and the conversion would let a caller read it as "nothing
 *   happened" without deciding whether to retry - the same reasoning `ContentBindOutcome` carries.
 */
struct VN_GRAPHICS_API FrameThreadingOutcome {
    /**
     * @brief What became of the call (see the struct's own note).
     */
    enum class Status : std::uint8_t
    {
        Applied,          // The mode is the one asked for (it changed, or it already was that).
        RefusedFromFrame, // Called on this engine's own frame thread: the running mode cannot end itself.
        RefusedInFlight,  // Another host thread is building a frame: a switch is an entry between frames.
    };

    /**
     * @brief Builds one explicit answer (there is no default-constructed answer).
     *
     * @param answer What the mode change did.
     */
    explicit FrameThreadingOutcome(Status answer) noexcept
      : status(answer)
    {}

    Status status; ///< Which answer this is.

    /**
     * @brief Gets whether the mode is the one the call asked for.
     *
     * @return true when @ref status is #Status::Applied (changed or already there).
     */
    bool applied() const noexcept
    {
        return status == Status::Applied;
    }

    /**
     * @brief Gets whether a frame refused the switch (either reason; @ref status names which).
     *
     * @return true when @ref status is #Status::RefusedFromFrame or #Status::RefusedInFlight.
     */
    bool refused() const noexcept
    {
        return status != Status::Applied;
    }
};

/**
 * @brief Why an engine lifecycle verb refused to change the engine.
 *
 * @details
 * - REENTRANT / CONCURRENT follow the frame interval's two refusal rules: the calling thread already holds the
 *   interval (a hook or a diagnostic sink inside a frame) or another host thread is building/answering a frame.
 * - NO_DEVICE / DEVICE_NOT_UP describe `initialize()`'s two attach preconditions; the engine borrows a device and
 *   never brings it up itself.
 */
enum class EngineLifecycleRefusal : std::uint8_t
{
    Reentrant,   // Called from the thread that holds this engine's frame interval; nothing changed.
    Concurrent,  // Another host thread was recording; the lifecycle verb was refused rather than queued.
    NoDevice,    // initialize(): setDevice() was never called.
    DeviceNotUp, // initialize(): the borrowed device has not been brought up by its creator.
};

/**
 * @brief What one lifecycle verb (`setDevice`, `initialize`, `shutdown`) answered.
 *
 * @details
 * - TWO MUTUALLY EXCLUSIVE ANSWERS (`G4`): Applied means the requested state now holds; Refused means nothing changed
 *   and `reason` names the precondition that blocked it. A refusal is a value first; the one-per-episode diagnostic is
 *   the log half, not the only way a host can learn it.
 * - There is no default-constructed answer: success must be stated, never assumed.
 */
struct VN_GRAPHICS_API EngineLifecycleOutcome {
    /**
     * @brief The answer (see the struct's own note).
     */
    enum class Status : std::uint8_t
    {
        Applied, // The requested state now holds (including an idempotent no-op).
        Refused, // Nothing changed; see reason.
    };

    /**
     * @brief Builds one explicit answer (there is no default-constructed answer).
     *
     * @param answer Whether the lifecycle verb changed the engine.
     * @param why    The blocking precondition when @p answer is Refused.
     */
    EngineLifecycleOutcome(Status answer, EngineLifecycleRefusal why = EngineLifecycleRefusal::Reentrant) noexcept
      : status(answer)
      , reason(why)
    {}

    Status                 status; ///< Which answer this is.
    EngineLifecycleRefusal reason{ EngineLifecycleRefusal::Reentrant }; ///< Why, when #status is Refused.

    /**
     * @brief Gets whether the requested state now holds.
     *
     * @return true when the verb applied (including an idempotent no-op).
     */
    bool applied() const noexcept
    {
        return status == Status::Applied;
    }

    /**
     * @brief Gets whether the verb changed nothing.
     *
     * @return true when the lifecycle entry was refused; see @ref reason.
     */
    bool refused() const noexcept
    {
        return status == Status::Refused;
    }

    /**
     * @brief Gets the same answer as @ref applied, for a caller that tests the result directly.
     *
     * @return true when the verb applied.
     */
    explicit operator bool() const noexcept
    {
        return applied();
    }
};

/**
 * @brief Where the engine half of a frame runs (see frame(); the content half always runs on the caller's thread).
 *
 * @details
 * - Inline (the default): both halves run inside frame(), on the calling thread - the behaviour every existing host and
 *   test has, and the one that needs no thread at all. That calling thread is the content thread for the frame.
 * - EngineThread: frame() builds the content half here (hooks, publication, compile/describe and binding each draw to
 *   its immutable publication) and hands the engine half - the expansion, which includes collecting each view's draw
 *   list from that publication, and the execute/present call - to a thread this engine owns. frame() then returns
 *   Submitted, the picture follows one frame later, and waitForFrame(n) is how a host asks "is frame n on screen
 *   yet" (screenshot, benchmark, shutdown).
 */
enum class FrameThreading : std::uint8_t
{
    Inline,      // Both halves on the calling thread; frame() returns Ran.
    EngineThread // The engine half on this engine's own thread; frame() returns Submitted.
};

/**
 * @brief High-level render engine managing the frame loop and render state.
 *
 * @details
 * - It imposes NO fixed pipeline: nothing renders unless the caller states passes (applyPlan, or a chain). Each
 *   frame() runs the registered passes in the order the pass graph resolves (dependencies first, the announced order
 *   as the tie-break), then ends and swaps; a top / HUD pass is just a pass whose stage / order places it last -
 *   there is no separate overlay concept.
 * - A pure scheduler: it carries no content scene, no camera and no input forwarding. Every pass draws the
 *   content its own declaration states (PassDesc::content) or nothing; the primary interactive view
 *   lives in a SceneView that borrows this engine. Which pass draws into which SURFACE is the surface's own
 *   declaration (see RenderArea), never something the engine infers.
 * - THE ENGINE KNOWS NO WINDOW: the window belongs to the AREA - the area holds the TARGET its device made
 *   (RenderArea::bindTarget) and the size a host reports (resize), and the engine holds neither. It
 *   drives the frame: with no area target it asks the device (one that presents nothing answers none), it
 *   names the area's target in the frame it hands over, and it presents through it at the frame's tail
 *   (PresentTarget::present). A device that presents nothing presents nothing - a frame is complete
 *   without one.
 * - Drawing itself is delegated to the RenderDevice supplied via setDevice().
 * - OWNERSHIP AND LIFETIME (`graphics-threading.md` 2.21 / C26): the host owns this engine and keeps it alive for
 *   every dependent object and callback - RenderArea, SceneView, PassChain, PassRegistry / OutputRegistry /
 *   DiagnosticsHandle, and every closure they hand in. It is the ROOT and is destroyed LAST. Synchronous callbacks
 *   (the diagnostic sink, a frame update, an overlay's update / layout step, a resize step, a device route report) are BORROWED:
 *   they may edit their own object through the documented API, and must not destroy the engine, the object whose
 *   method is running, or release the engine's last owning handle. `~RenderEngine` waits for a submitted frame and
 *   joins the frame thread, so the last owning handle may be released on any host thread - never from a callback
 *   running on this engine's own frame thread. The verbs that can run host code take no `self` parameter: the
 *   caller's own reference is the contract, not a per-call guard. The narrow handle / area factories (`passes`,
 *   `outputs`, `diagnostics`, `createArea`) take `self` because they mint a `wptr` observer (C6: a handle is made
 *   from a handle); an engine that is gone makes those handles answer "gone" instead of reaching into freed memory.
 * - THREAD [HOST SERIALIZED] (default): unless an entry carries its own `THREAD` bullet, the verb belongs to
 *   the content thread and is not called concurrently with a frame build/answer or a lifecycle verb.
 * - THERE IS NO DEDICATED CONTENT THREAD: "content thread" is a role, not a thread this module creates or checks.
 *   The host thread that owns the content and calls `frame()` / `prepare()` (the GUI thread in the usual host) is
 *   the content thread; one host thread drives a frame at a time, and another may take the next turn once the
 *   interval is free, provided every content access is serialized with it.
 * - LIVE CONTENT IS NOT CROSS-THREAD READABLE: `Scene`, `Node`, `Geometry`, `Material`, `Camera`, `RenderPass`
 *   nodes, `RenderArea`, `SceneView`, `PassChain` and live `Buffer` / `Texture` bytes belong to the content thread
 *   for WRITES AND READS alike - a handle returned by `pass` / `passFor` does not make its node safe to read beside
 *   a compile, a plan edit or a content edit. The exceptions that cross threads are only the immutable
 *   `SceneSnapshotRef`, the locked `description()` / `cachedDescription()` getters of content objects, the atomic
 *   `Buffer::revision` / `Texture::revision` counters, and the engine half's upload read of live `Buffer` /
 *   `Texture` bytes (safe because the content thread edits those bytes only at the frame boundary, before `frame()`
 *   or inside a `FrameUpdate::onFrame()` callback, never while a frame is answering).
 * - THREAD READS: the PUBLISHED ANSWER getters (`presentRecord`, `frameResult`, `presentedCamera`, `frameTable`),
 *   `frameReport` (the backend's published frame books), the atomic diagnostic counts / sink installation, the
 *   composition snapshots (`device`, `capabilities`, `defaultContentProgram`) and the locked output verbs
 *   (`resolve`, `transientTarget`, `transientTargetCount`, `publish`, `unpublish`) are readable from any thread at
 *   any time. They are snapshots of the last ANSWERED frame: they may lag the content by one frame, and paired
 *   reads are correlated by their frame id. `frameDescription()` is not one of them: it reads the one frame value
 *   the building/answering thread fills, so wait for the answer before reading it from another thread. Lifecycle
 *   verbs (`setDevice`, `initialize`, `shutdown`, `setFrameThreading`) enter the frame interval; the other mutators
 *   (`setDefaultContentProgram`, `bindSnapshot`, `unbindSnapshot`) run on the content thread and are not concurrent
 *   with a device swap.
 */
class VN_GRAPHICS_API RenderEngine {

  public:
    /** @brief Constructs an empty engine (no device, no passes).
     *
     * Configure the chain explicitly (applyPlan) or through BuiltinPipeline::build, then setDevice()
     * before initialize().
     */
    RenderEngine();
    ~RenderEngine();

  public:
    /** @brief Gets the pass registry: the ONE table a frame runs from (see PassRegistry).
     *
     * @details
     * - THREAD [HOST SERIALIZED]: mints a weak observer from the caller's own handle; call it while that handle keeps the engine alive (the returned handle
     *   carries its own lease).
     * - The narrow contract a recipe (PassChain) depends on: registration, order, content access, and the owner
     *   scope relation that makes "the chain takes back what it registered" one call. The flat methods below
     *   (`passCount`, `passOrder`, ...) are shorthands for this handle and share its verb names and outcomes.
     * - The handle carries a lease, so it may outlive the engine: `isValid()` then answers false and every call is
     *   a no-op.
     *
     * @param self The caller's own handle to this engine; the returned handle observes it weakly (C6).
     * @return A handle over this engine's pass table.
     */
    PassRegistry passes(const sptr<RenderEngine>& self) noexcept;

    /** @brief Gets the named-output table (see OutputRegistry).
     *
     * @details
     * - THREAD [HOST SERIALIZED]: mints a weak observer from the caller's own handle; call it while that handle keeps the engine alive (the returned handle
     *   carries its own lease).
     * - The narrow contract for `publish` / `resolve` / `unpublish` and the compile's transients; the flat methods
     *   below are shorthands for this handle.
     *
     * @param self The caller's own handle to this engine; the returned handle observes it weakly (C6).
     * @return A handle over this engine's outputs.
     */
    OutputRegistry outputs(const sptr<RenderEngine>& self) noexcept;

    /** @brief Gets the engine's one diagnostic route (see DiagnosticsHandle).
     *
     * @details
     * - THREAD [HOST SERIALIZED]: mints a weak observer from the caller's own handle; call it while that handle keeps the engine alive (the returned handle
     *   carries its own lease).
     * - The narrow contract for counting and reporting; a recipe holds this instead of the whole engine, and the
     *   compile-time episode rule is preserved because the handle forwards to the engine's own report path.
     *
     * @param self The caller's own handle to this engine; the returned handle observes it weakly (C6).
     * @return A handle over this engine's diagnostic route.
     */
    DiagnosticsHandle diagnostics(const sptr<RenderEngine>& self) noexcept;

  public:
    /** @brief Gets the bound device.
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: copies the shared handle under the composition state lock; the returned rptr is borrowed and the device creator keeps it
     *   alive.
     *
     * @return The device, or nullptr when unset.
     */
    rptr<RenderBackend> device() const;

    /** @brief Sets the device used for drawing (see RenderDevice / RenderFrameExecutor).
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: waits for the frame in flight from another host thread and holds the interval across the swap; from the interval holder it
     *   is refused with `engine.device.refused_from_frame`, changing nothing. The frame interval orders frames, not
     *   content edits: a call moved to another host thread is safe only while the content thread is idle (the host
     *   serializes it with every content access, the same rule `graphics-threading.md` 2.23 states).
     * - SHARED OWNERSHIP, BORROWED LIFECYCLE AUTHORITY: the engine takes an intrusive reference, so the device
     *   cannot die while this engine still uses it, but it never brings the device up or takes it down - the party
     *   that created the device owns initialize()/shutdown() (see RenderDevice::initialize). That split is what
     *   lets two engines drive one device. Call before initialize(); setting the same instance again is a no-op.
     * - A FRAME IN FLIGHT IS FINISHED FIRST: the driver this call gives back is what the engine half may be executing
     *   through, and the session guard it replaces is what the content half compiles under - so a call from another
     *   host thread waits for either half and keeps the interval for the swap. A call from the thread that already
     *   holds the interval (a hook or a diagnostic sink on the frame thread) cannot wait for itself: it changes nothing
     *   and reports `engine.device.refused_from_frame` once per episode.
     * - The default content program is announced here, so a device brought up afterwards already knows what
     *   program-less content is drawn with - the device's own order asks for that before it comes up.
     * - The new device is handed this engine's ONE diagnostic route (see Diagnostics.hpp), so a host's
     *   sink and its single diagnosticCount() cover the device too.
     * - A DEVICE CHANGE ENDS THE OLD ATTACH: the borrowed surface target is unbound, the transients are released to
     *   the old device, and the engine is left not initialized - call initialize() again to attach to the new device
     *   (the target a new device makes, or the one bound to the area, is then resolved afresh).
     *
     * @param device Device used for drawing, or null to clear.
     * @return `Applied` when the swap landed (or the same device was already set); `Refused` with `Reentrant` when the
     *         calling thread holds the frame interval and the swap cannot wait for itself.
     */
    EngineLifecycleOutcome setDevice(sptr<RenderBackend> device);

    /** @brief Installs the sink that receives diagnostics.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: the route swaps the sink under its lock and destroys the replaced callback after releasing it.
     * - The backend reports what it could not serve (rejected geometry, dropped channel, shader fallback,
     *   target it could not build) and the engine reports what it could not wire - both instead of degrading
     *   silently; this is the host's programmatic channel to them (log / overlay / telemetry).
     * - The sink lives in the engine's ONE route (see Diagnostics.hpp), which the engine hands to the
     *   backend it drives - so installing it covers both, and a sink installed before setDevice() is in
     *   place the moment a device is set.
     * - A SINK THAT THROWS DOES NOT COST A FRAME ITS ANSWER: the report is counted before the callback is invoked,
     *   and the route never propagates the throw - so it is the host's to keep and never a reason for `waitForFrame`
     *   to time out (design 2.12, "a frame is always answered").
     *
     * @param sink Callback invoked for every diagnostic, or empty.
     */
    void setDiagnosticSink(DiagnosticSink sink);

    /** @brief Gets a COPY of the installed diagnostic sink (empty when unset).
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: returns a copy of the route's current sink.
     * - A copy, because the route may be replaced from another thread at any moment (see Diagnostics): a reference
     *   into its storage would be a handle on something a report is writing.
     *
     * @return The sink.
     */
    DiagnosticSink diagnosticSink() const
    {
        return diagnostics_.sink();
    }

    /**
     * @brief Gets how many command lists this engine's frames have COLLECTED (one per distinct view).
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: reads the publication store's memo counters under its lock.
     * - The witness of the per-view memo on the engine's side: a frame whose passes share a camera collects once for it
     *   and answers the rest from the memo (see contentCollectReuseCount), which is what "one camera, two passes" must
     *   cost.
     * - It counts what the SOURCE answered - the content's published snapshot, since a frame's draws are answered from
     *   it - so the number means the same thing wherever the frame runs.
     *
     * @return Total number of lists collected since construction.
     */
    std::uint64_t contentCollectCount() const noexcept;

    /**
     * @brief Gets how many collected lists this engine's frames answered from the per-view memo.
     *
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: reads the publication store's memo counters under its lock.
     *
     * @return Total number of reuses since construction.
     */
    std::uint64_t contentCollectReuseCount() const noexcept;

    /** @brief Gets how many diagnostics the ENGINE and its DEVICE reported through this engine's route.
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: atomic counter read; no lock and no host callback.
     * - ONE NUMBER, because there is one route: what the engine could not wire and what the backend could
     *   not serve are counted in the same place.
     * - THE HOST IS NOT PART OF IT (see DiagnosticOrigin): a report the layer above injected through
     *   reportHostProblem or reportDiagnostic(origin Host) is counted by the route but not here, so "how many problems did the engine find"
     *   stays decidable - a host bug and a wiring bug no longer read as one number.
     * - Counted whether or not a sink is installed, so a host can gate on "did anything unexpected
     *   happen" without listening.
     *
     * @return Total number of diagnostics the engine and its device reported.
     */
    std::size_t diagnosticCount() const noexcept;

    /** @brief Gets how many diagnostics of @p origin were reported through this engine's route.
     *
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: atomic counter read; no lock and no host callback.
     *
     * @param origin Origin to count.
     * @return Number of reported diagnostics with that origin.
     */
    std::size_t diagnosticCount(DiagnosticOrigin origin) const noexcept;

    /** @brief Gets how many diagnostics of @p category the ENGINE and its DEVICE reported.
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: atomic counter read; no lock and no host callback.
     * - The same scope as @ref diagnosticCount(): the per-category answer is about what the engine and its
     *   device ran into, not about what the host itself injected.
     *
     * @param category Category to count.
     * @return Number of reported diagnostics in that category.
     */
    std::size_t diagnosticCount(DiagnosticCategory category) const noexcept;

    /** @brief Gets whether neither the engine nor its device reported anything.
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: atomic counter read; no lock and no host callback.
     * - The gate a phase asserts on: a steady run that is expected to be uneventful asks this instead of
     *   reading the log. It uses the same scope as @ref diagnosticCount(), so the two answers agree.
     *
     * @return true when no diagnostic was reported by the engine or its device.
     */
    bool diagnosticsClean() const noexcept;

    /** @brief Reports one problem THE HOST found: counted, and marked with origin Host.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: counts atomically, then invokes a copied sink on the calling thread with no
     *   lock held; concurrent callers must serialize the sink's own shared state.
     * - THE HOST'S ENTRY, and that is what the origin records: a problem the layer above noticed is real
     *   and belongs on the same route (so the host's sink and the engine's log agree), but it is not an
     *   engine finding - diagnosticCount() leaves it out and diagnosticCount(DiagnosticOrigin::Host) counts
     *   it.
     * - NAMING NO CODE: the caller's sentence is all there is, so this is the migration form the gate
     *   ratchets; a report whose cause is known carries it as a RenderDiagnostic instead.
     * - CALLBACK LIFETIME (`graphics-threading.md` 2.21 / C26): the sink runs borrowed on the caller's thread and
     *   must keep the engine alive; it must not release the engine's last owning handle.
     *
     * @param severity How bad the situation is.
     * @param category What it is about.
     * @param message  Human-readable detail, naming the object it is about.
     */
    void reportHostProblem(vn::graphics::DiagnosticSeverity severity, vn::graphics::DiagnosticCategory category, const String& message);

    /** @brief Reports one problem as a whole diagnostic (see RenderDiagnostic).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: counts atomically, then invokes a copied sink on the calling thread with no
     *   lock held; concurrent callers must serialize the sink's own shared state.
     * - THE FORM THAT CARRIES A CODE: a compile problem names its cause (`engine.compile.*`), its subject (the pass)
     *   and its own severity, so a host can act on it and a test can assert on it rather than on the sentence.
     * - DURING A COMPILE the compile's own checks collect their findings in the pass table and its episode rule
     *   emits the survivors (see `detail::PassTable::reportCompileProblems`); this raw route entry reports the
     *   diagnostic with the origin it carries, so a caller uses it when it owns a coded `RenderDiagnostic`.
     * - CALLBACK LIFETIME (`graphics-threading.md` 2.21 / C26): the sink runs borrowed on the caller's thread and
     *   must keep the engine alive; it must not release the engine's last owning handle.
     *
     * @param diagnostic What to report.
     */
    void reportDiagnostic(const vn::graphics::RenderDiagnostic& diagnostic);


    /** @brief Attaches this engine to the device it borrows: ready to drive frames.
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: waits for the frame in flight from another host thread and attaches under the interval; from the interval holder it
     *   answers `Refused` (`Reentrant`), reports `engine.initialize.refused_from_frame` once per episode, and changes
     *   nothing. A call moved to another host thread is safe only while the content thread is idle (the interval
     *   orders frames, not content edits).
     * - The DEVICE IS NOT INITIALIZED HERE. It belongs to its creator (see RenderDevice::initialize), which brings it
     *   up (and follows a re-announced window) before this call; an engine that brought it up would tear a shared
     *   device down under whoever else is drawing through it.
     * - A device that is not up fails the attach and is reported ONCE per episode: a frame driven through it would
     *   look like a running engine drawing nothing.
     * - What the attach does: asks the device for a target when this engine's area holds none (the device's own
     *   window, or "no presentation" for a display-less device), and marks the engine ready. The size announced
     *   before attach is NOT replayed here: the first frame hands it to the target at its head, the same path every
     *   later size takes (see frame()'s engine half).
     * - AN INTERVAL ENTRY like setDevice (`graphics-threading.md` 2.24 / C28): another host thread waits for the
     *   frame in flight before the attach mutates the surface and readiness; a call from the thread that already
     *   holds the interval (a hook or a diagnostic sink inside a frame) cannot wait for itself, changes NOTHING and
     *   answers `Refused` (`Reentrant`), reporting `engine.initialize.refused_from_frame` once per episode.
     * - CALLBACK LIFETIME (`graphics-threading.md` 2.21 / C26): the device may report through this engine's route
     *   while it is asked for its target; the host's sink runs borrowed and must keep the engine alive.
     *
     * @return `Applied` when the engine is ready to render; `Refused` otherwise, with `NoDevice`, `DeviceNotUp` or
     *         `Reentrant` naming the precondition that blocked the attach.
     */
    EngineLifecycleOutcome initialize();

    /** @brief Detaches from the device: unbinds the area's target and stops driving frames.
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: waits for an answered frame and joins while holding the lease; another thread mid-build is refused
     *   (`engine.shutdown.refused_in_flight`), the interval holder is refused (`refused_from_frame`), and nothing is torn down on
     *   refusal. A call moved to another host thread is safe only while the content thread is idle (the interval
     *   orders frames, not content edits).
     * - THE DEVICE IS NOT SHUT DOWN: it is borrowed (see setDevice), and another engine may still be driving it. Its
     *   creator releases it - a host that also owns the device calls RenderDevice::shutdown() itself.
     * - The area's target is unbound FIRST, because it is one of the device's objects (see
     *   RenderDevice::createSurfaceTarget): nothing is left naming something the device may destroy.
     * - A host that comes back calls initialize() again, asks the device for a target and binds it - the
     *   "device lost, rebuild from the bottom" path.
     * - A TEARDOWN IS AN INTERVAL ENTRY (`graphics-threading.md` 2.20 / C25): it releases the transients and the surface
     *   a frame is using, and it joins the thread an answer runs on, so it takes the same lease `prepare()` takes. A
     *   call from a frame body (a diagnostic sink on the frame thread, a hook) or from another host thread mid-build
     *   tears NOTHING down and says why once (`engine.shutdown.refused_from_frame` / `refused_in_flight`) - a frame
     *   asked for its own teardown cannot wait for itself, and a half-stopped pump is the state that wedged the engine.
     *   A frame ANSWERED on the thread is waited for, as before.
     * - THE DESTRUCTOR DOES NOT GO THROUGH THIS VERB (`graphics-threading.md` 2.21): a destructor cannot be refused
     *   and has no later call to retry with, so it tears the session down directly (`teardown`). A submitted frame
     *   holds no owning handle, but the destructor waits for it to be answered and joins the frame thread first, so
     *   the teardown runs with the interval quiet; releasing the last owning handle from the frame thread itself is
     *   out of contract.
     *
     * @return `Applied` when the engine is detached; `Refused` with `Reentrant` or `Concurrent` when the interval
     *         blocked the teardown (nothing was torn down in that case).
     */
    EngineLifecycleOutcome shutdown();

    /**
     * @brief States which publication of @p scene this engine draws from now on.
     *
     * @details
     * - THREAD [HOST SERIALIZED]: states what the NEXT frame takes on the host/content thread; not concurrent with setDevice/initialize/shutdown, and a
     *   frame already built keeps the publication it took.
     * - THE EXPLICIT HALF OF PUBLISHING. `Scene::publish()` produces the value; this says which value THIS engine's
     *   frames draw. Together they are the whole handoff: a host publishes once, hands the answer over, and a frame
     *   then draws exactly that picture - not whatever the content happened to say when the frame ran.
     * - IT IS PER ENGINE AND PER SCENE. Two engines drawing one scene each hold their own publication, so an editor
     *   view and an offscreen bake can be one publication apart without either telling the other what to draw.
     * - An EMPTY handle binds an EMPTY PICTURE: every view then answers an empty list, which is the same answer as a
     *   scene whose content draws nothing. It does NOT withdraw the override - unbindSnapshot() does.
     * - IT IS AN OVERRIDE, NOT A REQUIRED STEP: a frame takes the scene's latest publication by default
     *   (`Scene::publishedSnapshot`), so a host that publishes and stops there always draws its own content. Bind when
     *   you want an OLDER or a DIFFERENT picture - an offscreen bake drawing the state an editor has moved past, two
     *   engines drawing one scene one publication apart.
     * - A BIND SURVIVES later publications: every frame built until the next bind or unbindSnapshot() draws the
     *   publishing value you named.
     *
     * @note
     * - A frame pins the publication it took when it was BUILT, so a bind (or a publish, or a withdrawal) landing
     *   while a frame is being answered never changes that frame's picture (see detail::PublicationStore).
     *
     * @param scene    The scene whose publication is being handed over.
     * @param snapshot The publication to draw (see ScenePublishResult::snapshot), or an empty handle to draw nothing.
     */
    void bindSnapshot(Scene& scene, const SceneSnapshotRef& snapshot);

    /**
     * @brief Withdraws @p scene's override: this engine draws the scene's latest publication again.
     *
     * @details
     * - THREAD [HOST SERIALIZED]: states what the NEXT frame takes on the host/content thread; not concurrent with setDevice/initialize/shutdown, and a
     *   frame already built keeps the publication it took.
     * - THE OTHER HALF OF bindSnapshot. Bind states "draw this one instead" and holds until something replaces it, so
     *   without a withdrawal an override would be a one-way door: a host that bound an older publication for an
     *   offscreen bake could never hand the engine back to that scene's live content without destroying the scene.
     * - IT ANSWERS NOTHING AND IS IDEMPOTENT: a scene that was never bound is already in the state this call states,
     *   and the state afterwards is what the caller acts on.
     * - AN OVERRIDE ALSO ENDS WITH ITS SCENE. The binding is keyed by the scene's identity, not its address, so a
     *   scene destroyed while bound takes its override with it - and a scene created later never inherits the old
     *   picture, even at the same address.
     * - Between frames, like bindSnapshot: it states what the NEXT frame takes, and a frame already built keeps the
     *   publication it took.
     *
     * @param scene The scene whose override is withdrawn.
     */
    void unbindSnapshot(Scene& scene);

    /**
     * @brief Prepares the frame the next frame() would build, without running it: a warm-up a host can budget.
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: claims the build lease and waits for an answer in flight; another host thread is refused Concurrent and the interval
     *   holder Reentrant. A prepare takes no frame number and re-checks readiness under the interval.
     * - WHAT IT IS. The frame is COMPILED exactly as frame() compiles it (the declarations are read as they stand,
     *   the same pass value comes out) and its draws are collected the same way, and then the compiled value is
     *   handed to the backend's `prepareFrame` - one wire, two verbs: what `prepare` builds is keyed by the same
     *   identities the next frame uses, so that frame finds them and builds nothing (`R23`).
     * - WHAT IT IS NOT. It is not a frame: nothing is acquired, recorded into a surface or presented, no counters of
     *   handled frames move, and `presentRecord()` / `presentedCamera()` keep describing the last frame that really
     *   ran. It is also not the "pre-frame warm-up" that used to live in initialize(): that one EXECUTED passes; this
     *   one is a query that may build what a frame would need.
     * - WHY A HOST CALLS IT. Compiling the first pipelines and uploading the first streams is where the first
     *   frames' cost is; a host that has just loaded content can pay it here, once, and see from the report what it
     *   cost. A caller that ignores it loses nothing: the next frame() does the same work inline, as before.
     * - IT DOES NOT CHANGE WHAT THE NEXT FRAME DRAWS. The declarations are re-read when that frame runs, so content,
     *   cameras and sizes that moved in between reach it as usual; what was prepared is a key, not a frozen picture.
     *
     * @warning
     * - Never while a frame is being answered: like every entry of this class it compiles the declarations, and
     *   it waits for a frame in flight on the engine thread first (between frames). A call from the thread that holds
     *   the interval is refused with EngineNotReadyReason::Reentrant, and one from another host thread with
     *   EngineNotReadyReason::Concurrent - the same two answers `frame()` gives, from the same claim.
     * - A prepared identity only helps while it stays the same one: an edit between the call and the frame is a new
     *   identity, and that frame compiles it (correct, and the price of the edit).
     * - CALLBACK LIFETIME (`graphics-threading.md` 2.21): the compile may invoke the diagnostic sink borrowed (its
     *   collected problems are emitted after the table lock); the sink must keep the engine alive and must not release
     *   its last owning handle.
     *
     * @return What the request did, with what it built (see PrepareReport); `outcome` is `NotReady` with `reason`
     *         (`NoDevice` / `NotInitialized` / `Reentrant` / `Concurrent`) when this engine cannot prepare anything
     *         right now.
     */
    PrepareReport prepare();

    /** @brief Renders one frame (compile, then announce the compiled value, end, swap).
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: claims the interval and waits for the previous answer; another host thread is refused Concurrent and the interval holder
     *   Reentrant. A NotReady result takes no frame number and advances no clock.
     * - Nothing is drawn when no pass is registered. The frame is COMPILED first (compileFrame): the
     *   declarations are read as they stand - which pass runs when, what its declared inputs resolve to,
     *   what is wrong with the set - and that same pass produces the frame's VALUE (FrameDescription).
     * - What the frame RUNS is that value: a disabled pass (its chain's PassChain::setPassEnabled) has no entry and
     *   does not run, and no pass is described or executed a second time. A pass whose work must run states it in
     *   its declaration (PassDesc) or through a FrameUpdate; the engine is the one path that compiles and runs it.
     *
     * - The frame is what the declarations ARE: there is no clock and no per-frame context to pass in. Content that
     *   animates measures its own time (an overlay's own wall clock, or a host that calls FrameUpdate::onFrame()
     *   before frame()), which is what the one `dt` a host had to hand over used to be - a number nothing in the
     *   frame read.
     * - ONE THREAD AT A TIME DRIVES THE FRAMES, AND A SECOND ONE IS REFUSED (`G4`): this verb and prepare() build the
     *   content half where they are called, so the calling thread is the content thread for that frame; a host may
     *   drive the next turn from another thread once the interval is free, provided every content access is
     *   serialized with it, but two calls never overlap. Both entries that cannot be resolved by waiting arrive as
     *   VALUES instead of a race: a call from the thread that already holds the interval (a hook or a diagnostic
     *   sink driving the same engine, see setFrameThreading) is EngineNotReadyReason::Reentrant, and one from
     *   ANOTHER host thread is EngineNotReadyReason::Concurrent. Nothing is queued - a second frame is not this
     *   design's pipeline (`graphics-threading.md` 2.17).
     * - LIFETIME (`graphics-threading.md` 2.21 / C26): the caller keeps this engine alive for the frame. In
     *   EngineThread mode a submitted frame's engine half runs on this engine's own thread; the host may release its
     *   last owning handle on any OTHER thread, and the destructor waits for the frame to be answered and joins the
     *   thread. A hook or a sink running on the frame thread must not release the engine's last handle.
     * - READINESS IS RE-CHECKED UNDER THE CLAIMED INTERVAL (`graphics-threading.md` 2.24 / C28): a call that finds the
     *   engine `NotReady`, including one that lost readiness while claiming the interval, consumes NO frame number and
     *   advances no frame clock.
     * - FRAME UPDATES RUN AT THE START OF THE CONTENT HALF (`addFrameUpdate`): after the interval is claimed and the
     *   previous answer is complete, on the caller's thread, before the frame number and clock advance and before the
     *   content half compiles; a callback that edits content publishes it for this frame. `prepare()` does not run them.
     *
     * @return What the call did (see FrameCallOutcome): `status.ran()` when this engine has no frame thread and the frame
     *         was answered before returning, `status.submitted()` when it was handed to one; `NotReady` with
     *         `reason` (`NoDevice` / `NotInitialized` / `Reentrant` / `Concurrent`) when nothing was compiled or handed
     *         over.
     */
    FrameCallOutcome frame();

    /**
     * @brief Registers a callback that runs on the content thread at the start of every frame.
     *
     * @details
     * - THE FRAME-START UPDATE POINT: a host adds an object here when content must be refreshed before each frame is
     *   compiled. `onFrame` runs inside `frame()` on the content thread after the frame interval is claimed and the
     *   previous frame is answered, and before the frame's content half reads declarations or publications; edits and
     *   the matching `Scene::publish` / `SceneView::publishContent` therefore belong to THIS frame.
     * - WORK FROM OTHER THREADS IS DELEGATED HERE: worker threads do not mutate scene, buffer or texture content
     *   directly. They hand requests to the content thread - the caller of `frame()` / `prepare()`, the GUI thread
     *   in the usual host - which drains them here (the previous frame's engine half is already finished, so no
     *   in-flight reader touches live bytes while the callback edits).
     * - PUBLICATION IS THE CALLBACK'S: content edits become this frame's picture only when published before
     *   `onFrame` returns (see `Scene::publish` / `SceneView::publishContent`). `prepare()` does not run frame updates.
     * - ORDER AND LIFETIME: callbacks run in registration order, and one frame runs the list as it stood at its
     *   start - a callback may add or remove for the next frame. null is ignored; adding the same pointer twice is one
     *   registration. The pointer is BORROWED and content-thread state: keep the object alive until removed (or until
     *   the engine is done) and do not destroy the engine or release its last owning handle from the callback.
     * - THREAD [CONTENT THREAD]: registration, removal and invocation belong to the content thread.
     *
     * @param update The callback to run, or null to ignore.
     */
    void addFrameUpdate(rptr<FrameUpdate> update);

    /**
     * @brief Removes a callback registered with @ref addFrameUpdate.
     *
     * @details
     * - Removing one that is not registered is a no-op. A callback removed while a frame is already running its
     *   update list still finishes that frame (the frame walks the snapshot taken when it started) and is absent from
     *   the next one.
     * - THREAD [CONTENT THREAD]: mutates the content thread's callback list.
     *
     * @param update The callback to remove.
     */
    void removeFrameUpdate(rptr<FrameUpdate> update);

    /** @brief Chooses where the engine half of each frame runs (see FrameThreading).
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: waits for an answer in flight when switching inline; refuses another host thread mid-build (RefusedInFlight) and the
     *   interval holder (RefusedFromFrame), leaving the mode unchanged.
     * - A LIFETIME DECISION, made once: switching to EngineThread starts this engine's frame thread, switching back to
     *   Inline stops and joins it. The switch takes the frame interval first, and joining still waits for an answer
     *   that is already in flight, so a host may switch between frames (not from inside a FrameUpdate::onFrame() call).
     * - A CALL MADE FROM THE ENGINE'S OWN FRAME THREAD CHANGES NOTHING, because the mode that thread is running under
     *   cannot be ended from inside it (`FrameRunner::stop` answers the same) - and it SAYS SO TWICE: the refusal is
     *   reported once per episode (`engine.threading.refused_from_frame`) and answered as
     *   FrameThreadingOutcome::Status::RefusedFromFrame, so a host that asked for a thread is not left believing its
     *   frames moved.
     * - A CALL FROM ANOTHER HOST THREAD WHILE A FRAME IS BEING BUILT IS REFUSED TOO (`engine.threading.refused_in_flight`,
     *   once per episode, the mode unchanged): a switch ends by joining the frame thread, so it is an entry that
     *   belongs between frames - the same interval `frame()` and `prepare()` claim, with the same two refusals
     *   (`graphics-threading.md` 2.17). Waiting for the frame instead would make a host verb turn into a stall of
     *   unknown length on whichever thread happened to ask.
     * - The thread is told nothing about the content: `frame()` still builds the content half on the caller's thread,
     *   and only the publications, the surface's window half and the device are touched on the other side.
     *
     * @param mode Where to run the engine half.
     * @return Which of the three answers this call got (see FrameThreadingOutcome): the mode is the one asked for, or
     *         a frame refused the switch and @ref status names the reason (`G4`).
     */
    FrameThreadingOutcome setFrameThreading(FrameThreading mode);

    /**
     * @brief Gets where the engine half of a frame runs (Inline until setFrameThreading says otherwise).
     *
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: reads the pump's atomic mode fact.
     *
     * @return Where the engine half of a frame runs (Inline until setFrameThreading says otherwise).
     */
    FrameThreading frameThreading() const noexcept;

    /** @brief Gets the id of the last frame this engine built (0 before the first one).
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: reads the last handed-out frame id atomically.
     * - The number a host hands to waitForFrame: it is the same number the frame carried, so "wait for the frame I just
     *   asked for" is `waitForFrame(frameNumber())`.
      *
      * @return The id of the last frame this engine built (0 before the first one).
     */
    std::uint64_t frameNumber() const noexcept;

    /** @brief Waits until frame @p number has been answered (executed and presented, or refused by the device).
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: waits on the pump's answer condition; returns false at once from the thread building/answering that frame or for an id
     *   never handed out.
     * - THE BOUNDED EXPLICIT WAIT OF THIS CLASS (design 2.12): `frame()` never waits for the device, so a host that
     *   needs "this frame is on screen" - a screenshot, a benchmark, shutdown - says so here. A lifecycle change that
     *   needs the interval quiet (an attach) has its own unbounded wait (waitBetweenFrames), and a pass-table change
     *   its own (PlanWait::Wait).
     * - Inline it is a no-op that answers true for every frame already built, because those were answered inside
     *   `frame()`.
     * - It does not start a frame, and it does not spin: it waits on the pump's answer condition, which is published
     *   when that frame is answered - whether its answer comes from this thread (inline) or the engine thread. A
     *   number the pump has already handed out can therefore be waited for while its content half is still building,
     *   not only after it was handed to an engine thread.
     * - A CALL FROM THE THREAD THAT IS BUILDING OR ANSWERING THAT FRAME ANSWERS FALSE AT ONCE: the content thread
     *   holding this pump's build (a hook or a sink), and the engine thread answering it, are the same frame the
     *   caller is inside, so waiting would be the thread waiting for itself. A number this pump never handed out also
     *   answers false at once, rather than burning the timeout.
     *
     * @param number  The frame id to wait for (see frameNumber).
     * @param timeout How long to wait.
     * @return true when that frame has been answered, false on timeout (or when it was never built, or from the
     *         thread that is building/answering it).
     */
    bool waitForFrame(std::uint64_t number, std::chrono::milliseconds timeout = std::chrono::milliseconds(5000));

    /** @brief Waits until the last frame this engine built has been answered (see waitForFrame).
     *
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: the no-number form: waits for the last frame built to be answered, with the same self-wait and unknown-id answers.
     *
     * @param timeout How long to wait.
     * @return true when it has been answered, false on timeout.
     */
    bool waitForFrame(std::chrono::milliseconds timeout = std::chrono::milliseconds(5000));

    /**
     * @brief Waits until no frame is being built or answered: the state between two frames.
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: waits for the interval to go quiet; returns immediately when the caller already holds the interval (a hook or a sink
     *   inside a frame).
     * - THE WAIT FOR A LIFECYCLE CHANGE THAT MUST NOT LAND IN A FRAME - an attach that moves the device's surface, a
     *   session's first picture. It takes NO timeout and answers no value: a frame that outlasts any bound is still
     *   a frame the change must not land in (`graphics-threading.md` 2.12), so a bound here would only turn "wait
     *   for the frame in flight" into "proceed under it".
     * - IT IS NOT waitForFrame: that one names a frame id and answers whether it was answered within a bound (a
     *   screenshot, a benchmark, shutdown). This one names no frame - it is the interval `detail::FramePump::recording`
     *   reads: a build (inline, on any thread) and an answer in flight.
     * - IT DOES NOT HOLD THE INTERVAL: the caller is the thread that drives the engine, and its next frame - or its
     *   pass-table change, whose own waiting gate is `PlanWait::Wait` - is its own to ask.
     * - CALLED FROM INSIDE THIS ENGINE'S OWN FRAME INTERVAL (a hook, or a diagnostic sink on the frame thread) it
     *   returns at once: the caller is the frame it would wait for.
     */
    void waitBetweenFrames();

    /** @brief What became of the picture of the last frame this engine ANSWERED (see PresentOutcome).
     *
     * @details
     * - ONE VALUE, TWO FACTS: which frame (its id, so a host can tell whether the frame it is waiting for has been
     *   answered yet) and what became of its picture. It is written by whichever half answers frames - the caller's
     *   inline, the engine thread otherwise - and may be read from any thread at any time.
     * - #PresentOutcome::Lost is the one answer a host must ACT on: the surface was there and the picture did not reach
     *   it for a reason a rebuild cannot fix (the window was destroyed under a frame, the platform refused the
     *   present), so the move is to re-attach - which must happen BETWEEN frames (the device verbs are the host's, and
     *   they need it quiet). The engine still forgets the applied size on a Lost answer, so a presenter that cannot
     *   tell Lost from Outdated gets its one next-frame re-announcement attempt; a surface that is really gone keeps
     *   answering Lost and the host re-attach remains the move.
     * - #PresentOutcome::Outdated is the one answer that needs NO host move and must not be read as a loss: the chain
     *   stopped matching the surface (a resize landed between a frame's acquire and its present), so the engine forgot
     *   the size it announced and the next frame presents the same content into the rebuilt chain. A host that re-acted
     *   to this would re-attach for a surface that is perfectly healthy - which is why it is a separate value and not
     *   folded into #Lost.
     * - #PresentOutcome::Failed is answered when the frame's engine half threw: it also means "the picture did not reach
     *   the surface", but the move is NOT a re-attach - read the `engine.frame.failed` diagnostic and fix what threw.
     *   The frame is answered either way, so `waitForFrame` never waits for a frame that will never finish.
     * - The frame's id never goes backwards and never skips: `frame` is the id of the frame that produced this answer.
     *
     * @return The last answered frame's id and picture outcome; frame 0 means no frame has been answered yet.
     */
    struct PresentRecord {
        std::uint64_t  frame{ 0 };                         ///< The frame this answer belongs to (0: none yet).
        PresentOutcome outcome{ PresentOutcome::Skipped }; ///< What became of its picture.
    };

    /**
     * @brief Gets what became of the last answered frame's picture (see PresentRecord).
     *
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: reads one packed atomic word (frame id and outcome).
     *
     * @return What became of the last answered frame's picture (see PresentRecord).
     */
    PresentRecord presentRecord() const noexcept;

    /** @brief Gets what the last ANSWERED frame was: its picture, the world it saw, and what it cost (see FrameResult).
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: copies the last answered frame result under its answer lock.
     * - ONE ANSWER FOR ONE FRAME. Every field describes the frame that produced it, and the whole value is written once,
     *   when that frame is answered - so a host reading while the next frame is being recorded never sees this frame's
     *   id beside the last frame's picture.
     * - THE VALUE A QUERY AIMS WITH: `query.snapshot` is the publication the picture was drawn from and `query.view`
     *   the view it was taken with (camera value, device-pixel area, layer mask), both taken when the frame was
     *   built. A pick, an anchor or a fit that asks about "what the user sees" reads them here instead of the live
     *   scene and camera (`I7`, design N17).
     * - `frame` stays 0 until something is answered (`answered()`), and `present` is the same answer `presentRecord()`
     *   carries - the one field a host must ACT on (`Lost` -> re-attach, between frames; `Failed` -> the engine half
     *   threw, see `engine.frame.failed` in the diagnostics: the picture will not come back by re-attaching).
     *
     * @note
     * - `presentedCamera()` is the camera half of `query.view`, kept as its own entry for callers that only aim.
     *
     * @return The last answered frame's result; an empty value (frame 0) before the first answer.
     */
    FrameResult frameResult() const;

    /** @brief Gets the camera the last ANSWERED frame's picture was taken with, when something presents this area.
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: reads the last answered frame result; nullopt before an answer or when no presenting camera was captured.
     * - The value a pointer query should aim with (design graphics-threading.md N17): the camera moves on the content's
     *   side and takes effect at once, while the picture on screen is the frame answered last - one frame behind when
     *   the engine half runs elsewhere. Aiming with the LIVE camera asks about a pose nobody has seen yet, which shows
     *   up as a pivot or a selection that is off by exactly that frame's camera delta.
     * - It is the presenting pass' camera, taken when the frame was BUILT (the same conversion the frame's draws carry),
     *   and published when the frame is answered - beside presentRecord(), and read from any thread.
     * - Absent when nothing presents this engine's area (an offline bake, a device that presents nothing): a query then
     *   keeps using the live camera, which is the right answer when there is no picture to disagree with.
     * - It is the camera half of `query.view` in RenderEngine::frameResult, kept as its own entry for callers that
     *   only aim.
     *
     * @return The snapshot, or nullopt (see above).
     */
    std::optional<CameraSnapshot> presentedCamera() const;

    /** @brief Gets the width the frame is laid out on, as the host announced it (see RenderArea::resize).
     *
     * @details
     * - THREAD [CONTENT THREAD]: reads the area's announcement on the content thread; not an any-thread snapshot.
     * - The surface's shape is the one number a builder or a host needs from the engine while it is assembling
     *   passes (BuiltinPipeline::build lays its targets out on it). It is not a per-frame value: it changes when the
     *   surface is resized, and everything that reads it reads the same fact.
     * - CONTENT THREAD, AND THAT IS THE CONTRACT: the number is the host's announcement (`RenderArea::resize`)
     *   recorded with the surface, so it is asked between frames where content is edited. The engine half never reads
     *   it live - a frame carries its own size to the swap chain (`SurfaceLedger::applyFrameSize`) - which is what
     *   keeps "what this frame was laid out on" and "what the surface is now" from being confused.
     *
     * @return Width in the units the host announced (logical pixels for the Qt host; 0 until the first resize).
     */
    int areaWidth() const noexcept;

    /** @brief Gets the height the frame is laid out on (see areaWidth).
     *
     * @details
     * - THREAD [CONTENT THREAD]: reads the area's announcement on the content thread; not an any-thread snapshot.
     * - The other axis of `areaWidth()`: same owner, same announcement, same content thread.
     *
     * @return Height in the units the host announced (0 until the first resize).
     */
    int areaHeight() const noexcept;

    /** @brief Gets the context of the frame the engine is about to build (see FrameContext).
     *
     * @details
     * - THREAD [CONTENT THREAD]: reads the content-side frame clock and area announcement on the content thread.
     * - THE ONE VALUE THE PER-FRAME WORK SHARES: the host composes nothing, it asks once and hands the answer to
     *   `SceneView::update` / `PassChain::update`, which pass the same value to every object of that frame
     *   (`FrameUpdate::onFrame`).
     * - A PURE READ OF THE ENGINE'S CURRENT FACTS, TAKEN ONCE PER FRAME: the frame id is `frameNumber() + 1` (the
     *   frame a `frame()` call would build next), and the size and ratio are the ones the surface states right now -
     *   so two calls separated by a `frame()` or a resize CAN answer differently. What a host relies on is the other
     *   half: it asks once at the head of its per-frame update and hands that ONE value to `SceneView::update` /
     *   `PassChain::update`, which is what makes every object of one frame see the same context. Only
     *   `elapsed_seconds` moves with the frame clock, once per `frame()`.
     * - THE TIME IS ONE FRAME BEHIND: it is the interval between the two most recent frames, measured at the head of
     *   `frame()` - the value a consumer of "how fast is the loop running" wants, and the price of keeping this call
     *   free of side effects. It is wall-clock; a host that needs a fixed step keeps its own clock.
     *
     * - CONTENT-THREAD READ: the frame clock and the area's announcement are content-side state; this is not an
     *   any-thread snapshot (the per-frame `FrameContext` handed to a frame update is).
     *
     * @return The frame's context; `frame_number` is the next frame id (`frameNumber() + 1`, 1 before any frame
     *         ran), and the area fields are empty when no host announced a surface yet.
     */
    FrameContext frameContext() const noexcept;

    /** @brief Gets what the device can do, as one value (see RenderDevice::capabilities).
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: copies the device handle under the composition lock, then asks the device; the local copy keeps it alive for the call.
     * - The answer is the DEVICE's own, `presentation` included: "can this session show frames somewhere"
     *   is a device property, so a host reads ONE value from ONE object. The engine itself asks the same
     *   value where a capability decides how a frame is driven (see frame()).
     *
     * @return The device's capabilities, whole; everything false when no device is set (nothing can be
     *         claimed).
     */
    Capabilities capabilities() const noexcept;

    /** @brief Gets the device's own report about its frames (see RenderFrameExecutor::frameReport).
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: holds the composition lock across the backend's published-books read, so a concurrent setDevice cannot return the driver
     *   before the read.
     * - The frame half of the device is the only place that knows how a frame went; one question, one
     *   answer - the frame that just ended, what is retained, and where the frame clock is, with the parts
     *   this device does not keep left disengaged rather than reading as zeros.
     *
     * @return The report; all parts disengaged when no backend is set (nothing is measured).
     */
    FrameReport frameReport() const noexcept;

    /** @brief Gets the order a registered pass runs at in this engine's frame.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock and returns a value.
     * - The order lives in the ENGINE (a plan states it), not on the pass, so this is the one way to
     *   ask where it sits - and an answer doubles as the liveness query: a removed pass answers nothing, so
     *   an answer IS the pass being in the frame.
     * - The caller this exists for is a HOST (and tests): the area a pass presents is a declaration
     *   (RenderArea::present), and this is how a host finds out whether that pass is still in the frame
     *   (see RenderArea::presentingPass).
     *
     * @param pass Pass to look up (an empty handle answers nothing).
     * @return The pass' order, or nullopt when no such pass is registered.
     */
    std::optional<int> passOrder(const sptr<RenderPass>& pass) const;

    /** @brief Gets what a frame of this engine consists of: the passes it runs, in order.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock and copies the last answered costs; returned rows name borrowed pass nodes.
     * - The table is COMPILED from the registered passes (see compileFrame); every frame compiles its own,
     *   so the answer is the last frame's table - what the ENGINE announced for it - or, before any
     *   frame, the table the current declarations would compile to. Both are the same compile, so a report
     *   cannot disagree with what the engine hands over.
     * - The order here is the DECLARATION order (order, then registration); the engine's scheduler turns it
     *   into execution order for the frame it hands a backend (see frameDescription), so the two differ
     *   exactly where a dependency overrides the announced priority. A report that claims "what actually
     *   ran" reads the executor's own table.
     * - What it is for: a test asserting the SHAPE of a frame instead of counting passes or comparing
     *   pointers, a dev switch printing one table, and a host checking what a pipeline actually registered.
     * - THE NUMBERS IT CARRIES ARE THE LAST ANSWERED FRAME'S (see `PassRow::record_micros`): the rows are the
     *   declarations as they stand, the costs are joined to them by pass identity, so a host that reads it right after
     *   `waitForFrame` sees that frame whole, one that reads it while a frame is in flight still sees the frame before,
     *   and a pass registered since then answers 0 instead of somebody else's number.
     *
     * @return The table, in announcement order; empty when nothing is registered.
     */
    FrameTable frameTable() const;

    /** @brief Applies @p plan to this engine's pass table, diffing it by pass name.
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: decides and applies under the phase gate; PlanWait::Refuse answers Busy while a frame records, PlanWait::Wait waits for
     *   the answer (the interval holder is still refused Busy); an invalid or refused plan changes nothing.
     * - WHAT CHANGES: a name the engine does not have is added, a name it has is updated IN PLACE (the pass
     *   node survives, so the backend state keyed by it - pipeline variant, retained set, timing - does not
     *   have to be rebuilt), and a name the plan no longer states is removed (its backend state and owned
     *   target released). No separate add/remove call is involved, which is the
     *   point: the plan is one value, and applying it is one call.
     * - WHAT "IN PLACE" DOES NOT COVER: a pass whose KIND changed (Scene -> Fullscreen) cannot become the other
     *   object, so that name is removed and re-added under the same scope and name. Every other field a
     *   PassDesc states is adopted as the pass' new declaration.
     * - THE PLAN'S VOCABULARY IS `DrawKind` (Scene / Fullscreen), and the node built from a declaration is the built-in
     *   of its kind: a custom pass CLASS (a subclass overriding `describe()`) is not registrable - what is custom
     *   about a picture is stated as data (a program override, a viewport, a depth band, a declared input). There is
     *   no custom-kind registry (`G8`).
     * - THE WHOLE PLAN IS CHECKED FIRST (see validatePlan) and a plan with ANY problem is applied ENTIRELY
     *   or not at all: a half-applied table would be a state nobody declared.
     * - A PASS THE PLAN DOES NOT NAME IS REMOVED by the whole-session form; the scoped overload leaves the rows the
     *   plan does not name alone unless its `PlanScope` says otherwise. A pass whose name is empty cannot be stated
     *   at all, which is why every plan pass must be named.
     *
     * @warning
     * - THE PASS TABLE IS EDITED BETWEEN FRAMES: a call that lands while this engine is BUILDING a frame (its
     *   content half: hooks, publication, compile) or ANSWERING one (its engine half on the frame thread) is REFUSED
     *   with `PlanResult::refusal == PlanRefusal::Busy` (no partial change). Inline and threaded are the same rule;
     *   the interval is `detail::FramePump::recording`, not "is the frame thread busy". A caller whose change must
     *   land asks the waiting form instead (the overload taking PlanWait::Wait): it waits for the frame in flight to
     *   be answered and then applies, and is refused only from inside that frame.
     *
     * @param plan The plan to apply (see Plan).
     * @return What the call did (see PlanResult): applied, invalid (with every problem), or refused with a reason.
     */
    [[nodiscard]] PlanResult applyPlan(const Plan& plan);

    /** @brief Applies @p plan, doing what @p wait states when a frame is being built or answered (see applyPlan).
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: decides and applies under the phase gate; PlanWait::Refuse answers Busy while a frame records, PlanWait::Wait waits for
     *   the answer (the interval holder is still refused Busy); an invalid or refused plan changes nothing.
     * - THE WAITING FORM OF THE WHOLE-SESSION APPLY: with #PlanWait::Wait the call waits for the frame in flight to
     *   be answered and applies the plan between frames (refused only from inside that frame, which cannot wait for
     *   itself); with #PlanWait::Refuse it is exactly `applyPlan(plan)`.
     *
     * @param plan The plan to apply (see Plan).
     * @param wait What the call does when a frame is being built or answered (see PlanWait).
     * @return What the call did (see PlanResult).
     */
    [[nodiscard]] PlanResult applyPlan(const Plan& plan, PlanWait wait);

    /**
     * @brief Applies @p plan as @p scope's rows: an upsert that leaves every other contributor's rows alone.
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: decides and applies under the phase gate; PlanWait::Refuse answers Busy while a frame records, PlanWait::Wait waits for
     *   the answer (the interval holder is still refused Busy); an invalid or refused plan changes nothing.
     * - WHAT A SCOPED PLAN IS FOR. One engine is drawn by several contributors (a view's chain, a demo's own passes,
     *   a host's overlay), and each states its own rows under a `PassScope`. A scoped apply resolves the plan against
     *   the rows @p scope already owns: a name it already owns is updated IN PLACE (the node, and every backend state
     *   keyed by it, survives), a name it does not own is ADDED, and every row owned by someone else is left as it is.
     * - WHAT IT DOES WITH THE ROWS IT NO LONGER NAMES is @p mode's answer (`PlanScope`): #PlanScope::Merge leaves
     *   them (a scoped plan states what this contributor draws, not what the session is), #PlanScope::Replace removes
     *   them, so this scope's rows become exactly the plan's rows - which is what a rebuild needs (a recipe that drops
     *   an overlay must leave no pass drawing it, backlog `T95`). Whole-scope teardown is
     *   RenderEngine::removePassesOwnedBy (a destructor's take-back).
     * - A NAME IS SCOPED BY ITS OWNER: a plan is refused with `DuplicatePassName` when it names one pass twice, while
     *   another contributor's row of the same name is a different identity `(scope, name)` - two views on one engine
     *   may each state their own "main". `pass(name)` answers the first matching row; `passFor(name, scope)` names
     *   one contributor's row unambiguously.
     * - THE WHOLE RESULTING TABLE IS VALIDATED: a scoped plan is checked against itself (`validatePlan`) AND against
     *   the rows that survive beside it for session-wide identities - a transient target is shared by name across
     *   every scope, so a scoped declaration with another shape or extent than a surviving row is refused with
     *   `TransientConflict` before anything is removed or replaced.
     *
     * @warning
     * - A plan is a pass-table change: refused with `PlanRefusal::Busy` while this engine is building or answering a
     *   frame (see applyPlan).
     *
     * @param plan  The rows this contributor states (name = identity, as in the whole-session form).
     * @param scope The contributor scope the rows belong to (an invalid scope is refused as a precondition).
     * @param mode  What to do with this scope's rows the plan does not name (see PlanScope).
     * @return What the call did (see PlanResult): applied, invalid (with every problem), or refused with a reason.
     */
    [[nodiscard]] PlanResult applyPlan(const Plan& plan, PassScope scope, PlanScope mode);

    /** @brief Applies @p plan as @p scope's rows, doing what @p wait states when a frame is being built or answered.
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: decides and applies under the phase gate; PlanWait::Refuse answers Busy while a frame records, PlanWait::Wait waits for
     *   the answer (the interval holder is still refused Busy); an invalid or refused plan changes nothing.
     * - THE WAITING FORM OF THE SCOPED APPLY: with #PlanWait::Wait the call waits for the frame in flight to be
     *   answered and applies the plan between frames (refused only from inside that frame, which cannot wait for
     *   itself); with #PlanWait::Refuse it is exactly `applyPlan(plan, scope, mode)`.
     *
     * @param plan  The rows this contributor states (see Plan).
     * @param scope The contributor scope the rows belong to (see applyPlan).
     * @param mode  What to do with this scope's rows the plan does not name (see PlanScope).
     * @param wait  What the call does when a frame is being built or answered (see PlanWait).
     * @return What the call did (see PlanResult).
     */
    [[nodiscard]] PlanResult applyPlan(const Plan& plan, PassScope scope, PlanScope mode, PlanWait wait);

    /**
     * @brief Finds the registered pass whose name is @p name.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock and returns a borrowed node handle; the node's own accessors remain CONTENT THREAD state.
     * - THE LOOKUP A PLAN IS APPLIED WITH: a plan identifies a pass by its name, so this is how a host finds the node
     *   it stated (the handle the old addPass family used to return).
     *
     * @param name Pass name (a plan's identity).
     * @return The registered node, or an empty handle when no entry carries that name.
     */
    sptr<RenderPass> pass(const String& name) const;

    /**
     * @brief Finds the pass @p scope stated under @p name.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock and returns a borrowed node handle; the node's own accessors remain CONTENT THREAD state.
     * - THE UNAMBIGUOUS LOOKUP. `pass(name)` answers the first row with that name; a plan's identity is
     *   `(scope, name)` on the scoped form (see applyPlan), so a contributor that reads its own rows back has to say
     *   whose they are - two views of one engine may each have a "main". An invalid scope answers null.
     *
     * @param name  Pass name.
     * @param scope The scope that stated it.
     * @return The node, or an empty handle.
     */
    sptr<RenderPass> passFor(const String& name, PassScope scope) const;

    /** @brief Answers the Plan this engine runs, as a value (the inverse of applyPlan).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock and returns a value copy.
     * - Built from the registered passes, each one stating its EFFECTIVE order, so `applyPlan(engine.plan())`
     *   is a no-op: the plan read back reproduces the pass table.
     * - THE ONE PRECONDITION IS A NAME. A plan identifies each pass by its name (`Plan`), and an empty name cannot be
     *   expressed - `validatePlan` refuses it, because a plan that cannot be diffed would be applied as "remove
     *   everything, add everything". A pass with no name cannot be expressed at all: name every pass.
     * - What is NOT here: the measured facts (the last frame's record time) and the scope bookkeeping - those
     *   belong to the compile and to whoever registered the pass, not to the declared plan (see FrameTable, which is
     *   the COMPILED frame and a different value).
     *
     * @return The plan, in engine order; empty when nothing is registered.
     */
    Plan plan() const;

    /**
     * @brief Answers the rows one contributor stated, as a value (the scoped inverse of applyPlan(plan, scope, mode)).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock and returns a value copy.
     * - A scoped plan speaks only for its own entries, so reading them back is `planFor(scope)` - `plan()` is the
     *   whole table and cannot say which entry belongs to whom.
     *
     * @param scope The scope whose rows are answered (an invalid scope answers an empty plan).
     * @return The rows that scope stated, in engine order.
     */
    Plan planFor(PassScope scope) const;

    /** @brief Gets the frame the last compile produced, as a value (see FrameDescription).
     *
     * @details
     * - THREAD [HOST SERIALIZED]: borrowed reference to the frame value the current build/answer fills; wait for the answer before reading it from another
     *   thread.
     * - THE FRAME THE ENGINE IS ABOUT TO RUN, in the form a backend consumes: every enabled pass in
     *   EXECUTION order (the engine's own stable topological sort) with its identity, order, resolved inputs
     *   and what it issues - assembled by the compile, before anything is dispatched. Read it to see exactly
     *   what a frame is made of; a backend is handed the same value once this path drives the frame
     *   (RenderFrameExecutor::executeFrame).
     * - The value is a BORROWED snapshot (see FrameDescription): it is valid until the next compile, and
     *   its order IS the execution order - a backend keeps it, and a cyclic component is already removed and
     *   reported before the value is published.
     *
     * @warning With a frame thread (setFrameThreading) the value's command lists are filled by the ENGINE half, so
     *          reading them before `waitForFrame` is reading while another thread writes: wait for the frame first.
     *          Without one (the default) it is complete as soon as frame() returns.
     *
     * @return The value, valid until the next compile and borrowed throughout; empty before the first frame.
     */
    const FrameDescription& frameDescription() const noexcept;

    /** @brief Gets how many transient targets the current plan hands out (see PassDesc::target.name).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the image-table lock and returns one instant count.
     * - The witness of the compile owning transient storage: one per DISTINCT transient a frame declares
     *   (same identity and shape = ONE shared target), it does not grow with the frame count, and a shape
     *   change replaces rather than adds.
     *
     * @return Number of live transient targets.
     */
    std::size_t transientTargetCount() const noexcept;

    /** @brief Gets the transient target a declaration asked for, by its declared identity
     * (PassDesc::target.name).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the image-table lock and returns a borrowed target; the next compile may replace or retire it.
     * - A declared transient is owned by the compile, so this is how its OWNER reaches it (to preview it,
     *   read it back, or state a relationship the declaration cannot - "this target borrows that transient's
     *   depth" is a composition, RenderTarget::shareDepth its mechanism).
     * - The answer is the instance live NOW: re-ask after a pass-table change, because a transient is REPLACED
     *   when its declared shape moves (PassDesc::target.shape) - a handle kept across a resize describes a
     *   target the compile has already let go.
     * - The answer is BORROWED: what is guaranteed is "the instance that was live at this instant", not its
     *   survival.
     *
     * @param identity Identity a pass declared (its target name).
     * @return The target, or null when nothing declares that identity (including every call before the
     *         first compiled frame - a transient is the compile's product, not the build's).
     */
    rptr<RenderTarget> transientTarget(const String& identity) const;

    /** @brief Sets the DEFAULT program for content: what a drawable naming none of its own gets.
     *
     * @details
     * - THREAD [HOST SERIALIZED]: safe while a frame runs; serialize it with setDevice/initialize/shutdown. The backend is called with no engine lock held.
     * - A default, not an override: a drawable's own program (DrawItem::program, Geometry::setProgram,
     *   StateNode::setProgram) still wins. The name says so - "setContentProgram" would read as "shade all
     *   content with this".
     * - Forwarded to the backend (before initialize() it is the session's decision; on a running session
     *   the backend re-bakes the shading side).
     * - SAFE WHILE A FRAME IS IN FLIGHT (`G4` / C23): the program is taken as a VALUE here (its description, not the
     *   live object) and the backend reads it under its own lock, so a host may switch the default shading while a
     *   frame runs - the same family as the `publish` table, while `releaseContent` parks what it drops instead.
     *   SERIALISED WITH LIFECYCLE CHANGES: call it on the host/content thread, never concurrently with `setDevice`,
     *   `initialize` or `shutdown` (the session it forwards to changes in those verbs).
     * - The engine's default is forwardProgram(): a NAMED program, chosen once in the constructor - not a
     *   lookup that hides which shading a scene gets. Hand it flatForwardProgram() to shade flat, or null to
     *   decline: content without its own program is then reported and not drawn, never shaded with something
     *   the host did not name.
     *
     * @param program Program to use, or null for none.
     */
    void setDefaultContentProgram(sptr<const ShaderProgram> program);

    /** @brief Gets the default content program.
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: returns a copy taken under the composition state lock.
     *
     * @return The program, or null when content without its own program is declined.
     */
    sptr<const ShaderProgram> defaultContentProgram() const;

    /** @brief Releases the device's GPU residency of a content object the host still owns.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: copies the device snapshot under the composition lock and calls the device's release verb, which locks/parks internally
     *   and may report through a borrowed callback.
     * - The object remains valid and keeps its revision; the next frame that names it uploads, compiles or
     *   builds its tables again. This is the explicit release for a host under memory pressure that still
     *   wants to keep its logical content.
     * - Recognized content: Geometry, ShaderProgram and Texture - and, through the overloads below, the stream
     *   buffers a geometry reads. Materials keep no per-material GPU state (their values are packed into each draw's
     *   uniform buffer), so there is no material release overload. The release is scheduled through the backend's
     *   retirement queue (see RenderDevice::releaseContent), not done synchronously.
     * - The objects leave the tables at once and are destroyed only when the device proves no submission names them,
     *   so a release that lands while a frame is being recorded is the covered case (see RenderDevice::releaseContent).
     *   It is not a between-frames verb.
     * - It names the value the object has CACHED (`Geometry::cachedDescription()` / `ShaderProgram::cachedDescription()`)
     *   and never builds one, so it allocates nothing and writes no cache: a revision nobody has described has nothing
     *   resident, and a superseded revision ends at the frame end that finds its value ended.
     * - CALLBACK LIFETIME (`graphics-threading.md` 2.21 / C26): the backend may report through this engine's route
     *   while it releases; the host's sink runs borrowed and must keep the engine alive.
     *
     * @param content Content object to evict; null is refused.
     * @return true when the object was recognized and the release was accepted; false when it is not content,
     *         no device is bound, or the backend cannot park the release safely.
     */
    bool releaseContent(rptr<const Object> content);

    /** @brief Releases the GPU residency of the streams a geometry reads from @p buffer (see RenderDevice).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: copies the device snapshot under the composition lock and calls the device's release verb, which locks/parks internally
     *   and may report through a borrowed callback.
     * - The geometry that reads the buffer is NOT touched: only the GPU copy goes, and the next frame that draws
     *   it uploads the stream again. To drop every stream of a geometry, release the Geometry.
     *
     * @param buffer Vertex or instance stream buffer.
     * @return true when the buffer was recognized and the release was accepted.
     */
    bool releaseContent(const vn::Buffer<float>& buffer);

    /** @brief Releases the GPU residency of the index stream read from @p buffer (see RenderDevice).
     *
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: copies the device snapshot under the composition lock and calls the device's release verb, which locks/parks internally
     *   and may report through a borrowed callback.
     *
     * @param buffer Index buffer.
     * @return true when the buffer was recognized and the release was accepted.
     */
    bool releaseContent(const vn::Buffer<std::uint32_t>& buffer);

    /** @brief Gets the number of registered passes.
     *
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock.
     *
     * @return Number of rows in the engine's pass table.
     */
    std::size_t passCount() const;

    /** @brief Rebinds which scene a registered pass renders.
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: decides and applies under the phase gate; PlanWait::Refuse answers Refused while a frame records, PlanWait::Wait waits for
     *   the answer; an unregistered pass answers NotRegistered and changes nothing.
     * - The binding is written into the pass' declaration (`PassDesc::content`) - the same one storage a plan writes
     *   and the compile reads.
     * - A SHAPE CHANGE LIKE A PLAN (`G4` / C20): refused with `ContentBindOutcome::Status::Refused` while this engine
     *   is building or answering a frame, reported once per episode as `engine.pass.changed_during_frame`. The
     *   declaration is what a compile walks, so the two doors onto it answer the same rule instead of one of them
     *   being the unstated exception; the same call is accepted between frames. A caller whose bind must land asks
     *   the waiting form instead (the overload taking PlanWait::Wait, see PlanWait).
     *
     * @param pass    Pass in the engine's table (an empty handle answers NotRegistered).
     * @param content New content scene; null clears the binding (a base scene pass then draws nothing).
     * @return Which of the three answers this call got (see ContentBindOutcome): the declaration now states
     *         @p content, no such pass is registered, or a frame refused the change.
     */
    [[nodiscard]] ContentBindOutcome bindPassContent(const sptr<RenderPass>& pass, sptr<Scene> content);

    /** @brief Rebinds which scene @p pass renders, doing what @p wait states when a frame is being built or answered.
     *
     * @details
     * - THREAD [INTERVAL ENTRY]: decides and applies under the phase gate; PlanWait::Refuse answers Refused while a frame records, PlanWait::Wait waits for
     *   the answer; an unregistered pass answers NotRegistered and changes nothing.
     * - THE WAITING FORM OF THE CONTENT BIND: with #PlanWait::Wait the call waits for the frame in flight to be
     *   answered and rebinds between frames (refused only from inside that frame, which cannot wait for itself);
     *   with #PlanWait::Refuse it is exactly `bindPassContent(pass, content)`.
     *
     * @param pass    Pass in the engine's table (an empty handle answers NotRegistered).
     * @param content New content scene; null clears the binding.
     * @param wait    What the call does when a frame is being built or answered (see PlanWait).
     * @return Which of the three answers this call got (see ContentBindOutcome).
     */
    [[nodiscard]] ContentBindOutcome bindPassContent(const sptr<RenderPass>& pass, sptr<Scene> content, PlanWait wait);

    /** @brief Gets the content scene a registered pass renders.
     *
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the pass-table lock and returns a borrowed scene handle from the node's declaration.
     *
     * @param pass Pass in the engine's table (an empty handle answers nullptr).
     * @return The bound content, or nullptr when the pass has none or is not registered.
     */
    rptr<Scene> contentOf(const sptr<RenderPass>& pass) const;

    /** @brief Binds a render target to a published output name (a standing host binding).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the image-table lock; a frame already building keeps the bindings its head took, so the change lands on the next
     *   frame.
     * - The binding KEEPS until unpublish() (or another publish() replaces it) - unlike a pass' output,
     *   which is published once per frame: a host has no per-frame hook to re-publish from, so its binding
     *   must not be tied to a frame.
     * - Consumers declared by name resolve it, and an object-typed input addressing the same target is
     *   available too (a host binding counts as produced every frame). Publishing twice under one name
     *   replaces the binding - a host swapping what it offers, not a collision.
     * - A name can only be served by a target, so a null @p target is reported (once per name, until a real
     *   target is published or unpublish() withdraws the name) instead of ignored - the host would
     *   otherwise believe the name is served.
     *
     *
     * @param name   Output name consumers resolve against.
     * @param target Target to bind (a reference is kept; null is reported).
     */
    void publish(const String& name, sptr<RenderTarget> target);

    /** @brief Looks up a published render target by output name.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the image-table lock; the returned target is borrowed from the binding or the pass publication.
     * - A pass' publication from THIS frame wins over a host binding of the same name (the pass ran and its
     *   content is this frame's); otherwise a standing host binding answers.
     * - The tables it walks are locked, so a lookup racing a compile or another host's publish never tears. The
     *   answer is BORROWED - the target is kept alive by the binding it came from (or by the pass that published it),
     *   not by the value handed back.
     *
     * @param name Output name to look up.
     * @return The published target, or nullptr when nothing is published under @p name.
     */
    rptr<RenderTarget> resolve(const String& name) const;

    /** @brief Removes a HOST binding: the standing target published under @p name is withdrawn.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the image-table lock; a frame already building keeps the bindings its head took.
     * - A PASS' PUBLICATION IS NOT A HOST BINDING: it lives only for the frame that compiled it and is replaced or
     *   dropped at the next compile, so unpublishing a name only removes the host's standing binding; a pass output
     *   of the same name still serves this frame until the next frame is built.
     *
     * @param name Output name to remove (no-op when not published).
     */
    void unpublish(const String& name);

    /** @brief Creates the ONE render area this engine drives (see RenderArea).
     *
     * @details
     * - THREAD [CONTENT THREAD]: content-thread setup before frames; the host serializes it with lifecycle verbs, and the engine owns the area.
     * - ONE ENGINE, ONE AREA, OWNED HERE: the engine keeps the area it created, so the 1:1 relation has an owner
     *   instead of a paragraph of documentation, and the host holds a handle to the same object (dropping it does
     *   not destroy the area; the engine does). Filament's `Engine` and its `SwapChain`, and O3DE's `WindowContext`,
     *   are the same shape.
     * - A SECOND call answers null and says so once per episode: two areas on one engine would both declare the
     *   picture for one frame (they draw over each other, and only one's target is the frame's default framebuffer)
     *   while the other's size quietly drove the passes. A host that wants a second window builds a second engine; a
     *   device may serve several.
     * - The ENGINE OWNS the area it created; a host handle keeps it alive too, and the area observes this engine
     *   weakly: an area a host kept after the engine is gone answers "no presentation" instead of reaching into freed
     *   memory (the same weak-observer rule as the narrow handles).
     *
     * @param self The caller's own handle to this engine; the area observes it weakly (C6).
     * @return The area this engine now drives, or nullptr when it already drives one (reported once).
     */
    [[nodiscard]] sptr<RenderArea> createArea(const sptr<RenderEngine>& self);

  private:
    friend class RenderArea; // its one area: announces its size, and asks whether it is the one

    /** @brief Answers whether @p area is the one area this engine drives (see createArea).
     *
     * @details
     * - The question `RenderArea` asks before it lets a declaration through: an area another engine drives would
     *   present nothing at all, so the area says so once instead of silently dropping the picture (design: one
     *   engine, one area).
     *
     * @param area Area to check (null answers false).
     * @return true when @p area is this engine's own.
     */
    bool drivesArea(rptr<const RenderArea> area) const noexcept;

    /** @brief Compiles this frame's declarations into the table the frame runs from (see FrameTable).
     *
     * @details
     * - THE ONE PLACE A FRAME IS DECIDED (see detail::PassTable::compile): compiled every frame - no declaration
     *   tells the engine it moved, because reading the declarations IS the compile. The ORDER and WIRING and this
     *   set's PROBLEMS are the pass table's; the engine half's expansion follows below.
     *
     * @param frame The frame value to compile into (the pump's storage, borrowed for the call).
     */
    void compileFrame(detail::EngineFrame& frame);

    /** @brief Builds ONE frame's content half into @p frame (the pump's one frame value). */
    void buildContentHalf(detail::EngineFrame& frame);

    /** @brief Runs the frame's ENGINE half: the window half of the size, the expansion of every draw, execute/present.
     *
     * @details
     * - The seam `buildContentHalf` hands over (see `.ai/design/graphics-threading.md` 2.12): it touches the publications,
     *   the target and the device - never the content - so it is what runs on the engine thread.
     * - It takes the frame EXPLICITLY instead of reading a member: the build and the answer are two calls on one
     *   value with the hand-over between them, so passing the value is the seam.
     * - The size it hands the window half is the one the frame was LAID OUT on, not the surface's current size: an
     *   announcement that arrived while the frame was being built belongs to the next frame.
     *
     * @param frame The frame value to answer (borrowed; it outlives the call because it is the pump's frame value).
     */
    void runEngineHalf(detail::EngineFrame& frame);

    /** @brief Releases what a driving session holds: the frame in flight, the thread, the transients and the surface.
     *
     * @details
     * - THE BODY BOTH SPELLINGS SHARE (`G1`): `shutdown()` takes the interval first and answers a refusal to the
     *   host; the destructor calls this directly, because a destructor cannot be refused (`G4`) and the interval is
     *   free there by construction - every entry that runs host code holds a reference (see `frame` / `prepare`), so
     *   the last release always happens outside a frame.
     * - It finishes the frame in flight and stops the thread, so the caller must NOT be inside a frame's build or
     *   answer when it runs; `shutdown()`'s interval entry is what guarantees that for a host.
     */
    void teardown();

    /** @brief Runs one frame's engine half, turning a throw into a frame answer (see @ref runEngineHalf).
     *
     * @details
     * - THIS is what the pump is handed, in both modes, so a frame is answered exactly once whatever happens inside:
     *   inline the exception used to reach the host mid-`frame()`, and on a frame thread it left the thread function,
     *   which is `std::terminate` (design 2.12 - a frame is a value and is always answered).
     * - The failure is reported as `engine.frame.failed` and answered with #PresentOutcome::Failed: the frame is
     *   complete, the waiter wakes, and the picture is known not to have been drawn.
     *
     * @param frame The frame value to answer (borrowed; one of the pump's one frame value).
     */
    void answerEngineHalf(detail::EngineFrame& frame);

    /** @brief Reports why an engine half threw and answers its frame with #PresentOutcome::Failed.
     *
     * @param frame The frame that was being answered.
     * @param what  What was thrown, as the report's sentence says it.
     */
    void reportEngineHalfFailure(detail::EngineFrame& frame, const char* what);

    /** @brief Publishes one answered frame's outcome, its whole answer, and its completion.
     *
     * @details
     * - ONE WRITER for both an answered frame and a failed one: a host reading the answer must not have to know which
     *   produced it, and the completion a `waitForFrame` blocks on happens exactly here.
     * - The frame's PER-PASS COST is part of that answer (see `PassRow::record_micros`): it was measured on
     *   the frame's own value by both halves and is handed over here, under one lock, so a table read after
     *   `waitForFrame` reports the frame that just finished and a frame still in flight reports nothing new.
     *
     * @param frame The frame whose engine half is over (borrowed; `outcome` is already its answer).
     */
    void publishFrameAnswer(detail::EngineFrame& frame);

    /** @brief Answers the frame's draws: one expansion per described pass.
     *
     * @details
     * - The ENGINE HALF of a frame (design 2.12): every draw the compiled frame value described is asked of its source here,
     *   after every pass has been described - so one frame answers ONE publication (N16), and nothing in this
     *   function reads content: the content half already bound every scene draw to its publication (see
     *   detail::bindSceneDraws), so this half reads values only.
     * - What it costs per pass lands in @p frame's own `pass_costs`, beside the content half's share: the number
     *   belongs to the frame and is published with its answer, never into the plan.
     *
     * @param frame The frame whose draws to answer.
     */
    void expandFrameValue(detail::EngineFrame& frame);

    friend class PassRegistry;

    /** @brief The one apply body; @p scope invalid means the whole-session form (private distinction). */
    [[nodiscard]] PlanResult applyPlanInternal(const Plan& plan, PassScope scope, PlanScope mode, PlanWait wait);

    /** @brief Removes every pass owned by @p scope, or records the take-back for the next frame head.
     *
     * @details
     * - Ownership is ONE PASS TABLE with a PassScope value per entry (see PassChain): an entry is removed by its own
     *   name inside that scope, and taking a whole scope back is one walk.
     *
     * - THE ONE PASS-TABLE CHANGE THAT IS NEVER REFUSED (see `graphics-threading.md` 2.19): its caller is a destructor
     *   (`~PassChain`, `~SceneView`) and cannot retry, so between frames it is applied now and inside one it is
     *   DEFERRED to the next frame head - the first moment the table is nobody's to walk. A deferred take-back removes
     *   the entries that existed when it was asked for, never an entry registered after the ask.
     * - A frame already built or being answered keeps the plan it compiled: the passes hold their camera, content,
     *   program and target by strong reference, so a dead owner's passes are drawn once more at most - and the next
     *   frame no longer announces them.
     * - A DEFERRED TAKE-BACK RECORDS ITSELF IN A LIST THAT CAN GROW (`G10`), so this call may allocate and is not
     *   `noexcept`: its caller is a destructor (`~PassChain`, `~SceneView`) with no later call to retry, so under
     *   memory exhaustion that destructor terminates - the cost of never dropping a take-back.
     *
     * @param scope The contributor scope whose passes are taken back (an invalid scope is a no-op).
     */
    void removePassesOwnedBy(PassScope scope);

    /**
     * @brief Answers why this engine cannot drive a frame NOW, or nullopt when it is ready.
     *
     * @details
     * - Reads the composition state under `state_mutex_`; callers that will build or prepare re-check it while
     *   holding the frame interval, so a lifecycle change that landed between the fast answer and the claim is
     *   observed before any work (and before a frame id) is taken.
     *
     * @return `NoDevice`, `NotInitialized`, or nullopt when device, readiness and session are all present.
     */
    [[nodiscard]] std::optional<EngineNotReadyReason> notReadyReason() const;

    /** @brief Copies the attached device under the composition state lock (null when none is set). */
    [[nodiscard]] sptr<RenderBackend> deviceSnapshot() const;

    /** @brief Returns the first enabled pass that needs a target this backend cannot draw into.
     *
     * A backend reporting no off-screen support IGNORES a non-null target (see
     * RenderDevice::capabilities), so such a pass draws into the window instead of where the
     * pipeline expects it, and nothing else in the frame would notice (see frame(), the one caller).
     *
     * @return The first enabled pass with a non-null render target, or null when the backend supports
     *         targets or no pass asks for one.
     */
    rptr<const RenderPass> passNeedingAnUnsupportedTarget() const;

    // THE COMPOSITION STATE BELOW is read/written ONLY under `state_mutex_` for cross-thread snapshots, and its
    // mutating verbs (`setDevice`, `initialize`, `shutdown`, destructor) hold the frame interval across the change
    // (`graphics-threading.md` 2.24 / C28). The frame path may read it without the lock ONLY while it holds the
    // interval (a build) or while its answer is outstanding (the lifecycle verbs wait for that answer).
    mutable std::mutex state_mutex_;
    sptr<RenderBackend> device_;
    // THIS ENGINE'S FRAME DRIVER: borrowed from the device (RenderDevice::createFrameDriver) and returned to it
    // (RenderDevice::releaseFrameDriver) when the device is replaced or this engine dies. The device owns it, so a NULL
    // SESSION means the device could not hand one out - frames then answer NotInitialized rather than guess a driver.
    RenderFrameExecutor* session_{ nullptr };
    // The engine's ONE diagnostic route (see Diagnostics.hpp): the host's sink lives inside it, and the
    // backend the engine drives reports through this very instance (setDiagnosticsRoute), which is what
    // makes diagnosticCount() the whole truth instead of half of it.
    Diagnostics diagnostics_;
    // The shading a drawable that names no program gets. A named program, not an enum: set once in
    // the constructor to forwardProgram(), replaced by setDefaultContentProgram(), and null means "decline".
    sptr<const ShaderProgram> default_content_program_;
    // The shape the frame is laid out on, as the host announced it (see areaWidth / RenderArea::resize) lives with the
    // surface ledger (see detail::SurfaceLedger): the engine holds neither the size nor the area, only the handle that
    // composes them.
    // Monotonic content-frame token, announced to every rendered scene each
    // frame (Scene::setContentFrame): the passes of one frame that draw the same
    // scene through the same camera then share one tree walk instead of walking
    // it once per pass. 0 = no frame announced yet, which is also what a caller
    // that never renders sees (no memoising at all).
    std::uint64_t content_frame_       = 0;
    /// Ready to drive frames, written under the frame interval + `state_mutex_` (see the composition state block).
    bool          initialized_         = false;
    // The frame clock (see frameContext): the head of frame() takes one reading and keeps the interval between the two
    // most recent frames in `frame_context_`, which is what a consumer asking "how fast is this loop running" wants.
    // Measured here and nowhere else, so two overlays cannot window the same frame differently.
    FrameContext                           frame_context_{};
    std::chrono::steady_clock::time_point   last_frame_tick_{};
    bool                                    frame_tick_taken_ = false;
    /// Frame-start update callbacks, borrowed and content-thread state (see addFrameUpdate / frame()).
    std::vector<rptr<FrameUpdate>>          frame_updates_;
    /**
     * @brief Takes the frame clock's one reading and records the interval since the previous one (see frameContext).
     */
    void advanceFrameClock() noexcept;
    // The one area this engine drives, its announced size and the target a frame presents through: OWNED by the
    // surface ledger, because a 1:1 relation needs one of its two ends to own it. The engine reads a target from it -
    // the engine owns no window and no handle (see the class contract).
    std::unique_ptr<detail::SurfaceLedger> surface_;
    /// "The borrowed device is not up" is one condition too (see initialize): re-armed when a device is set, so the
    /// same device answering the same thing does not say it twice, and a different one gets its own say.
    ReportOnce device_not_up_{};
    // The episode of "the backend cannot draw the off-screen targets the pipeline asks for" (see frame()):
    // said once, re-armed the moment no enabled pass needs a target. The shared helper, like every other
    // one-condition episode in this class.
    ReportOnce unsupported_target_reported_{};

    /// The frame's image tables: host bindings, this frame's productions/publications, and transients. Kept
    /// out of the engine so passes, ordering and the compile stay the engine's only business (see
    /// FrameResources).
    std::unique_ptr<detail::FrameResources> resources_;

    /// THE FRAME PUMP: the frame numbers, the one frame value, the thread that may run the engine half, and the
    /// answer a host waits for (see detail::FramePump).
    std::unique_ptr<detail::FramePump> pump_;

    /// The episode of the "the pass table cannot change during a frame" report (see beginPassTableChange).
    ReportOnce pass_table_change_episode_;

    /// The episode of "setFrameThreading() was asked from this engine's own frame thread" (see setFrameThreading).
    ReportOnce frame_thread_change_episode_;

    /// The episode of "shutdown() was asked from inside a frame (or beside one)" (see shutdown).
    ReportOnce shutdown_episode_;

    /// The episode of "setDevice() was asked from inside the frame interval and waited for itself" (see setDevice).
    ReportOnce device_change_episode_{};

    /// The episode of "initialize() was asked from the thread that already holds the frame interval" (see initialize).
    ReportOnce initialize_episode_{};

    /**
     * @brief Decides whether a pass-table change may be applied now, and answers the gate that keeps it so.
     *
     * @details
     * - THE ONE PLACE THE RULE IS SPELLED OUT (design graphics-threading.md 2.12, C20): the pass entries, the resources
     *   table and the backend's retained state are what a compile walks - the content half's, inline and on the frame
     *   thread alike - so a change that lands inside either half is REFUSED rather than applied to a list something is
     *   already reading.
     * - WHY IT ANSWERS A LOCK AND NOT A BOOL (`G1`): the decision and the change must be one step. A bare "may I?"
     *   that the caller then acts on lets a compile begin between the two, which is exactly the window the old
     *   runner-based predicate left open. The gate is the pump's phase lock, so a frame cannot start building between
     *   the answer and the apply.
     * - @p wait IS THE CALLER'S ANSWER TO "A FRAME RECORDS" (see PlanWait): #PlanWait::Refuse answers empty at once;
     *   #PlanWait::Wait takes the gate by waiting for the frame in flight (FramePump::waitPhaseGate), so the wait is
     *   part of the same critical section and a call from the interval's own thread is still refused (a thread cannot
     *   wait for itself). Both forms report the same episode.
     * - Private on purpose: it is the engine's own guard, not a question a host asks.
     * - ONE REPORT PER EPISODE: a host that forgot to wait hears it the first time; an accepted change re-arms it, so a
     *   second, separate mistake still speaks.
     *
     * @param verb Name of the refused call, for the sentence.
     * @param wait What the call does when a frame is being built or answered (see PlanWait).
     * @return The gate to hold while applying (empty: refused, and the episode has been reported if it should speak).
     */
    [[nodiscard]] std::optional<std::unique_lock<std::mutex>> beginPassTableChange(const char* verb, PlanWait wait);
    /// The last ANSWERED frame's whole answer and its per-pass cost live with the pump (see detail::FramePump), beside
    /// the completion number they are published with - one unit owns "what a host reads about the frame that just
    /// finished".
    // THE PUBLICATION CHANNEL. Its verbs are the content side's (see detail::PublicationStore): publish, bind, and the
    // lookup the frame's bind step does - so a frame value crosses with publications in it, never with live content
    // (G2/G12), and the engine half's only call on it is `beginFrame` (the token the per-view memos share).
    std::unique_ptr<detail::PublicationStore> publications_;
    /// THE PASS TABLE: the registered passes, the plan diff and the compile (see detail::PassTable). It borrows the
    /// route, the publication store and the image tables above, so it is constructed after them - and the engine
    /// composes it while holding none of its tables.
    std::unique_ptr<detail::PassTable> pass_table_;
};

VN_GRAPHICS_NS_END
